#pragma once

#include "Models.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class AudioEngine;
class Library;
struct ImFont;

struct DirectCutFonts {
    ImFont* body = nullptr;
    ImFont* bold = nullptr;
    ImFont* subHeader = nullptr;
    ImFont* caption = nullptr;
};

struct DirectCutCallbacks {
    std::function<void(const std::string& filePath, double startSeconds, double endSeconds)> onPreviewRange;
    std::function<void(const std::string& filePath)> onBeforeReplaceFile;
    std::function<void(const std::string& filePath)> onFileSaved;
    std::function<void(int saveAction)> onRememberSaveAction;
};

class DirectCutPage {
public:
    DirectCutPage();
    ~DirectCutPage();

    DirectCutPage(const DirectCutPage&) = delete;
    DirectCutPage& operator=(const DirectCutPage&) = delete;

    void ClearBuffers();
    void LoadFile(const std::string& utf8Path, const std::string& displayName = {});
    void SyncCurrentTrackIfEmpty(const std::string& currentTrackPath, const std::string& displayName);

    void Render(
        HWND hwnd,
        AudioEngine& audio,
        Library& library,
        const AppSettings& settings,
        const std::string& currentPlayingPath,
        const std::string& currentTrackDisplay,
        const DirectCutFonts& fonts,
        const DirectCutCallbacks& callbacks);

    bool IsSaveModalOpen() const { return saveModalOpen_; }
    const std::string& GetLoadedPath() const { return loadedPath_; }

private:
    struct Mp3FrameInfo {
        size_t offset = 0;      // Byte offset inside raw file buffer
        size_t size = 0;        // Frame byte length
        int sampleRate = 44100;
        int samplesPerFrame = 1152;
        int bitrateKbps = 128;
        int channels = 2;
        int mpegVersion = 3;    // 3=MPEG1, 2=MPEG2, 0=MPEG2.5
        double startSec = 0.0;
        double endSec = 0.0;
        float energy = 0.0f;    // Normalized 0..1 envelope energy
        float rmsDb = 0.0f;     // True decoded per-frame RMS amplitude in dBFS
        float peakDb = 0.0f;    // True decoded per-frame peak amplitude in dBFS
        bool hasPcm = false;    // True only when decoded PCM samples mapped to this frame
        bool isXingHeader = false;
        bool isSilent = false;
        bool markedCut = false;
        size_t sideInfoOffset = 0;
        int gainFieldCount = 0;
        uint32_t gainBitOffsets[4] = { 0, 0, 0, 0 };
    };

    struct Mp3Document {
        std::string filePath;
        std::string displayName;
        std::vector<uint8_t> rawBytes;
        size_t id3v2End = 0;          // Prefix bytes (ID3v2 tags + cover)
        size_t tailStart = 0;         // Suffix start (ID3v1 / APEv2 tags)
        bool hasXingFrame = false;
        size_t xingFrameIndex = 0;
        double totalDuration = 0.0;
        int primarySampleRate = 44100;
        int primaryChannels = 2;
        std::vector<Mp3FrameInfo> frames;
        std::vector<float> waveformPeaks; // Downsampled envelope (up to 4096 bins)
        bool hasPcmAnalysis = false;      // True if real PCM RMS dBFS was computed
        bool validMp3 = false;
        std::string errorText;
    };

    struct SilenceSpan {
        size_t startFrame = 0;
        size_t endFrame = 0;
        double startSec = 0.0;
        double endSec = 0.0;
    };

    static Mp3Document ParseMp3FileWorker(const std::string& utf8Path, const std::string& displayName);
    static void AnalyzeWaveformAndSilence(Mp3Document& doc);
    static bool SaveCutMp3(
        const Mp3Document& doc,
        const std::vector<bool>& cutMask,
        size_t keepStartFrame,
        size_t keepEndFrame,
        bool gentleBoundaryTaper,
        const std::wstring& outPathWide,
        std::string& outError);

    void StartAsyncLoad(const std::string& utf8Path, const std::string& displayName);
    void PollAsyncLoad();
    void JoinLoader();

    void ApplySilenceDetection();
    void SnapSelectionToQuietBoundary(size_t& startFrame, size_t& endFrame) const;
    size_t TimeToFrame(double sec) const;
    double FrameToTime(size_t frameIdx) const;
    double GetEffectiveDuration() const;
    void ComputeKeptStats(size_t& outCutFrames, double& outCutSec, int& outSilenceSpans) const;
    void ExecuteSave(
        HWND hwnd,
        AudioEngine& audio,
        const AppSettings& settings,
        bool replaceOriginal,
        bool rememberChoice,
        const DirectCutCallbacks& callbacks);
    void OpenSaveDialogOrExecute(
        HWND hwnd,
        AudioEngine& audio,
        const AppSettings& settings,
        const DirectCutCallbacks& callbacks);

    std::string PickAudioFileWin32(HWND hwnd) const;
    std::string PickSaveCopyFileWin32(HWND hwnd, const std::string& sourcePath) const;

    // Async worker state
    std::thread loadThread_;
    std::mutex loadMutex_;
    std::atomic<bool> loading_{ false };
    std::atomic<bool> loadReady_{ false };
    std::atomic<uint64_t> loadGeneration_{ 0 };
    Mp3Document pendingDoc_;
    uint64_t pendingGen_ = 0;

    // Active loaded document
    Mp3Document doc_;
    std::string loadedPath_;
    std::string lastAutoSyncedTrackPath_;
    std::vector<SilenceSpan> detectedSilence_;
    bool silenceTrimActive_ = false;
    bool autoSilenceAfterLoad_ = false;
    int lastSilenceCount_ = 0;
    double lastSilenceRemovedSec_ = 0.0;

    // Editing state
    bool ringtoneMode_ = false;
    double ringtoneStartSec_ = 0.0;
    static constexpr double kRingtoneDurationSec = 30.0;

    bool hasSelection_ = false;
    double selBeginSec_ = 0.0;
    double selEndSec_ = 0.0;
    bool isDraggingSelection_ = false;
    double dragAnchorSec_ = 0.0;

    double playheadSec_ = 0.0;
    double previewStopSec_ = -1.0;
    bool previewActive_ = false;

    float zoomFactor_ = 1.0f;
    float scrollFrac_ = 0.0f;

    // Save modal
    bool saveModalOpen_ = false;
    bool saveModalOpenRequested_ = false;
    bool pendingSilenceSaveModal_ = false;
    bool rememberSaveChoice_ = false;
    bool saveModalIsSilence_ = false;
    bool saveModalIsRingtone_ = false;
    int modalSilenceCount_ = 0;
    double modalRemovedSec_ = 0.0;

    // Status feedback
    std::string statusMessage_;
    bool statusIsError_ = false;
    float statusTimer_ = 0.0f;
};

