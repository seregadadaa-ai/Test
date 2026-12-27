#pragma once

#include "Models.h"

#include <Windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

class ArtistPhotoService;
class Library;
class TextureCache;
struct ImFont;

struct StatsPageFonts {
    ImFont* body = nullptr;
    ImFont* bold = nullptr;
    ImFont* header = nullptr;
    ImFont* stat = nullptr;
    ImFont* caption = nullptr;
};

class StatsPage {
public:
    enum class Period {
        Week,
        Month,
        Year,
        AllTime
    };

    enum class ChartPeriod {
        Last7Days,
        Last30Days,
        Last90Days,
        Last180Days,
        Last365Days,
        AllTime
    };

    enum class ActivityFilter {
        All,
        Tracks,
        Albums,
        Soundtracks,
        Rated
    };

    enum class CollageMode {
        Albums,
        Tracks
    };

    enum class SubView {
        Overview,
        AllArtists,
        AllAlbums,
        AllTracks
    };

    void MarkDirty() { dirty_ = true; }

    void Render(
        HWND hwnd,
        Library& library,
        TextureCache& textures,
        ArtistPhotoService& artistPhotos,
        const std::vector<TrackItem>& allTracks,
        const std::vector<AlbumItem>& allAlbums,
        const std::unordered_map<std::string, size_t>& pathToIndex,
        const StatsPageFonts& fonts,
        const std::function<void(const std::string& filePath)>& onPlayTrack,
        const std::function<void(const std::string& albumTitle, const std::string& artistName)>& onOpenAlbum,
        const std::function<void(const std::string& artistName)>& onOpenArtist = nullptr,
        const std::function<void(const std::string& filePath, bool openPopup)>& onTrackContextMenu = nullptr);

private:
    struct RankedEntry {
        std::string key;
        std::string title;
        std::string subtitle;
        std::string artist;
        std::string album;
        std::string coverPath;
        std::string trackPath;
        int playCount = 0;
        int rating = 0;
    };

    struct DayBucket {
        int year = 0;
        int month = 0;
        int day = 0;
        std::string dateKey;    // YYYY-MM-DD
        std::string displayRu;  // DD.MM.YYYY
        int playCount = 0;
        double totalSeconds = 0.0;
    };

    struct ActivityRow {
        std::string title;
        std::string subtitle;
        std::string coverPath;
        std::string trackPath;
        std::string albumTitle;
        std::string albumArtist;
        std::string durationText;
        int rating = 0;
        int64_t timestamp = 0;
        bool isAlbum = false;
        bool isRatedOnly = false;
    };

    void RebuildCollageOrder(const std::vector<RankedEntry>& items, CollageMode mode);
    bool ExportCollagePng(HWND hwnd, const std::vector<RankedEntry>& orderedTiles);

    bool dirty_ = true;
    uint64_t lastStatsVersion_ = 0;
    Period period_ = Period::AllTime;
    ChartPeriod artistsPeriod_ = ChartPeriod::AllTime;
    ChartPeriod albumsPeriod_ = ChartPeriod::AllTime;
    ChartPeriod tracksPeriod_ = ChartPeriod::Last30Days;
    SubView subView_ = SubView::Overview;
    bool scrollResetPending_ = false;
    bool artistsExpanded_ = false;
    bool albumsExpanded_ = false;
    bool tracksExpanded_ = false;
    int itemsPerPage_ = 20;   // 10 / 15 / 20 per page
    int tracksPage_ = 0;
    int artistsPage_ = 0;
    int albumsPage_ = 0;

    ActivityFilter activityFilter_ = ActivityFilter::All;
    CollageMode collageMode_ = CollageMode::Albums;
    bool collageShowLabels_ = true;
    bool collageShowPlays_ = true;
    std::string selectedDayKey_;
    std::string statusBannerText_;
    float statusBannerTimer_ = 0.0f;

    // Preserved user drag-and-drop tile ordering (up to 9 tiles)
    std::vector<std::string> albumCollageKeys_;
    std::vector<std::string> trackCollageKeys_;
    int collageClickSwapIdx_ = -1;
    std::unordered_map<unsigned int, float> hoverAnim_;
};
