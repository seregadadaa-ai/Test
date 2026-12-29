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
struct ID3D11Device;
struct ID3D11ShaderResourceView;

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

    enum class SubView {
        Overview,
        AllArtists,
        AllAlbums,
        AllTracks,
        YearReview
    };

    enum class LibHistoryPeriod {
        Days7,
        Days30,
        Months12,
        AllTime
    };

    enum class LibHistoryMode {
        All,
        AddedOnly,
        RemovedOnly
    };

    ~StatsPage() { Shutdown(); }

    void MarkDirty() {
        dirty_ = true;
        achCacheDirty_ = true;
    }

    void Shutdown();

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
        const std::function<void(const std::string& filePath, bool openPopup)>& onTrackContextMenu = nullptr,
        size_t completedDiscographiesCount = 0,
        const std::function<void(std::vector<CompletedDiscographyInfo>&)>& getCompletedDiscographies = nullptr,
        const std::function<void()>& onPauseAudio = nullptr,
        const std::function<void(double seconds)>& onSeekAudio = nullptr,
        const std::function<void(std::string& outPath, bool& outPlaying, double& outPosSec, double& outDurSec)>& getPlaybackState = nullptr);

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

    struct LibHistoryBucket {
        std::string key;
        std::string shortLabel;
        std::string fullLabel;
        int addedCount = 0;
        int removedCount = 0;
        int netDelta = 0;
        int cumulativeCount = 0;
        std::vector<LibraryHistoryEvent> events;
    };

    struct AchDetailItem {
        std::string title;
        std::string subtitle;
        int64_t timestamp = 0;
    };

    struct AchSeriesState {
        std::string id;
        std::string title;
        std::string description;
        int seriesNumber = 0;     // 1..30
        size_t current = 0;
        std::vector<size_t> tiers;
        int unlockedTierIdx = -1; // index into tiers, -1 if locked
        std::vector<int64_t> tierUnlockDates;
        std::vector<AchDetailItem> details;
        bool isSpecialEnlightened = false;
        bool isGoldGlow = false;
        unsigned int accentColor = 0;
    };

    struct RatingSummary {
        double trackAvg = 0.0;
        double albumAvg = 0.0;
        double overallAvg = 0.0;
        int trackCount = 0;
        int albumCount = 0;
        int hist[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    };

    struct YearBattleEntry {
        std::string filePath;
        std::string title;
        std::string artist;
        std::string album;
        std::string coverPath;
        int playCount = 0;
        int rating = 0;
    };

    struct YearBattleSnapshot {
        std::vector<YearBattleEntry> roundTracks;
        std::vector<YearBattleEntry> nextRound;
        size_t pairIndex = 0;
        std::string roundTitle;
    };

    struct AlbumBattleEntry {
        std::string albumKey;
        std::string title;
        std::string artist;
        std::string coverPath;
        double rating = 0.0;
        int playCount = 0;
        std::vector<YearBattleEntry> tracks;
    };

    struct AlbumBattleSnapshot {
        std::vector<AlbumBattleEntry> roundAlbums;
        std::vector<AlbumBattleEntry> nextRound;
        std::vector<AlbumBattleEntry> reserve;
        size_t pairIndex = 0;
        size_t duelIdxA = 0;
        size_t duelIdxB = 0;
    };

    void EnsureAchievementTextures(ID3D11Device* device);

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

    // Year in Review ("Итоги года") - Dark Bento vertical presentation & animations
    int reviewYear_ = 0;
    int lastYearReviewYear_ = 0;
    int yearReviewRevealedBlocks_ = 1;
    bool yearReviewPresenting_ = false;
    float yearReviewSlideAnim_ = 1.0f;
    float yearReviewHeroAnim_ = 0.0f;
    float yearReviewTargetScrollY_ = -1.0f;
    float yearReviewWheelCooldown_ = 0.0f;

    // Interactive VS Battle tournament ("Битва года": Tracks & Albums)
    int battleMode_ = 0; // 0 = Битва треков, 1 = Битва альбомов
    bool battleActive_ = false;
    int battleYear_ = 0;
    int battleBracketSize_ = 16;
    std::vector<YearBattleEntry> battleRoundTracks_;
    std::vector<YearBattleEntry> battleNextRound_;
    size_t battlePairIndex_ = 0;
    std::vector<YearBattleSnapshot> battleHistory_;
    bool battleJustWon_ = false;
    YearBattleChampion battleLastChampion_;
    std::string battlePreviewPath_;
    std::string battleHoveredPath_;
    bool battleHoverAutoStarted_ = false;
    float battlePairAnim_ = 1.0f;
    uint64_t battleRngSeed_ = 0x9E3779B97F4A7C15ULL;

    // Album Battle (track-by-track elimination between top-rated albums)
    bool albBattleActive_ = false;
    int albBattleYear_ = 0;
    int albBattleBracketSize_ = 8;
    std::vector<AlbumBattleEntry> albBattleRound_;
    std::vector<AlbumBattleEntry> albBattleNextRound_;
    std::vector<AlbumBattleEntry> albBattleReserve_;
    size_t albBattlePairIndex_ = 0;
    size_t albBattleDuelIdxA_ = 0;
    size_t albBattleDuelIdxB_ = 0;
    std::vector<AlbumBattleSnapshot> albBattleHistory_;
    bool albBattleJustWon_ = false;
    AlbumBattleEntry albBattleChampion_;
    float albBattlePairAnim_ = 1.0f;

    // Library Addition & Removal History continuous curve chart cache
    LibHistoryPeriod libHistoryPeriod_ = LibHistoryPeriod::Months12;
    LibHistoryMode libHistoryMode_ = LibHistoryMode::All;
    std::string selectedLibHistoryKey_;
    uint64_t libHistoryCacheLibVer_ = 0;
    uint64_t libHistoryCacheStatsVer_ = 0;
    size_t libHistoryCacheTrackCount_ = 0;
    LibHistoryPeriod libHistoryCachePeriod_ = LibHistoryPeriod::Months12;
    LibHistoryMode libHistoryCacheMode_ = LibHistoryMode::All;
    int libHistoryAdded7d_ = 0;
    int libHistoryRemoved7d_ = 0;
    int libHistoryAdded30d_ = 0;
    int libHistoryRemoved30d_ = 0;
    int libHistoryAddedAll_ = 0;
    int libHistoryRemovedAll_ = 0;
    std::vector<LibHistoryBucket> libHistoryBuckets_;

    // 30-series progressive achievements cache
    bool achCacheDirty_ = true;
    uint64_t achCacheStatsVer_ = 0;
    uint64_t achCacheLibVer_ = 0;
    size_t achCacheDiscoCount_ = 0;
    std::vector<AchSeriesState> achSeries_;
    int selectedAchIdx_ = -1;
    bool achModalOpen_ = false;
    bool resetStatsModalOpen_ = false;

    // D3D11 textures for embedded achievement icons (Series #1)
    ID3D11ShaderResourceView* achTexSyringePurple_ = nullptr;
    ID3D11ShaderResourceView* achTexSyringeBlue_ = nullptr;
    ID3D11ShaderResourceView* achTexEnlightenedEye_ = nullptr;
    bool achTexturesAttempted_ = false;

    ActivityFilter activityFilter_ = ActivityFilter::All;
    std::string selectedDayKey_;
    std::string statusBannerText_;
    float statusBannerTimer_ = 0.0f;

    std::unordered_map<unsigned int, float> hoverAnim_;
};
