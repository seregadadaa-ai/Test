#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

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

    // Smoothly fades out active audio to zero silence before releasing OS file handles.
    void FadeOutAndReleaseFileLock(const std::string& utf8Path);

    // Loads a streaming audio file, seeks to startSeconds at silence, and optionally starts with FadeIn.
    bool PlayFileAtPosition(const std::string& utf8Path, double startSeconds, bool startPlaying);

    void SetVolume(float volume);
    float GetVolume() const;
    void SetNormalizationEnabled(bool enabled);
    bool IsNormalizationEnabled() const;

    bool IsPlaying() const;
    bool HasActiveSound() const;
    double GetCurrentSeconds() const;
    double GetTotalSeconds() const;
    std::string GetCurrentFilePath() const;

    // Optional A-B loop range (used by DirectCut 30s ringtone preview).
    void SetLoopRange(double startSeconds, double endSeconds);
    void ClearLoopRange();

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
    enum class TransitionState : int {
        Playing = 0,
        FadeOut = 1,
        SeekAndSilence = 2,
        FadeIn = 3
    };

    enum class PendingAction : int {
        None = 0,
        Seek = 1,
        Pause = 2,
        SeekEnd = 3,
        SwitchTrack = 4,
        Stop = 5,
        Restart = 6
    };

    static constexpr float kFadeOutMs = 12.5f;    // 12.5 ms smooth declick fade-out at any sample rate
    static constexpr float kSilenceMs = 3.0f;     // 3.0 ms pure zero-silence bridge after seek/switch
    static constexpr float kFadeInMs = 12.5f;     // 12.5 ms smooth declick fade-in at any sample rate
    static constexpr size_t kFftRingSize = 4096;  // Power of two lock-free PCM ring buffer

    int GetFadeOutFrames() const;
    int GetSilenceFrames() const;
    int GetFadeInFrames() const;

    void DestroySlotLocked(int slot);
    void ExecutePendingActionInCallback();
    void ResetAgcState();
    void ArmFadeOutLocked(PendingAction action);
    void ArmFadeInLocked();

    mutable std::mutex mutex_;
    std::mutex audioCbMutex_;
    std::mutex stateMutex_;

    ma_engine* engine_ = nullptr;
    ma_device* device_ = nullptr;
    ma_sound* sounds_[2] = { nullptr, nullptr };
    bool slotAllocated_[2] = { false, false };
    std::string slotFilePath_[2];
    int activeSlot_ = 0;

    // Staged sound prepared off the audio thread for clickless track switching
    ma_sound* pendingSound_ = nullptr;
    std::string pendingSoundPath_;
    double pendingSoundDuration_ = 0.0;

    // Frame-accurate callback state machine (zero clicks on seek, pause, stop, or track switch)
    std::atomic<int> state_{ static_cast<int>(TransitionState::Playing) };
    std::atomic<int> pendingAction_{ static_cast<int>(PendingAction::None) };
    std::atomic<double> pendingSeekSeconds_{ 0.0 };
    std::atomic<uint64_t> pendingSeekFrame_{ 0 };
    std::atomic<bool> pendingSeekFrameValid_{ false };
    std::atomic<bool> actionExecutedInSilence_{ false };
    std::atomic<int> fadeCounter_{ 0 };
    std::atomic<int> silenceCounter_{ 0 };
    std::atomic<uint64_t> stateSeq_{ 0 };
    std::atomic<bool> seekRequestedEnd_{ false };

    // Optional A-B loop range (prevents advancing to next track at end of ringtone segment)
    std::atomic<bool> loopRangeEnabled_{ false };
    std::atomic<double> loopStartSeconds_{ 0.0 };
    std::atomic<double> loopEndSeconds_{ 0.0 };

    // Optional AGC / RMS normalization state (reset to neutral during silence bridge)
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
    uint32_t activeSampleRate_ = 44100;
    std::string currentFilePath_;
};

