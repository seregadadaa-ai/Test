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

struct AchievementRecord {
    std::string id;
    int64_t unlockedAt = 0;
};

struct LibraryHistoryEvent {
    std::string action;       // "added" or "removed"
    std::string trackPath;
    std::string canonicalKey; // artist + title + album (lowercase)
    std::string title;
    std::string artist;
    std::string album;
    int64_t timestamp = 0;
};

struct TrashItem {
    std::string kind = "track"; // "track" or "album"
    std::string filePath;
    std::string canonicalKey;
    std::string title;
    std::string artist;
    std::string album;
    std::string genre;
    std::string coverPath;
    std::string qualityText;
    std::string sizeText;
    std::string durationText;
    uint64_t fileSizeBytes = 0;
    double durationSeconds = 0.0;
    int year = 0;
    int rating = 0;
    bool isSkipped = false;
    std::string customTags;
    int64_t addedTimestamp = 0;
    int64_t lastPlayedTimestamp = 0;
    int64_t deletedAt = 0;
    std::vector<TrashItem> subTracks; // Used when kind == "album"
};

struct ArchivedTrackStats {
    std::string canonicalKey;
    std::string title;
    std::string artist;
    std::string album;
    int rating = 0;
    bool isSkipped = false;
    int64_t lastPlayedTimestamp = 0;
};

struct CompletedDiscographyInfo {
    std::string artist;
    std::string coverPath;
    size_t totalTracks = 0;
    size_t listenedTracks = 0;
    bool isSoundtrack = false;
    bool completed = false;
    int64_t completedYear = 0;
};

struct YearBattleChampion {
    int year = 0;
    std::string title;
    std::string artist;
    std::string album;
    std::string filePath;
    std::string coverPath;
    // Runner-up (2nd place) and 3rd place for winners podium
    std::string secondTitle;
    std::string secondArtist;
    std::string secondAlbum;
    std::string secondFilePath;
    std::string secondCoverPath;
    std::string thirdTitle;
    std::string thirdArtist;
    std::string thirdAlbum;
    std::string thirdFilePath;
    std::string thirdCoverPath;
    int bracketSize = 16;
    int64_t wonAt = 0;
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

struct ListeningProgressItem {
    std::string filePath;
    std::string title;
    std::string artist;
    std::string album;
    std::string coverPath;
    double positionSeconds = 0.0;
    double durationSeconds = 0.0;
    bool completed = false;
    int64_t lastUpdated = 0;
};

struct AppSettings {
    bool autoRemoveListenLaterOnComplete = false;
    bool enableStatsCounting = true;
    int listenCountMode = 0;     // 0 = percent of duration, 1 = minimum seconds
    int minListenPercent = 50;   // 10..100
    int minListenSeconds = 30;   // 5..180
    int uiScale = 1;             // Unified global scale: 0 = Small, 1 = Medium, 2 = Large
    int statsCardSize = 1;       // Legacy mirror of uiScale for backwards compatibility
    int tracksRowScale = 1;      // Legacy mirror of uiScale for backwards compatibility
    int ratingsScale = 1;        // Legacy mirror of uiScale for backwards compatibility
    bool enableVolumeNormalization = false; // Default OFF
    bool enableSpekTab = true;              // Default ON
    bool enableDirectCutTab = false;        // Default OFF
    bool enableTrashTab = false;            // Default OFF ("Корзина")
    int directCutSaveAction = 0;            // 0 = ask, 1 = replace original, 2 = save copy
    std::vector<int> completedYearReviews;  // Years where Spotify Wrapped presentation was finished
    float volume = 0.75f;                   // Persisted master volume [0.0 .. 1.0]
    bool showCurrentlyListening = true;
    bool currentlyListeningInListenLater = true;
    bool currentlyListeningInDiscography = true;
    int currentlyListeningMode = 2; // 0 = albums only, 1 = tracks only, 2 = albums + tracks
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
    DirectCut,
    Stats,
    Ratings,
    ListenLater,
    Trash,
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
    Small = 0,
    Medium = 1,
    Large = 2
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
    // Strip Windows extended-length prefixes (\\?\ or \\.\)
    if (out.size() >= 8 && out.compare(0, 8, "\\\\?\\unc\\") == 0) {
        out = "\\\\" + out.substr(8);
    } else if (out.size() >= 4 && (out.compare(0, 4, "\\\\?\\") == 0 || out.compare(0, 4, "\\\\.\\") == 0)) {
        out = out.substr(4);
    }
    // Collapse redundant consecutive backslashes (preserving UNC leading \\)
    std::string collapsed;
    collapsed.reserve(out.size());
    const bool isUnc = (out.size() >= 2 && out[0] == '\\' && out[1] == '\\');
    size_t idx = 0;
    if (isUnc) {
        collapsed.push_back('\\');
        collapsed.push_back('\\');
        while (idx < out.size() && out[idx] == '\\') ++idx;
    }
    bool prevSlash = false;
    for (; idx < out.size(); ++idx) {
        const char ch = out[idx];
        if (ch == '\\') {
            if (!prevSlash) collapsed.push_back('\\');
            prevSlash = true;
        } else {
            collapsed.push_back(ch);
            prevSlash = false;
        }
    }
    while (collapsed.size() > 3 && collapsed.back() == '\\') {
        collapsed.pop_back();
    }
    return collapsed;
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

inline std::vector<std::string> SplitArtists(const std::string& artist) {
    const std::string trimmed = Trim(artist);
    if (trimmed.empty()) {
        return { u8"Неизвестный исполнитель" };
    }

    auto isSepWordChar = [](wchar_t ch) -> bool {
        return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
               (ch >= L'0' && ch <= L'9') || (ch >= 0x0400 && ch <= 0x04FF);
    };

    const std::wstring wide = Utf8ToWide(trimmed);
    const std::wstring lower = Utf8ToWide(ToLowerUtf8(trimmed));
    const size_t n = wide.size();

    auto matchAt = [&](size_t pos, const wchar_t* kw) -> size_t {
        size_t klen = 0;
        while (kw[klen] != L'\0') ++klen;
        if (pos + klen > n) return 0;
        for (size_t i = 0; i < klen; ++i) {
            if (lower[pos + i] != kw[i]) return 0;
        }
        return klen;
    };

    std::vector<std::string> rawParts;
    std::wstring current;
    size_t i = 0;
    while (i < n) {
        const wchar_t ch = wide[i];

        // Replace enclosing parens/brackets around feat markers cleanly
        if (ch == L'(' || ch == L'[' || ch == L')' || ch == L']') {
            if (ch == L'(' || ch == L'[') {
                size_t p = i + 1;
                while (p < n && wide[p] == L' ') ++p;
                if (matchAt(p, L"feat.") || matchAt(p, L"ft.") || matchAt(p, L"featuring ") ||
                    matchAt(p, L"feat ") || matchAt(p, L"ft ")) {
                    if (!current.empty()) {
                        rawParts.push_back(WideToUtf8(current));
                        current.clear();
                    }
                    i = p;
                    continue;
                }
            } else {
                // Trim dangling close bracket if we split inside parens
                if (!current.empty()) {
                    size_t nextNonSpace = i + 1;
                    while (nextNonSpace < n && wide[nextNonSpace] == L' ') ++nextNonSpace;
                    if (nextNonSpace == n || wide[nextNonSpace] == L',' || wide[nextNonSpace] == L';' ||
                        wide[nextNonSpace] == L'/' || wide[nextNonSpace] == L'&') {
                        rawParts.push_back(WideToUtf8(current));
                        current.clear();
                        ++i;
                        continue;
                    }
                }
            }
        }

        // Single-character delimiters: , ; & / ×
        if (ch == L',' || ch == L';' || ch == L'&' || ch == L'/' || ch == L'\u00D7') {
            if (!current.empty()) {
                rawParts.push_back(WideToUtf8(current));
                current.clear();
            }
            ++i;
            continue;
        }

        // Word-boundary feat./ft./featuring/x tokens
        const bool prevBoundary = (i == 0) || !isSepWordChar(wide[i - 1]);
        if (prevBoundary) {
            static const wchar_t* kKw[] = {
                L"featuring", L"feat.", L"feat", L"ft.", L"ft", L"x"
            };
            size_t matchedLen = 0;
            for (const wchar_t* kw : kKw) {
                const size_t kl = matchAt(i, kw);
                if (kl == 0) continue;
                const size_t endPos = i + kl;
                const bool nextBoundary = (endPos >= n) || !isSepWordChar(wide[endPos]);
                // For bare "x", require whitespace on both sides to avoid splitting names like "X Japan"
                if (kw[0] == L'x' && kw[1] == L'\0') {
                    const bool leftSp = (i > 0 && wide[i - 1] == L' ');
                    const bool rightSp = (endPos < n && wide[endPos] == L' ');
                    if (!leftSp || !rightSp) continue;
                }
                if (nextBoundary) {
                    matchedLen = kl;
                    break;
                }
            }
            if (matchedLen > 0) {
                if (!current.empty()) {
                    rawParts.push_back(WideToUtf8(current));
                    current.clear();
                }
                i += matchedLen;
                continue;
            }
        }

        current.push_back(ch);
        ++i;
    }
    if (!current.empty()) {
        rawParts.push_back(WideToUtf8(current));
    }

    std::vector<std::string> out;
    std::vector<std::string> seenLower;
    for (const auto& p : rawParts) {
        std::string clean = Trim(p);
        while (!clean.empty() && (clean.front() == '(' || clean.front() == '[' || clean.front() == '-' || clean.front() == '.')) {
            if (clean.front() == '.') break;
            clean.erase(clean.begin());
            clean = Trim(clean);
        }
        while (!clean.empty() && (clean.back() == ')' || clean.back() == ']' || clean.back() == ',' || clean.back() == ';')) {
            clean.pop_back();
            clean = Trim(clean);
        }
        if (clean.empty()) continue;
        const std::string cl = ToLowerUtf8(clean);
        if (std::find(seenLower.begin(), seenLower.end(), cl) != seenLower.end()) continue;
        seenLower.push_back(cl);
        out.push_back(std::move(clean));
    }

    if (out.empty()) {
        out.push_back(trimmed);
    }
    return out;
}

inline std::string ExtractPrimaryArtist(const std::string& artist) {
    const auto parts = SplitArtists(artist);
    return parts.empty() ? u8"Неизвестный исполнитель" : parts.front();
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


inline std::string CleanDisplayTitleFromFilename(const std::string& rawName) {
    std::string s = Trim(rawName);
    if (s.empty()) return s;
    // Strip leading track number patterns like "01 - ", "05. ", "5_", "02 "
    size_t pos = 0;
    while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
    if (pos > 0 && pos <= 4 && pos < s.size()) {
        size_t sep = pos;
        while (sep < s.size() && (s[sep] == ' ' || s[sep] == '.' || s[sep] == '-' || s[sep] == '_' || s[sep] == ')')) ++sep;
        if (sep > pos && sep < s.size()) {
            s = Trim(s.substr(sep));
        }
    }
    return s.empty() ? Trim(rawName) : s;
}

inline std::string MakeCanonicalTrackKey(const std::string& artist, const std::string& title, const std::string& album) {
    std::string a = ToLowerUtf8(Trim(artist));
    std::string t = ToLowerUtf8(Trim(title));
    std::string al = ToLowerUtf8(Trim(album));
    return a + "\n" + t + "\n" + al;
}

inline bool IsYearReviewCompleted(const AppSettings& s, int year) {
    return std::find(s.completedYearReviews.begin(), s.completedYearReviews.end(), year) != s.completedYearReviews.end();
}

} // namespace TextUtil

