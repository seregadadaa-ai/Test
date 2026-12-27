#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

struct ma_device;
struct ma_engine;
struct ma_sound;

struct AudioProbeInfo {
    double durationSeconds = 0.0;
    int sampleRate = 0;
    int bitsPerSample = 0;
    int channels = 0;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool Init();
    void Shutdown();

    bool PlayFile(const std::string& utf8Path);
    bool RestartCurrent();
    void TogglePlayPause();
    void Pause();
    void Resume();
    void Stop();
    void SeekSeconds(double seconds);

    // Synchronously stops and uninitializes matching (or all) audio file handles
    // so external tag writers can modify the file without Windows sharing violations.
    void ReleaseFileLock(const std::string& utf8Path = {});

    void SetVolume(float volume);
    float GetVolume() const;
    void SetNormalizationEnabled(bool enabled);
    bool IsNormalizationEnabled() const;

    bool IsPlaying() const;
    bool HasActiveSound() const;
    double GetCurrentSeconds() const;
    double GetTotalSeconds() const;
    std::string GetCurrentFilePath() const;

    // Returns true once when a track reaches natural EOF (not triggered on manual Stop).
    bool ConsumeTrackEnded();

    // Lightweight metadata probe via miniaudio decoder (supports Unicode/Cyrillic paths).
    static bool ProbeAudioInfo(const std::string& utf8Path, AudioProbeInfo& outInfo);

    // Real-time playback callback entry point (invoked by miniaudio device thread).
    void RenderAudioFrames(float* pOutput, uint32_t frameCount, uint32_t channels);

    // Lock-free snapshot of the most recent mono PCM samples for live FFT visualization.
    void CopyRecentPcmSamples(float* outSamples, size_t count, int& outSampleRate) const;
    bool IsOutputActive() const;

private:
    static constexpr int kDeclickSampleCount = 882;    // ~20 ms raised-cosine fade-in at 44.1 kHz
    static constexpr int kSeekFadeOutSamples = 882;    // ~20 ms raised-cosine fade-out before seek/pause/end
    static constexpr int kSeekSilenceSamples = 132;    // ~3 ms pure zero-silence bridge during decoder seek
    static constexpr size_t kFftRingSize = 4096;       // Power of two lock-free PCM ring buffer

    void DestroySlotLocked(int slot);
    void ReapExpiredFadeSlotsLocked();
    void SeekWorkerLoop();
    void CancelPendingSeek();

    mutable std::mutex mutex_;
    std::mutex audioCbMutex_;

    ma_engine* engine_ = nullptr;
    ma_device* device_ = nullptr;
    ma_sound* sounds_[2] = { nullptr, nullptr };
    bool slotAllocated_[2] = { false, false };
    bool slotFadingOut_[2] = { false, false };
    std::string slotFilePath_[2];
    std::chrono::steady_clock::time_point slotFadeStopAt_[2]{};
    int activeSlot_ = 0;

    std::atomic<int> declickFadeInSamples_{ 0 };
    std::atomic<int> seekFadeOutRemaining_{ 0 };
    std::atomic<int> seekSilenceRemaining_{ 0 };
    std::atomic<bool> seekFadeOutComplete_{ false };
    std::atomic<bool> mutedForSeek_{ false };
    std::atomic<bool> hasPendingSeek_{ false };
    std::atomic<uint64_t> seekGeneration_{ 0 };
    std::atomic<double> pendingSeekSeconds_{ 0.0 };
    std::atomic<bool> seekWorkerStop_{ false };
    std::mutex seekMutex_;
    std::condition_variable seekCv_;
    std::thread seekWorker_;

    std::atomic<bool> seekRequestedEnd_{ false };
    std::atomic<bool> pendingSeekEndFade_{ false };
    std::atomic<bool> pendingPauseFade_{ false };
    std::atomic<bool> normalizationEnabled_{ false };
    float normRmsSq_ = 0.025f;
    float normGain_ = 1.0f;

    std::atomic<float> targetVolume_{ 0.75f };
    float currentGain_ = 0.75f;
    float prevOut_[2] = { 0.0f, 0.0f };

    std::array<float, kFftRingSize> fftRing_{};
    std::atomic<uint32_t> fftWritePos_{ 0 };
    std::atomic<uint32_t> engineSampleRate_{ 44100 };

    bool initialized_ = false;
    bool hasSound_ = false;
    bool isPlaying_ = false;
    bool suppressEndedCheck_ = false;
    float volume_ = 0.75f;
    double cachedDurationSeconds_ = 0.0;
    std::string currentFilePath_;
};
