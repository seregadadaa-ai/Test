#pragma once

#include "ArtistPage.h"
#include "DiscographyPage.h"
#include "DirectCutPage.h"
#include "Models.h"
#include "SpekPage.h"
#include "StatsPage.h"
#include "TagEditor.h"

#include <Windows.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class ArtistPhotoService;
class AudioEngine;
class Library;
class TextureCache;

struct ImFont;

class MusicPlayerUI {
public:
    MusicPlayerUI(AudioEngine& audio, Library& library, TextureCache& textures, ArtistPhotoService& artistPhotos);
    ~MusicPlayerUI();

    void Init(HWND hwnd);
    void Shutdown();
    void SetWindowCallbacks(
        std::function<void()> onMinimizeWindow,
        std::function<void()> onCloseWindow);
    void SetMiniPlayerCallbacks(
        std::function<void()> onEnterMiniMode,
        std::function<void()> onExitMiniMode,
        std::function<void()> onMinimizeMini,
        std::function<void()> onToggleAlwaysOnTop,
        std::function<bool()> onIsAlwaysOnTop,
        std::function<void()> onResetMiniSize);
    void Render();
    void OnTrackEnded();

    // Window / OS integration entry points (called from main.cpp)
    void HandleDroppedPaths(const std::vector<std::wstring>& pathsWide, POINT clientPt);
    void OpenStartupFile(const std::wstring& filePathWide);
    void SetMiniModeActive(bool active) { miniModeActive_ = active; if (!active) { miniQueuePopupOpen_ = false; miniVolumePopupOpen_ = false; } }
    bool IsMiniQueueOpen() const { return miniModeActive_ && miniQueuePopupOpen_; }
    RECT GetMiniQueueRect() const { return miniQueueClientRect_; }
    bool IsMiniVolumeOpen() const { return miniModeActive_ && miniVolumePopupOpen_; }
    RECT GetMiniVolumeRect() const { return miniVolumeClientRect_; }
    bool IsRepeatModalOpen() const { return repeatModalOpen_ || openRepeatModalRequested_; }

private:
    struct NavEntry {
        ActiveTab tab = ActiveTab::Tracks;
        std::string albumTitleLower;
        std::string albumArtistLower;
        std::string artistLower;
        std::string customTabId;
    };

    void ApplyTheme();
    void LoadFonts();

    void SyncLibraryIfNeeded();
    void RebuildFilteredTracks(bool force = false);
    void SortFilteredTracks();
    void RebuildLookupMap();

    void RenderTopBar(float width);
    void RenderTier2SearchBar(float width);
    void RenderTier3ControlBar(float width);
    void RenderViewModeCombo(float width);
    void RenderQueueSidebar(float width, float height);
    void RenderBottomBar(float width, float height);
    void RenderMiniPlayer(float width, float height);
    void RenderRepeatCountModal();
    void RenderRatingPopup();
    void RenderTabNameModal();
    void RenderCustomTagsModal();
    void RenderClearPlaylistConfirmModal();
    void RenderDeleteQueueSelectedConfirmModal();
    void RenderListenLaterConfirmModal();
    void RenderDeleteFileConfirmModal();
    void RebuildCurrentlyListeningCache(bool forDiscography);
    float RenderCurrentlyListeningSection(float padX, float availW, float startY, bool filterToDiscography = false);

    void RenderTracksTab();
    void RenderDiscographyTab();
    void RenderArtistsTab();
    void RenderAlbumsTab();
    void RenderStatsTab();
    void RenderSpekTab();
    void RenderDirectCutTab();
    void RenderRatingsTab();
    void RenderListenLaterTab();
    void RenderTrashTab();
    void RenderSettingsTab();
    void PruneRemovedPaths(const std::vector<std::string>& removedPaths);
    void RenderCustomTab();
    void RenderAlbumDetailTab();
    void RenderArtistDetailTab();
    void ApplyUnifiedScale(int scaleVal);

    void RenderTrackTable(const char* tableId, const std::vector<size_t>& indices, bool showArtist, bool showAlbum, bool allowCustomReorder);
    void RenderTrackContextMenu(const TrackItem& track, const std::vector<size_t>& contextList, size_t trackIndex);
    void RenderCoverBox(const std::string& coverPath, float size, float rounding, const char* fallbackId, const std::string& fallbackAudioPath = {});
    void RenderCoverBoxFit(const std::string& coverPath, float w, float h, float rounding, uint32_t roundFlags = 0);
    void RenderAlbumCardGrid(const char* id, const std::vector<AlbumItem>& albums, float cardWidth);
    void RenderArtistCardGrid(const char* id, const std::vector<ArtistSummaryItem>& artists, float cardWidth);

    void NavigateTo(const NavEntry& entry);
    void NavigateToAlbum(const std::string& albumTitle, const std::string& artistName);
    void NavigateToArtist(const std::string& artistName);
    void NavigateBack();
    std::string GetAlbumBackButtonLabel() const;
    const CustomTabItem* FindActiveCustomTab() const;

    bool StartPlaybackFile(const std::string& filePath, PlaySource source, int queueIdx = -1);
    void PlayTrackByIndex(size_t allTracksIdx, const std::vector<size_t>* newContext = nullptr);
    void PlayQueueItem(int queueIdx);
    void PlayPrev();
    void PlayNext();
    void EnqueueTrack(const std::string& filePath);
    void EnqueueTracksByIndices(const std::vector<size_t>& indices);
    void EnqueueAlbum(const std::string& albumTitleLower, const std::string& artistLower);
    void EnqueueArtist(const std::string& artistLower);
    void PlayAlbumImmediately(const std::string& albumTitleLower, const std::string& artistLower);
    void PlayArtistImmediately(const std::string& artistLower);
    void SaveQueuePlaylistDialog();
    void ToggleTrackSkipped(const std::string& utf8FilePath, bool newSkipped);
    bool IsTrackSkipped(const std::string& utf8FilePath) const;
    void SetTrackRating(const std::string& utf8FilePath, int rating);
    int GetTrackRating(const std::string& utf8FilePath) const;
    void OpenRatingPopup(const std::string& utf8FilePath);
    void OpenAlbumRatingPopup(const std::string& artistLower, const std::string& albumLower);

    std::string PickFolderDialog();
    std::string PickSavePlaylistDialog();
    std::wstring PickImageFileDialogWide();
    void DeleteSelectedQueueItems();
    void RevealInExplorer(const std::string& utf8FilePath);
    const TrackItem* FindTrackByPath(const std::string& utf8Path) const;
    const TrackItem* GetCurrentTrackItem() const;
    void UpdateFallbackCurrentTrack(const std::string& filePath, const TrackItem* hint = nullptr);
    std::string CurrentSearchScopeKey() const;
    void SyncSearchScopeIfNeeded();
    void PersistVolumeSetting(bool immediate = false);
    bool DoesTrackQualifyForStats(const TrackItem& tr, double realSec, bool atNaturalEnd = false) const;
    void HandleListenLaterTrackCompleted(const std::string& filePath, double listenedSec, double durationSec, bool reachedNaturalEnd);
    void SaveCurrentListeningProgress(bool forceSave = false, double overridePosSec = -1.0, double overrideDurSec = -1.0);
    void ResumeListeningProgressItem(const ListeningProgressItem& item);

    HWND hwnd_ = nullptr;
    AudioEngine& audio_;
    Library& library_;
    TextureCache& textures_;
    ArtistPhotoService& artistPhotos_;

    std::function<void()> onMinimizeWindow_;
    std::function<void()> onCloseWindow_;
    std::function<void()> onEnterMiniMode_;
    std::function<void()> onExitMiniMode_;
    std::function<void()> onMinimizeMini_;
    std::function<void()> onToggleAlwaysOnTop_;
    std::function<bool()> onIsAlwaysOnTop_;
    std::function<void()> onResetMiniSize_;
    bool miniModeActive_ = false;
    bool miniVolumePopupOpen_ = false;
    bool miniQueuePopupOpen_ = false;
    RECT miniQueueClientRect_{ 0, 0, 0, 0 };
    RECT miniVolumeClientRect_{ 0, 0, 0, 0 };
    bool trashEmptyConfirmOpen_ = false;
    std::vector<TrashItem> trashCache_;
    uint64_t trashCacheLibVer_ = 0;

    ImFont* fontBody_ = nullptr;
    ImFont* fontBold_ = nullptr;
    ImFont* fontSubHeader_ = nullptr;
    ImFont* fontHeader_ = nullptr;
    ImFont* fontStat_ = nullptr;
    ImFont* fontSmall_ = nullptr;

    // Library snapshot (updated only when Library::GetVersion() changes)
    uint64_t libraryVersion_ = 0;
    std::vector<TrackItem> allTracks_;
    std::vector<AlbumItem> allAlbums_;
    std::vector<ArtistSummaryItem> allArtists_;
    std::vector<CustomTabItem> tabs_;
    std::vector<std::string> listenLaterTracks_;
    std::vector<SavedAlbumRef> listenLaterAlbums_;
    std::unordered_set<std::string> listenLaterListenedTracks_;
    std::unordered_set<std::string> listenLaterListenedAlbums_;
    std::unordered_map<std::string, int> albumRatings_;
    std::vector<ListeningProgressItem> listeningProgress_;
    AppSettings appSettings_;
    AppSettings pendingSettings_;
    bool pendingSettingsInitialized_ = false;
    float settingsSavedFeedbackTimer_ = 0.0f;
    float listeningProgressSaveTimer_ = 0.0f;
    bool currentlyListeningExpanded_ = false;
    struct CurrentlyListeningCard {
        std::string key;
        bool isAlbum = false;
        std::string title;
        std::string subtitle;
        std::string coverPath;
        float progress = 0.0f;
        int64_t lastUpdated = 0;
        ListeningProgressItem resumeTarget;
    };
    bool clCacheDirtyListenLater_ = true;
    bool clCacheDirtyDisco_ = true;
    int clLastMode_ = -1;
    uint64_t clLastDiscoSig_ = 0;
    std::vector<CurrentlyListeningCard> clCardsListenLater_;
    std::vector<CurrentlyListeningCard> clCardsDisco_;
    std::vector<std::string> clOrderListenLater_;
    std::vector<std::string> clOrderDisco_;
    std::string tracksCacheKey_;
    std::unordered_map<std::string, size_t> pathToIndex_;

    // Filtered & sorted view indices
    std::vector<size_t> filteredTrackIndices_;
    std::vector<size_t> filteredAlbumIndices_;
    std::vector<size_t> filteredArtistIndices_;
    std::vector<ArtistSummaryItem> cachedVisibleArtists_;
    std::vector<AlbumItem> cachedVisibleAlbums_;
    std::vector<size_t> detailTrackIndices_;
    std::vector<AlbumItem> detailArtistAlbums_;

    uint64_t filteredTotalBytes_ = 0;
    double filteredTotalDuration_ = 0.0;

    // UI state
    enum class CustomTabViewMode {
        Tracks,
        Artists,
        Albums
    };
    enum class RatingsFilter {
        All,
        Tracks,
        Albums
    };
    enum class AlbumRatingTypeFilter {
        All,
        Manual,
        AutoFromTracks
    };
    enum class RatingsSort {
        RatingDesc,
        RatingAsc,
        TitleAsc,
        SizeDesc
    };
    ActiveTab activeTab_ = ActiveTab::Tracks;
    CustomTabViewMode customTabViewMode_ = CustomTabViewMode::Tracks;
    RatingsFilter ratingsFilter_ = RatingsFilter::All;
    AlbumRatingTypeFilter ratingsAlbumTypeFilter_ = AlbumRatingTypeFilter::All;
    RatingsSort ratingsSort_ = RatingsSort::RatingDesc;
    std::string activeCustomTabId_;
    std::vector<size_t> customTabTrackIndices_;
    std::vector<AlbumItem> customTabAlbums_;
    std::vector<ArtistSummaryItem> customTabArtists_;
    uint64_t customTabTotalBytes_ = 0;
    double customTabTotalDuration_ = 0.0;
    std::vector<NavEntry> backStack_;
    std::string activeAlbumTitleLower_;
    std::string activeAlbumArtistLower_;
    std::string activeAlbumDisplayTitle_;
    std::string activeAlbumDisplayArtist_;
    std::string activeArtistLower_;
    std::string activeArtistDisplayName_;
    ArtistPage artistPage_;
    DiscographyPage discographyPage_;
    SpekPage spekPage_;
    DirectCutPage directCutPage_;
    StatsPage statsPage_;
    TagEditor tagEditor_;
    std::unordered_map<std::string, int> lastSelectedAlbumTrackByKey_;
    bool pendingAlbumDetailScroll_ = false;

    // Tab creation / rename modal ("Свой раздел по папке")
    bool openTabModalRequested_ = false;
    bool focusTabModalInput_ = false;
    bool tabModalIsRename_ = false;
    bool pendingTabModalBrowse_ = false;
    std::string pendingTabModalScanFolder_;
    std::string tabModalTargetId_;
    std::string tabModalBuffer_;
    std::string tabModalFolderBuffer_;

    // Custom search tags modal ("Свои теги для поиска")
    bool openCustomTagsModalRequested_ = false;
    bool focusCustomTagsInput_ = false;
    std::string customTagsModalTrackPath_;
    std::string customTagsModalTrackTitle_;
    std::string customTagsModalBuffer_;

    std::string searchText_;
    std::string searchLower_;
    std::unordered_map<std::string, std::string> perTabSearchText_;
    std::string lastSearchScopeKey_;
    SearchField searchField_ = SearchField::All;
    bool focusSearchRequested_ = false;

    SortMode sortMode_ = SortMode::TitleAsc;
    RowScale rowScale_ = RowScale::Medium;

    // Queue panel visibility & OS drop hit rect
    bool showQueue_ = true;
    RECT queuePanelClientRect_{ 0, 0, 0, 0 };

    // Playback queue & context (independent repeat counters)
    std::vector<QueueItem> queueItems_;
    std::vector<std::string> playbackContextPaths_;
    std::string currentPlayingPath_;
    PlaySource playSource_ = PlaySource::MainList;
    int currentQueueIndex_ = -1;

    // Main-list repeat & order modes (NEVER touched by queue playback)
    bool repeatOffActive_ = true;
    int repeatRemaining_ = 0;
    int repeatEditValue_ = 0;
    int repeatModalTargetQueueIdx_ = -1;
    bool openRepeatModalRequested_ = false;
    bool repeatModalOpen_ = false;
    bool focusRepeatInput_ = false;
    bool shuffleEnabled_ = false;
    std::mt19937 rng_;

    // Multi-selection state for right "Плейлист" panel (Shift range / Ctrl toggle / Delete / bulk drag-reorder)
    std::unordered_set<int> selectedQueueIndices_;
    int queueSelectionAnchor_ = -1;

    // Track / album rating popup
    std::string ratingPopupTrackPath_;
    bool ratingPopupIsAlbum_ = false;
    std::string ratingPopupArtistLower_;
    std::string ratingPopupAlbumLower_;
    bool openRatingPopupRequested_ = false;

    // Listening statistics tracking (wall-clock steady_clock, accurate even when minimized/throttled)
    double currentTrackPlayAccumSec_ = 0.0;
    bool currentTrackPlayRecorded_ = false;
    std::chrono::steady_clock::time_point lastPlayTick_{};
    bool hasLastPlayTick_ = false;

    // Seek & volume guards
    bool isSeeking_ = false;
    float seekPreviewSec_ = 0.0f;
    float volume_ = 0.75f;
    float lastNonZeroVolume_ = 0.75f;
    bool muted_ = false;
    bool initialVolumeApplied_ = false;
    bool volumeSaveDirty_ = false;
    float volumeSaveDebounceTimer_ = 0.0f;

    TrackItem fallbackCurrentTrack_;
    bool hasFallbackCurrentTrack_ = false;

    // 144 FPS DeltaTime UI animation state
    std::unordered_map<unsigned int, float> hoverAnim_;
    float activeTabIndicatorX_ = 52.0f;
    float activeTabIndicatorW_ = 64.0f;
    bool tabIndicatorInitialized_ = false;
    ActiveTab lastRenderedTab_ = ActiveTab::Tracks;
    std::string lastRenderedCustomTabId_;
    float pageFadeAlpha_ = 1.0f;
    float modalBackdropAlpha_ = 0.0f;
    float queueDragActiveAnim_ = 0.0f;
    float queueDropHoverAnim_ = 0.0f;
    float queueDropFlashAnim_ = 0.0f;
    float queueDropPulsePhase_ = 0.0f;
    bool openClearPlaylistModalRequested_ = false;
    bool openDeleteQueueSelectedModalRequested_ = false;

    enum class ListenLaterConfirmAction {
        None,
        RemoveTrack,
        RemoveAlbum,
        ClearAll
    };
    bool openListenLaterConfirmRequested_ = false;
    ListenLaterConfirmAction listenLaterConfirmAction_ = ListenLaterConfirmAction::None;
    std::string listenLaterConfirmTitle_;
    std::string listenLaterConfirmTrackPath_;
    std::string listenLaterConfirmAlbumTitleLower_;
    std::string listenLaterConfirmAlbumArtistLower_;

    // Delete file(s) confirmation modal ("Удалить файл" / "Удалить файлы альбома")
    bool openDeleteFileModalRequested_ = false;
    bool deleteFileModalIsAlbum_ = false;
    std::string deleteFileModalTitle_;
    std::vector<std::string> deleteFileModalPaths_;
    std::string deleteFileModalArtistLower_;
    std::string deleteFileModalAlbumLower_;
};

