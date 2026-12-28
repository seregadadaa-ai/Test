#pragma once

#include "Models.h"

#include <d3d11.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class AudioEngine;
class Library;
class TextureCache;
struct ImFont;

struct TagEditorFonts {
    ImFont* body = nullptr;
    ImFont* bold = nullptr;
    ImFont* header = nullptr;
    ImFont* caption = nullptr;
};

class TagEditor {
public:
    TagEditor();
    ~TagEditor();

    TagEditor(const TagEditor&) = delete;
    TagEditor& operator=(const TagEditor&) = delete;

    // Opens the Tag Editor modal prefilled with real tags & embedded cover read via TagLib.
    void Open(const TrackItem& track);

    // Must be called before D3D11 device teardown. Joins background workers and frees DX11 SRVs.
    void Shutdown();

    bool IsOpen() const { return isOpen_; }

    // Renders both "Редактор тегов" and the nested "Выберите обложку и теги" modal.
    // onSaved(filePath, oldCoverPath, newCoverPath) fires after physical TagLib write + Library update.
    void Render(
        ID3D11Device* device,
        TextureCache& textures,
        Library& library,
        AudioEngine& audio,
        const TagEditorFonts& fonts,
        const std::function<void(const std::string& filePath, const std::string& oldCoverPath, const std::string& newCoverPath)>& onSaved);

private:
    struct OnlineCandidate {
        std::string source;        // "iTunes" or "Deezer"
        std::string title;
        std::string artist;
        std::string album;
        std::string genre;
        int year = 0;
        std::string thumbUrl;
        std::string fullCoverUrl;
        int expectedW = 0;
        int expectedH = 0;
        int actualW = 0;
        int actualH = 0;

        // Render-thread owned GPU thumbnail
        ID3D11ShaderResourceView* srv = nullptr;
        bool thumbFailed = false;
    };

    struct SearchPayload {
        uint64_t generation = 0;
        bool ok = false;
        std::string errorText;
        std::vector<OnlineCandidate> items;
    };

    struct ThumbPayload {
        uint64_t generation = 0;
        size_t index = 0;
        int width = 0;
        int height = 0;
        std::vector<unsigned char> rgba;
        bool ok = false;
    };

    struct FullCoverPayload {
        uint64_t generation = 0;
        bool ok = false;
        std::vector<unsigned char> bytes;
    };

    void StartOnlineSearch();
    void CancelWorkers();
    void ReleaseCandidateSrvs();
    void ReleasePreviewSrv();
    void UpdatePreviewSrvFromBytes(ID3D11Device* device, const std::vector<unsigned char>& bytes);
    void PumpAsyncResults(ID3D11Device* device);
    void ApplyCandidateMetadataAndStartFullDownload(const OnlineCandidate& cand);
    std::string PickLocalImageDialog();
    void SaveChangesToFileAndLibrary(
        ID3D11Device* device,
        TextureCache& textures,
        Library& library,
        AudioEngine& audio,
        const std::function<void(const std::string& filePath, const std::string& oldCoverPath, const std::string& newCoverPath)>& onSaved);

    void RenderPickerModal(ID3D11Device* device, TextureCache& textures, const TagEditorFonts& fonts);

    bool isOpen_ = false;
    bool openMainModalRequested_ = false;
    bool openPickerModalRequested_ = false;
    bool pickerOpen_ = false;
    bool closePickerRequested_ = false;
    bool closeMainRequested_ = false;

    // Target track & editable tag fields
    std::string targetFilePath_;
    std::string originalCoverPath_;
    std::string title_;
    std::string album_;
    std::string artist_;
    std::string albumArtist_;
    std::string yearStr_;
    std::string genre_;
    std::string trackNumStr_;

    // Cover editing state (render-thread owned)
    std::vector<unsigned char> pendingCoverBytes_;
    ID3D11ShaderResourceView* previewSrv_ = nullptr;
    bool previewNeedsUpload_ = false;
    bool coverModified_ = false;
    bool coverRemoved_ = false;
    std::string editorErrorText_;

    // Online search & picker state
    std::string searchArtist_;
    std::string searchTitle_;
    bool addGenre_ = true;
    bool addCover_ = true;
    int selectedCandidateIdx_ = -1;
    std::string searchStatusText_;
    std::atomic<bool> searchRunning_{ false };
    std::atomic<bool> fullCoverDownloading_{ false };
    std::atomic<uint64_t> searchGen_{ 0 };
    std::atomic<bool> stop_{ false };

    std::vector<OnlineCandidate> candidates_;

    std::mutex workerMutex_;
    std::vector<std::thread> activeThreads_;

    std::mutex resultsMutex_;
    std::vector<SearchPayload> readySearches_;
    std::vector<ThumbPayload> readyThumbs_;
    std::vector<FullCoverPayload> readyFullCovers_;
};

