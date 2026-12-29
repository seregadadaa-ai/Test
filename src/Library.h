#pragma once

#include "Models.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Library {
public:
    Library();
    ~Library();

    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    // Creates %LocalAppData%\MusicPlayer\ and Covers\ folders and reads library.json fast (< 5 ms).
    void LoadIndex();
    void SaveIndex();

    // Listening statistics persisted in %LocalAppData%\MusicPlayer\stats.json
    void LoadStats();
    void SaveStats();
    void ScheduleSaveIndex(int delayMs = 1500);
    void ScheduleSaveStats(int delayMs = 1500);
    void FlushPendingSaves();
    // Returns true once after a background folder scan finishes and commits tracks, so the main thread persists library.json.
    bool ConsumePendingMainThreadSave();
    bool HasTracks() const;
    void RecordListenEvent(const TrackItem& track, int64_t unixTimestampSec, double actualListenedSeconds = 0.0);
    void GetListenEventsSnapshot(std::vector<ListenEvent>& out) const;
    void GetRatingHistorySnapshot(std::vector<RatingChangeEntry>& out) const;
    bool RemoveRatingHistoryEntry(const std::string& trackPath, int64_t timestamp, int oldRating, int newRating);
    void GetAchievementsSnapshot(std::vector<AchievementRecord>& out) const;
    bool RecordAchievementUnlocked(const std::string& id, int64_t unixTimestampSec);
    void GetLibraryHistorySnapshot(std::vector<LibraryHistoryEvent>& out) const;
    void RecordLibraryHistoryEvent(const std::string& action, const TrackItem& track, int64_t unixTimestampSec = 0);
    void RecordTrackDeleted(const TrackItem& track, int64_t unixTimestampSec = 0, bool saveImmediately = false);
    void ResetStatistics();
    uint64_t GetStatsVersion() const { return statsVersion_.load(); }

    // Starts recursive background scan of utf8Folder (non-blocking).
    void StartScanFolder(const std::string& utf8Folder);
    // Manually refreshes all saved musicFolders (invoked strictly by user action, never at startup).
    void StartManualRefreshSavedFolders();
    // Runs only when a folder is already saved in library.json yet 0 tracks loaded from cache.
    // Does nothing on first run (no folder) or on normal restarts (tracks already cached).
    bool NeedsStartupRecoveryScan() const;
    void StartAutoRestoreIfEmpty();
    std::string GetPersistenceStatusText() const;
    void GetMusicFoldersSnapshot(std::vector<std::string>& out) const;
    void CancelScan();

    // Synchronously imports audio files/folders (used when immediate playback path is needed at startup).
    // Returns ordered UTF-8 file paths of valid imported/existing audio files.
    std::vector<std::string> AddPathsImmediate(const std::vector<std::wstring>& pathsWide);

    // Non-blocking background import for Explorer Drag & Drop (reads TagLib on worker thread, never blocks 144 FPS).
    struct ImportBatchResult {
        std::vector<std::string> importedPaths;
        bool enqueueToPlaylist = false;
        bool playFirstImmediately = false;
    };
    void QueueImportPaths(const std::vector<std::wstring>& pathsWide, bool enqueueToPlaylist, bool playFirstImmediately);
    bool ConsumeImportedBatch(ImportBatchResult& outBatch);

    bool IsScanning() const { return scanning_.load(); }
    uint64_t GetVersion() const { return version_.load(); }
    std::string GetStatusText() const;

    void GetTracksSnapshot(std::vector<TrackItem>& out) const;
    void PurgeDeletedTrackFromAllSections(const std::string& utf8FilePath);
    void PurgeDeletedTrackFromAllSectionsW(const std::wstring& normalizedPath);
    void RefreshLibraryMissingFiles(bool async = true);
    bool RemoveTrack(const std::string& utf8FilePath);
    bool RemoveAlbum(const std::string& artistLower, const std::string& albumLower);
    double ComputeAlbumAutoRating(const std::string& artistLower, const std::string& albumLower) const;
    void GetTrashSnapshot(std::vector<TrashItem>& out) const;
    bool RestoreTrashItem(size_t index);
    bool DeleteTrashItemPermanently(size_t index);
    void EmptyTrash();
    void MarkYearReviewCompleted(int year, bool completed = true);
    bool GetYearBattleChampion(int year, YearBattleChampion& out) const;
    void SetYearBattleChampion(const YearBattleChampion& champ);
    bool SetTrackSkipped(const std::string& utf8FilePath, bool skipped);
    bool SetTrackRating(const std::string& utf8FilePath, int rating);
    bool SetTrackCustomTags(const std::string& utf8FilePath, const std::string& customTags);
    int GetAlbumRating(const std::string& artistLower, const std::string& albumLower) const;
    void SetAlbumRating(const std::string& artistLower, const std::string& albumLower, int rating);
    void GetAlbumRatingsSnapshot(std::unordered_map<std::string, int>& out) const;
    bool MarkTrackPlayed(const std::string& utf8FilePath, int64_t unixTimestampSec);
    bool UpdateTrackMetadata(
        const std::string& utf8FilePath,
        const std::string& title,
        const std::string& album,
        const std::string& artist,
        int year,
        const std::string& genre,
        const std::vector<unsigned char>* newCoverBytes,
        bool replaceOrRemoveCover,
        std::string* outNewCoverPath = nullptr,
        std::string* outOldCoverPath = nullptr);
    bool ReorderTrackCustom(
        const std::string& draggedPath,
        const std::string& targetPath,
        bool insertAfter,
        const std::vector<std::string>& visibleOrderPaths);

    static std::vector<AlbumItem> BuildAlbums(const std::vector<TrackItem>& tracks);
    static std::vector<ArtistSummaryItem> BuildArtists(const std::vector<TrackItem>& tracks);

    // Custom tabs & navigation order (persisted in library.json)
    void GetTabsSnapshot(std::vector<CustomTabItem>& out) const;
    void SetTabs(std::vector<CustomTabItem> tabs);
    void AddTrackToCustomTab(const std::string& tabId, const std::string& utf8FilePath);
    void RemoveTrackFromCustomTab(const std::string& tabId, const std::string& utf8FilePath);
    void AddAlbumToCustomTab(const std::string& tabId, const SavedAlbumRef& albumRef);
    void RemoveAlbumFromCustomTab(const std::string& tabId, const std::string& titleLower, const std::string& artistLower);
    void ClearCustomTab(const std::string& tabId);

    // Isolated "Слушать позже" list (persisted in library.json)
    void GetListenLaterSnapshot(std::vector<std::string>& outTracks, std::vector<SavedAlbumRef>& outAlbums) const;
    void GetListenLaterListenedSnapshot(std::unordered_set<std::string>& outListenedTracks, std::unordered_set<std::string>& outListenedAlbums) const;
    void AddTrackToListenLater(const std::string& utf8FilePath);
    void RemoveTrackFromListenLater(const std::string& utf8FilePath);
    void AddAlbumToListenLater(const SavedAlbumRef& albumRef);
    void RemoveAlbumFromListenLater(const std::string& titleLower, const std::string& artistLower);
    void MarkListenLaterTrackListened(const std::string& utf8FilePath, bool listened = true);
    void MarkListenLaterAlbumListened(const std::string& titleLower, const std::string& artistLower, bool listened = true);
    bool IsListenLaterTrackListened(const std::string& utf8FilePath) const;
    bool IsListenLaterAlbumListened(const std::string& titleLower, const std::string& artistLower) const;
    void ClearListenLater();

    // Application settings (persisted in library.json)
    AppSettings GetSettings() const;
    void SetSettings(const AppSettings& settings, bool forceSave = false);

    // "Сейчас слушаю" (Currently Listening) progress persisted in library.json
    void GetListeningProgressSnapshot(std::vector<ListeningProgressItem>& out) const;
    void UpdateListeningProgress(const ListeningProgressItem& item, bool forceSave = false);
    void MarkListeningTrackCompleted(const std::string& utf8FilePath);
    void ClearListeningProgress();

private:
    void EnsureDirectories();
    void EnsureDefaultTabsLocked();
    void ScanWorker(std::wstring folderWide);
    std::string SaveCoverBytes(const unsigned char* data, size_t size);
    std::string FindFolderCover(const std::wstring& dirPath);
    TrackItem ParseTrackFile(const std::wstring& filePathWide, uint64_t fileSizeBytes);
    void SetStatusText(const std::string& text);
    bool PurgeDeletedTrackLocked(const std::string& targetNorm);
    void DeduplicateTracksLocked();
    void DeduplicateTracksFastLocked();
    void PruneOrphanedAlbumRefsLocked();
    void SaveWorkerLoop();
    void EnsureSaveWorkerStarted();
    void CheckMissingFilesWorker();

    std::wstring appDirWide_;
    std::wstring coversDirWide_;
    std::wstring indexPathWide_;
    std::wstring statsPathWide_;

    mutable std::mutex dataMutex_;
    std::vector<TrackItem> tracks_;
    std::vector<CustomTabItem> tabs_;
    std::vector<std::string> listenLaterTracks_;
    std::vector<SavedAlbumRef> listenLaterAlbums_;
    std::unordered_set<std::string> listenLaterListenedTracks_;
    std::unordered_set<std::string> listenLaterListenedAlbums_;
    std::unordered_map<std::string, int> albumRatings_;
    std::unordered_map<std::string, ListeningProgressItem> listeningProgress_;
    std::vector<YearBattleChampion> yearBattleChampions_;
    std::vector<std::string> musicFolders_;
    AppSettings settings_;
    bool allowEmptyTracksSave_ = false;

    mutable std::mutex fileWriteMutex_;
    std::atomic<bool> indexLoaded_{ false };
    std::atomic<bool> indexLoadFailedOnExistingFile_{ false };
    std::atomic<bool> diskIndexHasTracks_{ false };

    mutable std::mutex statsMutex_;
    std::vector<ListenEvent> listenEvents_;
    std::vector<RatingChangeEntry> ratingHistory_;
    std::vector<AchievementRecord> achievements_;
    std::vector<LibraryHistoryEvent> libraryHistory_;
    std::unordered_map<std::string, ArchivedTrackStats> archivedTrackStats_;
    std::vector<TrashItem> trashItems_;
    std::atomic<uint64_t> statsVersion_{ 1 };

    mutable std::mutex statusMutex_;
    std::string statusText_;
    std::string persistenceStatusText_;

    mutable std::mutex importMutex_;
    std::vector<ImportBatchResult> pendingImportBatches_;
    std::vector<std::thread> importThreads_;

    std::mutex saveMutex_;
    std::condition_variable saveCv_;
    std::thread saveThread_;
    bool saveThreadStarted_ = false;
    bool stopSaveThread_ = false;
    bool pendingSaveIndex_ = false;
    bool pendingSaveStats_ = false;
    std::chrono::steady_clock::time_point saveIndexDue_{};
    std::chrono::steady_clock::time_point saveStatsDue_{};

    std::atomic<uint64_t> version_{ 1 };
    std::atomic<bool> scanning_{ false };
    std::atomic<bool> cancelRequested_{ false };
    std::atomic<bool> scanWorkerIsAutoRefresh_{ false };
    std::atomic<bool> pendingMainThreadSave_{ false };
    std::atomic<bool> missingCheckRunning_{ false };
    std::mutex scanQueueMutex_;
    std::vector<std::wstring> pendingScanFolders_;
    std::thread scanThread_;
    std::thread missingCheckThread_;
};

