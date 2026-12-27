#define MA_IMPLEMENTATION
#include "miniaudio.h"

#include "AudioEngine.h"
#include "Models.h"

#include <algorithm>
#include <chrono>

namespace {

constexpr ma_uint64 kTrackFadeInMs = 8;
constexpr ma_uint64 kTrackFadeOutMs = 8;
constexpr ma_uint64 kSeekFadeOutMs = 5;
constexpr ma_uint64 kSeekFadeInMs = 8;
constexpr auto kFadeOutReapDelay = std::chrono::milliseconds(24);

} // namespace

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
    Shutdown();
}

bool AudioEngine::Init() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) return true;

    engine_ = new ma_engine();
    ma_engine_config cfg = ma_engine_config_init();
    if (ma_engine_init(&cfg, engine_) != MA_SUCCESS) {
        delete engine_;
        engine_ = nullptr;
        return false;
    }

    // Keep master engine volume at 1.0f so per-sound fade ramps control exact targetVolume
    ma_engine_set_volume(engine_, 1.0f);
    initialized_ = true;
    return true;
}

void AudioEngine::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    suppressEndedCheck_ = true;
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
}

void AudioEngine::ReapExpiredFadeSlotsLocked() {
    const auto now = std::chrono::steady_clock::now();
    for (int i = 0; i < 2; ++i) {
        if (slotFadingOut_[i] && now >= slotFadeStopAt_[i]) {
            DestroySlotLocked(i);
            if (i == activeSlot_ && !hasSound_) {
                isPlaying_ = false;
            }
        }
    }
}

bool AudioEngine::PlayFile(const std::string& utf8Path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !engine_ || utf8Path.empty()) {
        return false;
    }

    ReapExpiredFadeSlotsLocked();

    const std::wstring widePath = TextUtil::Utf8ToWide(utf8Path);
    if (widePath.empty()) {
        return false;
    }

    const int oldSlot = activeSlot_;
    const int nextSlot = 1 - activeSlot_;

    // Reuse the inactive slot cleanly
    DestroySlotLocked(nextSlot);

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

    const float targetVolume = std::clamp(volume_, 0.0f, 1.0f);

    // Smoothly fade out the previous active slot over 8 ms (no UI sleep_for)
    if (sounds_[oldSlot] && slotAllocated_[oldSlot]) {
        const float currentVol = std::clamp(ma_sound_get_current_fade_volume(sounds_[oldSlot]), 0.0f, 1.0f);
        ma_sound_set_fade_in_milliseconds(sounds_[oldSlot], currentVol > 0.0f ? currentVol : targetVolume, 0.0f, kTrackFadeOutMs);
        slotFadingOut_[oldSlot] = true;
        slotFadeStopAt_[oldSlot] = std::chrono::steady_clock::now() + kFadeOutReapDelay;
    }

    // Start the new slot from silence with an 8 ms fade-in to targetVolume
    ma_sound_set_fade_in_milliseconds(newSound, 0.0f, targetVolume, kTrackFadeInMs);
    if (ma_sound_start(newSound) != MA_SUCCESS) {
        ma_sound_uninit(newSound);
        delete newSound;
        return false;
    }

    sounds_[nextSlot] = newSound;
    slotAllocated_[nextSlot] = true;
    slotFadingOut_[nextSlot] = false;
    activeSlot_ = nextSlot;
    cachedDurationSeconds_ = newDuration;
    hasSound_ = true;
    isPlaying_ = true;
    suppressEndedCheck_ = false;
    currentFilePath_ = utf8Path;
    return true;
}

bool AudioEngine::RestartCurrent() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!initialized_ || !hasSound_ || !cur || slotFadingOut_[activeSlot_]) {
        return false;
    }

    const float targetVolume = std::clamp(volume_, 0.0f, 1.0f);
    const float currentVol = std::clamp(ma_sound_get_current_fade_volume(cur), 0.0f, 1.0f);
    suppressEndedCheck_ = true;
    ma_sound_set_fade_in_milliseconds(cur, currentVol, 0.0f, kSeekFadeOutMs);
    if (ma_sound_seek_to_pcm_frame(cur, 0) != MA_SUCCESS) {
        suppressEndedCheck_ = false;
        return false;
    }
    ma_sound_set_fade_in_milliseconds(cur, 0.0f, targetVolume, kSeekFadeInMs);
    if (ma_sound_start(cur) != MA_SUCCESS) {
        suppressEndedCheck_ = false;
        return false;
    }

    isPlaying_ = true;
    suppressEndedCheck_ = false;
    return true;
}

void AudioEngine::TogglePlayPause() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || slotFadingOut_[activeSlot_]) return;

    const float targetVolume = std::clamp(volume_, 0.0f, 1.0f);
    if (isPlaying_) {
        const float currentVol = std::clamp(ma_sound_get_current_fade_volume(cur), 0.0f, 1.0f);
        ma_sound_set_fade_in_milliseconds(cur, currentVol, 0.0f, kSeekFadeOutMs);
        ma_sound_stop(cur);
        isPlaying_ = false;
    } else {
        if (ma_sound_at_end(cur)) {
            ma_sound_seek_to_pcm_frame(cur, 0);
        }
        ma_sound_set_fade_in_milliseconds(cur, 0.0f, targetVolume, kTrackFadeInMs);
        ma_sound_start(cur);
        isPlaying_ = true;
        suppressEndedCheck_ = false;
    }
}

void AudioEngine::Pause() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || !isPlaying_ || slotFadingOut_[activeSlot_]) return;
    const float currentVol = std::clamp(ma_sound_get_current_fade_volume(cur), 0.0f, 1.0f);
    ma_sound_set_fade_in_milliseconds(cur, currentVol, 0.0f, kSeekFadeOutMs);
    ma_sound_stop(cur);
    isPlaying_ = false;
}

void AudioEngine::Resume() {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || isPlaying_ || slotFadingOut_[activeSlot_]) return;
    const float targetVolume = std::clamp(volume_, 0.0f, 1.0f);
    ma_sound_set_fade_in_milliseconds(cur, 0.0f, targetVolume, kTrackFadeInMs);
    ma_sound_start(cur);
    isPlaying_ = true;
    suppressEndedCheck_ = false;
}

void AudioEngine::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    suppressEndedCheck_ = true;
    ma_sound* cur = sounds_[activeSlot_];
    if (cur && slotAllocated_[activeSlot_]) {
        const float currentVol = std::clamp(ma_sound_get_current_fade_volume(cur), 0.0f, 1.0f);
        ma_sound_set_fade_in_milliseconds(cur, currentVol, 0.0f, kTrackFadeOutMs);
        slotFadingOut_[activeSlot_] = true;
        slotFadeStopAt_[activeSlot_] = std::chrono::steady_clock::now() + kFadeOutReapDelay;
    }
    hasSound_ = false;
    isPlaying_ = false;
    cachedDurationSeconds_ = 0.0;
    currentFilePath_.clear();
}

void AudioEngine::SeekSeconds(double seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    ma_sound* cur = sounds_[activeSlot_];
    if (!hasSound_ || !cur || slotFadingOut_[activeSlot_]) return;

    const double clamped = std::clamp(seconds, 0.0, std::max(0.0, cachedDurationSeconds_));
    ma_uint32 sampleRate = 0;
    if (ma_sound_get_data_format(cur, nullptr, nullptr, &sampleRate, nullptr, 0) == MA_SUCCESS && sampleRate > 0) {
        const ma_uint64 targetFrame = static_cast<ma_uint64>(clamped * static_cast<double>(sampleRate));
        const float targetVolume = std::clamp(volume_, 0.0f, 1.0f);
        const float currentVol = std::clamp(ma_sound_get_current_fade_volume(cur), 0.0f, 1.0f);

        suppressEndedCheck_ = true;
        // Fade down over 5 ms, seek PCM frame, immediately ramp back up to targetVolume over 8 ms
        ma_sound_set_fade_in_milliseconds(cur, currentVol, 0.0f, kSeekFadeOutMs);
        ma_sound_seek_to_pcm_frame(cur, targetFrame);
        ma_sound_set_fade_in_milliseconds(cur, 0.0f, targetVolume, kSeekFadeInMs);
        suppressEndedCheck_ = false;
    }
}

void AudioEngine::SetVolume(float volume) {
    std::lock_guard<std::mutex> lock(mutex_);
    volume_ = std::clamp(volume, 0.0f, 1.0f);
    ma_sound* cur = sounds_[activeSlot_];
    if (hasSound_ && cur && !slotFadingOut_[activeSlot_]) {
        const float currentVol = std::clamp(ma_sound_get_current_fade_volume(cur), 0.0f, 1.0f);
        ma_sound_set_fade_in_milliseconds(cur, currentVol, volume_, 6);
    }
}

float AudioEngine::GetVolume() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return volume_;
}

bool AudioEngine::IsPlaying() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isPlaying_;
}

bool AudioEngine::HasActiveSound() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return hasSound_;
}

double AudioEngine::GetCurrentSeconds() const {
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

