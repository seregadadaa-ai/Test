#include "ArtistPhotoService.h"

#include "Models.h"
#include "TextureCache.h"

#include <Windows.h>
#include <ShlObj.h>
#include <winhttp.h>
#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxJsonBytes = 2 * 1024 * 1024;
constexpr size_t kMaxImageBytes = 6 * 1024 * 1024;
constexpr int kHttpTimeoutMs = 4000; // Strict 4-second timeout per request

uint64_t Fnv1a64Str(const std::string& s) {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : s) {
        hash ^= static_cast<uint64_t>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool IsPlaceholderArtist(const std::string& lowerUtf8) {
    return lowerUtf8.empty() ||
           lowerUtf8 == "unknown artist" ||
           lowerUtf8 == "unknown" ||
           lowerUtf8 == "various artists" ||
           lowerUtf8 == u8"неизвестный исполнитель" ||
           lowerUtf8 == u8"неизвестен";
}

// Strict case-insensitive comparison after trim (normalizing whitespace only).
std::wstring NormalizeExactMatch(const std::string& utf8) {
    const std::string lower = TextUtil::ToLowerUtf8(TextUtil::Trim(utf8));
    const std::wstring wide = TextUtil::Utf8ToWide(lower);
    std::wstring out;
    out.reserve(wide.size());
    bool lastSpace = true;
    for (wchar_t ch : wide) {
        if (std::iswspace(ch)) {
            if (!lastSpace) {
                out.push_back(L' ');
                lastSpace = true;
            }
            continue;
        }
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
        lastSpace = false;
    }
    while (!out.empty() && out.back() == L' ') {
        out.pop_back();
    }
    return out;
}

bool ContainsForbiddenPromoWord(const std::string& candidateLower) {
    static const char* kForbidden[] = {
        "tribute",
        "anniversary",
        "years of",
        "30th",
        "25th",
        "20th",
        "10th",
        "soundtrack",
        "original game",
        "game ost",
        "video game",
        "ost",
        "karaoke",
        "cover band",
        "covers",
        "remaster",
        "deluxe",
        "instrumental version",
        "lullaby",
        "music box",
        "8-bit",
        "piano version",
        "made famous",
        "in the style of",
        "compilation",
        "collection",
        "hits of",
        "best of",
        "30 years",
        "25 years",
        "20 years",
        "easy music player",
        "music player",
        "clair obscur",
        "expedition 33",
        u8"трибьют",
        u8"юбилей",
        u8"саундтрек",
        u8"караоке",
        u8"кавер"
    };
    for (const char* word : kForbidden) {
        if (candidateLower.find(word) != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool IsDeezerDefaultPlaceholderUrl(const std::string& url) {
    if (url.empty()) return true;
    const std::string low = TextUtil::ToLowerUtf8(url);
    if (low.find("/images/artist//") != std::string::npos) return true;
    if (low.find("/artist/0/") != std::string::npos) return true;
    if (low.find("default") != std::string::npos) return true;
    if (low.find("placeholder") != std::string::npos) return true;
    if (low.find("d41d8cd98f00b204e9800998ecf8427e") != std::string::npos) return true;
    return false;
}

bool ValidateArtistPortraitBytes(const std::string& bytes) {
    if (bytes.size() < 4096) return false;
    int w = 0;
    int h = 0;
    int comp = 0;
    if (!stbi_info_from_memory(
            reinterpret_cast<const stbi_uc*>(bytes.data()),
            static_cast<int>(bytes.size()),
            &w, &h, &comp)) {
        return false;
    }
    if (w < 200 || h < 200) return false;
    const float aspect = static_cast<float>(w) / static_cast<float>(h);
    if (aspect > 1.65f || aspect < 0.62f) return false;
    return true;
}

bool WriteBytesAtomicWide(const std::wstring& targetWide, const std::string& bytes) {
    if (bytes.size() < 16) return false;
    const std::wstring tmpWide = targetWide + L".tmp";
    FILE* f = _wfopen(tmpWide.c_str(), L"wb");
    if (!f) return false;
    const size_t written = std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    if (written != bytes.size()) {
        DeleteFileW(tmpWide.c_str());
        return false;
    }
    if (!MoveFileExW(tmpWide.c_str(), targetWide.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpWide.c_str());
        return false;
    }
    return true;
}

bool ReadWholeFileBytesWide(const std::wstring& pathWide, std::vector<unsigned char>& outBytes) {
    outBytes.clear();
    if (pathWide.empty()) return false;
    FILE* f = _wfopen(pathWide.c_str(), L"rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long fsz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (fsz <= 0 || fsz > static_cast<long>(kMaxImageBytes * 3)) {
        std::fclose(f);
        return false;
    }
    outBytes.resize(static_cast<size_t>(fsz));
    const size_t got = std::fread(outBytes.data(), 1, outBytes.size(), f);
    std::fclose(f);
    if (got != outBytes.size()) {
        outBytes.clear();
        return false;
    }
    return true;
}

} // namespace

ArtistPhotoService::ArtistPhotoService() = default;

ArtistPhotoService::~ArtistPhotoService() {
    Shutdown();
}

void ArtistPhotoService::Init() {
    if (initialized_.load()) return;
    EnsureCacheDir();
    LoadCacheIndex();
    stopRequested_.store(false);
    workerThreads_.reserve(kWorkerCount);
    for (size_t i = 0; i < kWorkerCount; ++i) {
        workerThreads_.emplace_back(&ArtistPhotoService::WorkerLoop, this);
    }
    initialized_.store(true);
}

void ArtistPhotoService::Shutdown() {
    if (!initialized_.exchange(false)) return;
    stopRequested_.store(true);
    cv_.notify_all();
    for (auto& t : workerThreads_) {
        if (t.joinable()) {
            t.join();
        }
    }
    workerThreads_.clear();

    std::lock_guard<std::mutex> lock(mutex_);
    if (cacheDirty_) {
        SaveCacheIndexLocked();
    }
}

void ArtistPhotoService::EnsureCacheDir() {
    wchar_t localAppData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData)) && localAppData[0] != L'\0') {
        baseDirWide_ = std::wstring(localAppData) + L"\\MusicPlayer";
    } else {
        DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            baseDirWide_ = std::wstring(localAppData) + L"\\MusicPlayer";
        } else {
            baseDirWide_ = L".\\MusicPlayerData";
        }
    }

    artistsDirWide_ = baseDirWide_ + L"\\artist_photos_v2";
    cacheJsonWide_ = baseDirWide_ + L"\\artist_cache_v2.json";

    std::error_code ec;
    fs::create_directories(fs::path(artistsDirWide_), ec);

    // Clean up legacy v1 Artists folder containing mismatched game/album/promo images
    const std::wstring oldArtistsDir = baseDirWide_ + L"\\Artists";
    if (fs::exists(fs::path(oldArtistsDir), ec)) {
        fs::remove_all(fs::path(oldArtistsDir), ec);
    }
}

void ArtistPhotoService::LoadCacheIndex() {
    std::vector<unsigned char> raw;
    if (!ReadWholeFileBytesWide(cacheJsonWide_, raw) || raw.empty()) {
        return;
    }

    const std::string text(reinterpret_cast<const char*>(raw.data()), raw.size());
    const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
    if (!doc.is_object() || !doc.contains("entries") || !doc["entries"].is_object()) {
        return;
    }

    std::error_code ec;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = doc["entries"].begin(); it != doc["entries"].end(); ++it) {
        if (!it.value().is_string()) continue;
        const std::string key = TextUtil::ToLowerUtf8(TextUtil::Trim(it.key()));
        if (key.empty()) continue;
        const std::string pathUtf8 = it.value().get<std::string>();
        if (pathUtf8.empty()) {
            // Remember confirmed negative hit so we don't spam Deezer on every startup
            resolvedPaths_[key] = std::string{};
            requestedKeys_.insert(key);
            continue;
        }
        const std::wstring pathWide = TextUtil::Utf8ToWide(pathUtf8);
        if (!pathWide.empty() && fs::exists(fs::path(pathWide), ec) && fs::is_regular_file(fs::path(pathWide), ec) &&
            fs::file_size(fs::path(pathWide), ec) >= 4096) {
            resolvedPaths_[key] = pathUtf8;
            requestedKeys_.insert(key);
        }
    }
}

void ArtistPhotoService::SaveCacheIndexLocked() {
    if (cacheJsonWide_.empty()) return;
    nlohmann::json doc;
    doc["version"] = 2;
    nlohmann::json entries = nlohmann::json::object();
    for (const auto& kv : resolvedPaths_) {
        entries[kv.first] = kv.second;
    }
    doc["entries"] = std::move(entries);
    const std::string serialized = doc.dump(2);
    WriteBytesAtomicWide(cacheJsonWide_, serialized);
    cacheDirty_ = false;
}

std::wstring ArtistPhotoService::SanitizeArtistFileName(const std::string& artistName) {
    const std::string lower = TextUtil::ToLowerUtf8(TextUtil::Trim(artistName));
    std::wstring wide = TextUtil::Utf8ToWide(lower);
    std::wstring out;
    out.reserve(wide.size() + 8);

    for (wchar_t ch : wide) {
        if (ch == L' ' || ch == L'\t') {
            if (!out.empty() && out.back() != L'_') out.push_back(L'_');
            continue;
        }
        if (ch < 32 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' ||
            ch == L'/' || ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*') {
            continue;
        }
        out.push_back(ch);
        if (out.size() >= 64) break;
    }

    while (!out.empty() && (out.back() == L'.' || out.back() == L' ' || out.back() == L'_')) {
        out.pop_back();
    }

    if (out.empty()) {
        char hexBuf[32];
        std::snprintf(hexBuf, sizeof(hexBuf), "artist_%016llx",
            static_cast<unsigned long long>(Fnv1a64Str(lower)));
        out = TextUtil::Utf8ToWide(hexBuf);
    }

    return out + L".jpg";
}

std::wstring ArtistPhotoService::BuildCachePathWide(const std::string& artistName) const {
    return artistsDirWide_ + L"\\" + SanitizeArtistFileName(artistName);
}

std::string ArtistPhotoService::GetCachePathUtf8(const std::string& artistName) const {
    if (artistName.empty() || artistsDirWide_.empty()) return {};
    return TextUtil::WideToUtf8(BuildCachePathWide(artistName));
}

std::string ArtistPhotoService::UrlEncodeUtf8(const std::string& value) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(value.size() * 3);
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            encoded.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            encoded.push_back('+');
        } else {
            encoded.push_back('%');
            encoded.push_back(kHex[(c >> 4) & 0xF]);
            encoded.push_back(kHex[c & 0xF]);
        }
    }
    return encoded;
}

std::string ArtistPhotoService::GetOrRequestPhotoPath(const std::string& artistName) {
    if (!initialized_.load()) return {};
    if (artistName.empty()) return {};

    const std::string trimmed = TextUtil::Trim(artistName);
    const std::string key = TextUtil::ToLowerUtf8(trimmed);
    if (IsPlaceholderArtist(key)) return {};

    bool queuedNow = false;
    {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) return {};
        auto it = resolvedPaths_.find(key);
        if (it != resolvedPaths_.end()) {
            return it->second;
        }
        if (requestedKeys_.count(key) != 0) {
            return {};
        }
        requestedKeys_.insert(key);
        pendingQueue_.push_back(trimmed);
        queuedNow = true;
    }

    if (queuedNow) {
        cv_.notify_one();
    }
    return {};
}

std::string ArtistPhotoService::RefreshArtistPhoto(const std::string& artistName) {
    if (!initialized_.load() || artistName.empty()) return {};
    const std::string trimmed = TextUtil::Trim(artistName);
    const std::string key = TextUtil::ToLowerUtf8(trimmed);
    if (IsPlaceholderArtist(key)) return {};

    const std::wstring cacheWide = BuildCachePathWide(trimmed);
    const std::string cacheUtf8 = TextUtil::WideToUtf8(cacheWide);

    std::error_code ec;
    fs::remove(fs::path(cacheWide), ec);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        resolvedPaths_.erase(key);
        requestedKeys_.insert(key);
        pendingQueue_.push_front(trimmed);
        cacheDirty_ = true;
    }
    cv_.notify_one();
    version_.fetch_add(1, std::memory_order_release);
    return cacheUtf8;
}

std::string ArtistPhotoService::ResetArtistPhoto(const std::string& artistName) {
    if (!initialized_.load() || artistName.empty()) return {};
    const std::string trimmed = TextUtil::Trim(artistName);
    const std::string key = TextUtil::ToLowerUtf8(trimmed);
    if (IsPlaceholderArtist(key)) return {};

    const std::wstring cacheWide = BuildCachePathWide(trimmed);
    const std::string cacheUtf8 = TextUtil::WideToUtf8(cacheWide);

    std::error_code ec;
    fs::remove(fs::path(cacheWide), ec);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        resolvedPaths_[key] = std::string{};
        requestedKeys_.insert(key);
        SaveCacheIndexLocked();
    }
    version_.fetch_add(1, std::memory_order_release);
    return cacheUtf8;
}

std::string ArtistPhotoService::SetCustomArtistPhoto(const std::string& artistName, const std::wstring& sourceFileWide) {
    if (!initialized_.load() || artistName.empty() || sourceFileWide.empty()) return {};
    const std::string trimmed = TextUtil::Trim(artistName);
    const std::string key = TextUtil::ToLowerUtf8(trimmed);
    if (IsPlaceholderArtist(key)) return {};

    std::vector<unsigned char> rawBytes;
    if (!ReadWholeFileBytesWide(sourceFileWide, rawBytes) || rawBytes.empty()) {
        return {};
    }

    const std::wstring cacheWide = BuildCachePathWide(trimmed);
    const std::string cacheUtf8 = TextUtil::WideToUtf8(cacheWide);

    if (!TextureCache::SaveThumbnailJpeg(rawBytes.data(), rawBytes.size(), cacheWide, 1000)) {
        return {};
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        resolvedPaths_[key] = cacheUtf8;
        requestedKeys_.insert(key);
        SaveCacheIndexLocked();
    }
    version_.fetch_add(1, std::memory_order_release);
    return cacheUtf8;
}

bool ArtistPhotoService::HttpGetBytes(const std::wstring& urlWide, std::string& outBytes, size_t maxBytes) {
    outBytes.clear();
    if (urlWide.empty()) return false;

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = static_cast<DWORD>(-1);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(urlWide.c_str(), static_cast<DWORD>(urlWide.size()), 0, &uc)) {
        return false;
    }

    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0 && uc.lpszExtraInfo) {
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    if (path.empty()) path = L"/";

    const bool useTls = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    const INTERNET_PORT port = uc.nPort != 0
        ? uc.nPort
        : (useTls ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);

    HINTERNET hSession = WinHttpOpen(
        L"MusicPlayer/2.0 (WinHTTP)",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return false;

    // Strict 4-second timeout on resolve, connect, send, and receive
    WinHttpSetTimeouts(hSession, kHttpTimeoutMs, kHttpTimeoutMs, kHttpTimeoutMs, kHttpTimeoutMs);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    const DWORD reqFlags = useTls ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        reqFlags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (WinHttpQueryHeaders(
                hRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &statusCode,
                &statusSize,
                WINHTTP_NO_HEADER_INDEX) &&
            statusCode >= 200 && statusCode < 300) {
            std::vector<char> chunk(8192);
            ok = true;
            while (true) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
                    ok = false;
                    break;
                }
                if (avail == 0) break;
                if (outBytes.size() + avail > maxBytes) {
                    ok = false;
                    break;
                }
                if (chunk.size() < avail) chunk.resize(avail);
                DWORD readNow = 0;
                if (!WinHttpReadData(hRequest, chunk.data(), avail, &readNow)) {
                    ok = false;
                    break;
                }
                if (readNow == 0) break;
                outBytes.append(chunk.data(), readNow);
            }
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok && !outBytes.empty();
}

bool ArtistPhotoService::DownloadArtistPhoto(const std::string& artistName, const std::wstring& outPathWide) {
    const std::string primaryName = TextUtil::Trim(TextUtil::ExtractPrimaryArtist(artistName));
    if (primaryName.empty()) return false;

    const std::wstring targetNorm = NormalizeExactMatch(primaryName);
    if (targetNorm.empty()) return false;

    const std::string queryUrl =
        "https://api.deezer.com/search/artist?q=" + UrlEncodeUtf8(primaryName) + "&limit=15";

    std::string jsonBytes;
    if (!HttpGetBytes(TextUtil::Utf8ToWide(queryUrl), jsonBytes, kMaxJsonBytes)) {
        return false;
    }

    const nlohmann::json doc = nlohmann::json::parse(jsonBytes, nullptr, false);
    if (!doc.is_object() || !doc.contains("data") || !doc["data"].is_array() || doc["data"].empty()) {
        return false;
    }

    struct Candidate {
        std::string picXl;
        std::string picBig;
        int64_t fans = -1;
    };
    std::vector<Candidate> exactCandidates;

    for (const auto& item : doc["data"]) {
        if (!item.is_object()) continue;
        const std::string type = item.value("type", "");
        if (!type.empty() && type != "artist") continue;

        const std::string rawName = TextUtil::Trim(item.value("name", ""));
        if (rawName.empty()) continue;

        const std::string rawNameLower = TextUtil::ToLowerUtf8(rawName);
        if (ContainsForbiddenPromoWord(rawNameLower)) continue;

        // Strict case-insensitive exact match after trim
        const std::wstring candNorm = NormalizeExactMatch(rawName);
        if (candNorm != targetNorm) continue;

        // Strictly accept only picture_xl or picture_big, reject default/placeholder URLs
        std::string picXl = item.value("picture_xl", "");
        std::string picBig = item.value("picture_big", "");
        if (IsDeezerDefaultPlaceholderUrl(picXl)) picXl.clear();
        if (IsDeezerDefaultPlaceholderUrl(picBig)) picBig.clear();
        if (picXl.empty() && picBig.empty()) continue;

        const int64_t fans = item.value("nb_fan", static_cast<int64_t>(0));
        exactCandidates.push_back({ std::move(picXl), std::move(picBig), fans });
    }

    if (exactCandidates.empty()) {
        return false;
    }

    std::sort(exactCandidates.begin(), exactCandidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.fans > b.fans;
    });

    for (const auto& cand : exactCandidates) {
        if (!cand.picXl.empty()) {
            std::string imageBytes;
            if (HttpGetBytes(TextUtil::Utf8ToWide(cand.picXl), imageBytes, kMaxImageBytes) &&
                ValidateArtistPortraitBytes(imageBytes) &&
                WriteBytesAtomicWide(outPathWide, imageBytes)) {
                return true;
            }
        }
        if (!cand.picBig.empty()) {
            std::string imageBytes;
            if (HttpGetBytes(TextUtil::Utf8ToWide(cand.picBig), imageBytes, kMaxImageBytes) &&
                ValidateArtistPortraitBytes(imageBytes) &&
                WriteBytesAtomicWide(outPathWide, imageBytes)) {
                return true;
            }
        }
    }

    return false;
}

void ArtistPhotoService::WorkerLoop() {
    while (true) {
        std::string artistName;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&]() { return stopRequested_.load() || !pendingQueue_.empty(); });
            if (stopRequested_.load()) break;
            artistName = std::move(pendingQueue_.front());
            pendingQueue_.pop_front();
        }

        const std::string key = TextUtil::ToLowerUtf8(TextUtil::Trim(artistName));
        const std::wstring cacheWide = BuildCachePathWide(artistName);
        const std::string cacheUtf8 = TextUtil::WideToUtf8(cacheWide);

        std::error_code ec;
        bool ready = (fs::exists(fs::path(cacheWide), ec) &&
                      fs::is_regular_file(fs::path(cacheWide), ec) &&
                      fs::file_size(fs::path(cacheWide), ec) >= 4096);

        if (!ready && !stopRequested_.load()) {
            ready = DownloadArtistPhoto(artistName, cacheWide);
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            resolvedPaths_[key] = ready ? cacheUtf8 : std::string{};
            cacheDirty_ = true;
            SaveCacheIndexLocked();
        }
        version_.fetch_add(1, std::memory_order_release);
    }
}

