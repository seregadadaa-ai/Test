#pragma once

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

struct TrackItem {
    std::string filePath;
    std::string title;
    std::string artist;
    std::string album;
    std::string genre;
    std::string coverPath;
    std::string qualityText;
    std::string sizeText;
    std::string durationText;
    std::string titleLower;
    std::string artistLower;
    std::string albumLower;
    std::string customTags;
    std::string customTagsLower;
    uint64_t fileSizeBytes = 0;
    double durationSeconds = 0.0;
    int year = 0;
    bool isSkipped = false;
    int rating = 0;
    int customOrderIndex = 0;
    int64_t addedTimestamp = 0;
    int64_t lastPlayedTimestamp = 0;
};

struct AlbumItem {
    std::string title;
    std::string artist;
    std::string coverPath;
    std::string subtitleText;
    std::string titleLower;
    std::string artistLower;
    int trackCount = 0;
    int year = 0;
    double totalDurationSeconds = 0.0;
};

struct ArtistSummaryItem {
    std::string name;
    std::string nameLower;
    std::string coverPath;
    std::string subtitleText;
    int albumCount = 0;
    int trackCount = 0;
    double totalDurationSeconds = 0.0;
};

struct QueueItem {
    std::string filePath;
    int repeatCount = 1;
    int remainingRepeats = 1;
};

struct SavedAlbumRef {
    std::string titleLower;
    std::string artistLower;
    std::string title;
    std::string artist;
};

struct ListenEvent {
    std::string trackPath;
    std::string title;
    std::string artist;
    std::string album;
    std::string genre;
    int year = 0;
    double durationSeconds = 0.0;
    double actualListenedSeconds = 0.0;
    bool isSoundtrack = false;
    int64_t timestamp = 0;
};

struct RatingChangeEntry {
    std::string trackPath;
    int oldRating = 0;
    int newRating = 0;
    int64_t timestamp = 0;
};

struct CustomTabItem {
    std::string id;
    std::string title;
    std::string kind = "custom"; // "tracks", "discography", "stats", "listen_later", "settings", "custom"
    std::string folderPath;      // Optional bound folder for folder-based custom sections
    bool isBuiltIn = false;
    std::vector<std::string> trackPaths;
    std::vector<SavedAlbumRef> albums;
};

struct AppSettings {
    bool autoRemoveListenLaterOnComplete = false;
    bool enableStatsCounting = true;
    int listenCountMode = 0;     // 0 = percent of duration, 1 = minimum seconds
    int minListenPercent = 50;   // 10..100
    int minListenSeconds = 30;   // 5..180
    int uiScale = 2;             // Unified global scale: 0 = Tiny, 1 = Small, 2 = Medium, 3 = Large
    int statsCardSize = 1;       // Legacy mirror of uiScale for backwards compatibility
    int tracksRowScale = 2;      // Legacy mirror of uiScale for backwards compatibility
    int ratingsScale = 2;        // Legacy mirror of uiScale for backwards compatibility
    bool enableVolumeNormalization = false; // Default OFF
    bool enableSpekTab = true;              // Default ON
    float volume = 0.75f;                   // Persisted master volume [0.0 .. 1.0]
};

enum class PlaySource {
    MainList,
    Queue
};

enum class SearchField {
    All,
    Title,
    Artist,
    Album,
    CustomTags
};

enum class ActiveTab {
    Tracks,
    Discography,
    Artists,
    Albums,
    Spek,
    Stats,
    Ratings,
    ListenLater,
    Settings,
    CustomTab,
    AlbumDetail,
    ArtistDetail
};

enum class SortMode {
    Custom,
    TitleAsc,
    ArtistAsc,
    QualityDesc, // Deprecated/hidden from UI dropdown; kept only for fallback compatibility
    SizeDesc,
    RecentlyAddedDesc,
    RecentlyPlayedDesc
};

enum class RowScale {
    Tiny,
    Small,
    Medium,
    Large
};

namespace TextUtil {

inline std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), result.data(), size);
    return result;
}

inline std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), result.data(), size, nullptr, nullptr);
    return result;
}

inline std::string Trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n' || s[start] == '\0')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n' || s[end - 1] == '\0')) {
        --end;
    }
    return s.substr(start, end - start);
}

// Unicode & Cyrillic-aware lowercase via Windows CharLowerBuffW
inline std::string ToLowerUtf8(const std::string& utf8) {
    if (utf8.empty()) return {};
    std::wstring wide = Utf8ToWide(utf8);
    if (wide.empty()) return {};
    CharLowerBuffW(wide.data(), static_cast<DWORD>(wide.size()));
    return WideToUtf8(wide);
}

inline std::string NormalizePathForCompare(const std::string& utf8Path) {
    std::string out = ToLowerUtf8(Trim(utf8Path));
    for (char& c : out) {
        if (c == '/') c = '\\';
    }
    return out;
}

inline bool IsPathInsideFolder(const std::string& filePathUtf8, const std::string& folderPathUtf8) {
    if (filePathUtf8.empty() || folderPathUtf8.empty()) return false;
    std::string f = NormalizePathForCompare(filePathUtf8);
    std::string d = NormalizePathForCompare(folderPathUtf8);
    while (d.size() > 1 && d.back() == '\\' && !(d.size() == 3 && d[1] == ':')) {
        d.pop_back();
    }
    if (d.empty()) return false;
    if (f.size() <= d.size()) return false;
    if (f.compare(0, d.size(), d) != 0) return false;
    return (d.back() == '\\') || (f[d.size()] == '\\');
}

inline std::string GetFolderBaseName(const std::string& folderPathUtf8) {
    std::string trimmed = Trim(folderPathUtf8);
    while (trimmed.size() > 1 && (trimmed.back() == '\\' || trimmed.back() == '/')) {
        if (trimmed.size() == 3 && trimmed[1] == ':') break;
        trimmed.pop_back();
    }
    const size_t pos = trimmed.find_last_of("\\/");
    if (pos == std::string::npos) return trimmed;
    return trimmed.substr(pos + 1);
}

inline bool IsSupportedAudioExtension(const std::string& lowerExt) {
    return lowerExt == ".mp3" || lowerExt == ".flac" || lowerExt == ".wav" ||
           lowerExt == ".ogg" || lowerExt == ".m4a" || lowerExt == ".aac" ||
           lowerExt == ".wma" || lowerExt == ".opus" || lowerExt == ".mp2";
}

inline int ComputeQualityScore(const std::string& qualityText) {
    if (qualityText.empty()) return 0;
    std::string lower;
    lower.reserve(qualityText.size());
    for (unsigned char c : qualityText) {
        lower.push_back(static_cast<char>(std::tolower(c)));
    }

    int base = 0;
    if (lower.find("flac") != std::string::npos || lower.find("alac") != std::string::npos) {
        base = 500000;
    } else if (lower.find("wav") != std::string::npos) {
        base = 400000;
    } else if (lower.find("opus") != std::string::npos) {
        base = 120000;
    } else if (lower.find("ogg") != std::string::npos || lower.find("m4a") != std::string::npos || lower.find("aac") != std::string::npos) {
        base = 110000;
    } else if (lower.find("mp3") != std::string::npos) {
        base = 100000;
    } else {
        base = 50000;
    }

    // Parse bit depth / sample rate / bitrate numbers ("FLAC 24b/96k", "MP3 320k", "WAV 44.1k")
    int bits = 0;
    double rateOrKbps = 0.0;
    for (size_t i = 0; i < lower.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(lower[i]))) continue;
        char* endPtr = nullptr;
        const double val = std::strtod(lower.c_str() + i, &endPtr);
        const size_t nextIdx = static_cast<size_t>(endPtr - lower.c_str());
        if (nextIdx < lower.size() && lower[nextIdx] == 'b') {
            bits = static_cast<int>(val);
        } else if (nextIdx < lower.size() && lower[nextIdx] == 'k') {
            rateOrKbps = val;
        } else if (rateOrKbps == 0.0) {
            rateOrKbps = val;
        }
        i = nextIdx;
    }

    if (base >= 400000) {
        return base + bits * 1000 + static_cast<int>(std::lround(rateOrKbps * 10.0));
    }
    return base + static_cast<int>(std::lround(rateOrKbps));
}

inline std::string NormalizeArtist(const std::string& s) {
    const std::string trimmed = Trim(s);
    return trimmed.empty() ? u8"Неизвестный исполнитель" : trimmed;
}

inline std::string ExtractPrimaryArtist(const std::string& artist) {
    const std::string trimmed = Trim(artist);
    if (trimmed.empty()) return u8"Неизвестный исполнитель";

    size_t cutPos = trimmed.size();

    // Split on semicolon first
    const size_t semi = trimmed.find(';');
    if (semi != std::string::npos && semi < cutPos) {
        cutPos = semi;
    }

    // Split on featuring markers (case-insensitive)
    const std::string lower = ToLowerUtf8(trimmed);
    const char* markers[] = {
        " feat. ", " ft. ", " featuring ", " feat ", " ft ",
        "(feat.", "(ft.", "(featuring ",
        "[feat.", "[ft.", "[featuring "
    };
    for (const char* m : markers) {
        const size_t pos = lower.find(m);
        if (pos != std::string::npos && pos < cutPos) {
            cutPos = pos;
        }
    }

    std::string primary = Trim(trimmed.substr(0, cutPos));
    // Also strip trailing comma or ampersand remnants if any
    while (!primary.empty() && (primary.back() == ',' || primary.back() == ';')) {
        primary.pop_back();
        primary = Trim(primary);
    }
    return primary.empty() ? trimmed : primary;
}

inline std::string NormalizeAlbum(const std::string& s) {
    const std::string trimmed = Trim(s);
    return trimmed.empty() ? u8"Неизвестный альбом" : trimmed;
}

inline std::string FormatDuration(double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0.0) return "0:00";
    const long long total = static_cast<long long>(seconds);
    const long long hrs = total / 3600;
    const long long mins = (total % 3600) / 60;
    const long long secs = total % 60;
    char buf[32];
    if (hrs > 0) {
        std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", hrs, mins, secs);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld:%02lld", mins, secs);
    }
    return buf;
}

inline std::string FormatFileSize(uint64_t bytes) {
    if (bytes == 0) return "0.0 MB";
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    char buf[32];
    if (mb >= 1024.0) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", mb / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f MB", mb);
    }
    return buf;
}

inline std::string FormatTrackCountRu(size_t count) {
    const size_t mod100 = count % 100;
    const size_t mod10 = count % 10;
    if (mod100 >= 11 && mod100 <= 14) return std::to_string(count) + u8" треков";
    if (mod10 == 1) return std::to_string(count) + u8" трек";
    if (mod10 >= 2 && mod10 <= 4) return std::to_string(count) + u8" трека";
    return std::to_string(count) + u8" треков";
}

inline std::string FormatAlbumCountRu(size_t count) {
    const size_t mod100 = count % 100;
    const size_t mod10 = count % 10;
    if (mod100 >= 11 && mod100 <= 14) return std::to_string(count) + u8" альбомов";
    if (mod10 == 1) return std::to_string(count) + u8" альбом";
    if (mod10 >= 2 && mod10 <= 4) return std::to_string(count) + u8" альбома";
    return std::to_string(count) + u8" альбомов";
}

inline std::string FormatArtistCountRu(size_t count) {
    const size_t mod100 = count % 100;
    const size_t mod10 = count % 10;
    if (mod100 >= 11 && mod100 <= 14) return std::to_string(count) + u8" исполнителей";
    if (mod10 == 1) return std::to_string(count) + u8" исполнитель";
    if (mod10 >= 2 && mod10 <= 4) return std::to_string(count) + u8" исполнителя";
    return std::to_string(count) + u8" исполнителей";
}

inline std::string FormatLongDurationRu(double totalSeconds) {
    const long long totalMinutes = static_cast<long long>(std::round(totalSeconds / 60.0));
    if (totalMinutes >= 60) {
        return std::to_string(totalMinutes / 60) + u8" ч " + std::to_string(totalMinutes % 60) + u8" мин";
    }
    return std::to_string(totalMinutes) + u8" мин";
}

inline std::string FormatSummaryRu(size_t count, uint64_t totalBytes, double totalSeconds) {
    const double mb = static_cast<double>(totalBytes) / (1024.0 * 1024.0);
    char sizeBuf[64];
    if (mb >= 1024.0) {
        std::snprintf(sizeBuf, sizeof(sizeBuf), "%.0f MB (%.2f GB)", mb, mb / 1024.0);
    } else {
        std::snprintf(sizeBuf, sizeof(sizeBuf), "%.1f MB", mb);
    }

    const double totalMins = totalSeconds / 60.0;
    char durBuf[64];
    if (totalMins >= 60.0) {
        std::snprintf(durBuf, sizeof(durBuf), "%.0f мин (%.1f ч)", totalMins, totalMins / 60.0);
    } else {
        std::snprintf(durBuf, sizeof(durBuf), "%.0f мин", totalMins);
    }

    return FormatTrackCountRu(count) + u8"  •  " + sizeBuf + u8"  •  " + durBuf;
}

} // namespace TextUtil
