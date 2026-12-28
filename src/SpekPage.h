#pragma once

#include <Windows.h>
#include <d3d11.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class AudioEngine;
class TextureCache;
struct ImFont;

struct SpekPageFonts {
    ImFont* body = nullptr;
    ImFont* bold = nullptr;
    ImFont* header = nullptr;
    ImFont* smallFont = nullptr;
};

class SpekPage {
public:
    enum class ViewMode {
        Spectrum,
        RealSpectrum
    };

    enum class VerdictLevel {
        None,
        TrueQuality,
        PossibleTranscode,
        Transcode
    };

    SpekPage() = default;
    ~SpekPage();

    SpekPage(const SpekPage&) = delete;
    SpekPage& operator=(const SpekPage&) = delete;

    void Shutdown();
    void ReleaseResources();

    void StartAnalysis(const std::string& utf8FilePath);
    bool IsAnalyzing() const { return analyzing_.load(); }

    void Render(
        HWND hwnd,
        TextureCache& textures,
        const std::string& currentPlayingPath,
        const SpekPageFonts& fonts,
        AudioEngine* audio = nullptr);

private:
    struct AnalysisResult {
        bool ok = false;
        std::string filePath;
        std::string fileName;
        std::string codecLabel;
        std::string errorMessage;
        int sampleRate = 0;
        int channels = 0;
        int bitrateKbps = 0;
        double durationSec = 0.0;
        float maxFreqHz = 22050.0f;
        float cutoffFreqHz = 0.0f;
        VerdictLevel verdictLevel = VerdictLevel::None;
        std::string verdictHeadline;
        std::string verdictDetails;

        // Smoothed log-frequency curve in dB [-90 .. -10] covering 20 Hz .. 20 kHz
        std::vector<float> logCurveDb;
        // Full-track STFT spectrogram RGBA pixels (top row = maxFreqHz, bottom row = 0 Hz)
        int spectroW = 0;
        int spectroH = 0;
        std::vector<unsigned char> spectroRgba;
    };

    void JoinWorker();
    void UploadPendingTextureIfReady(ID3D11Device* device);
    void ReleaseSpectrogramSrv();
    std::string PickAudioFileDialog(HWND hwnd) const;
    static AnalysisResult ComputeAnalysis(
        const std::string& utf8Path,
        std::atomic<bool>& cancelFlag,
        std::atomic<float>& progressOut);

    ViewMode viewMode_ = ViewMode::Spectrum;

    std::thread worker_;
    std::atomic<bool> analyzing_{ false };
    std::atomic<bool> cancelRequested_{ false };
    std::atomic<float> progress_{ 0.0f };

    std::mutex resultMutex_;
    bool hasPendingResult_ = false;
    AnalysisResult pendingResult_;

    void UpdateLiveSpectrum(AudioEngine* audio, float dt);

    // UI-thread owned state
    bool hasData_ = false;
    AnalysisResult activeResult_;
    std::string analyzingTargetName_;
    ID3D11ShaderResourceView* spectroSrv_ = nullptr;
    int spectroTexW_ = 0;
    int spectroTexH_ = 0;
    float subTabIndicatorX_ = 0.0f;
    float subTabIndicatorW_ = 0.0f;
    bool subTabIndicatorInit_ = false;

    // Real-time live FFT state for SPECTRUM sub-tab (reads lock-free AudioEngine ring buffer)
    std::vector<float> liveCurveDb_;
    std::vector<float> livePcmBuf_;
    std::vector<float> liveRe_;
    std::vector<float> liveIm_;
    std::vector<float> liveHann_;
    bool liveInitialized_ = false;
    bool liveHasSignal_ = false;
    bool liveModeEnabled_ = false;
    bool liveFrozenAfterLimit_ = false;
    float liveElapsedSec_ = 0.0f;
    static constexpr float kLiveAutoStopSec = 10.0f;
    std::string liveTargetPath_;
};

