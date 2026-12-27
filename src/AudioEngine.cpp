#define MA_IMPLEMENTATION
#include "miniaudio.h"

#include "AudioEngine.h"
#include "Models.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace {

constexpr ma_uint32 kEngineChannels = 2;
constexpr ma_uint32 kEngineSampleRate = 44100;
constexpr auto kFadeOutReapDelay = std::chrono::milliseconds(18);
constexpr float kVolumeRampCoeff = 0.008f;   // smooth per-sample volume ramp (~3 ms)
constexpr float kMuteDecayFactor = 0.965f;   // clickless tail decay while muted/busy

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

void AudioEngine::RenderAudioFrames(float* pOutput, uint32_t frameCount, uint32_t channels) {
    const uint32_t chCount = (channels > 0) ? channels : 2;
    const float targetVol = std::clamp(targetVolume_.load(std::memory_order_relaxed), 0.0f, 1.0f);

    if (mutedForSeek_.load(std::memory_order_acquire)) {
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

    ma_uint64 framesRead = 0;
    const ma_result res = ma_engine_read_pcm_frames(engine_, pOutput, frameCount, &framesRead);
    if (res != MA_SUCCESS || framesRead < frameCount) {
        const size_t start = static_cast<size_t>(res == MA_SUCCESS ? framesRead : 0) * chCount;
        const size_t total = static_cast<size_t>(frameCount) * chCount;
        if (start < total) {
            std::memset(pOutput + start, 0, (total - start) * sizeof(float));
        }
    }

    int fadeOutRem = seekFadeOutRemaining_.load(std::memory_order_acquire);
    int silenceRem = seekSilenceRemaining_.load(std::memory_order_acquire);
    const bool applyFadeOut = (fadeOutRem > 0 || silenceRem > 0);
    int rem = declickFadeInSamples_.load(std::memory_order_relaxed);
    const bool applyDeclick = (rem > 0);

    const bool normEnabled = normalizationEnabled_.load(std::memory_order_relaxed);
    // AGC parameters (~44.1 kHz): target RMS ~ -16 dBFS (0.158), smooth attack/release, soft limiter
    constexpr float kTargetRms = 0.158f;
    constexpr float kRmsEnvCoeff = 0.00045f;   // ~50 ms RMS window
    constexpr float kAttackCoeff = 0.00065f;   // ~35 ms fast gain drop on loud passages
    constexpr float kReleaseCoeff = 0.00005f;  // ~450 ms gentle gain rise on quiet tracks

    uint32_t wp = fftWritePos_.load(std::memory_order_relaxed);
    bool completedSeekSilenceThisBlock = false;

    for (uint32_t i = 0; i < frameCount; ++i) {
        currentGain_ += (targetVol - currentGain_) * kVolumeRampCoeff;
        float declickGain = 1.0f;
        if (rem > 0) {
            const float t = 1.0f - (static_cast<float>(rem) / static_cast<float>(kDeclickSampleCount));
            // Smooth 0.0 -> 1.0 raised-cosine fade-in curve (~20 ms at 44.1 kHz)
            declickGain = 0.5f - 0.5f * std::cos(std::clamp(t, 0.0f, 1.0f) * 3.14159265f);
            --rem;
        }

        float seekFadeOutGain = 1.0f;
        if (applyFadeOut) {
            if (fadeOutRem > 0) {
                const float t = static_cast<float>(fadeOutRem) / static_cast<float>(kSeekFadeOutSamples);
                // Smooth 1.0 -> 0.0 raised-cosine fade-out curve (~20 ms at 44.1 kHz)
                seekFadeOutGain = 0.5f - 0.5f * std::cos(std::clamp(t, 0.0f, 1.0f) * 3.14159265f);
                --fadeOutRem;
                if (fadeOutRem == 0 && silenceRem <= 0) {
                    silenceRem = kSeekSilenceSamples;
                }
            } else if (silenceRem > 0) {
                // Explicit 2-4 ms pure zero-silence bridge before seeking/stopping decoder
                seekFadeOutGain = 0.0f;
                --silenceRem;
                if (silenceRem == 0) {
                    completedSeekSilenceThisBlock = true;
                }
            } else {
                seekFadeOutGain = 0.0f;
            }
        }

        if (seekFadeOutGain <= 0.0f) {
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
            // Ignore deep silence so noise floor isn't boosted aggressively
            if (power > 1e-6f) {
                normRmsSq_ += (power - normRmsSq_) * kRmsEnvCoeff;
            }
            const float rms = std::sqrt(std::max(normRmsSq_, 1e-6f));
            const float desiredGain = std::clamp(kTargetRms / rms, 0.35f, 3.2f);
            const float coeff = (desiredGain < normGain_) ? kAttackCoeff : kReleaseCoeff;
            normGain_ += (desiredGain - normGain_) * coeff;
            agcGain = normGain_;
        } else {
            // Smoothly glide back toward unity if normalization was turned off mid-playback
            normGain_ += (1.0f - normGain_) * 0.002f;
            agcGain = normGain_;
        }

        // Write post-AGC mono sample (volume-independent) into lock-free ring buffer for FFT
        fftRing_[wp & (kFftRingSize - 1)] = std::clamp(0.5f * (rawL + rawR) * agcGain * declickGain * seekFadeOutGain, -1.0f, 1.0f);
        ++wp;

        const float g = currentGain_ * declickGain * seekFadeOutGain * agcGain;
        float sampleL = rawL * g;
        float sampleR = rawR * g;

        if (normEnabled) {
            // Soft limiter knee above 0.88 prevents harsh clipping on boosted transients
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

    if (applyDeclick) {
        declickFadeInSamples_.store(rem, std::memory_order_release);
    }
    if (applyFadeOut) {
        seekFadeOutRemaining_.store(fadeOutRem, std::memory_order_release);
        seekSilenceRemaining_.store(silenceRem, std::memory_order_release);
        if (completedSeekSilenceThisBlock) {
            prevOut_[0] = 0.0f;
            prevOut_[1] = 0.0f;
            mutedForSeek_.store(true, std::memory_order_release);
            seekFadeOutComplete_.store(true, std::memory_order_release);
            seekCv_.notify_one();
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

    // Master gain is handled smoothly per-sample inside RenderAudioFrames.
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

    engineSampleRate_.store(kEngineSampleRate, std::memory_order_relaxed);
    fftRing_.fill(0.0f);
    fftWritePos_.store(0, std::memory_order_relaxed);
    currentGain_ = std::clamp(volume_, 0.0f, 1.0f);
    targetVolume_.store(currentGain_, std::memory_order_relaxed);
    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;
    declickFadeInSamples_.store(0, std::memory_order_relaxed);
    seekFadeOutRemaining_.store(0, std::memory_order_relaxed);
    seekSilenceRemaining_.store(0, std::memory_order_relaxed);
    seekFadeOutComplete_.store(false, std::memory_order_relaxed);
    hasPendingSeek_.store(false, std::memory_order_relaxed);
    pendingSeekEndFade_.store(false, std::memory_order_release);
    pendingPauseFade_.store(false, std::memory_order_release);
    mutedForSeek_.store(false, std::memory_order_release);

    if (ma_device_start(device_) != MA_SUCCESS) {
        ma_device_uninit(device_);
        delete device_;
        device_ = nullptr;
        ma_engine_uninit(engine_);
        delete engine_;
        engine_ = nullptr;
        return false;
    }

    seekWorkerStop_.store(false, std::memory_order_release);
    seekWorker_ = std::thread(&AudioEngine::SeekWorkerLoop, this);
    initialized_ = true;
    return true;
}

void AudioEngine::CancelPendingSeek() {
    seekGeneration_.fetch_add(1, std::memory_order_release);
    hasPendingSeek_.store(false, std::memory_order_release);
    pendingSeekEndFade_.store(false, std::memory_order_release);
    pendingPauseFade_.store(false, std::memory_order_release);
    seekFadeOutRemaining_.store(0, std::memory_order_release);
    seekSilenceRemaining_.store(0, std::memory_order_release);
    seekFadeOutComplete_.store(false, std::memory_order_release);
}

void AudioEngine::SeekWorkerLoop() {
    while (true) {
        uint64_t gen = 0;
        {
            std::unique_lock<std::mutex> sl(seekMutex_);
            seekCv_.wait(sl, [this]() {
                const bool anyPending =
                    hasPendingSeek_.load(std::memory_order_acquire) ||
                    pendingSeekEndFade_.load(std::memory_order_acquire) ||
                    pendingPauseFade_.load(std::memory_order_acquire);
                return seekWorkerStop_.load(std::memory_order_acquire) ||
                       (anyPending && seekFadeOutComplete_.load(std::memory_order_acquire));
            });
            if (seekWorkerStop_.load(std::memory_order_acquire)) {
                return;
            }
            gen = seekGeneration_.load(std::memory_order_acquire);
        }

        // Perform the actual decoder seek / pause / end transition while audio output is smoothly at exact 0.0f silence
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (seekGeneration_.load(std::memory_order_acquire) == gen) {
                ma_sound* cur = sounds_[activeSlot_];
                const bool doEnd = pendingSeekEndFade_.exchange(false, std::memory_order_acq_rel);
                const bool doPause = pendingPauseFade_.exchange(false, std::memory_order_acq_rel);
                const bool doSeek = hasPendingSeek_.load(std::memory_order_acquire);

                if (doEnd) {
                    hasPendingSeek_.store(false, std::memory_order_release);
                    suppressEndedCheck_ = true;
                    {
                        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
                        if (hasSound_ && cur && !slotFadingOut_[activeSlot_]) {
                            ma_sound_stop(cur);
                        }
                        prevOut_[0] = 0.0f;
                        prevOut_[1] = 0.0f;
                        isPlaying_ = false;
                    }
                    suppressEndedCheck_ = false;
                    seekRequestedEnd_.store(true, std::memory_order_release);
                } else if (doPause) {
                    hasPendingSeek_.store(false, std::memory_order_release);
                    suppressEndedCheck_ = true;
                    {
                        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
                        if (hasSound_ && cur && !slotFadingOut_[activeSlot_]) {
                            ma_sound_stop(cur);
                        }
                        prevOut_[0] = 0.0f;
                        prevOut_[1] = 0.0f;
                        isPlaying_ = false;
                    }
                    suppressEndedCheck_ = false;
                } else if (doSeek) {
                    const double targetSec = std::clamp(
                        pendingSeekSeconds_.load(std::memory_order_acquire),
                        0.0,
                        std::max(0.0, cachedDurationSeconds_));
                    if (hasSound_ && cur && !slotFadingOut_[activeSlot_]) {
                        ma_uint32 sampleRate = 0;
                        if (ma_sound_get_data_format(cur, nullptr, nullptr, &sampleRate, nullptr, 0) == MA_SUCCESS && sampleRate > 0) {
                            const ma_uint64 targetFrame = static_cast<ma_uint64>(targetSec * static_cast<double>(sampleRate));
                            const bool wasPlaying = isPlaying_;
                            suppressEndedCheck_ = true;
                            {
                                std::lock_guard<std::mutex> cbLock(audioCbMutex_);
                                ma_sound_stop(cur);
                                prevOut_[0] = 0.0f;
                                prevOut_[1] = 0.0f;
                                normRmsSq_ = 0.025f;
                                normGain_ = 1.0f;
                                declickFadeInSamples_.store(kDeclickSampleCount, std::memory_order_release);
                                ma_sound_seek_to_pcm_frame(cur, targetFrame);
                                if (wasPlaying) {
                                    ma_sound_start(cur);
                                    if (ma_sound_at_end(cur) || (cachedDurationSeconds_ > 0.5 && targetSec >= cachedDurationSeconds_ - 0.15)) {
                                        seekRequestedEnd_.store(true, std::memory_order_release);
                                    }
                                }
                            }
                            suppressEndedCheck_ = false;
                        }
                    }
                    hasPendingSeek_.store(false, std::memory_order_release);
                }

                seekFadeOutComplete_.store(false, std::memory_order_release);
                seekFadeOutRemaining_.store(0, std::memory_order_release);
                seekSilenceRemaining_.store(0, std::memory_order_release);
                mutedForSeek_.store(false, std::memory_order_release);
            }
        }
    }
}

void AudioEngine::Shutdown() {
    {
        std::lock_guard<std::mutex> sl(seekMutex_);
        seekWorkerStop_.store(true, std::memory_order_release);
        CancelPendingSeek();
    }
    seekCv_.notify_all();
    if (seekWorker_.joinable()) {
        seekWorker_.join();
    }

    std::lock_guard<std::mutex> lock(mutex_);
    suppressEndedCheck_ = true;
    mutedForSeek_.store(true, std::memory_order_release);

    // Stop and uninitialize playback device FIRST so the callback can never touch engine_/sounds_.
    if (device_) {
        ma_device_stop(device_);
        ma_device_uninit(device_);
        delete device_;
        device_ = nullptr;
    }

    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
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
    declickFadeInSamples_.store(0, std::memory_order_relaxed);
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
    slotFadingOut_[slot] = false;
    slotFilePath_[slot].clear();
}

void AudioEngine::ReapExpiredFadeSlotsLocked() {
    const auto now = std::chrono::steady_clock::now();
    bool needLock = false;
    for (int i = 0; i < 2; ++i) {
        if (slotFadingOut_[i] && now >= slotFadeStopAt_[i]) {
            needLock = true;
            break;
        }
    }
    if (!needLock) return;

    std::lock_guard<std::mutex> cbLock(audioCbMutex_);
    for (int i = 0; i < 2; ++i) {
        if (slotFadingOut_[i] && now >= slotFadeStopAt_[i]) {
            DestroySlotLocked(i);
            if (i == activeSlot_ && !hasSound_) {
                isPlaying_ = false;
            }
        }
    }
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
    if (!matchesAny) return;

    CancelPendingSeek();
    suppressEndedCheck_ = true;
    mutedForSeek_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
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
    }
    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;
    declickFadeInSamples_.store(0, std::memory_order_relaxed);
    mutedForSeek_.store(false, std::memory_order_release);
}

bool AudioEngine::PlayFile(const std::string& utf8Path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !engine_ || utf8Path.empty()) {
        return false;
    }

    CancelPendingSeek();
    ReapExpiredFadeSlotsLocked();

    const std::wstring widePath = TextUtil::Utf8ToWide(utf8Path);
    if (widePath.empty()) {
        return false;
    }

    // Load the new streaming sound outside audioCbMutex_ so disk I/O never stalls audio.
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

    const int oldSlot = activeSlot_;
    const int nextSlot = 1 - activeSlot_;

    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);

        DestroySlotLocked(nextSlot);

        // Immediately release previous active slot while the 1024-sample fade-in declicker
        // smoothly ramps the new track from 0.0 -> 1.0 (zero click, no lingering open file handle).
        if (sounds_[oldSlot] && slotAllocated_[oldSlot]) {
            ma_sound_stop(sounds_[oldSlot]);
            DestroySlotLocked(oldSlot);
        }

        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;
        declickFadeInSamples_.store(kDeclickSampleCount, std::memory_order_release);
        if (ma_sound_start(newSound) != MA_SUCCESS) {
            ma_sound_uninit(newSound);
            delete newSound;
            return false;
        }

        sounds_[nextSlot] = newSound;
        slotAllocated_[nextSlot] = true;
        slotFadingOut_[nextSlot] = false;
        slotFilePath_[nextSlot] = utf8Path;
        activeSlot_ = nextSlot;
        cachedDurationSeconds_ = newDuration;
        hasSound_ = true;
        isPlaying_ = true;
        suppressEndedCheck_ = false;
        seekRequestedEnd_.store(false, std::memory_order_release);
        normRmsSq_ = 0.025f;
        normGain_ = 1.0f;
        currentFilePath_ = utf8Path;
    }

    return true;
}

bool AudioEngine::RestartCurrent() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!initialized_ || !hasSound_ || !cur || slotFadingOut_[activeSlot_]) {
        return false;
    }

    CancelPendingSeek();
    suppressEndedCheck_ = true;
    mutedForSeek_.store(true, std::memory_order_release);
    bool ok = false;
    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        ma_sound_stop(cur);
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;
        declickFadeInSamples_.store(kDeclickSampleCount, std::memory_order_release);
        if (ma_sound_seek_to_pcm_frame(cur, 0) == MA_SUCCESS) {
            if (ma_sound_start(cur) == MA_SUCCESS && !ma_sound_at_end(cur)) {
                ok = true;
            }
        }
    }
    mutedForSeek_.store(false, std::memory_order_release);

    if (ok) {
        isPlaying_ = true;
    }
    suppressEndedCheck_ = false;
    return ok;
}

void AudioEngine::TogglePlayPause() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || slotFadingOut_[activeSlot_]) return;

    if (isPlaying_ && !pendingPauseFade_.load(std::memory_order_acquire)) {
        // Clickless 15 ms fade-out inside RenderAudioFrames, then stop in SeekWorkerLoop
        pendingSeekEndFade_.store(false, std::memory_order_release);
        hasPendingSeek_.store(false, std::memory_order_release);
        seekGeneration_.fetch_add(1, std::memory_order_release);
        pendingPauseFade_.store(true, std::memory_order_release);
        if (seekFadeOutRemaining_.load(std::memory_order_acquire) <= 0 &&
            !seekFadeOutComplete_.load(std::memory_order_acquire)) {
            seekFadeOutComplete_.store(false, std::memory_order_release);
            seekFadeOutRemaining_.store(kSeekFadeOutSamples, std::memory_order_release);
        }
        seekCv_.notify_one();
    } else {
        CancelPendingSeek();
        mutedForSeek_.store(false, std::memory_order_release);
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        if (ma_sound_at_end(cur)) {
            ma_sound_seek_to_pcm_frame(cur, 0);
        }
        prevOut_[0] = 0.0f;
        prevOut_[1] = 0.0f;
        declickFadeInSamples_.store(kDeclickSampleCount, std::memory_order_release);
        ma_sound_start(cur);
        isPlaying_ = true;
        suppressEndedCheck_ = false;
    }
}

void AudioEngine::Pause() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || !isPlaying_ || slotFadingOut_[activeSlot_]) return;
    if (pendingPauseFade_.load(std::memory_order_acquire)) return;
    pendingSeekEndFade_.store(false, std::memory_order_release);
    hasPendingSeek_.store(false, std::memory_order_release);
    seekGeneration_.fetch_add(1, std::memory_order_release);
    pendingPauseFade_.store(true, std::memory_order_release);
    if (seekFadeOutRemaining_.load(std::memory_order_acquire) <= 0 &&
        !seekFadeOutComplete_.load(std::memory_order_acquire)) {
        seekFadeOutComplete_.store(false, std::memory_order_release);
        seekFadeOutRemaining_.store(kSeekFadeOutSamples, std::memory_order_release);
    }
    seekCv_.notify_one();
}

void AudioEngine::Resume() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || slotFadingOut_[activeSlot_]) return;
    if (isPlaying_ && !pendingPauseFade_.load(std::memory_order_acquire)) return;
    CancelPendingSeek();
    mutedForSeek_.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> cbLock(audioCbMutex_);
    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;
    declickFadeInSamples_.store(kDeclickSampleCount, std::memory_order_release);
    ma_sound_start(cur);
    isPlaying_ = true;
    suppressEndedCheck_ = false;
}

void AudioEngine::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    CancelPendingSeek();
    suppressEndedCheck_ = true;
    mutedForSeek_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> cbLock(audioCbMutex_);
        DestroySlotLocked(0);
        DestroySlotLocked(1);
        hasSound_ = false;
        isPlaying_ = false;
        cachedDurationSeconds_ = 0.0;
        currentFilePath_.clear();
    }
    prevOut_[0] = 0.0f;
    prevOut_[1] = 0.0f;
    fftRing_.fill(0.0f);
    declickFadeInSamples_.store(0, std::memory_order_relaxed);
    mutedForSeek_.store(false, std::memory_order_release);
}

void AudioEngine::SeekSeconds(double seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || slotFadingOut_[activeSlot_]) return;

    const double clamped = std::clamp(seconds, 0.0, std::max(0.0, cachedDurationSeconds_));
    // If user scrubs right to the end of the track, run a smooth 15 ms fade-out first so there is zero click.
    if (cachedDurationSeconds_ > 0.5 && clamped >= cachedDurationSeconds_ - 0.15) {
        if (!isPlaying_) {
            CancelPendingSeek();
            seekRequestedEnd_.store(true, std::memory_order_release);
            return;
        }
        hasPendingSeek_.store(false, std::memory_order_release);
        pendingPauseFade_.store(false, std::memory_order_release);
        seekGeneration_.fetch_add(1, std::memory_order_release);
        pendingSeekEndFade_.store(true, std::memory_order_release);
        if (seekFadeOutRemaining_.load(std::memory_order_acquire) <= 0 &&
            !seekFadeOutComplete_.load(std::memory_order_acquire)) {
            seekFadeOutComplete_.store(false, std::memory_order_release);
            seekFadeOutRemaining_.store(kSeekFadeOutSamples, std::memory_order_release);
        }
        seekCv_.notify_one();
        return;
    }
    seekRequestedEnd_.store(false, std::memory_order_release);
    pendingSeekEndFade_.store(false, std::memory_order_release);
    pendingPauseFade_.store(false, std::memory_order_release);

    if (!isPlaying_) {
        // Paused: seek immediately without audible click, arm fade-in for next Resume()
        CancelPendingSeek();
        ma_uint32 sampleRate = 0;
        if (ma_sound_get_data_format(cur, nullptr, nullptr, &sampleRate, nullptr, 0) == MA_SUCCESS && sampleRate > 0) {
            const ma_uint64 targetFrame = static_cast<ma_uint64>(clamped * static_cast<double>(sampleRate));
            std::lock_guard<std::mutex> cbLock(audioCbMutex_);
            prevOut_[0] = 0.0f;
            prevOut_[1] = 0.0f;
            declickFadeInSamples_.store(kDeclickSampleCount, std::memory_order_release);
            ma_sound_seek_to_pcm_frame(cur, targetFrame);
        }
        return;
    }

    // Playing: coalesce rapid scrubbing and trigger a clickless 15 ms fade-out -> silent seek -> 15 ms fade-in
    pendingSeekSeconds_.store(clamped, std::memory_order_release);
    seekGeneration_.fetch_add(1, std::memory_order_release);
    hasPendingSeek_.store(true, std::memory_order_release);
    if (seekFadeOutRemaining_.load(std::memory_order_acquire) <= 0 &&
        !seekFadeOutComplete_.load(std::memory_order_acquire)) {
        seekFadeOutComplete_.store(false, std::memory_order_release);
        seekFadeOutRemaining_.store(kSeekFadeOutSamples, std::memory_order_release);
    }
    seekCv_.notify_one();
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
        normRmsSq_ = 0.025f;
        normGain_ = 1.0f;
    }
}

bool AudioEngine::IsNormalizationEnabled() const {
    return normalizationEnabled_.load(std::memory_order_relaxed);
}

bool AudioEngine::IsPlaying() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isPlaying_ && !pendingPauseFade_.load(std::memory_order_acquire);
}

bool AudioEngine::HasActiveSound() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return hasSound_;
}

bool AudioEngine::IsOutputActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return hasSound_ && isPlaying_ && !pendingPauseFade_.load(std::memory_order_acquire) &&
           !pendingSeekEndFade_.load(std::memory_order_acquire);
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
    if (hasPendingSeek_.load(std::memory_order_acquire)) {
        return std::max(0.0, pendingSeekSeconds_.load(std::memory_order_acquire));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || slotFadingOut_[activeSlot_]) return 0.0;

    float cursorSeconds = 0.0f;
    if (ma_sound_get_cursor_in_seconds(cur, &cursorSeconds) == MA_SUCCESS) {
        return std::max(0.0, static_cast<double>(cursorSeconds));
    }
    return 0.0;
}

double AudioEngine::GetTotalSeconds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cachedDurationSeconds_;
}

std::string AudioEngine::GetCurrentFilePath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return currentFilePath_;
}

bool AudioEngine::ConsumeTrackEnded() {
    if (seekRequestedEnd_.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (hasSound_) {
            isPlaying_ = false;
            return true;
        }
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ReapExpiredFadeSlotsLocked();

    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || slotFadingOut_[activeSlot_] || !isPlaying_ || suppressEndedCheck_) {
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
