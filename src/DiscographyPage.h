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
    std::function<void(const std::string& oldFilePath)> onBeforeReplaceFile;
    std::function<void(const std::string& oldFilePath, const std::string& newFilePath)> onFileReplaced;
    std::function<void(const std::string& filePath)> onRevealInExplorer;
    std::function<float(float padX, float availW, float startY)> renderCurrentlyListening;
};

class DiscographyPage {
public:
    DiscographyPage();

    void Init();
    void Load();
    void Save() const;
    void RefreshAll(const std::vector<TrackItem>& libraryTracks);
    void RecordTrackProgress(const std::string& filePath, double currentSec, double totalSec, bool forceSave = false);
    int GetTrackMaxPercent(const std::string& filePath) const;
    bool LookupTrackInfo(const std::string& filePath, TrackItem& outTrack) const;
    bool ContainsTrackOrAlbum(const std::string& filePath, const std::string& artistLower, const std::string& albumLower) const;
    uint64_t GetSignature() const {
        uint64_t h = static_cast<uint64_t>(discographies_.size()) * 1099511628211ULL;
        for (const auto& d : discographies_) {
            h ^= static_cast<uint64_t>(d.releases.size()) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            for (const auto& r : d.releases) {
                h ^= static_cast<uint64_t>(r.tracks.size()) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            }
        }
        return h;
    }
    void GetCompletedDiscographiesSnapshot(std::vector<CompletedDiscographyInfo>& out) const {
        out.clear();
        for (const auto& d : discographies_) {
            CompletedDiscographyInfo info;
            info.artist = d.artistName;
            size_t totalTracks = 0;
            size_t listenedTracks = 0;
            bool anyOst = false;
            bool allOst = true;
            for (const auto& r : d.releases) {
                if (info.coverPath.empty() && !r.coverPath.empty()) info.coverPath = r.coverPath;
                const std::string rl = TextUtil::ToLowerUtf8(r.title);
                const std::string al = TextUtil::ToLowerUtf8(d.artistName);
                const bool relIsOst =
                    (rl.find("soundtrack") != std::string::npos || rl.find("ost") != std::string::npos ||
                     rl.find("score") != std::string::npos || r.title.find(u8"Саундтрек") != std::string::npos ||
                     r.title.find(u8"саундтрек") != std::string::npos ||
                     al.find("soundtrack") != std::string::npos || al.find("ost") != std::string::npos ||
                     d.artistName.find(u8"Саундтрек") != std::string::npos ||
                     d.artistName.find(u8"саундтрек") != std::string::npos);
                if (relIsOst) {
                    anyOst = true;
                } else if (!r.tracks.empty()) {
                    allOst = false;
                }
                for (const auto& tr : r.tracks) {
                    ++totalTracks;
                    if (IsTrackListened(tr)) ++listenedTracks;
                }
            }
            info.totalTracks = totalTracks;
            info.listenedTracks = listenedTracks;
            info.isSoundtrack = (anyOst && allOst);
            info.completed = (totalTracks > 0 && listenedTracks >= totalTracks);
            out.push_back(std::move(info));
        }
    }
    size_t GetCompletedDiscographyCount() const {
        size_t completed = 0;
        for (const auto& d : discographies_) {
            size_t totalTracks = 0;
            size_t listenedTracks = 0;
            for (const auto& r : d.releases) {
                for (const auto& tr : r.tracks) {
                    ++totalTracks;
                    if (IsTrackListened(tr)) ++listenedTracks;
                }
            }
            if (totalTracks > 0 && listenedTracks >= totalTracks) {
                ++completed;
            }
        }
        return completed;
    }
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

    std::string ResolveCoverPath(const std::string& coverPath, const std::string& fallbackAudioPath) const;
    bool ReplaceTrackAudioFile(
        HWND hwnd,
        ArtistDiscography& disc,
        DiscographyRelease& rel,
        size_t trackIdx,
        const DiscographyCallbacks& callbacks);

    std::wstring storagePathWide_;
    std::wstring coversDirWide_;
    bool initialized_ = false;
    std::vector<ArtistDiscography> discographies_;
    std::unordered_set<std::string> expandedReleaseKeys_;
    std::unordered_map<std::string, float> rowHoverAnim_;

    // Per-track honest max listen percent (0..100), persisted in discographies.json
    std::unordered_map<std::string, int> trackMaxPercent_;
    bool trackProgressDirty_ = false;
    int64_t lastProgressSaveSec_ = 0;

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
    std::string pendingReplaceArtistId_;
    std::string pendingReplaceReleaseKey_;
    size_t pendingReplaceTrackIdx_ = 0;
    bool hasPendingReplace_ = false;
};

