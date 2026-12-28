#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Multi-threaded WinHTTP artist photo fetcher using Deezer's official open API (no API keys required).
// Caches downloaded portraits under %LocalAppData%\MusicPlayer\artist_photos_v2\{safe_artist_name}.jpg
// and indexes results in %LocalAppData%\MusicPlayer\artist_cache_v2.json.
class ArtistPhotoService {
public:
    ArtistPhotoService();
    ~ArtistPhotoService();

    ArtistPhotoService(const ArtistPhotoService&) = delete;
    ArtistPhotoService& operator=(const ArtistPhotoService&) = delete;

    void Init();
    void Shutdown();

    // Non-blocking: returns local cached JPEG path if ready, otherwise enqueues a background fetch and returns "".
    std::string GetOrRequestPhotoPath(const std::string& artistName);

    // Clears cached file for artistName and re-queues an immediate high-priority Deezer fetch.
    std::string RefreshArtistPhoto(const std::string& artistName);

    // Deletes cached photo for artistName and suppresses auto-refetch until manually refreshed.
    std::string ResetArtistPhoto(const std::string& artistName);

    // Saves a user-selected local image file into artist_photos_v2 and updates cache metadata.
    std::string SetCustomArtistPhoto(const std::string& artistName, const std::wstring& sourceFileWide);

    // Returns expected cache path (UTF-8) for invalidating TextureCache after refresh/reset/replace.
    std::string GetCachePathUtf8(const std::string& artistName) const;

    // Increments whenever a background photo download or manual update finishes.
    uint64_t GetVersion() const { return version_.load(std::memory_order_acquire); }

private:
    static constexpr size_t kWorkerCount = 5; // Parallel worker pool (4-6 threads)

    void EnsureCacheDir();
    void LoadCacheIndex();
    void SaveCacheIndexLocked();
    void WorkerLoop();
    bool DownloadArtistPhoto(const std::string& artistName, const std::wstring& outPathWide);
    std::wstring BuildCachePathWide(const std::string& artistName) const;

    static std::string UrlEncodeUtf8(const std::string& value);
    static std::wstring SanitizeArtistFileName(const std::string& artistName);
    static bool HttpGetBytes(const std::wstring& urlWide, std::string& outBytes, size_t maxBytes);

    std::wstring baseDirWide_;
    std::wstring artistsDirWide_;
    std::wstring cacheJsonWide_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::string> pendingQueue_;
    std::unordered_set<std::string> requestedKeys_;
    std::unordered_map<std::string, std::string> resolvedPaths_;
    bool cacheDirty_ = false;

    std::atomic<uint64_t> version_{ 1 };
    std::atomic<bool> initialized_{ false };
    std::atomic<bool> stopRequested_{ false };
    std::vector<std::thread> workerThreads_;
};

