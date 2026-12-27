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

// Background WinHTTP artist photo fetcher using Deezer's open API (no API keys required).
// Caches downloaded photos under %LocalAppData%\MusicPlayer\Artists\{safe_artist_name}.jpg.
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

    // Saves a user-selected local image file into %LocalAppData%\MusicPlayer\Artists\ and updates cache.
    std::string SetCustomArtistPhoto(const std::string& artistName, const std::wstring& sourceFileWide);

    // Returns expected cache path (UTF-8) for invalidating TextureCache after refresh/reset/replace.
    std::string GetCachePathUtf8(const std::string& artistName) const;

    // Increments whenever a background photo download or manual update finishes.
    uint64_t GetVersion() const { return version_.load(std::memory_order_acquire); }

private:
    void EnsureCacheDir();
    void WorkerLoop();
    bool DownloadArtistPhoto(const std::string& artistName, const std::wstring& outPathWide);
    std::wstring BuildCachePathWide(const std::string& artistName) const;

    static std::string UrlEncodeUtf8(const std::string& value);
    static std::wstring SanitizeArtistFileName(const std::string& artistName);
    static bool HttpGetBytes(const std::wstring& urlWide, std::string& outBytes, size_t maxBytes);

    std::wstring artistsDirWide_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::string> pendingQueue_;
    std::unordered_set<std::string> requestedKeys_;
    std::unordered_map<std::string, std::string> resolvedPaths_;

    std::atomic<uint64_t> version_{ 1 };
    std::atomic<bool> initialized_{ false };
    std::atomic<bool> stopRequested_{ false };
    std::thread workerThread_;
};
