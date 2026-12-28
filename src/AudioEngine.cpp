#define MA_IMPLEMENTATION
#include "miniaudio.h"

#include "AudioEngine.h"
#include "Models.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr ma_uint32 kEngineChannels = 2;
constexpr ma_uint32 kEngineSampleRate = 44100;
constexpr float kVolumeRampCoeff = 0.008f;   // smooth per-sample volume ramp (~3 ms)
constexpr float kMuteDecayFactor = 0.965f;   // clickless tail decay if callback lock contended
constexpr float kPiF = 3.14159265358979323846f;

void DeviceDataCallback(ma_device* pDevice, void* pOutput, const void* /*pInput*/, ma_uint32 frameCount) {
    if (!pDevice || !pOutput || frameCount == 0) return;
    auto* self = static_cast<AudioEngine*>(pDevice->pUserData);
    auto* out = static_cast<float*>(pOutput);
    const ma_uint32 channels = pDevice->playback.channels > 0 ? pDevice->playback.channels : kEngineChannels;
    if (!self) {
        std::memset(out, 0, static_cast<size_t>(frameCount) * channels * sizeof(float));
        return;
    }
    self->RenderAudioFrames(out, frameCount, channels);
}

} // namespace

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
    Shutdown();
}

void AudioEngine::ResetAgcState() {
    normRmsSq_ = 0.025f;
    normGain_ = 1.0f;
}

int AudioEngine::GetFadeOutFrames() const {
    const uint32_t sr = std::clamp(engineSampleRate_.load(std::memory_order_relaxed), 8000u, 384000u);
    return std::max(64, static_cast<int>(std::lround(static_cast<double>(sr) * (kFadeOutMs * 0.001))));
}

int AudioEngine::GetSilenceFrames() const {
    const uint32_t sr = std::clamp(engineSampleRate_.load(std::memory_order_relaxed), 8000u, 384000u);
    return std::max(32, static_cast<int>(std::lround(static_cast<double>(sr) * (kSilenceMs * 0.001))));
}

int AudioEngine::GetFadeInFrames() const {
    const uint32_t sr = std::clamp(engineSampleRate_.load(std::memory_order_relaxed), 8000u, 384000u);
    return std::max(64, static_cast<int>(std::lround(static_cast<double>(sr) * (kFadeInMs * 0.001))));
}

void AudioEngine::ArmFadeOutLocked(PendingAction action) {
    pendingAction_.store(static_cast<int>(action), std::memory_order_release);
    actionExecutedInSilence_.store(false, std::memory_order_release);

    const int fadeOutFrames = GetFadeOutFrames();
    const int silFrames = GetSilenceFrames();
    const int fadeInFrames = GetFadeInFrames();

    std::lock_guard<std::mutex> stLock(stateMutex_);
    const auto curState = static_cast<TransitionState>(state_.load(std::memory_order_relaxed));
    if (curState == TransitionState::SeekAndSilence) {
        // Already in exact 0.0f silence bridge: re-arm execution cleanly without clicking.
        silenceCounter_.store(silFrames, std::memory_order_relaxed);
        stateSeq_.fetch_add(1, std::memory_order_release);
        return;
    }
    if (curState == TransitionState::FadeOut) {
        // Keep ongoing fade-out ramp running smoothly until fadeGain reaches 0.0f.
        return;
    }
    if (curState == TransitionState::FadeIn) {
        // Reverse cleanly from current partial fade-in position so waveform never jumps.
        const int remIn = std::clamp(fadeCounter_.load(std::memory_order_relaxed), 0, fadeInFrames);
        const float curFadeFrac = 1.0f - static_cast<float>(remIn) / static_cast<float>(fadeInFrames);
        const int startOut = std::max(1, static_cast<int>(std::lround(curFadeFrac * static_cast<float>(fadeOutFrames))));
        fadeCounter_.store(startOut, std::memory_order_relaxed);
        silenceCounter_.store(0, std::memory_order_relaxed);
        state_.store(static_cast<int>(TransitionState::FadeOut), std::memory_order_relaxed);
        stateSeq_.fetch_add(1, std::memory_order_release);
        return;
    }
    fadeCounter_.store(fadeOutFrames, std::memory_order_relaxed);
    silenceCounter_.store(0, std::memory_order_relaxed);
    state_.store(static_cast<int>(TransitionState::FadeOut), std::memory_order_relaxed);
    stateSeq_.fetch_add(1, std::memory_order_release);
}

void AudioEngine::ArmFadeInLocked() {
    const int fadeOutFrames = GetFadeOutFrames();
    const int fadeInFrames = GetFadeInFrames();

    std::lock_guard<std::mutex> stLock(stateMutex_);
    const auto curState = static_cast<TransitionState>(state_.load(std::memory_order_relaxed));
    if (curState == TransitionState::FadeOut) {
        // Reverse cleanly from current partial fade-out gain so amplitude never jumps.
        const int remOut = std::clamp(fadeCounter_.load(std::memory_order_relaxed), 0, fadeOutFrames);
        const float curFadeFrac = static_cast<float>(remOut) / static_cast<float>(fadeOutFrames);
        const int remIn = std::max(1, static_cast<int>(std::lround((1.0f - curFadeFrac) * static_cast<float>(fadeInFrames))));
        fadeCounter_.store(remIn, std::memory_order_relaxed);
        silenceCounter_.store(0, std::memory_order_relaxed);
        state_.store(static_cast<int>(TransitionState::FadeIn), std::memory_order_relaxed);
        stateSeq_.fetch_add(1, std::memory_order_release);
        return;
    }
    if (curState == TransitionState::FadeIn) {
        return;
    }
    fadeCounter_.store(fadeInFrames, std::memory_order_relaxed);
    silenceCounter_.store(0, std::memory_order_relaxed);
    state_.store(static_cast<int>(TransitionState::FadeIn), std::memory_order_relaxed);
    stateSeq_.fetch_add(1, std::memory_order_release);
}

void AudioEngine::ExecutePendingActionInCallback() {
    const auto action = static_cast<PendingAction>(pendingAction_.exchange(static_cast<int>(PendingAction::None), std::memory_order_acq_rel));
    if (action == PendingAction::None) {
        return;
    }

    // Reset AGC/normalizer to neutral during pure zero-silence before new decoder frames arrive.
    ResetAgcState();
    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;

    ma_sound* cur = sounds_[activeSlot_];

    switch (action) {
    case PendingAction::Seek: {
        if (hasSound_ && cur) {
            ma_uint64 targetFrame = 0;
            if (pendingSeekFrameValid_.load(std::memory_order_acquire)) {
                targetFrame = pendingSeekFrame_.load(std::memory_order_acquire);
            } else {
                const double sec = std::max(0.0, pendingSeekSeconds_.load(std::memory_order_acquire));
                const ma_uint32 sr = activeSampleRate_ > 0 ? activeSampleRate_ : kEngineSampleRate;
                targetFrame = static_cast<ma_uint64>(sec * static_cast<double>(sr));
            }
            const bool wasPlaying = isPlaying_;
            suppressEndedCheck_ = true;
            ma_sound_stop(cur);
            ma_sound_seek_to_pcm_frame(cur, targetFrame);
            if (wasPlaying) {
                ma_sound_start(cur);
                if (ma_sound_at_end(cur)) {
                    isPlaying_ = false;
                    seekRequestedEnd_.store(true, std::memory_order_release);
                }
            }
            suppressEndedCheck_ = false;
        }
        break;
    }
    case PendingAction::Restart: {
        if (hasSound_ && cur) {
            suppressEndedCheck_ = true;
            ma_sound_stop(cur);
            ma_sound_seek_to_pcm_frame(cur, 0);
            if (ma_sound_start(cur) == MA_SUCCESS) {
                isPlaying_ = true;
            }
            suppressEndedCheck_ = false;
        }
        break;
    }
    case PendingAction::Pause: {
        suppressEndedCheck_ = true;
        if (hasSound_ && cur) {
            ma_sound_stop(cur);
        }
        isPlaying_ = false;
        suppressEndedCheck_ = false;
        break;
    }
    case PendingAction::SeekEnd: {
        suppressEndedCheck_ = true;
        if (hasSound_ && cur) {
            ma_sound_stop(cur);
        }
        isPlaying_ = false;
        suppressEndedCheck_ = false;
        seekRequestedEnd_.store(true, std::memory_order_release);
        break;
    }
    case PendingAction::Stop: {
        suppressEndedCheck_ = true;
        DestroySlotLocked(0);
        DestroySlotLocked(1);
        hasSound_ = false;
        isPlaying_ = false;
        cachedDurationSeconds_ = 0.0;
        currentFilePath_.clear();
        suppressEndedCheck_ = false;
        break;
    }
    case PendingAction::SwitchTrack: {
        if (pendingSound_) {
            const int oldSlot = activeSlot_;
            const int nextSlot = 1 - activeSlot_;
            DestroySlotLocked(nextSlot);
            if (sounds_[oldSlot] && slotAllocated_[oldSlot]) {
                ma_sound_stop(sounds_[oldSlot]);
                DestroySlotLocked(oldSlot);
            }
            ma_sound* next = pendingSound_;
            pendingSound_ = nullptr;
            if (ma_sound_start(next) == MA_SUCCESS) {
                ma_uint32 sr = kEngineSampleRate;
                ma_sound_get_data_format(next, nullptr, nullptr, &sr, nullptr, 0);
                activeSampleRate_ = (sr > 0) ? sr : kEngineSampleRate;
                sounds_[nextSlot] = next;
                slotAllocated_[nextSlot] = true;
                slotFilePath_[nextSlot] = pendingSoundPath_;
                activeSlot_ = nextSlot;
                cachedDurationSeconds_ = pendingSoundDuration_;
                currentFilePath_ = pendingSoundPath_;
                hasSound_ = true;
                isPlaying_ = true;
                suppressEndedCheck_ = false;
                seekRequestedEnd_.store(false, std::memory_order_release);
            } else {
                ma_sound_uninit(next);
                delete next;
                hasSound_ = false;
                isPlaying_ = false;
            }
            pendingSoundPath_.clear();
            pendingSoundDuration_ = 0.0;
        }
        break;
    }
    case PendingAction::None:
        break;
    }
}

void AudioEngine::RenderAudioFrames(float* pOutput, uint32_t frameCount, uint32_t channels) {
    const uint32_t chCount = (channels > 0) ? channels : 2;
    const float targetVol = std::clamp(targetVolume_.load(std::memory_order_relaxed), 0.0f, 1.0f);

    std::unique_lock<std::mutex> cbLock(audioCbMutex_, std::try_to_lock);
    if (!cbLock.owns_lock() || !engine_) {
        for (uint32_t i = 0; i < frameCount; ++i) {
            prevOut_[0] *= kMuteDecayFactor;
            prevOut_[1] *= kMuteDecayFactor;
            if (std::fabs(prevOut_[0]) < 1e-6f) prevOut_[0] = 0.0f;
            if (std::fabs(prevOut_[1]) < 1e-6f) prevOut_[1] = 0.0f;
            for (uint32_t c = 0; c < chCount; ++c) {
                pOutput[i * chCount + c] = prevOut_[c < 2 ? c : 1];
            }
        }
        return;
    }

    const int fadeOutFrames = GetFadeOutFrames();
    const int silFrames = GetSilenceFrames();
    const int fadeInFrames = GetFadeInFrames();

    uint64_t startSeq = 0;
    TransitionState st = TransitionState::Playing;
    int fadeCnt = 0;
    int silCnt = 0;
    {
        std::lock_guard<std::mutex> stLock(stateMutex_);
        startSeq = stateSeq_.load(std::memory_order_relaxed);
        st = static_cast<TransitionState>(state_.load(std::memory_order_relaxed));
        fadeCnt = fadeCounter_.load(std::memory_order_relaxed);
        silCnt = silenceCounter_.load(std::memory_order_relaxed);
    }

    // Pull audio frames from miniaudio engine only when not strictly emitting zero silence.
    // Even during FadeOut we pull live samples so the curve ramps real audio down smoothly to 0.0f.
    ma_uint64 framesRead = 0;
    if (st != TransitionState::SeekAndSilence) {
        const ma_result res = ma_engine_read_pcm_frames(engine_, pOutput, frameCount, &framesRead);
        if (res != MA_SUCCESS || framesRead < frameCount) {
            const size_t start = static_cast<size_t>(res == MA_SUCCESS ? framesRead : 0) * chCount;
            const size_t total = static_cast<size_t>(frameCount) * chCount;
            if (start < total) {
                std::memset(pOutput + start, 0, (total - start) * sizeof(float));
            }
        }
    } else {
        std::memset(pOutput, 0, static_cast<size_t>(frameCount) * chCount * sizeof(float));
    }

    const bool normEnabled = normalizationEnabled_.load(std::memory_order_relaxed);
    constexpr float kTargetRms = 0.158f;
    constexpr float kRmsEnvCoeff = 0.00045f;
    constexpr float kAttackCoeff = 0.00065f;
    constexpr float kReleaseCoeff = 0.00005f;

    uint32_t wp = fftWritePos_.load(std::memory_order_relaxed);
    bool pulledPostSeekBuffer = (st != TransitionState::SeekAndSilence);

    for (uint32_t i = 0; i < frameCount; ++i) {
        currentGain_ += (targetVol - currentGain_) * kVolumeRampCoeff;

        float fadeGain = 1.0f;

        if (st == TransitionState::FadeOut) {
            if (fadeCnt > 0) {
                const float t = static_cast<float>(fadeCnt) / static_cast<float>(fadeOutFrames);
                fadeGain = 0.5f - 0.5f * std::cos(std::clamp(t, 0.0f, 1.0f) * kPiF);
                --fadeCnt;
            }
            if (fadeCnt <= 0) {
                fadeGain = 0.0f;
                st = TransitionState::SeekAndSilence;
                silCnt = silFrames;
                actionExecutedInSilence_.store(false, std::memory_order_release);
            }
        } else if (st == TransitionState::SeekAndSilence) {
            fadeGain = 0.0f;
            if (!actionExecutedInSilence_.exchange(true, std::memory_order_acq_rel)) {
                // Execute seek / track swap / pause / stop strictly while fadeGain == 0.0f
                ExecutePendingActionInCallback();
            }
            if (silCnt > 0) {
                --silCnt;
            }
            if (silCnt <= 0) {
                // Transition to FadeIn only if playback is active; stay silent on Pause/Stop/End.
                if (hasSound_ && isPlaying_) {
                    st = TransitionState::FadeIn;
                    fadeCnt = fadeInFrames;
                    // Pull fresh decoded frames starting at exact new PCM position for the remainder of this block
                    if (!pulledPostSeekBuffer && i + 1 < frameCount) {
                        const uint32_t remFrames = frameCount - (i + 1);
                        ma_uint64 freshRead = 0;
                        float* dst = pOutput + static_cast<size_t>(i + 1) * chCount;
                        const ma_result r2 = ma_engine_read_pcm_frames(engine_, dst, remFrames, &freshRead);
                        if (r2 != MA_SUCCESS || freshRead < remFrames) {
                            const size_t start = static_cast<size_t>(r2 == MA_SUCCESS ? freshRead : 0) * chCount;
                            const size_t total = static_cast<size_t>(remFrames) * chCount;
                            if (start < total) {
                                std::memset(dst + start, 0, (total - start) * sizeof(float));
                            }
                        }
                        pulledPostSeekBuffer = true;
                    }
                } else {
                    st = TransitionState::Playing;
                    fadeCnt = 0;
                }
            }
        } else if (st == TransitionState::FadeIn) {
            if (fadeCnt > 0) {
                const float t = 1.0f - (static_cast<float>(fadeCnt) / static_cast<float>(fadeInFrames));
                fadeGain = 0.5f - 0.5f * std::cos(std::clamp(t, 0.0f, 1.0f) * kPiF);
                --fadeCnt;
            }
            if (fadeCnt <= 0) {
                st = TransitionState::Playing;
                fadeGain = 1.0f;
            }
        }

        if (fadeGain <= 0.0f) {
            for (uint32_t c = 0; c < chCount; ++c) {
                pOutput[i * chCount + c] = 0.0f;
            }
            prevOut_[0] = 0.0f;
            prevOut_[1] = 0.0f;
            fftRing_[wp & (kFftRingSize - 1)] = 0.0f;
            ++wp;
            continue;
        }

        // If we entered FadeIn from SeekAndSilence on the last frame of this buffer, output 0.0f cleanly.
        if (!pulledPostSeekBuffer) {
            for (uint32_t c = 0; c < chCount; ++c) {
                pOutput[i * chCount + c] = 0.0f;
            }
            prevOut_[0] = 0.0f;
            prevOut_[1] = 0.0f;
            fftRing_[wp & (kFftRingSize - 1)] = 0.0f;
            ++wp;
            continue;
        }

        float rawL = pOutput[i * chCount + 0];
        float rawR = (chCount > 1) ? pOutput[i * chCount + 1] : rawL;

        float agcGain = 1.0f;
        if (normEnabled) {
            const float power = 0.5f * (rawL * rawL + rawR * rawR);
            if (power > 1e-6f) {
                normRmsSq_ += (power - normRmsSq_) * kRmsEnvCoeff;
            }
            const float rms = std::sqrt(std::max(normRmsSq_, 1e-6f));
            const float desiredGain = std::clamp(kTargetRms / rms, 0.35f, 3.2f);
            const float coeff = (desiredGain < normGain_) ? kAttackCoeff : kReleaseCoeff;
            normGain_ += (desiredGain - normGain_) * coeff;
            agcGain = normGain_;
        } else {
            normGain_ += (1.0f - normGain_) * 0.002f;
            agcGain = normGain_;
        }

        fftRing_[wp & (kFftRingSize - 1)] = std::clamp(0.5f * (rawL + rawR) * agcGain * fadeGain, -1.0f, 1.0f);
        ++wp;

        const float g = currentGain_ * fadeGain * agcGain;
        float sampleL = rawL * g;
        float sampleR = rawR * g;

        if (normEnabled) {
            auto softLimit = [](float x) -> float {
                const float ax = std::fabs(x);
                if (ax <= 0.88f) return x;
                const float sgn = (x < 0.0f) ? -1.0f : 1.0f;
                return sgn * (0.88f + 0.11f * std::tanh((ax - 0.88f) / 0.11f));
            };
            sampleL = softLimit(sampleL);
            sampleR = softLimit(sampleR);
        }

        pOutput[i * chCount + 0] = std::clamp(sampleL, -0.999f, 0.999f);
        if (chCount > 1) {
            pOutput[i * chCount + 1] = std::clamp(sampleR, -0.999f, 0.999f);
        }
        for (uint32_t c = 2; c < chCount; ++c) {
            pOutput[i * chCount + c] = std::clamp(pOutput[i * chCount + c] * g, -0.999f, 0.999f);
        }

        prevOut_[0] = pOutput[i * chCount + 0];
        prevOut_[1] = (chCount > 1) ? pOutput[i * chCount + 1] : prevOut_[0];
    }

    fftWritePos_.store(wp, std::memory_order_release);
    {
        // Only commit evolved counters back if the UI thread did not arm a newer transition mid-block.
        std::lock_guard<std::mutex> stLock(stateMutex_);
        if (stateSeq_.load(std::memory_order_relaxed) == startSeq) {
            fadeCounter_.store(fadeCnt, std::memory_order_relaxed);
            silenceCounter_.store(silCnt, std::memory_order_relaxed);
            state_.store(static_cast<int>(st), std::memory_order_relaxed);
        }
    }
}

bool AudioEngine::Init() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) return true;

    engine_ = new ma_engine();
    ma_engine_config cfg = ma_engine_config_init();
    cfg.noDevice = MA_TRUE;
    cfg.channels = kEngineChannels;
    cfg.sampleRate = kEngineSampleRate;
    if (ma_engine_init(&cfg, engine_) != MA_SUCCESS) {
        delete engine_;
        engine_ = nullptr;
        return false;
    }

    ma_engine_set_volume(engine_, 1.0f);

    device_ = new ma_device();
    ma_device_config dcfg = ma_device_config_init(ma_device_type_playback);
    dcfg.playback.format = ma_format_f32;
    dcfg.playback.channels = kEngineChannels;
    dcfg.sampleRate = kEngineSampleRate;
    dcfg.dataCallback = DeviceDataCallback;
    dcfg.pUserData = this;

    if (ma_device_init(nullptr, &dcfg, device_) != MA_SUCCESS) {
        delete device_;
        device_ = nullptr;
        ma_engine_uninit(engine_);
        delete engine_;
        engine_ = nullptr;
        return false;
    }

    engineSampleRate_.store(device_->sampleRate > 0 ? device_->sampleRate : kEngineSampleRate, std::memory_order_relaxed);
    fftRing_.fill(0.0f);
    fftWritePos_.store(0, std::memory_order_relaxed);
    currentGain_ = std::clamp(volume_, 0.0f, 1.0f);
    targetVolume_.store(currentGain_, std::memory_order_relaxed);
    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;
    ResetAgcState();
    {
        std::lock_guard<std::mutex> stLock(stateMutex_);
        state_.store(static_cast<int>(TransitionState::Playing), std::memory_order_relaxed);
        fadeCounter_.store(0, std::memory_order_relaxed);
        silenceCounter_.store(0, std::memory_order_relaxed);
        stateSeq_.fetch_add(1, std::memory_order_release);
    }
    pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_relaxed);
    pendingSeekFrameValid_.store(false, std::memory_order_relaxed);
    actionExecutedInSilence_.store(false, std::memory_order_relaxed);
    seekRequestedEnd_.store(false, std::memory_order_relaxed);

    if (ma_device_start(device_) != MA_SUCCESS) {
        ma_device_uninit(device_);
        delete device_;
        device_ = nullptr;
        ma_engine_uninit(engine_);
        delete engine_;
        engine_ = nullptr;
        return false;
    }

    initialized_ = true;
    return true;
}

void AudioEngine::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    suppressEndedCheck_ = true;
    pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);

    if (device_) {
        ma_device_stop(device_);
        ma_device_uninit(device_);
        delete device_;
        device_ = nullptr;
    }

    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        if (pendingSound_) {
            ma_sound_uninit(pendingSound_);
            delete pendingSound_;
            pendingSound_ = nullptr;
        }
        pendingSoundPath_.clear();
        pendingSoundDuration_ = 0.0;
        DestroySlotLocked(0);
        DestroySlotLocked(1);
        hasSound_ = false;
        isPlaying_ = false;
        cachedDurationSeconds_ = 0.0;
        currentFilePath_.clear();
        if (engine_) {
            ma_engine_uninit(engine_);
            delete engine_;
            engine_ = nullptr;
        }
    }

    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;
    {
        std::lock_guard<std::mutex> stLock(stateMutex_);
        state_.store(static_cast<int>(TransitionState::Playing), std::memory_order_relaxed);
        fadeCounter_.store(0, std::memory_order_relaxed);
        silenceCounter_.store(0, std::memory_order_relaxed);
        stateSeq_.fetch_add(1, std::memory_order_release);
    }
    initialized_ = false;
}

void AudioEngine::DestroySlotLocked(int slot) {
    if (slot < 0 || slot > 1) return;
    if (sounds_[slot]) {
        ma_sound_stop(sounds_[slot]);
        ma_sound_uninit(sounds_[slot]);
        delete sounds_[slot];
        sounds_[slot] = nullptr;
    }
    slotAllocated_[slot] = false;
    slotFilePath_[slot].clear();
}

void AudioEngine::ReleaseFileLock(const std::string& utf8Path) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string normTarget = utf8Path.empty() ? std::string() : TextUtil::NormalizePathForCompare(utf8Path);
    const std::string normCur = currentFilePath_.empty() ? std::string() : TextUtil::NormalizePathForCompare(currentFilePath_);

    bool matchesAny = utf8Path.empty() || (!normCur.empty() && normCur == normTarget);
    if (!matchesAny) {
        for (int i = 0; i < 2; ++i) {
            if (slotAllocated_[i] && !slotFilePath_[i].empty() &&
                TextUtil::NormalizePathForCompare(slotFilePath_[i]) == normTarget) {
                matchesAny = true;
                break;
            }
        }
    }
    if (!matchesAny && !pendingSoundPath_.empty() &&
        TextUtil::NormalizePathForCompare(pendingSoundPath_) == normTarget) {
        matchesAny = true;
    }
    if (!matchesAny) return;

    suppressEndedCheck_ = true;
    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);
        if (pendingSound_) {
            if (utf8Path.empty() || TextUtil::NormalizePathForCompare(pendingSoundPath_) == normTarget) {
                ma_sound_uninit(pendingSound_);
                delete pendingSound_;
                pendingSound_ = nullptr;
                pendingSoundPath_.clear();
                pendingSoundDuration_ = 0.0;
            }
        }
        if (utf8Path.empty() || (!normCur.empty() && normCur == normTarget)) {
            DestroySlotLocked(0);
            DestroySlotLocked(1);
            hasSound_ = false;
            isPlaying_ = false;
            cachedDurationSeconds_ = 0.0;
            currentFilePath_.clear();
        } else {
            for (int i = 0; i < 2; ++i) {
                if (slotAllocated_[i] && !slotFilePath_[i].empty() &&
                    TextUtil::NormalizePathForCompare(slotFilePath_[i]) == normTarget) {
                    DestroySlotLocked(i);
                    if (i == activeSlot_) {
                        hasSound_ = false;
                        isPlaying_ = false;
                        cachedDurationSeconds_ = 0.0;
                        currentFilePath_.clear();
                    }
                }
            }
        }
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;
        {
            std::lock_guard<std::mutex> stLock(stateMutex_);
            state_.store(static_cast<int>(TransitionState::Playing), std::memory_order_relaxed);
            fadeCounter_.store(0, std::memory_order_relaxed);
            silenceCounter_.store(0, std::memory_order_relaxed);
            stateSeq_.fetch_add(1, std::memory_order_release);
        }
    }
}

void AudioEngine::FadeOutAndReleaseFileLock(const std::string& utf8Path) {
    if (utf8Path.empty()) {
        ReleaseFileLock({});
        return;
    }

    bool needWait = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::string normTarget = TextUtil::NormalizePathForCompare(utf8Path);
        const std::string normCur = currentFilePath_.empty() ? std::string() : TextUtil::NormalizePathForCompare(currentFilePath_);
        const bool matchesCurrent = (!normCur.empty() && normCur == normTarget);
        if (matchesCurrent && hasSound_ && isPlaying_) {
            ArmFadeOutLocked(PendingAction::Pause);
            needWait = true;
        }
    }

    if (needWait) {
        // Poll atomically for up to ~60 ms until the real-time callback finishes FadeOut -> Pause silence bridge.
        for (int attempt = 0; attempt < 30; ++attempt) {
            const auto st = static_cast<TransitionState>(state_.load(std::memory_order_acquire));
            const auto pa = static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire));
            if (pa == PendingAction::None && (st == TransitionState::Playing || st == TransitionState::SeekAndSilence)) {
                break;
            }
            Sleep(2);
        }
        Sleep(4);
    }

    ReleaseFileLock(utf8Path);
}

bool AudioEngine::PlayFileAtPosition(const std::string& utf8Path, double startSeconds, bool startPlaying) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !engine_ || utf8Path.empty()) {
        return false;
    }

    const std::wstring widePath = TextUtil::Utf8ToWide(utf8Path);
    if (widePath.empty()) {
        return false;
    }

    auto* newSound = new ma_sound();
    const ma_uint32 flags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;
    if (ma_sound_init_from_file_w(engine_, widePath.c_str(), flags, nullptr, nullptr, newSound) != MA_SUCCESS) {
        delete newSound;
        return false;
    }

    ma_sound_set_volume(newSound, 1.0f);

    float lengthSeconds = 0.0f;
    double newDuration = 0.0;
    if (ma_sound_get_length_in_seconds(newSound, &lengthSeconds) == MA_SUCCESS && lengthSeconds > 0.0f) {
        newDuration = static_cast<double>(lengthSeconds);
    }
    ma_uint32 sr = kEngineSampleRate;
    ma_sound_get_data_format(newSound, nullptr, nullptr, &sr, nullptr, 0);
    if (sr == 0) sr = kEngineSampleRate;

    const double clampedPos = std::clamp(startSeconds, 0.0, std::max(0.0, newDuration));
    if (clampedPos > 0.0) {
        const ma_uint64 targetFrame = static_cast<ma_uint64>(clampedPos * static_cast<double>(sr));
        ma_sound_seek_to_pcm_frame(newSound, targetFrame);
    }

    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        if (pendingSound_) {
            ma_sound_uninit(pendingSound_);
            delete pendingSound_;
            pendingSound_ = nullptr;
            pendingSoundPath_.clear();
            pendingSoundDuration_ = 0.0;
        }

        const int oldSlot = activeSlot_;
        const int nextSlot = 1 - activeSlot_;
        DestroySlotLocked(nextSlot);
        if (sounds_[oldSlot] && slotAllocated_[oldSlot]) {
            DestroySlotLocked(oldSlot);
        }

        ResetAgcState();
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;

        if (startPlaying) {
            if (ma_sound_start(newSound) != MA_SUCCESS) {
                ma_sound_uninit(newSound);
                delete newSound;
                return false;
            }
        }

        sounds_[nextSlot] = newSound;
        slotAllocated_[nextSlot] = true;
        slotFilePath_[nextSlot] = utf8Path;
        activeSlot_ = nextSlot;
        activeSampleRate_ = sr;
        cachedDurationSeconds_ = newDuration;
        hasSound_ = true;
        isPlaying_ = startPlaying;
        suppressEndedCheck_ = false;
        seekRequestedEnd_.store(false, std::memory_order_release);
        pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);
        currentFilePath_ = utf8Path;

        {
            std::lock_guard<std::mutex> stLock(stateMutex_);
            if (startPlaying) {
                fadeCounter_.store(GetFadeInFrames(), std::memory_order_relaxed);
                silenceCounter_.store(0, std::memory_order_relaxed);
                state_.store(static_cast<int>(TransitionState::FadeIn), std::memory_order_relaxed);
            } else {
                fadeCounter_.store(0, std::memory_order_relaxed);
                silenceCounter_.store(0, std::memory_order_relaxed);
                state_.store(static_cast<int>(TransitionState::Playing), std::memory_order_relaxed);
            }
            stateSeq_.fetch_add(1, std::memory_order_release);
        }
    }

    return true;
}

bool AudioEngine::PlayFile(const std::string& utf8Path) {
    ClearLoopRange();
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !engine_ || utf8Path.empty()) {
        return false;
    }

    const std::wstring widePath = TextUtil::Utf8ToWide(utf8Path);
    if (widePath.empty()) {
        return false;
    }

    // Load the new streaming sound outside audioCbMutex_ so disk I/O never stalls audio callback.
    auto* newSound = new ma_sound();
    const ma_uint32 flags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;
    if (ma_sound_init_from_file_w(engine_, widePath.c_str(), flags, nullptr, nullptr, newSound) != MA_SUCCESS) {
        delete newSound;
        return false;
    }

    ma_sound_set_volume(newSound, 1.0f);

    float lengthSeconds = 0.0f;
    double newDuration = 0.0;
    if (ma_sound_get_length_in_seconds(newSound, &lengthSeconds) == MA_SUCCESS && lengthSeconds > 0.0f) {
        newDuration = static_cast<double>(lengthSeconds);
    }
    ma_uint32 sr = kEngineSampleRate;
    ma_sound_get_data_format(newSound, nullptr, nullptr, &sr, nullptr, 0);
    if (sr == 0) sr = kEngineSampleRate;

    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);

        const bool currentlyAudible = hasSound_ && isPlaying_;
        if (currentlyAudible) {
            // Stage track switch so the callback performs a smooth 12.5 ms FadeOut -> 3.0 ms silence + swap + AGC reset -> 12.5 ms FadeIn
            if (pendingSound_) {
                ma_sound_uninit(pendingSound_);
                delete pendingSound_;
            }
            pendingSound_ = newSound;
            pendingSoundPath_ = utf8Path;
            pendingSoundDuration_ = newDuration;
            seekRequestedEnd_.store(false, std::memory_order_release);
            ArmFadeOutLocked(PendingAction::SwitchTrack);
            return true;
        }

        // Not currently playing: swap and start immediately with zero delay.
        if (pendingSound_) {
            ma_sound_uninit(pendingSound_);
            delete pendingSound_;
            pendingSound_ = nullptr;
            pendingSoundPath_.clear();
            pendingSoundDuration_ = 0.0;
        }

        const int oldSlot = activeSlot_;
        const int nextSlot = 1 - activeSlot_;
        DestroySlotLocked(nextSlot);
        if (sounds_[oldSlot] && slotAllocated_[oldSlot]) {
            DestroySlotLocked(oldSlot);
        }

        ResetAgcState();
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;

        if (ma_sound_start(newSound) != MA_SUCCESS) {
            ma_sound_uninit(newSound);
            delete newSound;
            return false;
        }

        sounds_[nextSlot] = newSound;
        slotAllocated_[nextSlot] = true;
        slotFilePath_[nextSlot] = utf8Path;
        activeSlot_ = nextSlot;
        activeSampleRate_ = sr;
        cachedDurationSeconds_ = newDuration;
        hasSound_ = true;
        isPlaying_ = true;
        suppressEndedCheck_ = false;
        seekRequestedEnd_.store(false, std::memory_order_release);
        currentFilePath_ = utf8Path;

        pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);
        {
            std::lock_guard<std::mutex> stLock(stateMutex_);
            fadeCounter_.store(GetFadeInFrames(), std::memory_order_relaxed);
            silenceCounter_.store(0, std::memory_order_relaxed);
            state_.store(static_cast<int>(TransitionState::FadeIn), std::memory_order_relaxed);
            stateSeq_.fetch_add(1, std::memory_order_release);
        }
    }

    return true;
}

bool AudioEngine::RestartCurrent() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!initialized_ || !hasSound_ || !cur) {
        return false;
    }

    if (isPlaying_) {
        ArmFadeOutLocked(PendingAction::Restart);
        return true;
    }

    std::lock_guard<std::mutex> cbLock(audioCbMutex_);
    suppressEndedCheck_ = true;
    ResetAgcState();
    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;
    ma_sound_stop(cur);
    const bool ok = (ma_sound_seek_to_pcm_frame(cur, 0) == MA_SUCCESS && ma_sound_start(cur) == MA_SUCCESS);
    if (ok) {
        isPlaying_ = true;
        seekRequestedEnd_.store(false, std::memory_order_release);
        pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);
        ArmFadeInLocked();
    }
    suppressEndedCheck_ = false;
    return ok;
}

void AudioEngine::TogglePlayPause() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur) return;

    const auto pending = static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire));
    if (isPlaying_ && pending != PendingAction::Pause) {
        ArmFadeOutLocked(PendingAction::Pause);
    } else {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        const auto curState = static_cast<TransitionState>(state_.load(std::memory_order_acquire));
        pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);
        actionExecutedInSilence_.store(false, std::memory_order_release);
        if (ma_sound_at_end(cur)) {
            ma_sound_seek_to_pcm_frame(cur, 0);
        }
        if (curState != TransitionState::FadeOut) {
            ResetAgcState();
            prevOut_[0] = 0.0f;
            prevOut_[1] = 0.0f;
        }
        ma_sound_start(cur);
        isPlaying_ = true;
        suppressEndedCheck_ = false;
        seekRequestedEnd_.store(false, std::memory_order_release);
        ArmFadeInLocked();
    }
}

void AudioEngine::Pause() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || !isPlaying_) return;
    if (static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire)) == PendingAction::Pause) return;
    ArmFadeOutLocked(PendingAction::Pause);
}

void AudioEngine::Resume() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur) return;
    if (isPlaying_ && static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire)) != PendingAction::Pause) return;

    std::lock_guard<std::mutex> cbLock(audioCbMutex_);
    const auto curState = static_cast<TransitionState>(state_.load(std::memory_order_acquire));
    pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);
    actionExecutedInSilence_.store(false, std::memory_order_release);
    if (curState != TransitionState::FadeOut) {
        ResetAgcState();
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;
    }
    ma_sound_start(cur);
    isPlaying_ = true;
    suppressEndedCheck_ = false;
    seekRequestedEnd_.store(false, std::memory_order_release);
    ArmFadeInLocked();
}

void AudioEngine::Stop() {
    ClearLoopRange();
    std::lock_guard<std::mutex> lock(mutex_);
    if (hasSound_ && isPlaying_) {
        ArmFadeOutLocked(PendingAction::Stop);
        return;
    }

    suppressEndedCheck_ = true;
    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        pendingAction_.store(static_cast<int>(PendingAction::None), std::memory_order_release);
        if (pendingSound_) {
            ma_sound_uninit(pendingSound_);
            delete pendingSound_;
            pendingSound_ = nullptr;
            pendingSoundPath_.clear();
            pendingSoundDuration_ = 0.0;
        }
        DestroySlotLocked(0);
        DestroySlotLocked(1);
        hasSound_ = false;
        isPlaying_ = false;
        cachedDurationSeconds_ = 0.0;
        currentFilePath_.clear();
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;
        fftRing_.fill(0.0f);
        {
            std::lock_guard<std::mutex> stLock(stateMutex_);
            state_.store(static_cast<int>(TransitionState::Playing), std::memory_order_relaxed);
            fadeCounter_.store(0, std::memory_order_relaxed);
            silenceCounter_.store(0, std::memory_order_relaxed);
            stateSeq_.fetch_add(1, std::memory_order_release);
        }
    }
}

void AudioEngine::SeekSeconds(double seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur) return;

    const double clamped = std::clamp(seconds, 0.0, std::max(0.0, cachedDurationSeconds_));

    // Seeking to 99-100% end: run short FadeOut + silence bridge before ending track!
    if (cachedDurationSeconds_ > 0.5 && clamped >= cachedDurationSeconds_ - 0.15) {
        if (!isPlaying_) {
            seekRequestedEnd_.store(true, std::memory_order_release);
            return;
        }
        pendingSeekSeconds_.store(clamped, std::memory_order_release);
        ArmFadeOutLocked(PendingAction::SeekEnd);
        return;
    }

    seekRequestedEnd_.store(false, std::memory_order_release);

    ma_uint32 sr = activeSampleRate_ > 0 ? activeSampleRate_ : kEngineSampleRate;
    ma_uint64 targetFrame = static_cast<ma_uint64>(clamped * static_cast<double>(sr));
    pendingSeekSeconds_.store(clamped, std::memory_order_release);
    pendingSeekFrame_.store(targetFrame, std::memory_order_release);
    pendingSeekFrameValid_.store(true, std::memory_order_release);

    if (!isPlaying_) {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        ResetAgcState();
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;
        ma_sound_seek_to_pcm_frame(cur, targetFrame);
        {
            std::lock_guard<std::mutex> stLock(stateMutex_);
            fadeCounter_.store(0, std::memory_order_relaxed);
            silenceCounter_.store(0, std::memory_order_relaxed);
            state_.store(static_cast<int>(TransitionState::Playing), std::memory_order_relaxed);
            stateSeq_.fetch_add(1, std::memory_order_release);
        }
        return;
    }

    // Playing: short declick FadeOut -> silence + seek + AGC reset -> FadeIn
    ArmFadeOutLocked(PendingAction::Seek);
}

void AudioEngine::SetVolume(float volume) {
    std::lock_guard<std::mutex> lock(mutex_);
    volume_ = std::clamp(volume, 0.0f, 1.0f);
    targetVolume_.store(volume_, std::memory_order_relaxed);
}

float AudioEngine::GetVolume() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return volume_;
}

void AudioEngine::SetNormalizationEnabled(bool enabled) {
    const bool prev = normalizationEnabled_.exchange(enabled, std::memory_order_relaxed);
    if (prev != enabled && enabled) {
        ResetAgcState();
    }
}

bool AudioEngine::IsNormalizationEnabled() const {
    return normalizationEnabled_.load(std::memory_order_relaxed);
}

bool AudioEngine::IsPlaying() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto pending = static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire));
    if (pending == PendingAction::Pause || pending == PendingAction::Stop || pending == PendingAction::SeekEnd) {
        return false;
    }
    return isPlaying_;
}

bool AudioEngine::HasActiveSound() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return hasSound_ || pendingSound_ != nullptr;
}

bool AudioEngine::IsOutputActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto pending = static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire));
    return hasSound_ && isPlaying_ &&
           pending != PendingAction::Pause &&
           pending != PendingAction::Stop &&
           pending != PendingAction::SeekEnd;
}

void AudioEngine::CopyRecentPcmSamples(float* outSamples, size_t count, int& outSampleRate) const {
    outSampleRate = static_cast<int>(engineSampleRate_.load(std::memory_order_relaxed));
    if (!outSamples || count == 0) return;
    if (count > kFftRingSize) {
        std::memset(outSamples, 0, count * sizeof(float));
        count = kFftRingSize;
    }
    const uint32_t wp = fftWritePos_.load(std::memory_order_acquire);
    const uint32_t mask = static_cast<uint32_t>(kFftRingSize - 1);
    const uint32_t start = wp - static_cast<uint32_t>(count);
    for (size_t i = 0; i < count; ++i) {
        outSamples[i] = fftRing_[(start + static_cast<uint32_t>(i)) & mask];
    }
}

double AudioEngine::GetCurrentSeconds() const {
    const auto pending = static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire));
    if (pending == PendingAction::Seek || pending == PendingAction::SeekEnd) {
        return std::max(0.0, pendingSeekSeconds_.load(std::memory_order_acquire));
    }
    if (pending == PendingAction::SwitchTrack) {
        return 0.0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur) return 0.0;

    float cursorSeconds = 0.0f;
    if (ma_sound_get_cursor_in_seconds(cur, &cursorSeconds) == MA_SUCCESS) {
        return std::max(0.0, static_cast<double>(cursorSeconds));
    }
    return 0.0;
}

double AudioEngine::GetTotalSeconds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pendingSound_) {
        return pendingSoundDuration_;
    }
    return cachedDurationSeconds_;
}

std::string AudioEngine::GetCurrentFilePath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pendingSound_ && !pendingSoundPath_.empty()) {
        return pendingSoundPath_;
    }
    return currentFilePath_;
}

void AudioEngine::SetLoopRange(double startSeconds, double endSeconds) {
    if (endSeconds > startSeconds + 0.1) {
        loopStartSeconds_.store(std::max(0.0, startSeconds), std::memory_order_release);
        loopEndSeconds_.store(endSeconds, std::memory_order_release);
        loopRangeEnabled_.store(true, std::memory_order_release);
    } else {
        loopRangeEnabled_.store(false, std::memory_order_release);
    }
}

void AudioEngine::ClearLoopRange() {
    loopRangeEnabled_.store(false, std::memory_order_release);
    loopStartSeconds_.store(0.0, std::memory_order_release);
    loopEndSeconds_.store(0.0, std::memory_order_release);
}

bool AudioEngine::ConsumeTrackEnded() {
    if (seekRequestedEnd_.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (hasSound_) {
            if (loopRangeEnabled_.load(std::memory_order_acquire)) {
                ma_sound* cur = sounds_[activeSlot_];
                if (cur) {
                    const double startSec = std::clamp(loopStartSeconds_.load(std::memory_order_acquire), 0.0, std::max(0.0, cachedDurationSeconds_));
                    const ma_uint32 sr = activeSampleRate_ > 0 ? activeSampleRate_ : kEngineSampleRate;
                    const ma_uint64 targetFrame = static_cast<ma_uint64>(startSec * static_cast<double>(sr));
                    pendingSeekSeconds_.store(startSec, std::memory_order_release);
                    pendingSeekFrame_.store(targetFrame, std::memory_order_release);
                    pendingSeekFrameValid_.store(true, std::memory_order_release);
                    isPlaying_ = true;
                    ArmFadeOutLocked(PendingAction::Seek);
                    return false;
                }
            }
            isPlaying_ = false;
            return true;
        }
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const auto pending = static_cast<PendingAction>(pendingAction_.load(std::memory_order_acquire));
    if (pending == PendingAction::SwitchTrack || pending == PendingAction::Seek ||
        pending == PendingAction::Restart || pending == PendingAction::Stop) {
        return false;
    }

    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || !isPlaying_ || suppressEndedCheck_) {
        return false;
    }

    if (loopRangeEnabled_.load(std::memory_order_acquire)) {
        const double startSec = std::clamp(loopStartSeconds_.load(std::memory_order_acquire), 0.0, std::max(0.0, cachedDurationSeconds_));
        const double endSec = loopEndSeconds_.load(std::memory_order_acquire);
        float cursorSec = 0.0f;
        const bool gotCursor = (ma_sound_get_cursor_in_seconds(cur, &cursorSec) == MA_SUCCESS);
        if (ma_sound_at_end(cur) || (gotCursor && endSec > startSec + 0.1 && static_cast<double>(cursorSec) >= endSec - 0.04)) {
            const ma_uint32 sr = activeSampleRate_ > 0 ? activeSampleRate_ : kEngineSampleRate;
            const ma_uint64 targetFrame = static_cast<ma_uint64>(startSec * static_cast<double>(sr));
            pendingSeekSeconds_.store(startSec, std::memory_order_release);
            pendingSeekFrame_.store(targetFrame, std::memory_order_release);
            pendingSeekFrameValid_.store(true, std::memory_order_release);
            ArmFadeOutLocked(PendingAction::Seek);
            return false;
        }
        return false;
    }

    if (ma_sound_at_end(cur)) {
        isPlaying_ = false;
        return true;
    }

    return false;
}

bool AudioEngine::ProbeAudioInfo(const std::string& utf8Path, AudioProbeInfo& outInfo) {
    outInfo = {};
    const std::wstring widePath = TextUtil::Utf8ToWide(utf8Path);
    if (widePath.empty()) return false;

    ma_decoder decoder;
    ma_decoder_config cfg = ma_decoder_config_init_default();
    if (ma_decoder_init_file_w(widePath.c_str(), &cfg, &decoder) != MA_SUCCESS) {
        return false;
    }

    ma_format format = ma_format_unknown;
    ma_uint32 channels = 0;
    ma_uint32 sampleRate = 0;
    if (ma_decoder_get_data_format(&decoder, &format, &channels, &sampleRate, nullptr, 0) == MA_SUCCESS) {
        outInfo.sampleRate = static_cast<int>(sampleRate);
        outInfo.channels = static_cast<int>(channels);
        switch (format) {
            case ma_format_s16: outInfo.bitsPerSample = 16; break;
            case ma_format_s24: outInfo.bitsPerSample = 24; break;
            case ma_format_s32: outInfo.bitsPerSample = 32; break;
            case ma_format_f32: outInfo.bitsPerSample = 32; break;
            case ma_format_u8:  outInfo.bitsPerSample = 8;  break;
            default:            outInfo.bitsPerSample = 0;  break;
        }
    }

    ma_uint64 frameCount = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &frameCount) == MA_SUCCESS && sampleRate > 0) {
        outInfo.durationSeconds = static_cast<double>(frameCount) / static_cast<double>(sampleRate);
    }

    ma_decoder_uninit(&decoder);
    return true;
}

