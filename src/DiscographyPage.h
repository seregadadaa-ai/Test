#pragma once

#include "Models.h"

#include <Windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Library;
class TextureCache;

struct ImFont;

enum class ReleaseCategory {
    Studio,
    Deluxe,
    EP,
    Demo,
    Single,
    Unreleased,
    Live,
    Instrumental
};

struct DiscographyTrack {
    std::string filePath;
    std::string title;
    std::string artist;
    std::string durationText;
    double durationSeconds = 0.0;
    int trackNumber = 0;
    bool isBonus = false;
};

struct DiscographyRelease {
    std::string key;
    std::string title;
    std::string artist;
    std::string coverPath;
    std::string folderPath;
    int year = 0;
    ReleaseCategory category = ReleaseCategory::Studio;
    std::vector<DiscographyTrack> tracks;
};

struct StudioAlbumInput {
    std::string folderPath;
    std::vector<std::string> bonusTrackPaths;
};

struct ArtistDiscography {
    std::string id;
    std::string artistName;
    std::string avatarPath;
    std::vector<StudioAlbumInput> studioInputs;
    std::string singlesFolder;
    std::string epFolder;
    std::string livesFolder;
    std::string instrumentalsFolder;
    std::string deluxeFolder;
    std::string demoFolder;
    std::string unreleasedFolder;
    std::vector<DiscographyRelease> releases;
};

struct DiscographyFonts {
    ImFont* body = nullptr;
    ImFont* bold = nullptr;
    ImFont* subHeader = nullptr;
    ImFont* header = nullptr;
    ImFont* caption = nullptr;
};

struct DiscographyCallbacks {
    std::function<void(const std::string& filePath, const std::vector<std::string>& contextPaths)> onPlayTrack;
    std::function<void(const std::string& filePath)> onEnqueueTrack;
    std::function<void(const std::string& filePath)> onOpenRating;
};

class DiscographyPage {
public:
    DiscographyPage();

    void Init();
    void Load();
    void Save() const;
    void RefreshAll(const std::vector<TrackItem>& libraryTracks);
    void Render(
        HWND hwnd,
        Library& library,
        TextureCache& textures,
        const std::vector<TrackItem>& libraryTracks,
        const std::unordered_map<std::string, size_t>& pathToIndex,
        const std::string& currentPlayingPath,
        const DiscographyFonts& fonts,
        const DiscographyCallbacks& callbacks);

    bool IsModalOpen() const { return modalOpen_ || openModalRequested_; }

private:
    void EnsureStoragePath();
    void SyncListenedCache(Library& library);
    bool IsTrackListened(const DiscographyTrack& tr) const;
    void OpenAddModal();
    void BuildDiscographyFromModal(const std::vector<TrackItem>& libraryTracks);
    void RebuildArtistReleases(ArtistDiscography& disc, const std::vector<TrackItem>& libraryTracks);
    void ScanCategoryFolder(
        const std::string& folderPath,
        ReleaseCategory category,
        const std::unordered_map<std::string, const TrackItem*>& libByNormPath,
        const std::string& fallbackArtist,
        std::vector<DiscographyRelease>& outReleases) const;
    void RenderAddModal(HWND hwnd, const std::vector<TrackItem>& libraryTracks, const DiscographyFonts& fonts);

    std::wstring storagePathWide_;
    bool initialized_ = false;
    std::vector<ArtistDiscography> discographies_;
    std::unordered_set<std::string> expandedReleaseKeys_;
    std::unordered_map<std::string, float> rowHoverAnim_;

    // Cached eternal stats lookup synced by Library::GetStatsVersion()
    uint64_t cachedStatsVersion_ = 0;
    std::unordered_set<std::string> listenedNormPaths_;
    std::unordered_set<std::string> listenedMetaKeys_;

    // Add discography modal state
    bool openModalRequested_ = false;
    bool modalOpen_ = false;
    std::vector<StudioAlbumInput> modalStudioInputs_;
    std::string modalSinglesFolder_;
    std::string modalEpFolder_;
    std::string modalLivesFolder_;
    std::string modalInstrumentalsFolder_;
    std::string modalDeluxeFolder_;
    std::string modalDemoFolder_;
    std::string modalUnreleasedFolder_;
    std::string modalErrorText_;

    // Pending actions executed after loop
    std::string pendingDeleteArtistId_;
    std::string pendingRefreshArtistId_;
};

