#include "Library.h"

#include "AudioEngine.h"
#include "TextureCache.h"

#include <KnownFolders.h>
#include <ShlObj.h>
#include <nlohmann/json.hpp>

#include <fileref.h>
#include <tag.h>
#include <tstring.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace {

constexpr uint64_t kMaxTagReadBytes = 16 * 1024 * 1024;

bool IsSoundtrackGenre(const std::string& genre) {
    if (genre.empty()) return false;
    const std::string gLow = TextUtil::ToLowerUtf8(genre);
    return gLow.find("soundtrack") != std::string::npos;
}

int64_t CurrentUnixSeconds() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::seconds>(now).count();
}

int64_t FileLastWriteUnixSeconds(const fs::path& p) {
    std::error_code ec;
    const auto ft = fs::last_write_time(p, ec);
    if (ec) return CurrentUnixSeconds();
    const auto sysNow = std::chrono::system_clock::now();
    const auto fileNow = fs::file_time_type::clock::now();
    const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(ft - fileNow + sysNow);
    return std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count();
}

uint64_t Fnv1a64(const unsigned char* data, size_t len) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        hash ^= static_cast<uint64_t>(data[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::string Hex64(uint64_t value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(value));
    return buf;
}

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string ToUpperAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return s;
}

bool IsSupportedAudioExt(const std::string& lowerExt) {
    return TextUtil::IsSupportedAudioExtension(lowerExt);
}

std::string CanonicalPathKey(const std::string& utf8Path) {
    if (utf8Path.empty()) return {};
    const std::wstring wide = TextUtil::Utf8ToWide(utf8Path);
    if (!wide.empty()) {
        std::error_code ec;
        const fs::path canon = fs::weakly_canonical(fs::path(wide), ec);
        if (!ec && !canon.empty()) {
            return TextUtil::NormalizePathForCompare(TextUtil::WideToUtf8(canon.wstring()));
        }
    }
    return TextUtil::NormalizePathForCompare(utf8Path);
}

// Returns a stable NTFS/filesystem physical file identifier (volume serial + file index)
// so hardlinks, 8.3 short names, symlinks, and extended-length paths resolve to the exact same key.
std::string BuildPhysicalFileIdKey(const std::string& utf8Path) {
    if (utf8Path.empty()) return {};
    const std::wstring wide = TextUtil::Utf8ToWide(utf8Path);
    if (wide.empty()) return {};
    HANDLE hFile = CreateFileW(
        wide.c_str(),
        0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return {};
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(hFile, &info);
    CloseHandle(hFile);
    if (!ok) return {};
    char buf[64];
    std::snprintf(buf, sizeof(buf), "fid:%08lx:%08lx:%08lx",
        static_cast<unsigned long>(info.dwVolumeSerialNumber),
        static_cast<unsigned long>(info.nFileIndexHigh),
        static_cast<unsigned long>(info.nFileIndexLow));
    return std::string(buf);
}

// Merges duplicate track metadata into existing record so no rating/tag/timestamp is ever lost.
void MergeDuplicateTrackMeta(TrackItem& existing, const TrackItem& dup) {
    if (existing.title.empty() && !dup.title.empty()) existing.title = dup.title;
    if (existing.artist.empty() && !dup.artist.empty()) existing.artist = dup.artist;
    if (existing.album.empty() && !dup.album.empty()) existing.album = dup.album;
    if (existing.genre.empty() && !dup.genre.empty()) existing.genre = dup.genre;
    if (existing.qualityText.empty() && !dup.qualityText.empty()) existing.qualityText = dup.qualityText;
    if (existing.durationSeconds <= 0.0 && dup.durationSeconds > 0.0) existing.durationSeconds = dup.durationSeconds;
    if (existing.rating == 0 && dup.rating > 0) existing.rating = dup.rating;
    if (!existing.isSkipped && dup.isSkipped) existing.isSkipped = true;
    if (existing.customTags.empty() && !dup.customTags.empty()) {
        existing.customTags = dup.customTags;
        existing.customTagsLower = dup.customTagsLower;
    }
    if (existing.coverPath.empty() && !dup.coverPath.empty()) existing.coverPath = dup.coverPath;
    if (existing.lastPlayedTimestamp < dup.lastPlayedTimestamp) existing.lastPlayedTimestamp = dup.lastPlayedTimestamp;
    if (existing.addedTimestamp == 0 || (dup.addedTimestamp > 0 && dup.addedTimestamp < existing.addedTimestamp)) {
        existing.addedTimestamp = dup.addedTimestamp;
    }
    if (existing.customOrderIndex > dup.customOrderIndex) existing.customOrderIndex = dup.customOrderIndex;
}

uint32_t ReadBE32(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint32_t ReadBE24(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0]) << 16) |
           (static_cast<uint32_t>(p[1]) << 8) |
           static_cast<uint32_t>(p[2]);
}

uint32_t ReadSyncsafe32(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0] & 0x7F) << 21) |
           (static_cast<uint32_t>(p[1] & 0x7F) << 14) |
           (static_cast<uint32_t>(p[2] & 0x7F) << 7) |
           (static_cast<uint32_t>(p[3] & 0x7F));
}

uint32_t ReadLE32(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool IsValidUtf8(const unsigned char* data, size_t len) {
    size_t i = 0;
    while (i < len) {
        const unsigned char c = data[i];
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= len || (data[i + 1] & 0xC0) != 0x80) return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= len || (data[i + 1] & 0xC0) != 0x80 || (data[i + 2] & 0xC0) != 0x80) return false;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= len || (data[i + 1] & 0xC0) != 0x80 || (data[i + 2] & 0xC0) != 0x80 || (data[i + 3] & 0xC0) != 0x80) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

std::string DecodeSingleByteTag(const unsigned char* data, size_t len) {
    while (len > 0 && (data[len - 1] == 0 || data[len - 1] == ' ')) --len;
    if (len == 0) return {};

    bool hasHigh = false;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] >= 0x80) {
            hasHigh = true;
            break;
        }
    }
    if (!hasHigh) {
        return TextUtil::Trim(std::string(reinterpret_cast<const char*>(data), len));
    }

    if (IsValidUtf8(data, len)) {
        return TextUtil::Trim(std::string(reinterpret_cast<const char*>(data), len));
    }

    const int wlen = MultiByteToWideChar(1251, 0, reinterpret_cast<const char*>(data), static_cast<int>(len), nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring wide(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(1251, 0, reinterpret_cast<const char*>(data), static_cast<int>(len), wide.data(), wlen);
    return TextUtil::Trim(TextUtil::WideToUtf8(wide));
}

std::string DecodeId3Text(const unsigned char* data, size_t len) {
    if (!data || len == 0) return {};
    const unsigned char encoding = data[0];
    const unsigned char* payload = data + 1;
    size_t plen = len - 1;

    if (encoding == 3) {
        while (plen > 0 && payload[plen - 1] == 0) --plen;
        return TextUtil::Trim(std::string(reinterpret_cast<const char*>(payload), plen));
    }

    if (encoding == 1 || encoding == 2) {
        bool bigEndian = (encoding == 2);
        if (plen >= 2) {
            if (payload[0] == 0xFF && payload[1] == 0xFE) {
                bigEndian = false;
                payload += 2;
                plen -= 2;
            } else if (payload[0] == 0xFE && payload[1] == 0xFF) {
                bigEndian = true;
                payload += 2;
                plen -= 2;
            }
        }

        const size_t chars = plen / 2;
        std::wstring wide;
        wide.reserve(chars);
        for (size_t i = 0; i < chars; ++i) {
            wchar_t ch = bigEndian
                ? static_cast<wchar_t>((static_cast<uint16_t>(payload[i * 2]) << 8) | payload[i * 2 + 1])
                : static_cast<wchar_t>(static_cast<uint16_t>(payload[i * 2]) | (static_cast<uint16_t>(payload[i * 2 + 1]) << 8));
            if (ch == 0) break;
            wide.push_back(ch);
        }
        return TextUtil::Trim(TextUtil::WideToUtf8(wide));
    }

    return DecodeSingleByteTag(payload, plen);
}

int ParseYearString(const std::string& s) {
    if (s.size() < 4) return 0;
    for (size_t i = 0; i + 4 <= s.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(s[i])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 2])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 3]))) {
            const int y = (s[i] - '0') * 1000 + (s[i + 1] - '0') * 100 +
                          (s[i + 2] - '0') * 10 + (s[i + 3] - '0');
            if (y >= 1900 && y <= 2100) return y;
        }
    }
    return 0;
}

std::string StripLeadingTrackNumber(std::string s) {
    size_t i = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    if (i > 0 && i <= 3 && i < s.size()) {
        size_t j = i;
        while (j < s.size() && (s[j] == '.' || s[j] == '-' || s[j] == '_' || s[j] == ' ')) ++j;
        if (j > i && j < s.size()) {
            return TextUtil::Trim(s.substr(j));
        }
    }
    return s;
}

struct ParsedTags {
    std::string title;
    std::string artist;
    std::string albumArtist;
    std::string album;
    std::string genre;
    int year = 0;
    int sampleRate = 0;
    int bitsPerSample = 0;
    double flacDurationSeconds = 0.0;
    std::vector<unsigned char> coverBytes;
};

const char* LookupId3v1Genre(unsigned char code) {
    static const char* kGenres[] = {
        "Blues","Classic Rock","Country","Dance","Disco","Funk","Grunge","Hip-Hop","Jazz","Metal",
        "New Age","Oldies","Other","Pop","R&B","Rap","Reggae","Rock","Techno","Industrial",
        "Alternative","Ska","Death Metal","Pranks","Soundtrack","Euro-Techno","Ambient","Trip-Hop","Vocal","Jazz+Funk",
        "Fusion","Trance","Classical","Instrumental","Acid","House","Game","Sound Clip","Gospel","Noise",
        "Alt. Rock","Bass","Soul","Punk","Space","Meditative","Instrumental Pop","Instrumental Rock","Ethnic","Gothic",
        "Darkwave","Techno-Industrial","Electronic","Pop-Folk","Eurodance","Dream","Southern Rock","Comedy","Cult","Gangsta",
        "Top 40","Christian Rap","Pop/Funk","Jungle","Native American","Cabaret","New Wave","Psychedelic","Rave","Showtunes",
        "Trailer","Lo-Fi","Tribal","Acid Punk","Acid Jazz","Polka","Retro","Musical","Rock & Roll","Hard Rock"
    };
    if (code < (sizeof(kGenres) / sizeof(kGenres[0]))) {
        return kGenres[code];
    }
    return "";
}

std::string CleanId3Genre(const std::string& raw) {
    std::string s = TextUtil::Trim(raw);
    if (s.empty()) return {};
    if (s.front() == '(') {
        const size_t closePos = s.find(')');
        if (closePos != std::string::npos && closePos > 1) {
            const std::string inside = s.substr(1, closePos - 1);
            bool allDigits = true;
            for (char ch : inside) {
                if (!std::isdigit(static_cast<unsigned char>(ch))) { allDigits = false; break; }
            }
            if (allDigits) {
                const std::string rest = TextUtil::Trim(s.substr(closePos + 1));
                if (!rest.empty()) return rest;
                const int code = std::atoi(inside.c_str());
                if (code >= 0 && code < 255) {
                    return LookupId3v1Genre(static_cast<unsigned char>(code));
                }
            }
        }
    }
    return s;
}

void ParseApicFrame(const unsigned char* data, size_t len, bool isId3v22, std::vector<unsigned char>& outCover) {
    if (!data || len < 6 || !outCover.empty()) return;

    const unsigned char encoding = data[0];
    size_t pos = 1;

    if (isId3v22) {
        if (pos + 4 >= len) return;
        pos += 3;
    } else {
        while (pos < len && data[pos] != 0) ++pos;
        if (pos + 2 >= len) return;
        ++pos;
    }

    ++pos;
    if (pos >= len) return;

    if (encoding == 1 || encoding == 2) {
        while (pos + 1 < len && !(data[pos] == 0 && data[pos + 1] == 0)) pos += 2;
        pos += 2;
    } else {
        while (pos < len && data[pos] != 0) ++pos;
        ++pos;
    }

    if (pos >= len) return;
    const size_t imgSize = len - pos;
    if (imgSize > 64 && imgSize <= kMaxTagReadBytes) {
        outCover.assign(data + pos, data + len);
    }
}

void ParseId3Tags(FILE* f, uint64_t fileSize, ParsedTags& tags) {
    unsigned char header[10];
    if (std::fseek(f, 0, SEEK_SET) != 0) return;
    if (std::fread(header, 1, 10, f) == 10 &&
        header[0] == 'I' && header[1] == 'D' && header[2] == '3') {
        const unsigned char major = header[3];
        const unsigned char flags = header[5];
        const uint32_t tagSize = ReadSyncsafe32(header + 6);

        if ((major == 2 || major == 3 || major == 4) &&
            tagSize > 0 && tagSize <= kMaxTagReadBytes && tagSize < fileSize) {
            std::vector<unsigned char> buf(tagSize);
            if (std::fread(buf.data(), 1, tagSize, f) == tagSize) {
                size_t pos = 0;
                if ((major == 3 || major == 4) && (flags & 0x40) && pos + 4 <= buf.size()) {
                    const uint32_t extSize = (major == 4)
                        ? ReadSyncsafe32(buf.data() + pos)
                        : ReadBE32(buf.data() + pos);
                    if (major == 4 && extSize <= buf.size() - pos) {
                        pos += extSize;
                    } else if (major == 3 && 4 + extSize <= buf.size() - pos) {
                        pos += 4 + extSize;
                    }
                }

                const size_t frameHdrSize = (major == 2) ? 6 : 10;
                while (pos + frameHdrSize <= buf.size()) {
                    if (buf[pos] == 0) break;

                    std::string id;
                    uint32_t frameSize = 0;
                    if (major == 2) {
                        id.assign(reinterpret_cast<const char*>(buf.data() + pos), 3);
                        frameSize = ReadBE24(buf.data() + pos + 3);
                    } else {
                        id.assign(reinterpret_cast<const char*>(buf.data() + pos), 4);
                        frameSize = (major == 4)
                            ? ReadSyncsafe32(buf.data() + pos + 4)
                            : ReadBE32(buf.data() + pos + 4);
                    }

                    pos += frameHdrSize;
                    if (frameSize == 0 || frameSize > buf.size() - pos) break;

                    const unsigned char* fdata = buf.data() + pos;
                    if (id == "TIT2" || id == "TT2") {
                        if (tags.title.empty()) tags.title = DecodeId3Text(fdata, frameSize);
                    } else if (id == "TPE1" || id == "TP1") {
                        if (tags.artist.empty()) tags.artist = DecodeId3Text(fdata, frameSize);
                    } else if (id == "TPE2" || id == "TP2") {
                        if (tags.albumArtist.empty()) tags.albumArtist = DecodeId3Text(fdata, frameSize);
                    } else if (id == "TALB" || id == "TAL") {
                        if (tags.album.empty()) tags.album = DecodeId3Text(fdata, frameSize);
                    } else if (id == "TCON" || id == "TCO") {
                        if (tags.genre.empty()) tags.genre = CleanId3Genre(DecodeId3Text(fdata, frameSize));
                    } else if (id == "TYER" || id == "TDRC" || id == "TYE") {
                        if (tags.year == 0) tags.year = ParseYearString(DecodeId3Text(fdata, frameSize));
                    } else if (id == "APIC" || id == "PIC") {
                        ParseApicFrame(fdata, frameSize, major == 2, tags.coverBytes);
                    }

                    pos += frameSize;
                }
            }
        }
    }

    if (fileSize >= 128 && (tags.title.empty() || tags.artist.empty() || tags.album.empty() || tags.genre.empty())) {
        if (std::fseek(f, -128, SEEK_END) == 0) {
            unsigned char v1[128];
            if (std::fread(v1, 1, 128, f) == 128 &&
                v1[0] == 'T' && v1[1] == 'A' && v1[2] == 'G') {
                if (tags.title.empty()) tags.title = DecodeSingleByteTag(v1 + 3, 30);
                if (tags.artist.empty()) tags.artist = DecodeSingleByteTag(v1 + 33, 30);
                if (tags.album.empty()) tags.album = DecodeSingleByteTag(v1 + 63, 30);
                if (tags.year == 0) tags.year = ParseYearString(DecodeSingleByteTag(v1 + 93, 4));
                if (tags.genre.empty() && v1[127] != 0xFF) tags.genre = LookupId3v1Genre(v1[127]);
            }
        }
    }
}

void ParseFlacMetadata(FILE* f, ParsedTags& tags) {
    if (std::fseek(f, 0, SEEK_SET) != 0) return;
    unsigned char magic[4];
    if (std::fread(magic, 1, 4, f) != 4 || std::memcmp(magic, "fLaC", 4) != 0) return;

    while (true) {
        unsigned char bh[4];
        if (std::fread(bh, 1, 4, f) != 4) break;
        const bool isLast = (bh[0] & 0x80) != 0;
        const unsigned char blockType = bh[0] & 0x7F;
        const uint32_t blockLen = ReadBE24(bh + 1);

        if (blockLen > kMaxTagReadBytes) break;

        if (blockType == 0 && blockLen >= 18) {
            std::vector<unsigned char> buf(blockLen);
            if (std::fread(buf.data(), 1, blockLen, f) != blockLen) break;
            const uint32_t sampleRate =
                (static_cast<uint32_t>(buf[10]) << 12) |
                (static_cast<uint32_t>(buf[11]) << 4) |
                (static_cast<uint32_t>(buf[12] >> 4));
            const int bitsPerSample =
                static_cast<int>(((buf[12] & 0x01) << 4) | ((buf[13] & 0xF0) >> 4)) + 1;
            const uint64_t totalSamples =
                (static_cast<uint64_t>(buf[13] & 0x0F) << 32) |
                (static_cast<uint64_t>(buf[14]) << 24) |
                (static_cast<uint64_t>(buf[15]) << 16) |
                (static_cast<uint64_t>(buf[16]) << 8) |
                static_cast<uint64_t>(buf[17]);
            tags.sampleRate = static_cast<int>(sampleRate);
            tags.bitsPerSample = bitsPerSample;
            if (sampleRate > 0 && totalSamples > 0) {
                tags.flacDurationSeconds = static_cast<double>(totalSamples) / static_cast<double>(sampleRate);
            }
        } else if (blockType == 4) {
            std::vector<unsigned char> buf(blockLen);
            if (std::fread(buf.data(), 1, blockLen, f) != blockLen) break;
            size_t pos = 0;
            if (pos + 4 <= buf.size()) {
                const uint32_t vendorLen = ReadLE32(buf.data() + pos);
                pos += 4;
                if (vendorLen <= buf.size() - pos) {
                    pos += vendorLen;
                    if (pos + 4 <= buf.size()) {
                        const uint32_t count = ReadLE32(buf.data() + pos);
                        pos += 4;
                        for (uint32_t i = 0; i < count && pos + 4 <= buf.size(); ++i) {
                            const uint32_t clen = ReadLE32(buf.data() + pos);
                            pos += 4;
                            if (clen > buf.size() - pos) break;
                            std::string kv(reinterpret_cast<const char*>(buf.data() + pos), clen);
                            pos += clen;
                            const size_t eq = kv.find('=');
                            if (eq == std::string::npos) continue;
                            const std::string key = ToUpperAscii(kv.substr(0, eq));
                            const std::string val = TextUtil::Trim(kv.substr(eq + 1));
                            if (key == "TITLE" && tags.title.empty()) tags.title = val;
                            else if (key == "ARTIST" && tags.artist.empty()) tags.artist = val;
                            else if (key == "ALBUMARTIST" && tags.albumArtist.empty()) tags.albumArtist = val;
                            else if (key == "ALBUM" && tags.album.empty()) tags.album = val;
                            else if (key == "GENRE" && tags.genre.empty()) tags.genre = val;
                            else if ((key == "DATE" || key == "YEAR") && tags.year == 0) tags.year = ParseYearString(val);
                        }
                    }
                }
            }
        } else if (blockType == 6 && tags.coverBytes.empty()) {
            std::vector<unsigned char> buf(blockLen);
            if (std::fread(buf.data(), 1, blockLen, f) != blockLen) break;
            size_t pos = 0;
            if (pos + 8 <= buf.size()) {
                pos += 4;
                const uint32_t mimeLen = ReadBE32(buf.data() + pos);
                pos += 4;
                if (mimeLen <= buf.size() - pos) {
                    pos += mimeLen;
                    if (pos + 4 <= buf.size()) {
                        const uint32_t descLen = ReadBE32(buf.data() + pos);
                        pos += 4;
                        if (descLen <= buf.size() - pos) {
                            pos += descLen;
                            if (pos + 20 <= buf.size()) {
                                pos += 16;
                                const uint32_t dataLen = ReadBE32(buf.data() + pos);
                                pos += 4;
                                if (dataLen > 64 && dataLen <= buf.size() - pos) {
                                    tags.coverBytes.assign(buf.data() + pos, buf.data() + pos + dataLen);
                                }
                            }
                        }
                    }
                }
            }
        } else {
            if (std::fseek(f, static_cast<long>(blockLen), SEEK_CUR) != 0) break;
        }

        if (isLast) break;
    }
}

std::string FormatQuality(const std::string& lowerExt, uint64_t fileSizeBytes, double durationSec, int sampleRate, int bitsPerSample) {
    if (lowerExt == ".flac") {
        if (bitsPerSample > 0 && sampleRate > 0) {
            char buf[48];
            const double khz = static_cast<double>(sampleRate) / 1000.0;
            if (sampleRate % 1000 == 0) {
                std::snprintf(buf, sizeof(buf), "FLAC %db/%dk", bitsPerSample, sampleRate / 1000);
            } else {
                std::snprintf(buf, sizeof(buf), "FLAC %db/%.1fk", bitsPerSample, khz);
            }
            return buf;
        }
        return "FLAC";
    }

    std::string label = lowerExt.empty() ? "AUDIO" : ToUpperAscii(lowerExt.substr(1));
    if (lowerExt == ".wav") {
        if (sampleRate > 0) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "WAV %.1fk", static_cast<double>(sampleRate) / 1000.0);
            return buf;
        }
        return "WAV";
    }

    if (durationSec > 1.0 && fileSizeBytes > 0) {
        const double rawKbps = (static_cast<double>(fileSizeBytes) * 8.0) / (durationSec * 1000.0);
        int kbps = static_cast<int>(std::lround(rawKbps));
        if (lowerExt == ".mp3" && kbps >= 305 && kbps <= 340) kbps = 320;
        if (kbps > 0 && kbps <= 4000) {
            return label + " " + std::to_string(kbps) + "k";
        }
    }
    return label;
}

void StripUtf8BomInPlace(std::string& s) {
    if (s.size() >= 3 &&
        static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        s.erase(0, 3);
    }
}

std::wstring ToExtendedWinPath(const std::wstring& path) {
    if (path.empty()) return {};
    if (path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\') {
        return L"\\\\?\\UNC\\" + path.substr(2);
    }
    if (path.size() >= 248 && path.size() >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
        std::wstring copy = path;
        std::replace(copy.begin(), copy.end(), L'/', L'\\');
        return L"\\\\?\\" + copy;
    }
    return path;
}

void NormalizeJsonTextBufferInPlace(std::string& s) {
    // Strip UTF-8 BOM (EF BB BF)
    StripUtf8BomInPlace(s);
    // Handle UTF-16LE BOM (FF FE) gracefully if file was ever re-saved externally
    if (s.size() >= 2 &&
        static_cast<unsigned char>(s[0]) == 0xFF &&
        static_cast<unsigned char>(s[1]) == 0xFE) {
        const size_t wcharCount = (s.size() - 2) / sizeof(wchar_t);
        if (wcharCount > 0) {
            std::wstring wide(wcharCount, L'\0');
            std::memcpy(wide.data(), s.data() + 2, wcharCount * sizeof(wchar_t));
            std::string utf8 = TextUtil::WideToUtf8(wide);
            if (!utf8.empty()) {
                s = std::move(utf8);
                StripUtf8BomInPlace(s);
            }
        }
    }
    while (!s.empty() && s.back() == '\0') {
        s.pop_back();
    }
}

bool ReadTextFileUtf8Crt(const std::wstring& path, std::string& out) {
    out.clear();
    if (path.empty()) return false;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) {
        const std::wstring extPath = ToExtendedWinPath(path);
        if (extPath != path) {
            f = _wfopen(extPath.c_str(), L"rb");
        }
    }
    if (!f) return false;
    if (_fseeki64(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const __int64 fsz = _ftelli64(f);
    if (fsz <= 0 || fsz > 512LL * 1024LL * 1024LL) {
        std::fclose(f);
        return false;
    }
    _fseeki64(f, 0, SEEK_SET);
    std::string buf(static_cast<size_t>(fsz), '\0');
    const size_t got = std::fread(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    if (got == 0) return false;
    buf.resize(got);
    NormalizeJsonTextBufferInPlace(buf);
    if (buf.empty()) return false;
    out = std::move(buf);
    return true;
}

bool WriteTextFileUtf8Crt(const std::wstring& path, const std::string& data) {
    if (path.empty()) return false;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) {
        const std::wstring extPath = ToExtendedWinPath(path);
        if (extPath != path) {
            f = _wfopen(extPath.c_str(), L"wb");
        }
    }
    if (!f) return false;
    bool ok = true;
    if (!data.empty()) {
        const size_t written = std::fwrite(data.data(), 1, data.size(), f);
        ok = (written == data.size());
    }
    if (std::fflush(f) != 0 || std::ferror(f) != 0) {
        ok = false;
    }
    if (std::fclose(f) != 0) {
        ok = false;
    }
    return ok;
}

bool ReadTextFileUtf8Win32(const std::wstring& path, std::string& out) {
    out.clear();
    if (path.empty()) return false;
    const std::wstring extPath = ToExtendedWinPath(path);
    HANDLE hFile = CreateFileW(
        extPath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0) {
        CloseHandle(hFile);
        return false;
    }
    if (fileSize.QuadPart > 512LL * 1024LL * 1024LL) {
        CloseHandle(hFile);
        return false;
    }

    const size_t totalBytes = static_cast<size_t>(fileSize.QuadPart);
    std::string buf(totalBytes, '\0');
    size_t offset = 0;
    while (offset < totalBytes) {
        const size_t remaining = totalBytes - offset;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 4U * 1024U * 1024U));
        DWORD readBytes = 0;
        if (!ReadFile(hFile, buf.data() + offset, chunk, &readBytes, nullptr)) {
            CloseHandle(hFile);
            return false;
        }
        if (readBytes == 0) break;
        offset += static_cast<size_t>(readBytes);
    }
    CloseHandle(hFile);
    if (offset == 0) return false;
    buf.resize(offset);
    NormalizeJsonTextBufferInPlace(buf);
    if (buf.empty()) return false;
    out = std::move(buf);
    return true;
}

bool WriteTextFileUtf8Win32(const std::wstring& path, const std::string& data) {
    if (path.empty()) return false;
    const std::wstring extPath = ToExtendedWinPath(path);
    const fs::path p(extPath);
    std::error_code ec;
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }
    HANDLE hFile = CreateFileW(
        extPath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    size_t offset = 0;
    while (offset < data.size()) {
        const size_t remaining = data.size() - offset;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 4U * 1024U * 1024U));
        DWORD writtenBytes = 0;
        if (!WriteFile(hFile, data.data() + offset, chunk, &writtenBytes, nullptr) || writtenBytes == 0) {
            CloseHandle(hFile);
            return false;
        }
        offset += static_cast<size_t>(writtenBytes);
    }
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    return offset == data.size();
}

bool ReadTextFileUtf8ViaIfstream(const std::wstring& path, std::string& out) {
    out.clear();
    if (path.empty()) return false;
    if (ReadTextFileUtf8Crt(path, out)) {
        return true;
    }
    if (ReadTextFileUtf8Win32(path, out)) {
        return true;
    }
    const fs::path p(ToExtendedWinPath(path));
    std::error_code ec;
    if (fs::exists(p, ec) && !ec && !fs::is_directory(p, ec)) {
        std::ifstream in(p, std::ios::binary);
        if (in.is_open()) {
            std::ostringstream ss;
            ss << in.rdbuf();
            if (!in.bad()) {
                out = ss.str();
                NormalizeJsonTextBufferInPlace(out);
                if (!out.empty()) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool WriteTextFileUtf8ViaOfstream(const std::wstring& path, const std::string& data) {
    if (path.empty()) return false;
    const std::wstring extPath = ToExtendedWinPath(path);
    const fs::path p(extPath);
    std::error_code ec;
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }
    if (WriteTextFileUtf8Crt(path, data)) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(extPath.c_str(), GetFileExInfoStandard, &fad) ||
            (((static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | static_cast<uint64_t>(fad.nFileSizeLow)) == data.size())) {
            return true;
        }
    }
    if (WriteTextFileUtf8Win32(path, data)) {
        return true;
    }
    bool ok = false;
    {
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            if (!data.empty()) {
                out.write(data.data(), static_cast<std::streamsize>(data.size()));
            }
            out.flush();
            ok = out.good() && !out.fail();
            out.close();
            if (out.fail()) ok = false;
        }
    }
    return ok;
}

bool ReadFileToStringWide(const std::wstring& path, std::string& out) {
    return ReadTextFileUtf8ViaIfstream(path, out);
}

bool IsFileNonEmptyOnDisk(const std::wstring& path) {
    if (path.empty()) return false;
    const std::wstring extPath = ToExtendedWinPath(path);
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(extPath.c_str(), GetFileExInfoStandard, &fad)) {
        if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return false;
        const uint64_t sz =
            (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) |
            static_cast<uint64_t>(fad.nFileSizeLow);
        return sz > 0;
    }
    const fs::path p(extPath);
    std::error_code ec;
    if (!fs::exists(p, ec) || ec) return false;
    if (fs::is_directory(p, ec)) return false;
    const auto sz = fs::file_size(p, ec);
    return !ec && sz > 0;
}

// Inspects an existing library.json file on disk to determine its state:
// 0 = missing or 0 bytes, 1 = valid JSON with empty tracks array,
// 2 = valid JSON with non-empty tracks array, -1 = non-empty unreadable/corrupt file.
int InspectExistingIndexFile(const std::wstring& path) {
    if (!IsFileNonEmptyOnDisk(path)) return 0;
    std::string raw;
    if (!ReadTextFileUtf8ViaIfstream(path, raw) || raw.empty()) {
        return -1;
    }
    nlohmann::json parsed = nlohmann::json::parse(raw.begin(), raw.end(), nullptr, false);
    if (!parsed.is_object()) return -1;
    if (parsed.contains("tracks") && parsed["tracks"].is_array()) {
        return parsed["tracks"].empty() ? 1 : 2;
    }
    if (parsed.contains("musicFolders") || parsed.contains("libraryFolders") ||
        parsed.contains("folders") || parsed.contains("selectedFolder") ||
        parsed.contains("tabs")) {
        return 1;
    }
    return -1;
}

// Exception-free typed JSON getters so malformed/null fields never throw or abort LoadIndex().
std::string JsonGetString(const nlohmann::json& j, const char* key, const std::string& def = {}) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return def;
    return it->get<std::string>();
}

uint64_t JsonGetU64(const nlohmann::json& j, const char* key, uint64_t def = 0) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_number_unsigned()) return it->get<uint64_t>();
    if (it->is_number_integer()) {
        const int64_t v = it->get<int64_t>();
        return v > 0 ? static_cast<uint64_t>(v) : 0;
    }
    if (it->is_number_float()) {
        const double v = it->get<double>();
        return (std::isfinite(v) && v > 0.0) ? static_cast<uint64_t>(v) : 0;
    }
    return def;
}

int64_t JsonGetI64(const nlohmann::json& j, const char* key, int64_t def = 0) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_number_integer() || it->is_number_unsigned()) return it->get<int64_t>();
    if (it->is_number_float()) {
        const double v = it->get<double>();
        return std::isfinite(v) ? static_cast<int64_t>(v) : def;
    }
    return def;
}

int JsonGetInt(const nlohmann::json& j, const char* key, int def = 0) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_number_integer() || it->is_number_unsigned()) return static_cast<int>(it->get<int64_t>());
    if (it->is_number_float()) {
        const double v = it->get<double>();
        return std::isfinite(v) ? static_cast<int>(v) : def;
    }
    return def;
}

double JsonGetDouble(const nlohmann::json& j, const char* key, double def = 0.0) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_number()) {
        const double v = it->get<double>();
        return std::isfinite(v) ? v : def;
    }
    return def;
}

float JsonGetFloat(const nlohmann::json& j, const char* key, float def = 0.0f) {
    const double v = JsonGetDouble(j, key, static_cast<double>(def));
    return std::isfinite(v) ? static_cast<float>(v) : def;
}

bool JsonGetBool(const nlohmann::json& j, const char* key, bool def = false) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_boolean()) return def;
    return it->get<bool>();
}

double SanitizeFiniteDouble(double v, double fallback = 0.0) {
    return std::isfinite(v) ? v : fallback;
}

std::wstring NormalizeWinDirForFind(std::wstring dir) {
    while (!dir.empty() && (dir.back() == L' ' || dir.back() == L'\t' || dir.back() == L'\r' || dir.back() == L'\n')) {
        dir.pop_back();
    }
    if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"') {
        dir = dir.substr(1, dir.size() - 2);
    }
    std::replace(dir.begin(), dir.end(), L'/', L'\\');
    while (dir.size() > 3 && dir.back() == L'\\') {
        dir.pop_back();
    }
    if (dir.size() == 2 && dir[1] == L':') {
        dir.push_back(L'\\');
    }
    return dir;
}

// Infers reasonable root music folders from existing tracks when upgrading a legacy library.json
// that did not yet store musicFolders.
std::vector<std::string> InferMusicFoldersFromTracks(const std::vector<TrackItem>& tracks) {
    std::unordered_map<std::wstring, std::vector<std::vector<std::wstring>>> byDrive;
    for (const auto& t : tracks) {
        const std::wstring w = TextUtil::Utf8ToWide(t.filePath);
        if (w.size() < 4 || w[1] != L':' || (w[2] != L'\\' && w[2] != L'/')) continue;
        std::wstring clean = w;
        std::replace(clean.begin(), clean.end(), L'/', L'\\');
        const size_t lastSlash = clean.find_last_of(L'\\');
        if (lastSlash == std::wstring::npos || lastSlash <= 2) continue;
        const std::wstring dir = clean.substr(0, lastSlash);
        std::wstring drive = clean.substr(0, 3);
        drive[0] = static_cast<wchar_t>(std::towupper(drive[0]));

        std::vector<std::wstring> parts;
        size_t pos = 3;
        while (pos < dir.size()) {
            const size_t next = dir.find(L'\\', pos);
            const std::wstring seg = (next == std::wstring::npos) ? dir.substr(pos) : dir.substr(pos, next - pos);
            if (!seg.empty()) parts.push_back(seg);
            if (next == std::wstring::npos) break;
            pos = next + 1;
        }
        if (!parts.empty()) {
            byDrive[drive].push_back(std::move(parts));
        }
    }

    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    for (const auto& kv : byDrive) {
        const std::wstring& drive = kv.first;
        const auto& dirs = kv.second;
        if (dirs.empty()) continue;

        // Group by first-level directory (e.g. D:\Music, D:\Downloads) so unrelated folders aren't merged to drive root
        std::unordered_map<std::wstring, std::vector<const std::vector<std::wstring>*>> byTop;
        for (const auto& p : dirs) {
            std::wstring topLower = p[0];
            CharLowerBuffW(topLower.data(), static_cast<DWORD>(topLower.size()));
            byTop[topLower].push_back(&p);
        }

        for (const auto& tkv : byTop) {
            const auto& group = tkv.second;
            size_t commonLen = group[0]->size();
            for (size_t gi = 1; gi < group.size(); ++gi) {
                const auto& cur = *group[gi];
                commonLen = std::min(commonLen, cur.size());
                size_t match = 0;
                while (match < commonLen) {
                    std::wstring a = (*group[0])[match];
                    std::wstring b = cur[match];
                    CharLowerBuffW(a.data(), static_cast<DWORD>(a.size()));
                    CharLowerBuffW(b.data(), static_cast<DWORD>(b.size()));
                    if (a != b) break;
                    ++match;
                }
                commonLen = match;
            }
            if (commonLen == 0) commonLen = 1;
            std::wstring folder = drive;
            for (size_t k = 0; k < commonLen; ++k) {
                if (!folder.empty() && folder.back() != L'\\') folder.push_back(L'\\');
                folder += (*group[0])[k];
            }
            const std::string utf8 = TextUtil::WideToUtf8(folder);
            if (!utf8.empty() && seen.insert(TextUtil::NormalizePathForCompare(utf8)).second) {
                result.push_back(utf8);
                if (result.size() >= 12) return result;
            }
        }
    }
    return result;
}

std::string ExtractExtensionLowerAscii(const std::wstring& filePathWide) {
    const size_t slashPos = filePathWide.find_last_of(L"\\/");
    const size_t dotPos = filePathWide.find_last_of(L'.');
    if (dotPos == std::wstring::npos || (slashPos != std::wstring::npos && dotPos < slashPos)) {
        return {};
    }
    return ToLowerAscii(TextUtil::WideToUtf8(filePathWide.substr(dotPos)));
}

std::string ExtractStemUtf8(const std::wstring& filePathWide) {
    const size_t slashPos = filePathWide.find_last_of(L"\\/");
    const size_t nameStart = (slashPos == std::wstring::npos) ? 0 : (slashPos + 1);
    const size_t dotPos = filePathWide.find_last_of(L'.');
    const size_t nameEnd = (dotPos != std::wstring::npos && dotPos > nameStart) ? dotPos : filePathWide.size();
    if (nameEnd <= nameStart) return {};
    return TextUtil::WideToUtf8(filePathWide.substr(nameStart, nameEnd - nameStart));
}

bool HasValidAudioExtensionUtf8(const std::string& utf8Path) {
    const std::string trimmed = TextUtil::Trim(utf8Path);
    if (trimmed.empty()) return false;
    const std::wstring wide = TextUtil::Utf8ToWide(trimmed);
    if (wide.empty()) return false;
    const std::string lowerExt = ExtractExtensionLowerAscii(wide);
    return TextUtil::IsSupportedAudioExtension(lowerExt);
}

struct DiscoveredAudioEntry {
    std::wstring path;
    uint64_t size = 0;
};

void CollectAudioFilesWin32Recursive(
    const std::wstring& dirWide,
    std::vector<DiscoveredAudioEntry>& out,
    const std::atomic<bool>* cancelFlag,
    int depth) {
    if (depth > 32 || dirWide.empty()) return;
    if (cancelFlag && cancelFlag->load()) return;

    const std::wstring cleanDir = NormalizeWinDirForFind(dirWide);
    const std::wstring searchBase = ToExtendedWinPath(cleanDir);
    std::wstring pattern = searchBase;
    if (!pattern.empty() && pattern.back() != L'\\') {
        pattern.push_back(L'\\');
    }
    pattern.push_back(L'*');

    WIN32_FIND_DATAW fd{};
#ifdef FIND_FIRST_EX_LARGE_FETCH
    const DWORD findFlags = FIND_FIRST_EX_LARGE_FETCH;
#else
    const DWORD findFlags = 0;
#endif
    HANDLE hFind = FindFirstFileExW(
        pattern.c_str(),
        FindExInfoBasic,
        &fd,
        FindExSearchNameMatch,
        nullptr,
        findFlags);
    if (hFind == INVALID_HANDLE_VALUE) {
        hFind = FindFirstFileW(pattern.c_str(), &fd);
    }
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        if (cancelFlag && cancelFlag->load()) break;
        const wchar_t* name = fd.cFileName;
        if (!name || name[0] == L'\0') continue;
        if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
            continue;
        }

        std::wstring fullPath = cleanDir;
        if (!fullPath.empty() && fullPath.back() != L'\\') {
            fullPath.push_back(L'\\');
        }
        fullPath += name;

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                continue;
            }
            CollectAudioFilesWin32Recursive(fullPath, out, cancelFlag, depth + 1);
        } else {
            const std::string ext = ExtractExtensionLowerAscii(fullPath);
            if (!IsSupportedAudioExt(ext)) continue;
            const uint64_t fsz =
                (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) |
                static_cast<uint64_t>(fd.nFileSizeLow);
            if (fsz == 0) continue;
            out.push_back({ std::move(fullPath), fsz });
        }
    } while (FindNextFileW(hFind, &fd) != 0);

    FindClose(hFind);
}

// Validates that an indexed track file exists on an online volume, is not a directory, and is non-empty.
// Keeps tracks residing on temporarily disconnected external drives/volumes intact.
bool ValidateTrackFileOnDisk(const std::string& trimmedUtf8Path, uint64_t& ioFileSizeBytes) {
    const std::wstring wpath = TextUtil::Utf8ToWide(trimmedUtf8Path);
    if (wpath.empty()) return false;
    const std::wstring extPath = ToExtendedWinPath(wpath);

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(extPath.c_str(), GetFileExInfoStandard, &fad)) {
        if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return false;
        }
        const uint64_t actualSize =
            (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) |
            static_cast<uint64_t>(fad.nFileSizeLow);
        if (actualSize == 0) {
            return false;
        }
        if (ioFileSizeBytes == 0) {
            ioFileSizeBytes = actualSize;
        }
        return true;
    }

    const DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_INVALID_NAME) {
        if (wpath.size() >= 3 && wpath[1] == L':' && (wpath[2] == L'\\' || wpath[2] == L'/')) {
            const wchar_t rootDrive[4] = { wpath[0], L':', L'\\', L'\0' };
            if (GetFileAttributesW(rootDrive) == INVALID_FILE_ATTRIBUTES) {
                // Drive is temporarily offline/unplugged; keep indexed record intact
                return true;
            }
        }
        return false;
    }
    return true;
}

bool IsValidTrackRecord(const TrackItem& t) {
    const std::string path = TextUtil::Trim(t.filePath);
    if (path.empty()) return false;
    if (!HasValidAudioExtensionUtf8(path)) return false;
    const std::string title = TextUtil::Trim(t.title);
    if (title.empty()) return false;
    // Reject completely empty placeholder records with no size, no duration, and placeholder title
    if (t.fileSizeBytes == 0 && t.durationSeconds <= 0.0) {
        const std::string tLow = TextUtil::ToLowerUtf8(title);
        if (tLow == "unknown" || tLow == u8"неизвестно" || tLow == u8"без названия") {
            return false;
        }
    }
    return true;
}

void PopulateDerivedFields(TrackItem& t) {
    t.filePath = TextUtil::Trim(t.filePath);
    t.title = TextUtil::Trim(t.title);
    t.artist = TextUtil::Trim(t.artist);
    t.album = TextUtil::Trim(t.album);
    t.genre = TextUtil::Trim(t.genre);
    t.customTags = TextUtil::Trim(t.customTags);
    if (t.title.empty() && !t.filePath.empty()) {
        const std::wstring wpath = TextUtil::Utf8ToWide(t.filePath);
        if (!wpath.empty()) {
            const std::string rawStem = TextUtil::Trim(ExtractStemUtf8(wpath));
            const std::string cleanStem = StripLeadingTrackNumber(rawStem);
            if (!cleanStem.empty()) {
                t.title = cleanStem;
            } else if (!rawStem.empty()) {
                t.title = rawStem;
            }
        }
    }
    t.artist = TextUtil::NormalizeArtist(t.artist);
    t.album = TextUtil::NormalizeAlbum(t.album);
    if (t.sizeText.empty()) t.sizeText = TextUtil::FormatFileSize(t.fileSizeBytes);
    if (t.durationText.empty()) t.durationText = TextUtil::FormatDuration(t.durationSeconds);
    t.titleLower = TextUtil::ToLowerUtf8(t.title);
    t.artistLower = TextUtil::ToLowerUtf8(t.artist);
    t.albumLower = TextUtil::ToLowerUtf8(t.album);
    t.customTagsLower = TextUtil::ToLowerUtf8(t.customTags);
}

void EnsureValidCustomOrder(std::vector<TrackItem>& tracks) {
    bool allZero = true;
    for (const auto& t : tracks) {
        if (t.customOrderIndex != 0) {
            allZero = false;
            break;
        }
    }
    if (allZero && !tracks.empty()) {
        std::sort(tracks.begin(), tracks.end(), [](const TrackItem& a, const TrackItem& b) {
            return a.titleLower < b.titleLower;
        });
        for (size_t i = 0; i < tracks.size(); ++i) {
            tracks[i].customOrderIndex = static_cast<int>(i);
        }
    }
}

} // namespace

Library::Library() {
    EnsureDirectories();
    std::lock_guard<std::mutex> lock(dataMutex_);
    EnsureDefaultTabsLocked();
}

void Library::EnsureDefaultTabsLocked() {
    auto hasKind = [&](const char* kind) {
        for (const auto& t : tabs_) {
            if (t.kind == kind) return true;
        }
        return false;
    };

    if (tabs_.empty()) {
        CustomTabItem tTracks;
        tTracks.id = "builtin_tracks";
        tTracks.title = u8"ТРЕКИ";
        tTracks.kind = "tracks";
        tTracks.isBuiltIn = true;
        tabs_.push_back(std::move(tTracks));

        CustomTabItem tDisc;
        tDisc.id = "builtin_discography";
        tDisc.title = u8"ДИСКОГРАФИИ";
        tDisc.kind = "discography";
        tDisc.isBuiltIn = true;
        tabs_.push_back(std::move(tDisc));

        CustomTabItem tStats;
        tStats.id = "builtin_stats";
        tStats.title = u8"СТАТИСТИКА";
        tStats.kind = "stats";
        tStats.isBuiltIn = true;
        tabs_.push_back(std::move(tStats));

        CustomTabItem tRatings;
        tRatings.id = "builtin_ratings";
        tRatings.title = u8"ОЦЕНКИ";
        tRatings.kind = "ratings";
        tRatings.isBuiltIn = true;
        tabs_.push_back(std::move(tRatings));

        CustomTabItem tLater;
        tLater.id = "builtin_listen_later";
        tLater.title = u8"СЛУШАТЬ ПОЗЖЕ";
        tLater.kind = "listen_later";
        tLater.isBuiltIn = true;
        tabs_.push_back(std::move(tLater));

        CustomTabItem tSpek;
        tSpek.id = "builtin_spek";
        tSpek.title = u8"SPEK";
        tSpek.kind = "spek";
        tSpek.isBuiltIn = true;
        tabs_.push_back(std::move(tSpek));

        CustomTabItem tDirectCut;
        tDirectCut.id = "builtin_directcut";
        tDirectCut.title = u8"DIRECTCUT";
        tDirectCut.kind = "directcut";
        tDirectCut.isBuiltIn = true;
        tabs_.push_back(std::move(tDirectCut));

        CustomTabItem tSettings;
        tSettings.id = "builtin_settings";
        tSettings.title = u8"НАСТРОЙКИ";
        tSettings.kind = "settings";
        tSettings.isBuiltIn = true;
        tabs_.push_back(std::move(tSettings));
        return;
    }

    if (!hasKind("tracks")) {
        CustomTabItem tTracks;
        tTracks.id = "builtin_tracks";
        tTracks.title = u8"ТРЕКИ";
        tTracks.kind = "tracks";
        tTracks.isBuiltIn = true;
        tabs_.insert(tabs_.begin(), std::move(tTracks));
    }
    if (!hasKind("discography")) {
        CustomTabItem tDisc;
        tDisc.id = "builtin_discography";
        tDisc.title = u8"ДИСКОГРАФИИ";
        tDisc.kind = "discography";
        tDisc.isBuiltIn = true;
        size_t insertAt = 0;
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].kind == "tracks") {
                insertAt = i + 1;
                break;
            }
        }
        tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(insertAt), std::move(tDisc));
    }
    if (!hasKind("stats")) {
        CustomTabItem tStats;
        tStats.id = "builtin_stats";
        tStats.title = u8"СТАТИСТИКА";
        tStats.kind = "stats";
        tStats.isBuiltIn = true;
        size_t insertAt = tabs_.size();
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].kind == "listen_later" || tabs_[i].kind == "settings") {
                insertAt = i;
                break;
            }
        }
        tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(insertAt), std::move(tStats));
    }
    if (!hasKind("ratings")) {
        CustomTabItem tRatings;
        tRatings.id = "builtin_ratings";
        tRatings.title = u8"ОЦЕНКИ";
        tRatings.kind = "ratings";
        tRatings.isBuiltIn = true;
        size_t insertAt = tabs_.size();
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].kind == "stats") {
                insertAt = i + 1;
                break;
            }
            if (tabs_[i].kind == "listen_later" || tabs_[i].kind == "settings") {
                insertAt = i;
                break;
            }
        }
        tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(insertAt), std::move(tRatings));
    }
    if (!hasKind("listen_later")) {
        CustomTabItem tLater;
        tLater.id = "builtin_listen_later";
        tLater.title = u8"СЛУШАТЬ ПОЗЖЕ";
        tLater.kind = "listen_later";
        tLater.isBuiltIn = true;
        tabs_.push_back(std::move(tLater));
    }
    if (!hasKind("spek")) {
        CustomTabItem tSpek;
        tSpek.id = "builtin_spek";
        tSpek.title = u8"SPEK";
        tSpek.kind = "spek";
        tSpek.isBuiltIn = true;
        size_t insertAt = tabs_.size();
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].kind == "stats" || tabs_[i].kind == "ratings" ||
                tabs_[i].kind == "listen_later" || tabs_[i].kind == "settings") {
                insertAt = i;
                break;
            }
        }
        tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(insertAt), std::move(tSpek));
    }
    if (!hasKind("directcut")) {
        CustomTabItem tDirectCut;
        tDirectCut.id = "builtin_directcut";
        tDirectCut.title = u8"DIRECTCUT";
        tDirectCut.kind = "directcut";
        tDirectCut.isBuiltIn = true;
        size_t insertAt = tabs_.size();
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].kind == "spek") {
                insertAt = i + 1;
                break;
            }
            if (tabs_[i].kind == "stats" || tabs_[i].kind == "ratings" ||
                tabs_[i].kind == "listen_later" || tabs_[i].kind == "settings") {
                insertAt = i;
                break;
            }
        }
        tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(insertAt), std::move(tDirectCut));
    }
    if (!hasKind("trash")) {
        CustomTabItem tTrash;
        tTrash.id = "builtin_trash";
        tTrash.title = u8"КОРЗИНА";
        tTrash.kind = "trash";
        tTrash.isBuiltIn = true;
        size_t insertAt = tabs_.size();
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i].kind == "settings") {
                insertAt = i;
                break;
            }
        }
        tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(insertAt), std::move(tTrash));
    }
    if (!hasKind("settings")) {
        CustomTabItem tSettings;
        tSettings.id = "builtin_settings";
        tSettings.title = u8"НАСТРОЙКИ";
        tSettings.kind = "settings";
        tSettings.isBuiltIn = true;
        tabs_.push_back(std::move(tSettings));
    }
}

Library::~Library() {
    CancelScan();
    FlushPendingSaves();
}

void Library::EnsureDirectories() {
    if (appDirWide_.empty()) {
        PWSTR knownLocalAppData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &knownLocalAppData)) &&
            knownLocalAppData && knownLocalAppData[0] != L'\0') {
            appDirWide_ = std::wstring(knownLocalAppData) + L"\\MusicPlayer";
        }
        if (knownLocalAppData) {
            CoTaskMemFree(knownLocalAppData);
        }
    }

    if (appDirWide_.empty()) {
        wchar_t localAppData[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData)) && localAppData[0] != L'\0') {
            appDirWide_ = std::wstring(localAppData) + L"\\MusicPlayer";
        } else {
            const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
            if (len > 0 && len < MAX_PATH) {
                appDirWide_ = std::wstring(localAppData) + L"\\MusicPlayer";
            } else {
                wchar_t exePath[MAX_PATH]{};
                const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
                if (exeLen > 0 && exeLen < MAX_PATH) {
                    const fs::path exeDir = fs::path(std::wstring(exePath, exeLen)).parent_path();
                    appDirWide_ = (exeDir / L"MusicPlayerData").wstring();
                } else {
                    appDirWide_ = L".\\MusicPlayerData";
                }
            }
        }
    }

    coversDirWide_ = appDirWide_ + L"\\Covers";
    indexPathWide_ = appDirWide_ + L"\\library.json";
    statsPathWide_ = appDirWide_ + L"\\stats.json";

    std::error_code ec;
    fs::create_directories(fs::path(ToExtendedWinPath(appDirWide_)), ec);
    CreateDirectoryW(appDirWide_.c_str(), nullptr);
    fs::create_directories(fs::path(ToExtendedWinPath(coversDirWide_)), ec);
    CreateDirectoryW(coversDirWide_.c_str(), nullptr);
}

void Library::LoadIndex() {
    EnsureDirectories();

    const bool mainFileNonEmpty = IsFileNonEmptyOnDisk(indexPathWide_);
    const std::wstring bakPath = indexPathWide_ + L".bak";
    const std::wstring tmpPath = indexPathWide_ + L".tmp";

    auto tryParseIndexFile = [](const std::wstring& path, nlohmann::json& outDoc) -> bool {
        std::string raw;
        if (!ReadTextFileUtf8ViaIfstream(path, raw) || raw.empty()) {
            return false;
        }
        nlohmann::json parsed = nlohmann::json::parse(raw.begin(), raw.end(), nullptr, false);
        if (!parsed.is_object()) {
            return false;
        }
        const bool hasKnownSection =
            (parsed.contains("tracks") && parsed["tracks"].is_array()) ||
            (parsed.contains("musicFolders") && parsed["musicFolders"].is_array()) ||
            (parsed.contains("libraryFolders") && parsed["libraryFolders"].is_array()) ||
            (parsed.contains("folders") && parsed["folders"].is_array()) ||
            (parsed.contains("selectedFolder") && parsed["selectedFolder"].is_string()) ||
            (parsed.contains("tabs") && parsed["tabs"].is_array());
        if (!hasKnownSection) {
            return false;
        }
        outDoc = std::move(parsed);
        return true;
    };

    auto collectLegacyIndexPaths = [&]() -> std::vector<std::wstring> {
        std::vector<std::wstring> candidates;
        wchar_t exePath[MAX_PATH]{};
        const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (exeLen > 0 && exeLen < MAX_PATH) {
            const fs::path exeDir = fs::path(std::wstring(exePath, exeLen)).parent_path();
            candidates.push_back((exeDir / L"MusicPlayerData" / L"library.json").wstring());
            candidates.push_back((exeDir / L"library.json").wstring());
        }
        PWSTR knownRoaming = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &knownRoaming)) &&
            knownRoaming && knownRoaming[0] != L'\0') {
            candidates.push_back(std::wstring(knownRoaming) + L"\\MusicPlayer\\library.json");
        }
        if (knownRoaming) {
            CoTaskMemFree(knownRoaming);
        }
        return candidates;
    };

    nlohmann::json doc;
    bool loadedFromFallback = false;
    if (!tryParseIndexFile(indexPathWide_, doc)) {
        if (tryParseIndexFile(bakPath, doc) || tryParseIndexFile(tmpPath, doc)) {
            loadedFromFallback = true;
        } else {
            for (const auto& legacyPath : collectLegacyIndexPaths()) {
                if (TextUtil::NormalizePathForCompare(TextUtil::WideToUtf8(legacyPath)) ==
                    TextUtil::NormalizePathForCompare(TextUtil::WideToUtf8(indexPathWide_))) {
                    continue;
                }
                if (tryParseIndexFile(legacyPath, doc)) {
                    loadedFromFallback = true;
                    break;
                }
            }
        }
        if (!loadedFromFallback) {
            if (mainFileNonEmpty) {
                // Existing non-empty library.json could not be read/parsed right now.
                // Preserve it untouched and forbid SaveIndex() from clobbering it with empty tracks.
                indexLoadFailedOnExistingFile_.store(true);
                diskIndexHasTracks_.store(true);
                const std::wstring unreadableBak = indexPathWide_ + L".unreadable.bak";
                if (!IsFileNonEmptyOnDisk(unreadableBak)) {
                    CopyFileW(ToExtendedWinPath(indexPathWide_).c_str(),
                              ToExtendedWinPath(unreadableBak).c_str(),
                              TRUE);
                }
                std::lock_guard<std::mutex> slock(statusMutex_);
                persistenceStatusText_ = u8"Ошибка чтения library.json (сохранён .unreadable.bak)";
            } else {
                indexLoadFailedOnExistingFile_.store(false);
                diskIndexHasTracks_.store(false);
            }
            indexLoaded_.store(true);
            return;
        }
    }

    // If the main file parsed cleanly with 0 tracks, check if .bak, .tmp, or a legacy copy has a real saved library
    if (!loadedFromFallback &&
        (!doc.contains("tracks") || !doc["tracks"].is_array() || doc["tracks"].empty())) {
        std::vector<std::wstring> recoveryCandidates = { bakPath, tmpPath };
        const auto legacyPaths = collectLegacyIndexPaths();
        recoveryCandidates.insert(recoveryCandidates.end(), legacyPaths.begin(), legacyPaths.end());
        for (const auto& cand : recoveryCandidates) {
            if (TextUtil::NormalizePathForCompare(TextUtil::WideToUtf8(cand)) ==
                TextUtil::NormalizePathForCompare(TextUtil::WideToUtf8(indexPathWide_))) {
                continue;
            }
            if (InspectExistingIndexFile(cand) == 2) {
                nlohmann::json recDoc;
                if (tryParseIndexFile(cand, recDoc) &&
                    recDoc.contains("tracks") && recDoc["tracks"].is_array() && !recDoc["tracks"].empty()) {
                    doc = std::move(recDoc);
                    loadedFromFallback = true;
                    break;
                }
            }
        }
    }

    std::vector<TrackItem> loaded;
    if (doc.contains("tracks") && doc["tracks"].is_array()) {
        loaded.reserve(doc["tracks"].size());
    }
    std::unordered_map<std::string, size_t> seenTrackIndexByKey;
    if (!loaded.capacity()) {
        seenTrackIndexByKey.reserve(16);
    } else {
        seenTrackIndexByKey.reserve(loaded.capacity());
    }

    int fallbackIdx = 0;
    if (doc.contains("tracks") && doc["tracks"].is_array()) {
        for (const auto& j : doc["tracks"]) {
            if (!j.is_object()) {
                continue;
            }
            TrackItem t;
            t.filePath = TextUtil::Trim(JsonGetString(j, "filePath"));
            if (t.filePath.empty()) {
                t.filePath = TextUtil::Trim(JsonGetString(j, "path"));
            }
            if (t.filePath.empty()) {
                continue;
            }
            // Validate strictly via UTF-8 -> UTF-16 std::wstring conversion (preserves Cyrillic & spaces)
            const std::wstring wideTrackPath = TextUtil::Utf8ToWide(t.filePath);
            if (wideTrackPath.empty()) {
                continue;
            }
            if (!HasValidAudioExtensionUtf8(t.filePath)) {
                continue;
            }

            t.title = TextUtil::Trim(JsonGetString(j, "title"));
            t.artist = TextUtil::Trim(JsonGetString(j, "artist"));
            t.album = TextUtil::Trim(JsonGetString(j, "album"));
            t.genre = TextUtil::Trim(JsonGetString(j, "genre"));
            t.customTags = TextUtil::Trim(JsonGetString(j, "customTags"));
            t.coverPath = TextUtil::Trim(JsonGetString(j, "coverPath"));
            t.qualityText = TextUtil::Trim(JsonGetString(j, "qualityText"));
            t.fileSizeBytes = JsonGetU64(j, "fileSizeBytes", 0);
            t.durationSeconds = std::max(0.0, JsonGetDouble(j, "durationSeconds", 0.0));
            t.year = JsonGetInt(j, "year", 0);
            t.isSkipped = JsonGetBool(j, "isSkipped", false);
            t.rating = std::clamp(JsonGetInt(j, "rating", 0), 0, 10);
            t.customOrderIndex = JsonGetInt(j, "customOrderIndex", fallbackIdx);
            t.addedTimestamp = JsonGetI64(j, "addedTimestamp", 0);
            t.lastPlayedTimestamp = JsonGetI64(j, "lastPlayedTimestamp", 0);
            ++fallbackIdx;

            // Reject only true empty placeholder records; never wipe valid Unicode tracks at load time.
            if (t.title.empty() && t.artist.empty() && t.album.empty() &&
                t.fileSizeBytes == 0 && t.durationSeconds <= 0.0) {
                continue;
            }

            PopulateDerivedFields(t);
            if (!IsValidTrackRecord(t)) {
                continue;
            }

            const std::string normKey = TextUtil::NormalizePathForCompare(t.filePath);
            auto dupIt = seenTrackIndexByKey.find(normKey);
            if (dupIt != seenTrackIndexByKey.end()) {
                MergeDuplicateTrackMeta(loaded[dupIt->second], t);
                continue;
            }
            const size_t newIdx = loaded.size();
            seenTrackIndexByKey.emplace(normKey, newIdx);
            loaded.push_back(std::move(t));
        }
    }

    EnsureValidCustomOrder(loaded);

    std::vector<CustomTabItem> loadedTabs;
    if (doc.contains("tabs") && doc["tabs"].is_array()) {
        for (const auto& jt : doc["tabs"]) {
            if (!jt.is_object()) continue;
            CustomTabItem tab;
            tab.id = JsonGetString(jt, "id");
            tab.title = JsonGetString(jt, "title");
            tab.kind = JsonGetString(jt, "kind", "custom");
            tab.folderPath = JsonGetString(jt, "folderPath");
            tab.isBuiltIn = JsonGetBool(jt, "isBuiltIn", false);
            if (tab.id.empty() || tab.title.empty()) continue;

            if (jt.contains("trackPaths") && jt["trackPaths"].is_array()) {
                std::unordered_set<std::string> seenTabPaths;
                for (const auto& tp : jt["trackPaths"]) {
                    if (tp.is_string()) {
                        const std::string s = tp.get<std::string>();
                        if (!s.empty() && seenTabPaths.insert(TextUtil::NormalizePathForCompare(s)).second) {
                            tab.trackPaths.push_back(s);
                        }
                    }
                }
            }
            if (jt.contains("albums") && jt["albums"].is_array()) {
                for (const auto& ja : jt["albums"]) {
                    if (!ja.is_object()) continue;
                    SavedAlbumRef ref;
                    ref.titleLower = JsonGetString(ja, "titleLower");
                    ref.artistLower = JsonGetString(ja, "artistLower");
                    ref.title = JsonGetString(ja, "title");
                    ref.artist = JsonGetString(ja, "artist");
                    if (!ref.titleLower.empty()) {
                        tab.albums.push_back(std::move(ref));
                    }
                }
            }
            loadedTabs.push_back(std::move(tab));
        }
    }

    std::vector<std::string> loadedLaterTracks;
    if (doc.contains("listenLaterTracks") && doc["listenLaterTracks"].is_array()) {
        std::unordered_set<std::string> seenLaterPaths;
        for (const auto& tp : doc["listenLaterTracks"]) {
            if (tp.is_string()) {
                const std::string s = tp.get<std::string>();
                if (!s.empty() && seenLaterPaths.insert(TextUtil::NormalizePathForCompare(s)).second) {
                    loadedLaterTracks.push_back(s);
                }
            }
        }
    }

    std::vector<SavedAlbumRef> loadedLaterAlbums;
    if (doc.contains("listenLaterAlbums") && doc["listenLaterAlbums"].is_array()) {
        for (const auto& ja : doc["listenLaterAlbums"]) {
            if (!ja.is_object()) continue;
            SavedAlbumRef ref;
            ref.titleLower = JsonGetString(ja, "titleLower");
            ref.artistLower = JsonGetString(ja, "artistLower");
            ref.title = JsonGetString(ja, "title");
            ref.artist = JsonGetString(ja, "artist");
            if (!ref.titleLower.empty()) {
                loadedLaterAlbums.push_back(std::move(ref));
            }
        }
    }

    std::unordered_map<std::string, int> loadedAlbumRatings;
    if (doc.contains("albumRatings") && doc["albumRatings"].is_object()) {
        for (auto it = doc["albumRatings"].begin(); it != doc["albumRatings"].end(); ++it) {
            if (it.value().is_number()) {
                const double dv = it.value().get<double>();
                if (std::isfinite(dv)) {
                    const int r = std::clamp(static_cast<int>(dv), 0, 10);
                    if (r > 0) loadedAlbumRatings[it.key()] = r;
                }
            }
        }
    }

    std::unordered_set<std::string> loadedLaterListenedTracks;
    if (doc.contains("listenLaterListenedTracks") && doc["listenLaterListenedTracks"].is_array()) {
        for (const auto& tp : doc["listenLaterListenedTracks"]) {
            if (tp.is_string()) {
                const std::string s = tp.get<std::string>();
                if (!s.empty()) loadedLaterListenedTracks.insert(TextUtil::NormalizePathForCompare(s));
            }
        }
    }

    std::unordered_set<std::string> loadedLaterListenedAlbums;
    if (doc.contains("listenLaterListenedAlbums") && doc["listenLaterListenedAlbums"].is_array()) {
        for (const auto& ak : doc["listenLaterListenedAlbums"]) {
            if (ak.is_string()) {
                const std::string s = ak.get<std::string>();
                if (!s.empty()) loadedLaterListenedAlbums.insert(s);
            }
        }
    }

    std::unordered_map<std::string, ListeningProgressItem> loadedProgress;
    if (doc.contains("listeningProgress") && doc["listeningProgress"].is_array()) {
        for (const auto& jp : doc["listeningProgress"]) {
            if (!jp.is_object()) continue;
            ListeningProgressItem item;
            item.filePath = JsonGetString(jp, "filePath");
            item.title = JsonGetString(jp, "title");
            item.artist = JsonGetString(jp, "artist");
            item.album = JsonGetString(jp, "album");
            item.coverPath = JsonGetString(jp, "coverPath");
            item.positionSeconds = std::max(0.0, JsonGetDouble(jp, "positionSeconds", 0.0));
            item.durationSeconds = std::max(0.0, JsonGetDouble(jp, "durationSeconds", 0.0));
            item.completed = JsonGetBool(jp, "completed", false);
            item.lastUpdated = JsonGetI64(jp, "lastUpdated", 0);
            if (!item.filePath.empty()) {
                loadedProgress[TextUtil::NormalizePathForCompare(item.filePath)] = std::move(item);
            }
        }
    }

    AppSettings loadedSettings;
    if (doc.contains("settings") && doc["settings"].is_object()) {
        const auto& js = doc["settings"];
        loadedSettings.autoRemoveListenLaterOnComplete = JsonGetBool(js, "autoRemoveListenLaterOnComplete", false);
        loadedSettings.enableStatsCounting = JsonGetBool(js, "enableStatsCounting", true);
        loadedSettings.listenCountMode = std::clamp(JsonGetInt(js, "listenCountMode", 0), 0, 1);
        loadedSettings.minListenPercent = std::clamp(JsonGetInt(js, "minListenPercent", 50), 10, 100);
        loadedSettings.minListenSeconds = std::clamp(JsonGetInt(js, "minListenSeconds", 30), 5, 180);
        const int rawScale = JsonGetInt(js, "uiScale", JsonGetInt(js, "tracksRowScale", 1));
        const int scaleVersion = JsonGetInt(js, "scaleV2", 0);
        int unifiedScale = 1;
        if (scaleVersion >= 1) {
            unifiedScale = std::clamp(rawScale, 0, 2);
        } else {
            // Migrate legacy 0=Tiny,1=Small,2=Medium,3=Large -> 0=Small,1=Medium,2=Large
            unifiedScale = std::clamp(rawScale <= 1 ? 0 : (rawScale - 1), 0, 2);
        }
        loadedSettings.uiScale = unifiedScale;
        loadedSettings.tracksRowScale = unifiedScale;
        loadedSettings.ratingsScale = unifiedScale;
        loadedSettings.statsCardSize = unifiedScale;
        loadedSettings.enableVolumeNormalization = JsonGetBool(js, "enableVolumeNormalization", false);
        loadedSettings.enableSpekTab = JsonGetBool(js, "enableSpekTab", true);
        loadedSettings.enableDirectCutTab = JsonGetBool(js, "enableDirectCutTab", false);
        loadedSettings.enableTrashTab = JsonGetBool(js, "enableTrashTab", false);
        loadedSettings.directCutSaveAction = std::clamp(JsonGetInt(js, "directCutSaveAction", 0), 0, 2);
        loadedSettings.completedYearReviews.clear();
        if (js.contains("completedYearReviews") && js["completedYearReviews"].is_array()) {
            for (const auto& yj : js["completedYearReviews"]) {
                if (yj.is_number_integer() || yj.is_number_unsigned()) {
                    const int yr = static_cast<int>(yj.get<int64_t>());
                    if (yr >= 2000 && yr <= 2100 &&
                        std::find(loadedSettings.completedYearReviews.begin(), loadedSettings.completedYearReviews.end(), yr) == loadedSettings.completedYearReviews.end()) {
                        loadedSettings.completedYearReviews.push_back(yr);
                    }
                }
            }
        }
        loadedSettings.volume = std::clamp(JsonGetFloat(js, "volume", 0.75f), 0.0f, 1.0f);
        loadedSettings.showCurrentlyListening = JsonGetBool(js, "showCurrentlyListening", true);
        loadedSettings.currentlyListeningInListenLater = JsonGetBool(js, "currentlyListeningInListenLater", true);
        loadedSettings.currentlyListeningInDiscography = JsonGetBool(js, "currentlyListeningInDiscography", true);
        loadedSettings.currentlyListeningMode = std::clamp(JsonGetInt(js, "currentlyListeningMode", 2), 0, 2);
    }

    std::vector<std::string> loadedMusicFolders;
    std::unordered_set<std::string> seenFolders;
    auto pushFolderIfValid = [&](const std::string& rawFolder) {
        const std::string fp = TextUtil::Trim(rawFolder);
        if (fp.empty()) return;
        const std::wstring wideFp = TextUtil::Utf8ToWide(fp);
        if (wideFp.empty()) return;
        const std::string cleanUtf8 = TextUtil::WideToUtf8(NormalizeWinDirForFind(wideFp));
        if (!cleanUtf8.empty() && seenFolders.insert(TextUtil::NormalizePathForCompare(cleanUtf8)).second) {
            loadedMusicFolders.push_back(cleanUtf8);
        }
    };
    if (doc.contains("musicFolders") && doc["musicFolders"].is_array()) {
        for (const auto& jf : doc["musicFolders"]) {
            if (jf.is_string()) pushFolderIfValid(jf.get<std::string>());
        }
    }
    if (doc.contains("libraryFolders") && doc["libraryFolders"].is_array()) {
        for (const auto& jf : doc["libraryFolders"]) {
            if (jf.is_string()) pushFolderIfValid(jf.get<std::string>());
        }
    }
    if (doc.contains("folders") && doc["folders"].is_array()) {
        for (const auto& jf : doc["folders"]) {
            if (jf.is_string()) pushFolderIfValid(jf.get<std::string>());
        }
    }
    const std::string selectedFolderFallback = JsonGetString(doc, "selectedFolder");
    if (!selectedFolderFallback.empty()) {
        pushFolderIfValid(selectedFolderFallback);
    }
    for (const auto& tab : loadedTabs) {
        if (!tab.folderPath.empty()) {
            pushFolderIfValid(tab.folderPath);
        }
    }
    if (loadedMusicFolders.empty() && !loaded.empty()) {
        const auto inferred = InferMusicFoldersFromTracks(loaded);
        for (const auto& fp : inferred) {
            pushFolderIfValid(fp);
        }
    }

    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        tracks_ = std::move(loaded);
        tabs_ = std::move(loadedTabs);
        EnsureDefaultTabsLocked();
        listenLaterTracks_ = std::move(loadedLaterTracks);
        listenLaterAlbums_ = std::move(loadedLaterAlbums);
        listenLaterListenedTracks_ = std::move(loadedLaterListenedTracks);
        listenLaterListenedAlbums_ = std::move(loadedLaterListenedAlbums);
        albumRatings_ = std::move(loadedAlbumRatings);
        listeningProgress_ = std::move(loadedProgress);
        musicFolders_ = std::move(loadedMusicFolders);
        settings_ = loadedSettings;
    }

    // Load trashItems from library.json using exception-free getters
    std::vector<TrashItem> loadedTrash;
    auto parseTrashObj = [](const nlohmann::json& j) -> TrashItem {
        TrashItem ti;
        ti.kind = JsonGetString(j, "kind", "track");
        ti.filePath = JsonGetString(j, "filePath");
        ti.canonicalKey = JsonGetString(j, "canonicalKey");
        ti.title = JsonGetString(j, "title");
        ti.artist = JsonGetString(j, "artist");
        ti.album = JsonGetString(j, "album");
        ti.genre = JsonGetString(j, "genre");
        ti.coverPath = JsonGetString(j, "coverPath");
        ti.qualityText = JsonGetString(j, "qualityText");
        ti.sizeText = JsonGetString(j, "sizeText");
        ti.durationText = JsonGetString(j, "durationText");
        ti.fileSizeBytes = JsonGetU64(j, "fileSizeBytes", 0);
        ti.durationSeconds = std::max(0.0, JsonGetDouble(j, "durationSeconds", 0.0));
        ti.year = JsonGetInt(j, "year", 0);
        ti.rating = std::clamp(JsonGetInt(j, "rating", 0), 0, 10);
        ti.isSkipped = JsonGetBool(j, "isSkipped", false);
        ti.customTags = JsonGetString(j, "customTags");
        ti.addedTimestamp = JsonGetI64(j, "addedTimestamp", 0);
        ti.lastPlayedTimestamp = JsonGetI64(j, "lastPlayedTimestamp", 0);
        ti.deletedAt = JsonGetI64(j, "deletedAt", 0);
        if (ti.canonicalKey.empty()) {
            ti.canonicalKey = TextUtil::MakeCanonicalTrackKey(ti.artist, ti.title, ti.album);
        }
        return ti;
    };
    if (doc.contains("trashItems") && doc["trashItems"].is_array()) {
        loadedTrash.reserve(doc["trashItems"].size());
        for (const auto& j : doc["trashItems"]) {
            if (!j.is_object()) continue;
            TrashItem ti = parseTrashObj(j);
            if (j.contains("subTracks") && j["subTracks"].is_array()) {
                for (const auto& sj : j["subTracks"]) {
                    if (sj.is_object()) ti.subTracks.push_back(parseTrashObj(sj));
                }
            }
            const bool validTrackTrash = (ti.kind != "album" && !TextUtil::Trim(ti.filePath).empty() && HasValidAudioExtensionUtf8(ti.filePath));
            const bool validAlbumTrash = (ti.kind == "album" && !ti.subTracks.empty());
            if (validTrackTrash || validAlbumTrash) {
                loadedTrash.push_back(std::move(ti));
            }
        }
    }
    std::vector<YearBattleChampion> loadedChamps;
    if (doc.contains("yearBattleChampions") && doc["yearBattleChampions"].is_array()) {
        for (const auto& cj : doc["yearBattleChampions"]) {
            if (!cj.is_object()) continue;
            YearBattleChampion ch;
            ch.year = JsonGetInt(cj, "year", 0);
            ch.title = JsonGetString(cj, "title");
            ch.artist = JsonGetString(cj, "artist");
            ch.album = JsonGetString(cj, "album");
            ch.filePath = JsonGetString(cj, "filePath");
            ch.coverPath = JsonGetString(cj, "coverPath");
            ch.secondTitle = JsonGetString(cj, "secondTitle");
            ch.secondArtist = JsonGetString(cj, "secondArtist");
            ch.secondAlbum = JsonGetString(cj, "secondAlbum");
            ch.secondFilePath = JsonGetString(cj, "secondFilePath");
            ch.secondCoverPath = JsonGetString(cj, "secondCoverPath");
            ch.thirdTitle = JsonGetString(cj, "thirdTitle");
            ch.thirdArtist = JsonGetString(cj, "thirdArtist");
            ch.thirdAlbum = JsonGetString(cj, "thirdAlbum");
            ch.thirdFilePath = JsonGetString(cj, "thirdFilePath");
            ch.thirdCoverPath = JsonGetString(cj, "thirdCoverPath");
            ch.bracketSize = JsonGetInt(cj, "bracketSize", 16);
            ch.wonAt = JsonGetI64(cj, "wonAt", 0);
            if (ch.year >= 2000 && ch.year <= 2100 && !ch.title.empty()) {
                loadedChamps.push_back(std::move(ch));
            }
        }
    }
    bool hasTracksNow = false;
    size_t loadedTrackCount = 0;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        trashItems_ = std::move(loadedTrash);
        yearBattleChampions_ = std::move(loadedChamps);
        DeduplicateTracksFastLocked();
        PruneOrphanedAlbumRefsLocked();
        loadedTrackCount = tracks_.size();
        hasTracksNow = (loadedTrackCount > 0);
    }
    diskIndexHasTracks_.store(hasTracksNow && !loadedFromFallback);
    indexLoadFailedOnExistingFile_.store(false);
    indexLoaded_.store(true);
    {
        std::lock_guard<std::mutex> slock(statusMutex_);
        if (hasTracksNow) {
            persistenceStatusText_ = u8"Загружено из кэша: " + std::to_string(loadedTrackCount);
        } else {
            persistenceStatusText_.clear();
        }
    }
    version_.fetch_add(1);

    // Only repair/migrate main library.json when recovered from a backup/tmp/legacy file.
    if (loadedFromFallback && hasTracksNow) {
        SaveIndex();
    }
}

void Library::SaveIndex() {
    // Never write library.json before LoadIndex() finishes.
    if (!indexLoaded_.load()) {
        return;
    }

    EnsureDirectories();

    std::vector<TrackItem> copy;
    bool allowEmpty = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        copy = tracks_;
        allowEmpty = allowEmptyTracksSave_;
    }

    // Refuse to overwrite an existing non-empty library.json with an empty tracks array
    // unless the user explicitly deleted the last track.
    if (copy.empty() && !allowEmpty) {
        if (indexLoadFailedOnExistingFile_.load()) {
            return;
        }
        const int existingState = InspectExistingIndexFile(indexPathWide_);
        if (existingState == 2 || existingState == -1) {
            return;
        }
    }

    nlohmann::json arr = nlohmann::json::array();
    for (const auto& t : copy) {
        arr.push_back({
            { "filePath", t.filePath },
            { "title", t.title },
            { "artist", t.artist },
            { "album", t.album },
            { "genre", t.genre },
            { "customTags", t.customTags },
            { "coverPath", t.coverPath },
            { "qualityText", t.qualityText },
            { "fileSizeBytes", t.fileSizeBytes },
            { "durationSeconds", SanitizeFiniteDouble(t.durationSeconds, 0.0) },
            { "year", t.year },
            { "isSkipped", t.isSkipped },
            { "rating", t.rating },
            { "customOrderIndex", t.customOrderIndex },
            { "addedTimestamp", t.addedTimestamp },
            { "lastPlayedTimestamp", t.lastPlayedTimestamp }
        });
    }

    std::vector<CustomTabItem> tabsCopy;
    std::vector<std::string> laterTracksCopy;
    std::vector<SavedAlbumRef> laterAlbumsCopy;
    std::unordered_set<std::string> laterListenedTracksCopy;
    std::unordered_set<std::string> laterListenedAlbumsCopy;
    std::unordered_map<std::string, int> albumRatingsCopy;
    std::unordered_map<std::string, ListeningProgressItem> progressCopy;
    std::vector<std::string> musicFoldersCopy;
    AppSettings settingsCopy;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        tabsCopy = tabs_;
        laterTracksCopy = listenLaterTracks_;
        laterAlbumsCopy = listenLaterAlbums_;
        laterListenedTracksCopy = listenLaterListenedTracks_;
        laterListenedAlbumsCopy = listenLaterListenedAlbums_;
        albumRatingsCopy = albumRatings_;
        progressCopy = listeningProgress_;
        musicFoldersCopy = musicFolders_;
        settingsCopy = settings_;
    }

    nlohmann::json tabsJson = nlohmann::json::array();
    for (const auto& tab : tabsCopy) {
        nlohmann::json albArr = nlohmann::json::array();
        for (const auto& a : tab.albums) {
            albArr.push_back({
                { "titleLower", a.titleLower },
                { "artistLower", a.artistLower },
                { "title", a.title },
                { "artist", a.artist }
            });
        }
        tabsJson.push_back({
            { "id", tab.id },
            { "title", tab.title },
            { "kind", tab.kind },
            { "folderPath", tab.folderPath },
            { "isBuiltIn", tab.isBuiltIn },
            { "trackPaths", tab.trackPaths },
            { "albums", std::move(albArr) }
        });
    }

    nlohmann::json laterAlbJson = nlohmann::json::array();
    for (const auto& a : laterAlbumsCopy) {
        laterAlbJson.push_back({
            { "titleLower", a.titleLower },
            { "artistLower", a.artistLower },
            { "title", a.title },
            { "artist", a.artist }
        });
    }

    nlohmann::json laterListenedTracksJson = nlohmann::json::array();
    for (const auto& p : laterListenedTracksCopy) {
        laterListenedTracksJson.push_back(p);
    }

    nlohmann::json laterListenedAlbumsJson = nlohmann::json::array();
    for (const auto& k : laterListenedAlbumsCopy) {
        laterListenedAlbumsJson.push_back(k);
    }

    nlohmann::json albumRatingsJson = nlohmann::json::object();
    for (const auto& kv : albumRatingsCopy) {
        if (kv.second > 0) {
            albumRatingsJson[kv.first] = kv.second;
        }
    }

    nlohmann::json progressJson = nlohmann::json::array();
    for (const auto& kv : progressCopy) {
        const auto& p = kv.second;
        progressJson.push_back({
            { "filePath", p.filePath },
            { "title", p.title },
            { "artist", p.artist },
            { "album", p.album },
            { "coverPath", p.coverPath },
            { "positionSeconds", SanitizeFiniteDouble(p.positionSeconds, 0.0) },
            { "durationSeconds", SanitizeFiniteDouble(p.durationSeconds, 0.0) },
            { "completed", p.completed },
            { "lastUpdated", p.lastUpdated }
        });
    }

    const int uScale = std::clamp(settingsCopy.uiScale, 0, 2);
    const float safeVol = std::clamp(static_cast<float>(SanitizeFiniteDouble(settingsCopy.volume, 0.75)), 0.0f, 1.0f);
    nlohmann::json settingsJson = {
        { "autoRemoveListenLaterOnComplete", settingsCopy.autoRemoveListenLaterOnComplete },
        { "enableStatsCounting", settingsCopy.enableStatsCounting },
        { "listenCountMode", std::clamp(settingsCopy.listenCountMode, 0, 1) },
        { "minListenPercent", std::clamp(settingsCopy.minListenPercent, 10, 100) },
        { "minListenSeconds", std::clamp(settingsCopy.minListenSeconds, 5, 180) },
        { "scaleV2", 1 },
        { "uiScale", uScale },
        { "statsCardSize", uScale },
        { "tracksRowScale", uScale },
        { "ratingsScale", uScale },
        { "enableVolumeNormalization", settingsCopy.enableVolumeNormalization },
        { "enableSpekTab", settingsCopy.enableSpekTab },
        { "enableDirectCutTab", settingsCopy.enableDirectCutTab },
        { "enableTrashTab", settingsCopy.enableTrashTab },
        { "directCutSaveAction", std::clamp(settingsCopy.directCutSaveAction, 0, 2) },
        { "completedYearReviews", settingsCopy.completedYearReviews },
        { "volume", safeVol },
        { "showCurrentlyListening", settingsCopy.showCurrentlyListening },
        { "currentlyListeningInListenLater", settingsCopy.currentlyListeningInListenLater },
        { "currentlyListeningInDiscography", settingsCopy.currentlyListeningInDiscography },
        { "currentlyListeningMode", std::clamp(settingsCopy.currentlyListeningMode, 0, 2) }
    };

    std::vector<TrashItem> trashCopy;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        trashCopy = trashItems_;
    }
    auto serializeTrashObj = [](const TrashItem& ti) -> nlohmann::json {
        return {
            { "kind", ti.kind },
            { "filePath", ti.filePath },
            { "canonicalKey", ti.canonicalKey },
            { "title", ti.title },
            { "artist", ti.artist },
            { "album", ti.album },
            { "genre", ti.genre },
            { "coverPath", ti.coverPath },
            { "qualityText", ti.qualityText },
            { "sizeText", ti.sizeText },
            { "durationText", ti.durationText },
            { "fileSizeBytes", ti.fileSizeBytes },
            { "durationSeconds", SanitizeFiniteDouble(ti.durationSeconds, 0.0) },
            { "year", ti.year },
            { "rating", ti.rating },
            { "isSkipped", ti.isSkipped },
            { "customTags", ti.customTags },
            { "addedTimestamp", ti.addedTimestamp },
            { "lastPlayedTimestamp", ti.lastPlayedTimestamp },
            { "deletedAt", ti.deletedAt }
        };
    };
    nlohmann::json trashJson = nlohmann::json::array();
    for (const auto& ti : trashCopy) {
        nlohmann::json obj = serializeTrashObj(ti);
        if (!ti.subTracks.empty()) {
            nlohmann::json subArr = nlohmann::json::array();
            for (const auto& st : ti.subTracks) subArr.push_back(serializeTrashObj(st));
            obj["subTracks"] = std::move(subArr);
        }
        trashJson.push_back(std::move(obj));
    }

    std::vector<YearBattleChampion> champsCopy;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        champsCopy = yearBattleChampions_;
    }
    nlohmann::json champsJson = nlohmann::json::array();
    for (const auto& ch : champsCopy) {
        champsJson.push_back({
            { "year", ch.year },
            { "title", ch.title },
            { "artist", ch.artist },
            { "album", ch.album },
            { "filePath", ch.filePath },
            { "coverPath", ch.coverPath },
            { "secondTitle", ch.secondTitle },
            { "secondArtist", ch.secondArtist },
            { "secondAlbum", ch.secondAlbum },
            { "secondFilePath", ch.secondFilePath },
            { "secondCoverPath", ch.secondCoverPath },
            { "thirdTitle", ch.thirdTitle },
            { "thirdArtist", ch.thirdArtist },
            { "thirdAlbum", ch.thirdAlbum },
            { "thirdFilePath", ch.thirdFilePath },
            { "thirdCoverPath", ch.thirdCoverPath },
            { "bracketSize", ch.bracketSize },
            { "wonAt", ch.wonAt }
        });
    }

    nlohmann::json root = {
        { "version", 9 },
        { "trashItems", std::move(trashJson) },
        { "yearBattleChampions", std::move(champsJson) },
        { "musicFolders", std::move(musicFoldersCopy) },
        { "tracks", std::move(arr) },
        { "tabs", std::move(tabsJson) },
        { "listenLaterTracks", std::move(laterTracksCopy) },
        { "listenLaterAlbums", std::move(laterAlbJson) },
        { "listenLaterListenedTracks", std::move(laterListenedTracksJson) },
        { "listenLaterListenedAlbums", std::move(laterListenedAlbumsJson) },
        { "albumRatings", std::move(albumRatingsJson) },
        { "listeningProgress", std::move(progressJson) },
        { "settings", std::move(settingsJson) }
    };

    const std::string dumped = root.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    if (dumped.empty()) return;

    std::lock_guard<std::mutex> ioLock(fileWriteMutex_);
    const std::wstring tmpPath = indexPathWide_ + L".tmp";
    const std::wstring bakPath = indexPathWide_ + L".bak";

    // If we previously failed to parse an existing library.json and now have real tracks to save,
    // keep a one-time copy of the unreadable file before overwriting it.
    if (!copy.empty() && indexLoadFailedOnExistingFile_.load()) {
        const std::wstring unreadableBak = indexPathWide_ + L".unreadable.bak";
        std::error_code ec;
        if (IsFileNonEmptyOnDisk(indexPathWide_) && !fs::exists(fs::path(ToExtendedWinPath(unreadableBak)), ec)) {
            fs::copy_file(
                fs::path(ToExtendedWinPath(indexPathWide_)),
                fs::path(ToExtendedWinPath(unreadableBak)),
                fs::copy_options::none,
                ec);
        }
        indexLoadFailedOnExistingFile_.store(false);
    }

    // Write atomically via _wfopen (matching SaveStats()) with Win32 CreateFileW & ofstream fallbacks.
    const std::wstring tmpExt = ToExtendedWinPath(tmpPath);
    const std::wstring idxExt = ToExtendedWinPath(indexPathWide_);
    const std::wstring bakExt = ToExtendedWinPath(bakPath);

    bool writeOk = WriteTextFileUtf8ViaOfstream(tmpPath, dumped);
    if (!writeOk || !IsFileNonEmptyOnDisk(tmpPath)) {
        const DWORD lastErr = GetLastError();
        // Fallback: direct write if we aren't risking wiping non-empty tracks
        if (!copy.empty() || allowEmpty || InspectExistingIndexFile(indexPathWide_) != 2) {
            writeOk = WriteTextFileUtf8Crt(indexPathWide_, dumped) ||
                      WriteTextFileUtf8Win32(indexPathWide_, dumped);
            if (writeOk) {
                diskIndexHasTracks_.store(!copy.empty());
                std::lock_guard<std::mutex> slock(statusMutex_);
                persistenceStatusText_ = u8"Сохранено: " + std::to_string(copy.size());
            } else {
                std::lock_guard<std::mutex> slock(statusMutex_);
                persistenceStatusText_ = u8"Ошибка записи library.json (код " + std::to_string(lastErr) + ")";
            }
        }
        if (writeOk && allowEmpty) {
            std::lock_guard<std::mutex> lock(dataMutex_);
            allowEmptyTracksSave_ = false;
        }
        return;
    }

    // Update library.json.bak without re-parsing the entire JSON on every save.
    const bool idxNonEmpty = IsFileNonEmptyOnDisk(indexPathWide_);
    const bool bakExists = IsFileNonEmptyOnDisk(bakPath);
    if (idxNonEmpty && (diskIndexHasTracks_.load() || !bakExists)) {
        CopyFileW(idxExt.c_str(), bakExt.c_str(), FALSE);
    }

    bool moved = false;
    DWORD lastMoveErr = 0;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (MoveFileExW(tmpExt.c_str(), idxExt.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
            break;
        }
        lastMoveErr = GetLastError();
        Sleep(20);
    }
    if (!moved) {
        if (MoveFileExW(tmpExt.c_str(), idxExt.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            moved = true;
        } else if (CopyFileW(tmpExt.c_str(), idxExt.c_str(), FALSE)) {
            moved = true;
            DeleteFileW(tmpExt.c_str());
        } else if (!copy.empty() || allowEmpty || InspectExistingIndexFile(indexPathWide_) != 2) {
            if (WriteTextFileUtf8Crt(indexPathWide_, dumped) ||
                WriteTextFileUtf8Win32(indexPathWide_, dumped)) {
                moved = true;
                DeleteFileW(tmpExt.c_str());
            } else {
                lastMoveErr = GetLastError();
            }
        }
    }

    if (moved) {
        diskIndexHasTracks_.store(!copy.empty());
        std::lock_guard<std::mutex> slock(statusMutex_);
        persistenceStatusText_ = u8"Сохранено: " + std::to_string(copy.size());
    } else {
        std::lock_guard<std::mutex> slock(statusMutex_);
        persistenceStatusText_ = u8"Ошибка замены library.json (код " + std::to_string(lastMoveErr) + ")";
    }
    if (allowEmpty) {
        std::lock_guard<std::mutex> lock(dataMutex_);
        allowEmptyTracksSave_ = false;
    }
}

void Library::GetMusicFoldersSnapshot(std::vector<std::string>& out) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    out = musicFolders_;
}

void Library::StartScanFolder(const std::string& utf8Folder) {
    if (utf8Folder.empty()) return;
    const std::wstring folderWide = TextUtil::Utf8ToWide(utf8Folder);
    if (folderWide.empty()) return;
    CancelScan();

    {
        std::lock_guard<std::mutex> qlock(scanQueueMutex_);
        pendingScanFolders_.clear();
    }
    scanWorkerIsAutoRefresh_.store(false);
    cancelRequested_.store(false);
    scanning_.store(true);
    SetStatusText(u8"Поиск аудиофайлов...");
    scanThread_ = std::thread(&Library::ScanWorker, this, folderWide);
}

void Library::StartManualRefreshSavedFolders() {
    if (!indexLoaded_.load() || scanning_.load()) return;

    std::vector<std::wstring> foldersWide;
    std::unordered_set<std::string> seenNorm;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        auto addFolder = [&](const std::string& utf8) {
            const std::string trimmed = TextUtil::Trim(utf8);
            if (trimmed.empty()) return;
            const std::wstring w = TextUtil::Utf8ToWide(trimmed);
            if (w.empty()) return;
            const std::string norm = TextUtil::NormalizePathForCompare(trimmed);
            if (seenNorm.insert(norm).second) {
                foldersWide.push_back(NormalizeWinDirForFind(w));
            }
        };
        for (const auto& f : musicFolders_) addFolder(f);
        for (const auto& tab : tabs_) {
            if (!tab.folderPath.empty()) addFolder(tab.folderPath);
        }
    }

    if (foldersWide.empty()) {
        SetStatusText(u8"Папка с музыкой не выбрана");
        return;
    }

    std::wstring first = std::move(foldersWide.front());
    foldersWide.erase(foldersWide.begin());
    {
        std::lock_guard<std::mutex> qlock(scanQueueMutex_);
        pendingScanFolders_ = std::move(foldersWide);
    }
    if (scanThread_.joinable()) {
        scanThread_.join();
    }
    scanWorkerIsAutoRefresh_.store(false);
    cancelRequested_.store(false);
    scanning_.store(true);
    SetStatusText(u8"Обновление библиотеки...");
    scanThread_ = std::thread(&Library::ScanWorker, this, std::move(first));
}

bool Library::NeedsStartupRecoveryScan() const {
    if (!indexLoaded_.load()) return false;
    std::lock_guard<std::mutex> lock(dataMutex_);
    if (!tracks_.empty()) return false;
    if (!musicFolders_.empty()) return true;
    for (const auto& tab : tabs_) {
        if (!tab.folderPath.empty()) return true;
    }
    return false;
}

void Library::StartAutoRestoreIfEmpty() {
    // Only recover if a folder is ALREADY saved in library.json AND 0 tracks were loaded.
    // On normal restarts (tracks already cached) or first launch (no folder), this returns immediately.
    if (!NeedsStartupRecoveryScan()) return;
    StartManualRefreshSavedFolders();
}

std::string Library::GetPersistenceStatusText() const {
    std::lock_guard<std::mutex> lock(statusMutex_);
    return persistenceStatusText_;
}

void Library::CancelScan() {
    cancelRequested_.store(true);
    {
        std::lock_guard<std::mutex> qlock(scanQueueMutex_);
        pendingScanFolders_.clear();
    }
    if (scanThread_.joinable()) {
        scanThread_.join();
    }
    if (missingCheckThread_.joinable()) {
        missingCheckThread_.join();
    }
    std::vector<std::thread> threads;
    {
        std::lock_guard<std::mutex> lock(importMutex_);
        threads.swap(importThreads_);
    }
    for (auto& th : threads) {
        if (th.joinable()) th.join();
    }
    scanning_.store(false);
}

void Library::EnsureSaveWorkerStarted() {
    std::lock_guard<std::mutex> lock(saveMutex_);
    if (!saveThreadStarted_) {
        stopSaveThread_ = false;
        saveThreadStarted_ = true;
        saveThread_ = std::thread(&Library::SaveWorkerLoop, this);
    }
}

void Library::SaveWorkerLoop() {
    for (;;) {
        bool doIndex = false;
        bool doStats = false;
        {
            std::unique_lock<std::mutex> lock(saveMutex_);
            for (;;) {
                if (stopSaveThread_) {
                    doIndex = pendingSaveIndex_;
                    doStats = pendingSaveStats_;
                    pendingSaveIndex_ = false;
                    pendingSaveStats_ = false;
                    break;
                }
                const auto now = std::chrono::steady_clock::now();
                if (pendingSaveIndex_ && now >= saveIndexDue_) {
                    doIndex = true;
                    pendingSaveIndex_ = false;
                }
                if (pendingSaveStats_ && now >= saveStatsDue_) {
                    doStats = true;
                    pendingSaveStats_ = false;
                }
                if (doIndex || doStats) {
                    break;
                }
                if (pendingSaveIndex_ && pendingSaveStats_) {
                    saveCv_.wait_until(lock, std::min(saveIndexDue_, saveStatsDue_));
                } else if (pendingSaveIndex_) {
                    saveCv_.wait_until(lock, saveIndexDue_);
                } else if (pendingSaveStats_) {
                    saveCv_.wait_until(lock, saveStatsDue_);
                } else {
                    saveCv_.wait(lock);
                }
            }
        }
        if (doIndex) SaveIndex();
        if (doStats) SaveStats();
        std::lock_guard<std::mutex> lock(saveMutex_);
        if (stopSaveThread_ && !pendingSaveIndex_ && !pendingSaveStats_) {
            break;
        }
    }
}

void Library::ScheduleSaveIndex(int delayMs) {
    if (!indexLoaded_.load()) return;
    EnsureSaveWorkerStarted();
    {
        std::lock_guard<std::mutex> lock(saveMutex_);
        pendingSaveIndex_ = true;
        saveIndexDue_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(100, delayMs));
    }
    saveCv_.notify_one();
}

void Library::ScheduleSaveStats(int delayMs) {
    EnsureSaveWorkerStarted();
    {
        std::lock_guard<std::mutex> lock(saveMutex_);
        pendingSaveStats_ = true;
        saveStatsDue_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(100, delayMs));
    }
    saveCv_.notify_one();
}

void Library::FlushPendingSaves() {
    bool joinNeeded = false;
    {
        std::lock_guard<std::mutex> lock(saveMutex_);
        if (saveThreadStarted_) {
            stopSaveThread_ = true;
            joinNeeded = true;
        }
    }
    saveCv_.notify_all();
    if (joinNeeded && saveThread_.joinable()) {
        saveThread_.join();
    }
    bool needIndex = false;
    bool needStats = false;
    {
        std::lock_guard<std::mutex> lock(saveMutex_);
        needIndex = pendingSaveIndex_;
        needStats = pendingSaveStats_;
        pendingSaveIndex_ = false;
        pendingSaveStats_ = false;
        saveThreadStarted_ = false;
    }
    if (needIndex) SaveIndex();
    if (needStats) SaveStats();
}

bool Library::ConsumePendingMainThreadSave() {
    return pendingMainThreadSave_.exchange(false, std::memory_order_acq_rel);
}

bool Library::HasTracks() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return !tracks_.empty();
}

void Library::QueueImportPaths(const std::vector<std::wstring>& pathsWide, bool enqueueToPlaylist, bool playFirstImmediately) {
    if (pathsWide.empty()) return;
    // Prune finished detached-style import threads cleanly
    std::lock_guard<std::mutex> lock(importMutex_);
    importThreads_.emplace_back([this, pathsWide, enqueueToPlaylist, playFirstImmediately]() {
        std::vector<std::string> imported = AddPathsImmediate(pathsWide);
        if (imported.empty()) return;
        ImportBatchResult batch;
        batch.importedPaths = std::move(imported);
        batch.enqueueToPlaylist = enqueueToPlaylist;
        batch.playFirstImmediately = playFirstImmediately;
        std::lock_guard<std::mutex> ql(importMutex_);
        pendingImportBatches_.push_back(std::move(batch));
    });
}

bool Library::ConsumeImportedBatch(ImportBatchResult& outBatch) {
    std::lock_guard<std::mutex> lock(importMutex_);
    if (pendingImportBatches_.empty()) return false;
    outBatch = std::move(pendingImportBatches_.front());
    pendingImportBatches_.erase(pendingImportBatches_.begin());
    return true;
}

std::vector<std::string> Library::AddPathsImmediate(const std::vector<std::wstring>& pathsWide) {
    std::vector<std::string> resultPaths;
    std::vector<std::pair<std::wstring, uint64_t>> filesToImport;
    std::error_code ec;

    for (const auto& rawPath : pathsWide) {
        if (rawPath.empty()) continue;
        const std::wstring cleanPath = NormalizeWinDirForFind(rawPath);
        const std::wstring extPath = ToExtendedWinPath(cleanPath);
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(extPath.c_str(), GetFileExInfoStandard, &fad)) {
            continue;
        }
        if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            std::vector<DiscoveredAudioEntry> found;
            CollectAudioFilesWin32Recursive(cleanPath, found, nullptr, 0);
            for (auto& fe : found) {
                filesToImport.emplace_back(std::move(fe.path), fe.size);
            }
        } else {
            const std::string ext = ExtractExtensionLowerAscii(cleanPath);
            if (!IsSupportedAudioExt(ext)) continue;
            const uint64_t fsz =
                (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) |
                static_cast<uint64_t>(fad.nFileSizeLow);
            if (fsz == 0) continue;
            filesToImport.emplace_back(cleanPath, fsz);
        }
    }

    if (filesToImport.empty()) {
        return resultPaths;
    }

    std::unordered_map<std::string, size_t> existingIdx;
    int maxOrder = -1;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        existingIdx.reserve(tracks_.size());
        for (size_t i = 0; i < tracks_.size(); ++i) {
            existingIdx[CanonicalPathKey(tracks_[i].filePath)] = i;
            if (tracks_[i].customOrderIndex > maxOrder) maxOrder = tracks_[i].customOrderIndex;
        }
    }

    std::unordered_map<std::wstring, std::string> folderCoverCache;
    std::vector<TrackItem> newTracks;
    std::unordered_set<std::string> seenResult;
    std::unordered_set<std::string> seenNewKeys;

    for (const auto& entry : filesToImport) {
        const std::string utf8Path = TextUtil::WideToUtf8(entry.first);
        const std::string canonKey = CanonicalPathKey(utf8Path);
        if (seenResult.insert(canonKey).second) {
            resultPaths.push_back(utf8Path);
        }

        auto exIt = existingIdx.find(canonKey);
        if (exIt != existingIdx.end()) {
            continue;
        }
        if (!seenNewKeys.insert(canonKey).second) {
            continue;
        }

        TrackItem parsed = ParseTrackFile(entry.first, entry.second);
        // Never substitute foreign folder images onto tracks without their own embedded cover art.
        parsed.customOrderIndex = ++maxOrder;
        parsed.addedTimestamp = CurrentUnixSeconds();
        newTracks.push_back(std::move(parsed));
    }

    if (!newTracks.empty()) {
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            std::unordered_map<std::string, size_t> presentIdx;
            presentIdx.reserve(tracks_.size());
            int curMax = -1;
            for (size_t i = 0; i < tracks_.size(); ++i) {
                presentIdx[CanonicalPathKey(tracks_[i].filePath)] = i;
                if (tracks_[i].customOrderIndex > curMax) curMax = tracks_[i].customOrderIndex;
            }
            for (auto& nt : newTracks) {
                const std::string key = CanonicalPathKey(nt.filePath);
                auto pit = presentIdx.find(key);
                if (pit == presentIdx.end()) {
                    // Relink preserved stats/rating by canonical Artist+Title+Album key when returning a removed track
                    const std::string cKey = TextUtil::MakeCanonicalTrackKey(nt.artist, nt.title, nt.album);
                    {
                        std::lock_guard<std::mutex> slock(statsMutex_);
                        auto ait = archivedTrackStats_.find(cKey);
                        if (ait != archivedTrackStats_.end()) {
                            if (nt.rating == 0 && ait->second.rating > 0) nt.rating = ait->second.rating;
                            if (!nt.isSkipped && ait->second.isSkipped) nt.isSkipped = true;
                            if (nt.lastPlayedTimestamp == 0 && ait->second.lastPlayedTimestamp > 0) {
                                nt.lastPlayedTimestamp = ait->second.lastPlayedTimestamp;
                            }
                        }
                    }
                    LibraryHistoryEvent ev;
                    ev.action = "added";
                    ev.trackPath = nt.filePath;
                    ev.canonicalKey = cKey;
                    ev.title = nt.title;
                    ev.artist = nt.artist;
                    ev.album = nt.album;
                    ev.timestamp = nt.addedTimestamp > 0 ? nt.addedTimestamp : CurrentUnixSeconds();
                    {
                        std::lock_guard<std::mutex> slock(statsMutex_);
                        libraryHistory_.push_back(std::move(ev));
                    }
                    statsVersion_.fetch_add(1);

                    nt.customOrderIndex = ++curMax;
                    presentIdx.emplace(key, tracks_.size());
                    tracks_.push_back(std::move(nt));
                } else {
                    TrackItem& existing = tracks_[pit->second];
                    if (existing.title.empty() && !nt.title.empty()) existing.title = nt.title;
                    if (existing.artist.empty() && !nt.artist.empty()) existing.artist = nt.artist;
                    if (existing.album.empty() && !nt.album.empty()) existing.album = nt.album;
                    if (existing.genre.empty() && !nt.genre.empty()) existing.genre = nt.genre;
                    if (existing.coverPath.empty() && !nt.coverPath.empty()) existing.coverPath = nt.coverPath;
                    if (existing.durationSeconds <= 0.0 && nt.durationSeconds > 0.0) existing.durationSeconds = nt.durationSeconds;
                    if (existing.qualityText.empty() && !nt.qualityText.empty()) existing.qualityText = nt.qualityText;
                    PopulateDerivedFields(existing);
                }
            }
            DeduplicateTracksLocked();
        }
        version_.fetch_add(1);
        SaveIndex();
    }

    return resultPaths;
}

std::string Library::GetStatusText() const {
    std::lock_guard<std::mutex> lock(statusMutex_);
    return statusText_;
}

void Library::SetStatusText(const std::string& text) {
    std::lock_guard<std::mutex> lock(statusMutex_);
    statusText_ = text;
}

void Library::GetTracksSnapshot(std::vector<TrackItem>& out) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    out = tracks_;
}

void Library::PruneOrphanedAlbumRefsLocked() {
    std::unordered_set<std::string> validAlbumKeys;
    std::unordered_set<std::string> validTrackNorms;
    validAlbumKeys.reserve(tracks_.size());
    validTrackNorms.reserve(tracks_.size());
    for (const auto& t : tracks_) {
        validTrackNorms.insert(CanonicalPathKey(t.filePath));
        validAlbumKeys.insert(t.artistLower + "\n" + t.albumLower);
    }

    auto albumStillExists = [&](const SavedAlbumRef& ref) {
        return validAlbumKeys.count(ref.artistLower + "\n" + ref.titleLower) > 0;
    };

    listenLaterTracks_.erase(
        std::remove_if(listenLaterTracks_.begin(), listenLaterTracks_.end(), [&](const std::string& p) {
            return validTrackNorms.count(CanonicalPathKey(p)) == 0;
        }),
        listenLaterTracks_.end());
    listenLaterAlbums_.erase(
        std::remove_if(listenLaterAlbums_.begin(), listenLaterAlbums_.end(), [&](const SavedAlbumRef& ref) {
            return !albumStillExists(ref);
        }),
        listenLaterAlbums_.end());

    for (auto it = listenLaterListenedTracks_.begin(); it != listenLaterListenedTracks_.end(); ) {
        if (validTrackNorms.count(CanonicalPathKey(*it)) == 0) it = listenLaterListenedTracks_.erase(it);
        else ++it;
    }
    for (auto it = listenLaterListenedAlbums_.begin(); it != listenLaterListenedAlbums_.end(); ) {
        if (validAlbumKeys.count(*it) == 0) it = listenLaterListenedAlbums_.erase(it);
        else ++it;
    }
    for (auto it = listeningProgress_.begin(); it != listeningProgress_.end(); ) {
        if (validTrackNorms.count(CanonicalPathKey(it->second.filePath)) == 0) it = listeningProgress_.erase(it);
        else ++it;
    }
    for (auto& tab : tabs_) {
        tab.trackPaths.erase(
            std::remove_if(tab.trackPaths.begin(), tab.trackPaths.end(), [&](const std::string& p) {
                return validTrackNorms.count(CanonicalPathKey(p)) == 0;
            }),
            tab.trackPaths.end());
        tab.albums.erase(
            std::remove_if(tab.albums.begin(), tab.albums.end(), [&](const SavedAlbumRef& ref) {
                return !albumStillExists(ref);
            }),
            tab.albums.end());
    }
}

void Library::DeduplicateTracksLocked() {
    if (tracks_.empty()) return;
    std::vector<TrackItem> unique;
    unique.reserve(tracks_.size());
    std::unordered_map<std::string, size_t> seenByKey;
    seenByKey.reserve(tracks_.size() * 2);

    for (auto& t : tracks_) {
        if (!IsValidTrackRecord(t)) continue;
        const std::string canonKey = CanonicalPathKey(t.filePath);
        const std::string fidKey = BuildPhysicalFileIdKey(t.filePath);
        std::string exactMetaKey;
        if (t.fileSizeBytes > 0 && !t.titleLower.empty() && !t.artistLower.empty()) {
            const int durTenths = static_cast<int>(std::llround(t.durationSeconds * 10.0));
            exactMetaKey = "meta:" + t.artistLower + "\n" + t.albumLower + "\n" + t.titleLower + "\n" +
                std::to_string(t.fileSizeBytes) + "\n" + std::to_string(durTenths);
        }

        auto dupIt = seenByKey.find(canonKey);
        if (dupIt == seenByKey.end() && !fidKey.empty()) {
            dupIt = seenByKey.find(fidKey);
        }
        if (dupIt == seenByKey.end() && !exactMetaKey.empty()) {
            dupIt = seenByKey.find(exactMetaKey);
        }
        if (dupIt != seenByKey.end()) {
            MergeDuplicateTrackMeta(unique[dupIt->second], t);
            seenByKey.emplace(canonKey, dupIt->second);
            if (!fidKey.empty()) seenByKey.emplace(fidKey, dupIt->second);
            if (!exactMetaKey.empty()) seenByKey.emplace(exactMetaKey, dupIt->second);
            continue;
        }
        const size_t idx = unique.size();
        seenByKey.emplace(canonKey, idx);
        if (!fidKey.empty()) seenByKey.emplace(fidKey, idx);
        if (!exactMetaKey.empty()) seenByKey.emplace(exactMetaKey, idx);
        unique.push_back(std::move(t));
    }
    if (unique.size() != tracks_.size()) {
        tracks_ = std::move(unique);
        EnsureValidCustomOrder(tracks_);
    }
}

void Library::DeduplicateTracksFastLocked() {
    if (tracks_.empty()) return;
    std::vector<TrackItem> unique;
    unique.reserve(tracks_.size());
    std::unordered_map<std::string, size_t> seenByKey;
    seenByKey.reserve(tracks_.size() * 2);

    for (auto& t : tracks_) {
        if (!IsValidTrackRecord(t)) continue;
        // Pure in-memory normalization (zero disk syscalls) for instant <10 ms startup load.
        const std::string normKey = TextUtil::NormalizePathForCompare(t.filePath);
        std::string exactMetaKey;
        if (t.fileSizeBytes > 0 && !t.titleLower.empty() && !t.artistLower.empty()) {
            const int durTenths = static_cast<int>(std::llround(t.durationSeconds * 10.0));
            exactMetaKey = "meta:" + t.artistLower + "\n" + t.albumLower + "\n" + t.titleLower + "\n" +
                std::to_string(t.fileSizeBytes) + "\n" + std::to_string(durTenths);
        }

        auto dupIt = seenByKey.find(normKey);
        if (dupIt == seenByKey.end() && !exactMetaKey.empty()) {
            dupIt = seenByKey.find(exactMetaKey);
        }
        if (dupIt != seenByKey.end()) {
            MergeDuplicateTrackMeta(unique[dupIt->second], t);
            seenByKey.emplace(normKey, dupIt->second);
            if (!exactMetaKey.empty()) seenByKey.emplace(exactMetaKey, dupIt->second);
            continue;
        }
        const size_t idx = unique.size();
        seenByKey.emplace(normKey, idx);
        if (!exactMetaKey.empty()) seenByKey.emplace(exactMetaKey, idx);
        unique.push_back(std::move(t));
    }
    if (unique.size() != tracks_.size()) {
        tracks_ = std::move(unique);
        EnsureValidCustomOrder(tracks_);
    }
}

bool Library::PurgeDeletedTrackLocked(const std::string& targetNorm) {
    if (targetNorm.empty()) return false;
    bool changed = false;

    const size_t prevTracks = tracks_.size();
    tracks_.erase(
        std::remove_if(tracks_.begin(), tracks_.end(), [&](const TrackItem& t) {
            return CanonicalPathKey(t.filePath) == targetNorm;
        }),
        tracks_.end());
    if (tracks_.size() != prevTracks) changed = true;

    const size_t prevLater = listenLaterTracks_.size();
    listenLaterTracks_.erase(
        std::remove_if(listenLaterTracks_.begin(), listenLaterTracks_.end(), [&](const std::string& p) {
            return CanonicalPathKey(p) == targetNorm;
        }),
        listenLaterTracks_.end());
    if (listenLaterTracks_.size() != prevLater) changed = true;

    if (listenLaterListenedTracks_.erase(targetNorm) > 0) changed = true;
    for (auto it = listenLaterListenedTracks_.begin(); it != listenLaterListenedTracks_.end(); ) {
        if (CanonicalPathKey(*it) == targetNorm) {
            it = listenLaterListenedTracks_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    if (listeningProgress_.erase(targetNorm) > 0) changed = true;
    for (auto it = listeningProgress_.begin(); it != listeningProgress_.end(); ) {
        if (CanonicalPathKey(it->second.filePath) == targetNorm) {
            it = listeningProgress_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    for (auto& tab : tabs_) {
        const size_t prevTab = tab.trackPaths.size();
        tab.trackPaths.erase(
            std::remove_if(tab.trackPaths.begin(), tab.trackPaths.end(), [&](const std::string& p) {
                return CanonicalPathKey(p) == targetNorm;
            }),
            tab.trackPaths.end());
        if (tab.trackPaths.size() != prevTab) changed = true;
    }

    PruneOrphanedAlbumRefsLocked();
    return changed;
}

void Library::PurgeDeletedTrackFromAllSections(const std::string& utf8FilePath) {
    if (utf8FilePath.empty()) return;
    const std::string targetNorm = CanonicalPathKey(utf8FilePath);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        changed = PurgeDeletedTrackLocked(targetNorm);
    }
    if (changed) {
        version_.fetch_add(1);
        ScheduleSaveIndex(500);
    }
}

void Library::PurgeDeletedTrackFromAllSectionsW(const std::wstring& normalizedPath) {
    if (normalizedPath.empty()) return;
    PurgeDeletedTrackFromAllSections(TextUtil::WideToUtf8(normalizedPath));
}

void Library::CheckMissingFilesWorker() {
    std::vector<TrackItem> snapshot;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        snapshot = tracks_;
    }
    if (snapshot.empty()) return;

    std::vector<TrackItem> missingTracks;
    for (const auto& t : snapshot) {
        if (cancelRequested_.load()) return;
        if (t.filePath.empty()) continue;
        const std::wstring wpath = TextUtil::Utf8ToWide(t.filePath);
        if (wpath.empty()) continue;
        const std::wstring extPath = ToExtendedWinPath(wpath);
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(extPath.c_str(), GetFileExInfoStandard, &fad)) {
            if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                continue;
            }
            missingTracks.push_back(t);
            continue;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_INVALID_NAME) {
            // Skip if parent drive/volume itself is temporarily disconnected (prevents wiping unplugged external drives).
            if (wpath.size() >= 3 && wpath[1] == L':' && (wpath[2] == L'\\' || wpath[2] == L'/')) {
                const wchar_t rootDrive[4] = { wpath[0], L':', L'\\', L'\0' };
                if (GetFileAttributesW(rootDrive) == INVALID_FILE_ATTRIBUTES) {
                    continue;
                }
            }
            missingTracks.push_back(t);
        }
    }

    if (missingTracks.empty()) return;

    // Anti-wipe safeguard: never silently purge the entire library if all tracks appear unreachable
    // at once (e.g., changed drive letter, unmounted volume, or permission glitch).
    if (missingTracks.size() == snapshot.size() && snapshot.size() >= 3) {
        return;
    }

    const int64_t nowTs = CurrentUnixSeconds();
    bool purgedAny = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (const auto& mt : missingTracks) {
            if (PurgeDeletedTrackLocked(CanonicalPathKey(mt.filePath))) {
                purgedAny = true;
            }
        }
    }
    for (const auto& mt : missingTracks) {
        RecordTrackDeleted(mt, nowTs, false);
    }
    if (purgedAny) {
        version_.fetch_add(1);
        SaveIndex();
        SaveStats();
    }
}

void Library::RefreshLibraryMissingFiles(bool async) {
    if (!async) {
        CheckMissingFilesWorker();
        return;
    }
    if (missingCheckRunning_.exchange(true)) return;
    if (missingCheckThread_.joinable()) {
        missingCheckThread_.join();
    }
    missingCheckThread_ = std::thread([this]() {
        CheckMissingFilesWorker();
        missingCheckRunning_.store(false);
    });
}

void Library::RecordTrackDeleted(const TrackItem& track, int64_t unixTimestampSec, bool saveImmediately) {
    if (track.filePath.empty() && track.title.empty()) return;
    const int64_t ts = (unixTimestampSec > 0) ? unixTimestampSec : CurrentUnixSeconds();
    const std::string normP = CanonicalPathKey(track.filePath);
    const std::string cKey = TextUtil::MakeCanonicalTrackKey(track.artist, track.title, track.album);
    bool appended = false;
    {
        std::lock_guard<std::mutex> slock(statsMutex_);
        ArchivedTrackStats arch;
        arch.canonicalKey = cKey;
        arch.title = track.title;
        arch.artist = track.artist;
        arch.album = track.album;
        arch.rating = track.rating;
        arch.isSkipped = track.isSkipped;
        arch.lastPlayedTimestamp = track.lastPlayedTimestamp;
        if (!cKey.empty()) {
            archivedTrackStats_[cKey] = std::move(arch);
        }

        // Only append "removed" if there is no later "removed" event already logged since the last "added".
        std::string lastAction;
        for (auto it = libraryHistory_.rbegin(); it != libraryHistory_.rend(); ++it) {
            const bool pathMatch = (!normP.empty() && CanonicalPathKey(it->trackPath) == normP);
            const bool keyMatch = (!cKey.empty() && it->canonicalKey == cKey);
            if (pathMatch || keyMatch) {
                lastAction = it->action;
                break;
            }
        }
        if (lastAction != "removed") {
            LibraryHistoryEvent ev;
            ev.action = "removed";
            ev.trackPath = track.filePath;
            ev.canonicalKey = cKey;
            ev.title = !track.title.empty()
                ? track.title
                : TextUtil::WideToUtf8(std::filesystem::path(TextUtil::Utf8ToWide(track.filePath)).stem().wstring());
            ev.artist = track.artist;
            ev.album = track.album;
            ev.timestamp = ts;
            libraryHistory_.push_back(std::move(ev));
            appended = true;
        }
    }
    statsVersion_.fetch_add(1);
    if (saveImmediately) {
        SaveStats();
    } else if (appended) {
        ScheduleSaveStats(500);
    }
}

bool Library::RemoveTrack(const std::string& utf8FilePath) {
    bool removed = false;
    TrackItem removedCopy{};
    bool moveToTrash = false;
    const int64_t nowTs = CurrentUnixSeconds();
    const std::string targetNorm = CanonicalPathKey(utf8FilePath);
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        moveToTrash = settings_.enableTrashTab;
        for (auto it = tracks_.begin(); it != tracks_.end(); ++it) {
            if (it->filePath == utf8FilePath || CanonicalPathKey(it->filePath) == targetNorm) {
                removedCopy = *it;
                removed = true;
                break;
            }
        }
        if (removed) {
            PurgeDeletedTrackLocked(targetNorm);
            if (moveToTrash) {
                TrashItem ti;
                ti.kind = "track";
                ti.filePath = removedCopy.filePath;
                ti.canonicalKey = TextUtil::MakeCanonicalTrackKey(removedCopy.artist, removedCopy.title, removedCopy.album);
                ti.title = removedCopy.title;
                ti.artist = removedCopy.artist;
                ti.album = removedCopy.album;
                ti.genre = removedCopy.genre;
                ti.coverPath = removedCopy.coverPath;
                ti.qualityText = removedCopy.qualityText;
                ti.sizeText = removedCopy.sizeText;
                ti.durationText = removedCopy.durationText;
                ti.fileSizeBytes = removedCopy.fileSizeBytes;
                ti.durationSeconds = removedCopy.durationSeconds;
                ti.year = removedCopy.year;
                ti.rating = removedCopy.rating;
                ti.isSkipped = removedCopy.isSkipped;
                ti.customTags = removedCopy.customTags;
                ti.addedTimestamp = removedCopy.addedTimestamp;
                ti.lastPlayedTimestamp = removedCopy.lastPlayedTimestamp;
                ti.deletedAt = nowTs;
                trashItems_.insert(trashItems_.begin(), std::move(ti));
            }
        }
    }
    if (removed) {
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            if (tracks_.empty()) allowEmptyTracksSave_ = true;
        }
        RecordTrackDeleted(removedCopy, nowTs, true);
        version_.fetch_add(1);
        SaveIndex();
    }
    return removed;
}

bool Library::RemoveAlbum(const std::string& artistLower, const std::string& albumLower) {
    std::vector<TrackItem> removedTracks;
    bool moveToTrash = false;
    const int64_t nowTs = CurrentUnixSeconds();
    std::unordered_set<std::string> removedNorms;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        moveToTrash = settings_.enableTrashTab;
        for (const auto& t : tracks_) {
            if (t.artistLower == artistLower && t.albumLower == albumLower) {
                removedNorms.insert(CanonicalPathKey(t.filePath));
                removedTracks.push_back(t);
            }
        }
        if (!removedTracks.empty()) {
            for (const auto& norm : removedNorms) {
                PurgeDeletedTrackLocked(norm);
            }
            if (moveToTrash) {
                TrashItem albumTi;
                albumTi.kind = "album";
                albumTi.title = removedTracks.front().album;
                albumTi.album = removedTracks.front().album;
                albumTi.artist = removedTracks.front().artist;
                albumTi.coverPath = removedTracks.front().coverPath;
                albumTi.year = removedTracks.front().year;
                albumTi.deletedAt = nowTs;
                double sumDur = 0.0;
                for (const auto& rt : removedTracks) {
                    if (albumTi.coverPath.empty() && !rt.coverPath.empty()) albumTi.coverPath = rt.coverPath;
                    sumDur += rt.durationSeconds;
                    TrashItem st;
                    st.kind = "track";
                    st.filePath = rt.filePath;
                    st.canonicalKey = TextUtil::MakeCanonicalTrackKey(rt.artist, rt.title, rt.album);
                    st.title = rt.title;
                    st.artist = rt.artist;
                    st.album = rt.album;
                    st.genre = rt.genre;
                    st.coverPath = rt.coverPath;
                    st.qualityText = rt.qualityText;
                    st.sizeText = rt.sizeText;
                    st.durationText = rt.durationText;
                    st.fileSizeBytes = rt.fileSizeBytes;
                    st.durationSeconds = rt.durationSeconds;
                    st.year = rt.year;
                    st.rating = rt.rating;
                    st.isSkipped = rt.isSkipped;
                    st.customTags = rt.customTags;
                    st.addedTimestamp = rt.addedTimestamp;
                    st.lastPlayedTimestamp = rt.lastPlayedTimestamp;
                    st.deletedAt = nowTs;
                    albumTi.subTracks.push_back(std::move(st));
                }
                albumTi.durationSeconds = sumDur;
                trashItems_.insert(trashItems_.begin(), std::move(albumTi));
            }
        }
    }
    if (!removedTracks.empty()) {
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            if (tracks_.empty()) allowEmptyTracksSave_ = true;
        }
        for (const auto& rt : removedTracks) {
            RecordTrackDeleted(rt, nowTs, false);
        }
        version_.fetch_add(1);
        SaveStats();
        SaveIndex();
        return true;
    }
    return false;
}

double Library::ComputeAlbumAutoRating(const std::string& artistLower, const std::string& albumLower) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    const std::string key = artistLower + "\n" + albumLower;
    auto it = albumRatings_.find(key);
    if (it != albumRatings_.end() && it->second > 0) {
        return static_cast<double>(it->second);
    }
    int total = 0;
    int rated = 0;
    int sum = 0;
    for (const auto& t : tracks_) {
        if (t.artistLower == artistLower && t.albumLower == albumLower) {
            ++total;
            if (t.rating > 0) {
                ++rated;
                sum += t.rating;
            }
        }
    }
    if (total > 0 && rated == total) {
        return static_cast<double>(sum) / static_cast<double>(total);
    }
    return 0.0;
}

void Library::GetTrashSnapshot(std::vector<TrashItem>& out) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    out = trashItems_;
}

bool Library::RestoreTrashItem(size_t index) {
    TrashItem item;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (index >= trashItems_.size()) return false;
        item = std::move(trashItems_[index]);
        trashItems_.erase(trashItems_.begin() + static_cast<ptrdiff_t>(index));
    }

    auto buildTrack = [](const TrashItem& ti, int orderIdx) -> TrackItem {
        TrackItem t;
        t.filePath = ti.filePath;
        t.title = ti.title;
        t.artist = ti.artist;
        t.album = ti.album;
        t.genre = ti.genre;
        t.coverPath = ti.coverPath;
        t.qualityText = ti.qualityText;
        t.sizeText = ti.sizeText;
        t.durationText = ti.durationText;
        t.fileSizeBytes = ti.fileSizeBytes;
        t.durationSeconds = ti.durationSeconds;
        t.year = ti.year;
        t.rating = ti.rating;
        t.isSkipped = ti.isSkipped;
        t.customTags = ti.customTags;
        t.addedTimestamp = ti.addedTimestamp > 0 ? ti.addedTimestamp : CurrentUnixSeconds();
        t.lastPlayedTimestamp = ti.lastPlayedTimestamp;
        t.customOrderIndex = orderIdx;
        PopulateDerivedFields(t);
        return t;
    };

    std::vector<TrackItem> restoredList;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        int maxOrder = -1;
        std::unordered_set<std::string> present;
        for (const auto& t : tracks_) {
            present.insert(CanonicalPathKey(t.filePath));
            if (t.customOrderIndex > maxOrder) maxOrder = t.customOrderIndex;
        }
        auto tryInsert = [&](const TrashItem& src) {
            const std::string cleanPath = TextUtil::Trim(src.filePath);
            if (cleanPath.empty() || !HasValidAudioExtensionUtf8(cleanPath)) return;
            uint64_t fsz = src.fileSizeBytes;
            if (!ValidateTrackFileOnDisk(cleanPath, fsz)) return;
            const std::string norm = CanonicalPathKey(cleanPath);
            if (!present.insert(norm).second) return;
            TrackItem nt = buildTrack(src, ++maxOrder);
            nt.filePath = cleanPath;
            nt.fileSizeBytes = fsz;
            PopulateDerivedFields(nt);
            if (!IsValidTrackRecord(nt)) return;
            restoredList.push_back(nt);
            tracks_.push_back(std::move(nt));
        };
        if (item.kind == "album" && !item.subTracks.empty()) {
            for (const auto& st : item.subTracks) tryInsert(st);
        } else {
            tryInsert(item);
        }
    }

    if (!restoredList.empty()) {
        const int64_t nowTs = CurrentUnixSeconds();
        std::lock_guard<std::mutex> slock(statsMutex_);
        for (const auto& rt : restoredList) {
            LibraryHistoryEvent ev;
            ev.action = "added";
            ev.trackPath = rt.filePath;
            ev.canonicalKey = TextUtil::MakeCanonicalTrackKey(rt.artist, rt.title, rt.album);
            ev.title = rt.title;
            ev.artist = rt.artist;
            ev.album = rt.album;
            ev.timestamp = nowTs;
            libraryHistory_.push_back(std::move(ev));
        }
        statsVersion_.fetch_add(1);
    }

    version_.fetch_add(1);
    SaveStats();
    SaveIndex();
    return true;
}

bool Library::DeleteTrashItemPermanently(size_t index) {
    bool ok = false;
    TrashItem deletedCopy;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (index < trashItems_.size()) {
            deletedCopy = trashItems_[index];
            trashItems_.erase(trashItems_.begin() + static_cast<ptrdiff_t>(index));
            ok = true;
        }
    }
    if (ok) {
        bool statsAdded = false;
        const int64_t nowTs = CurrentUnixSeconds();
        auto ensureRemovedEvent = [&](const TrashItem& ti) {
            if (ti.filePath.empty() && ti.title.empty()) return;
            const std::string normP = CanonicalPathKey(ti.filePath);
            const std::string cKey = !ti.canonicalKey.empty()
                ? ti.canonicalKey
                : TextUtil::MakeCanonicalTrackKey(ti.artist, ti.title, ti.album);
            bool alreadyLogged = false;
            for (const auto& existing : libraryHistory_) {
                if (existing.action != "removed") continue;
                if ((!normP.empty() && CanonicalPathKey(existing.trackPath) == normP) ||
                    (!cKey.empty() && existing.canonicalKey == cKey)) {
                    alreadyLogged = true;
                    break;
                }
            }
            if (!alreadyLogged) {
                LibraryHistoryEvent ev;
                ev.action = "removed";
                ev.trackPath = ti.filePath;
                ev.canonicalKey = cKey;
                ev.title = !ti.title.empty()
                    ? ti.title
                    : TextUtil::WideToUtf8(std::filesystem::path(TextUtil::Utf8ToWide(ti.filePath)).stem().wstring());
                ev.artist = ti.artist;
                ev.album = ti.album;
                ev.timestamp = (ti.deletedAt > 0) ? ti.deletedAt : nowTs;
                libraryHistory_.push_back(std::move(ev));
                statsAdded = true;
            }
        };
        {
            std::lock_guard<std::mutex> slock(statsMutex_);
            if (deletedCopy.kind == "album" && !deletedCopy.subTracks.empty()) {
                for (const auto& st : deletedCopy.subTracks) ensureRemovedEvent(st);
            } else {
                ensureRemovedEvent(deletedCopy);
            }
        }
        if (statsAdded) {
            statsVersion_.fetch_add(1);
            SaveStats();
        }
        version_.fetch_add(1);
        SaveIndex();
    }
    return ok;
}

void Library::EmptyTrash() {
    std::vector<TrashItem> emptied;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (!trashItems_.empty()) {
            emptied = std::move(trashItems_);
            trashItems_.clear();
        }
    }
    if (!emptied.empty()) {
        bool statsAdded = false;
        const int64_t nowTs = CurrentUnixSeconds();
        auto ensureRemovedEvent = [&](const TrashItem& ti) {
            if (ti.filePath.empty() && ti.title.empty()) return;
            const std::string normP = CanonicalPathKey(ti.filePath);
            const std::string cKey = !ti.canonicalKey.empty()
                ? ti.canonicalKey
                : TextUtil::MakeCanonicalTrackKey(ti.artist, ti.title, ti.album);
            bool alreadyLogged = false;
            for (const auto& existing : libraryHistory_) {
                if (existing.action != "removed") continue;
                if ((!normP.empty() && CanonicalPathKey(existing.trackPath) == normP) ||
                    (!cKey.empty() && existing.canonicalKey == cKey)) {
                    alreadyLogged = true;
                    break;
                }
            }
            if (!alreadyLogged) {
                LibraryHistoryEvent ev;
                ev.action = "removed";
                ev.trackPath = ti.filePath;
                ev.canonicalKey = cKey;
                ev.title = !ti.title.empty()
                    ? ti.title
                    : TextUtil::WideToUtf8(std::filesystem::path(TextUtil::Utf8ToWide(ti.filePath)).stem().wstring());
                ev.artist = ti.artist;
                ev.album = ti.album;
                ev.timestamp = (ti.deletedAt > 0) ? ti.deletedAt : nowTs;
                libraryHistory_.push_back(std::move(ev));
                statsAdded = true;
            }
        };
        {
            std::lock_guard<std::mutex> slock(statsMutex_);
            for (const auto& ti : emptied) {
                if (ti.kind == "album" && !ti.subTracks.empty()) {
                    for (const auto& st : ti.subTracks) ensureRemovedEvent(st);
                } else {
                    ensureRemovedEvent(ti);
                }
            }
        }
        if (statsAdded) {
            statsVersion_.fetch_add(1);
            SaveStats();
        }
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::MarkYearReviewCompleted(int year, bool completed) {
    if (year < 2000 || year > 2100) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        auto it = std::find(settings_.completedYearReviews.begin(), settings_.completedYearReviews.end(), year);
        if (completed && it == settings_.completedYearReviews.end()) {
            settings_.completedYearReviews.push_back(year);
            changed = true;
        } else if (!completed && it != settings_.completedYearReviews.end()) {
            settings_.completedYearReviews.erase(it);
            changed = true;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

bool Library::GetYearBattleChampion(int year, YearBattleChampion& out) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    for (const auto& ch : yearBattleChampions_) {
        if (ch.year == year) {
            out = ch;
            return true;
        }
    }
    return false;
}

void Library::SetYearBattleChampion(const YearBattleChampion& champ) {
    if (champ.year < 2000 || champ.year > 2100 || champ.title.empty()) return;
    YearBattleChampion copy = champ;
    if (copy.wonAt <= 0) copy.wonAt = CurrentUnixSeconds();
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        bool replaced = false;
        for (auto& ch : yearBattleChampions_) {
            if (ch.year == copy.year) {
                ch = copy;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            yearBattleChampions_.push_back(copy);
        }
    }
    version_.fetch_add(1);
    SaveIndex();
}

bool Library::SetTrackSkipped(const std::string& utf8FilePath, bool skipped) {
    bool updated = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& t : tracks_) {
            if (t.filePath == utf8FilePath) {
                t.isSkipped = skipped;
                updated = true;
                break;
            }
        }
    }
    if (updated) {
        SaveIndex();
    }
    return updated;
}

bool Library::SetTrackRating(const std::string& utf8FilePath, int rating) {
    const int clamped = std::clamp(rating, 0, 10);
    bool updated = false;
    int prevRating = 0;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& t : tracks_) {
            if (t.filePath == utf8FilePath) {
                prevRating = t.rating;
                t.rating = clamped;
                updated = true;
                break;
            }
        }
    }
    if (updated) {
        if (prevRating > 0 && clamped > 0 && prevRating != clamped) {
            RatingChangeEntry entry;
            entry.trackPath = utf8FilePath;
            entry.oldRating = prevRating;
            entry.newRating = clamped;
            entry.timestamp = CurrentUnixSeconds();
            {
                std::lock_guard<std::mutex> lock(statsMutex_);
                ratingHistory_.push_back(std::move(entry));
                if (ratingHistory_.size() > 10000) {
                    ratingHistory_.erase(
                        ratingHistory_.begin(),
                        ratingHistory_.begin() + static_cast<ptrdiff_t>(ratingHistory_.size() - 10000));
                }
            }
            statsVersion_.fetch_add(1);
            SaveStats();
        }
        version_.fetch_add(1);
        SaveIndex();
    }
    return updated;
}

bool Library::SetTrackCustomTags(const std::string& utf8FilePath, const std::string& customTags) {
    if (utf8FilePath.empty()) return false;
    const std::string trimmed = TextUtil::Trim(customTags);
    const std::string lower = TextUtil::ToLowerUtf8(trimmed);
    bool updated = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& t : tracks_) {
            if (t.filePath == utf8FilePath) {
                t.customTags = trimmed;
                t.customTagsLower = lower;
                updated = true;
                break;
            }
        }
    }
    if (updated) {
        version_.fetch_add(1);
        SaveIndex();
    }
    return updated;
}

bool Library::MarkTrackPlayed(const std::string& utf8FilePath, int64_t unixTimestampSec) {
    bool updated = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& t : tracks_) {
            if (t.filePath == utf8FilePath) {
                t.lastPlayedTimestamp = unixTimestampSec;
                updated = true;
                break;
            }
        }
    }
    if (updated) {
        ScheduleSaveIndex(1500);
    }
    return updated;
}

bool Library::UpdateTrackMetadata(
    const std::string& utf8FilePath,
    const std::string& title,
    const std::string& album,
    const std::string& artist,
    int year,
    const std::string& genre,
    const std::vector<unsigned char>* newCoverBytes,
    bool replaceOrRemoveCover,
    std::string* outNewCoverPath,
    std::string* outOldCoverPath) {
    if (utf8FilePath.empty()) return false;

    std::string savedCover;
    if (replaceOrRemoveCover && newCoverBytes && !newCoverBytes->empty()) {
        savedCover = SaveCoverBytes(newCoverBytes->data(), newCoverBytes->size());
    }

    bool updated = false;
    std::string oldCover;
    std::string finalCover;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& t : tracks_) {
            if (t.filePath == utf8FilePath) {
                oldCover = t.coverPath;
                t.title = TextUtil::Trim(title);
                t.album = TextUtil::Trim(album);
                t.artist = TextUtil::Trim(artist);
                t.year = (year >= 1900 && year <= 2100) ? year : 0;
                t.genre = TextUtil::Trim(genre);
                if (replaceOrRemoveCover) {
                    if (newCoverBytes && !newCoverBytes->empty()) {
                        t.coverPath = savedCover;
                    } else {
                        t.coverPath.clear();
                    }
                }
                PopulateDerivedFields(t);
                finalCover = t.coverPath;
                updated = true;
                break;
            }
        }
    }

    if (outOldCoverPath) *outOldCoverPath = oldCover;
    if (outNewCoverPath) *outNewCoverPath = finalCover;

    if (updated) {
        version_.fetch_add(1);
        SaveIndex();
    }
    return updated;
}

bool Library::ReorderTrackCustom(
    const std::string& draggedPath,
    const std::string& targetPath,
    bool insertAfter,
    const std::vector<std::string>& visibleOrderPaths) {
    if (draggedPath.empty() || targetPath.empty() || draggedPath == targetPath) {
        return false;
    }

    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (tracks_.size() < 2) return false;

        std::unordered_map<std::string, size_t> idxByPath;
        idxByPath.reserve(tracks_.size());
        for (size_t i = 0; i < tracks_.size(); ++i) {
            idxByPath[tracks_[i].filePath] = i;
        }
        if (!idxByPath.count(draggedPath) || !idxByPath.count(targetPath)) {
            return false;
        }

        // Build complete ordered path list: visible order first (if any), then remaining tracks in customOrderIndex order.
        std::vector<std::string> order;
        order.reserve(tracks_.size());
        std::unordered_set<std::string> added;
        added.reserve(tracks_.size());

        for (const auto& p : visibleOrderPaths) {
            if (idxByPath.count(p) && added.insert(p).second) {
                order.push_back(p);
            }
        }

        std::vector<size_t> remaining;
        for (size_t i = 0; i < tracks_.size(); ++i) {
            if (!added.count(tracks_[i].filePath)) {
                remaining.push_back(i);
            }
        }
        std::sort(remaining.begin(), remaining.end(), [&](size_t a, size_t b) {
            if (tracks_[a].customOrderIndex != tracks_[b].customOrderIndex) {
                return tracks_[a].customOrderIndex < tracks_[b].customOrderIndex;
            }
            return tracks_[a].titleLower < tracks_[b].titleLower;
        });
        for (size_t i : remaining) {
            order.push_back(tracks_[i].filePath);
        }

        auto dragIt = std::find(order.begin(), order.end(), draggedPath);
        if (dragIt == order.end()) return false;
        order.erase(dragIt);

        auto targIt = std::find(order.begin(), order.end(), targetPath);
        if (targIt == order.end()) return false;
        if (insertAfter) ++targIt;
        order.insert(targIt, draggedPath);

        for (size_t i = 0; i < order.size(); ++i) {
            const size_t trackIdx = idxByPath[order[i]];
            if (tracks_[trackIdx].customOrderIndex != static_cast<int>(i)) {
                tracks_[trackIdx].customOrderIndex = static_cast<int>(i);
                changed = true;
            }
        }
    }

    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
    return changed;
}

std::string Library::SaveCoverBytes(const unsigned char* data, size_t size) {
    if (!data || size < 64) return {};

    const uint64_t hash = Fnv1a64(data, size);
    const std::wstring outWide = coversDirWide_ + L"\\" + TextUtil::Utf8ToWide(Hex64(hash)) + L".jpg";
    const std::string outUtf8 = TextUtil::WideToUtf8(outWide);

    std::error_code ec;
    if (fs::exists(fs::path(outWide), ec)) {
        int existingW = 0;
        int existingH = 0;
        if (TextureCache::GetImageFileDimensions(outWide, existingW, existingH) &&
            std::max(existingW, existingH) >= 400) {
            return outUtf8;
        }
        // Existing cached file is missing metadata or smaller than 400 px: regenerate from source bytes
        if (TextureCache::SaveThumbnailJpeg(data, size, outWide, 400)) {
            return outUtf8;
        }
        return outUtf8;
    }

    if (TextureCache::SaveThumbnailJpeg(data, size, outWide, 400)) {
        return outUtf8;
    }
    return {};
}

std::string Library::FindFolderCover(const std::wstring& dirPath) {
    static const wchar_t* kNames[] = {
        L"cover.jpg", L"cover.jpeg", L"cover.png",
        L"folder.jpg", L"folder.jpeg", L"folder.png",
        L"front.jpg", L"front.png"
    };

    std::error_code ec;
    const fs::path dir(dirPath);
    for (const wchar_t* name : kNames) {
        const fs::path candidate = dir / name;
        if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
            const uint64_t fsz = fs::file_size(candidate, ec);
            if (!ec && fsz > 64 && fsz <= kMaxTagReadBytes) {
                FILE* f = _wfopen(candidate.c_str(), L"rb");
                if (f) {
                    std::vector<unsigned char> bytes(static_cast<size_t>(fsz));
                    const size_t got = std::fread(bytes.data(), 1, bytes.size(), f);
                    std::fclose(f);
                    if (got == bytes.size()) {
                        return SaveCoverBytes(bytes.data(), bytes.size());
                    }
                }
            }
        }
    }
    return {};
}

TrackItem Library::ParseTrackFile(const std::wstring& filePathWide, uint64_t fileSizeBytes) {
    TrackItem t;
    const fs::path p(filePathWide);
    t.filePath = TextUtil::WideToUtf8(filePathWide);
    t.fileSizeBytes = fileSizeBytes;
    t.addedTimestamp = FileLastWriteUnixSeconds(p);

    const std::string lowerExt = ToLowerAscii(TextUtil::WideToUtf8(p.extension().wstring()));
    ParsedTags tags;

    FILE* f = _wfopen(filePathWide.c_str(), L"rb");
    if (f) {
        if (lowerExt == ".flac") {
            ParseFlacMetadata(f, tags);
        } else {
            ParseId3Tags(f, fileSizeBytes, tags);
        }
        std::fclose(f);
    }

    // Use TagLib::FileRef for reliable cross-format genre & metadata reading (M4A/OGG/OPUS/MP3/FLAC/WAV)
    {
        TagLib::FileRef ref(TagLib::FileName(filePathWide.c_str()), false);
        if (!ref.isNull() && ref.tag()) {
            const TagLib::Tag* tg = ref.tag();
            const std::string tlGenre = TextUtil::Trim(CleanId3Genre(tg->genre().to8Bit(true)));
            if (!tlGenre.empty()) tags.genre = tlGenre;
            if (tags.title.empty()) tags.title = TextUtil::Trim(tg->title().to8Bit(true));
            if (tags.artist.empty()) tags.artist = TextUtil::Trim(tg->artist().to8Bit(true));
            if (tags.album.empty()) tags.album = TextUtil::Trim(tg->album().to8Bit(true));
            if (tags.year <= 0 && tg->year() > 1900 && tg->year() < 2100) tags.year = static_cast<int>(tg->year());
        }
    }

    t.title = TextUtil::Trim(tags.title);
    t.artist = TextUtil::Trim(tags.artist.empty() ? tags.albumArtist : tags.artist);
    t.album = TextUtil::Trim(tags.album);
    t.genre = TextUtil::Trim(tags.genre);
    t.year = tags.year;

    const std::string rawStem = TextUtil::Trim(ExtractStemUtf8(filePathWide));
    std::string stem = StripLeadingTrackNumber(rawStem);
    if (stem.empty()) stem = rawStem;
    if (t.title.empty()) {
        const size_t dash = stem.find(" - ");
        if (dash != std::string::npos && t.artist.empty()) {
            t.artist = TextUtil::Trim(stem.substr(0, dash));
            t.title = TextUtil::Trim(stem.substr(dash + 3));
        } else {
            t.title = stem;
        }
        if (t.title.empty()) {
            t.title = rawStem;
        }
    }
    if (t.album.empty() && p.has_parent_path()) {
        const std::string parentName = TextUtil::Trim(TextUtil::WideToUtf8(p.parent_path().filename().wstring()));
        if (!parentName.empty()) {
            t.album = parentName;
        }
    }

    int sampleRate = tags.sampleRate;
    int bitsPerSample = tags.bitsPerSample;
    if (lowerExt == ".flac" && tags.flacDurationSeconds > 0.0) {
        t.durationSeconds = tags.flacDurationSeconds;
    } else {
        AudioProbeInfo probe;
        if (AudioEngine::ProbeAudioInfo(t.filePath, probe)) {
            if (probe.durationSeconds > 0.0) t.durationSeconds = probe.durationSeconds;
            if (sampleRate == 0) sampleRate = probe.sampleRate;
            if (bitsPerSample == 0) bitsPerSample = probe.bitsPerSample;
        }
    }

    t.qualityText = FormatQuality(lowerExt, t.fileSizeBytes, t.durationSeconds, sampleRate, bitsPerSample);

    if (!tags.coverBytes.empty()) {
        t.coverPath = SaveCoverBytes(tags.coverBytes.data(), tags.coverBytes.size());
    }

    PopulateDerivedFields(t);
    return t;
}

void Library::ScanWorker(std::wstring folderWide) {
    const bool isAutoRefresh = scanWorkerIsAutoRefresh_.load();
    bool anyFolderInaccessible = false;
    bool anyChangesSaved = false;
    std::wstring currentFolder = std::move(folderWide);

    for (;;) {
        if (cancelRequested_.load()) break;

        const std::wstring cleanRoot = NormalizeWinDirForFind(currentFolder);
        const std::wstring extRoot = ToExtendedWinPath(cleanRoot);
        WIN32_FILE_ATTRIBUTE_DATA rootFad{};
        bool rootAccessible =
            !cleanRoot.empty() &&
            GetFileAttributesExW(extRoot.c_str(), GetFileExInfoStandard, &rootFad) &&
            (rootFad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;

        if (!rootAccessible) {
            anyFolderInaccessible = true;
            if (!isAutoRefresh) {
                SetStatusText(u8"Папка недоступна");
            }
        } else {
            std::vector<DiscoveredAudioEntry> discovered;
            CollectAudioFilesWin32Recursive(cleanRoot, discovered, &cancelRequested_, 0);
            if (cancelRequested_.load()) break;

            if (discovered.empty()) {
                if (!isAutoRefresh) {
                    SetStatusText(u8"Аудиофайлы в папке не найдены");
                }
            } else {
                std::unordered_map<std::string, TrackItem> existingMap;
                int maxOrder = -1;
                {
                    std::lock_guard<std::mutex> lock(dataMutex_);
                    existingMap.reserve(tracks_.size() + discovered.size());
                    for (const auto& t : tracks_) {
                        const std::string key = isAutoRefresh
                            ? TextUtil::NormalizePathForCompare(t.filePath)
                            : CanonicalPathKey(t.filePath);
                        existingMap[key] = t;
                        if (t.customOrderIndex > maxOrder) maxOrder = t.customOrderIndex;
                    }
                }

                const size_t total = discovered.size();
                size_t processed = 0;
                size_t newlyAddedOrUpdated = 0;

                for (const auto& entry : discovered) {
                    if (cancelRequested_.load()) break;

                    ++processed;
                    const std::string utf8Path = TextUtil::WideToUtf8(entry.path);
                    const std::string key = isAutoRefresh
                        ? TextUtil::NormalizePathForCompare(utf8Path)
                        : CanonicalPathKey(utf8Path);
                    auto it = existingMap.find(key);
                    if (isAutoRefresh) {
                        // Startup background check: never re-read tags or probe already-cached tracks.
                        if (it != existingMap.end()) {
                            continue;
                        }
                    } else {
                        if (processed == 1 || processed % 10 == 0 || processed == total) {
                            SetStatusText(u8"Сканирование: " + std::to_string(processed) + " / " + std::to_string(total));
                        }
                        if (it != existingMap.end() && it->second.fileSizeBytes == entry.size &&
                            !it->second.qualityText.empty() && IsValidTrackRecord(it->second)) {
                            continue;
                        }
                    }

                    if (isAutoRefresh) {
                        SetStatusText(u8"Новые треки: " + std::to_string(newlyAddedOrUpdated + 1));
                    }

                    TrackItem parsed = ParseTrackFile(entry.path, entry.size);
                    // Never substitute foreign folder images onto tracks without their own embedded cover art.

                    if (it != existingMap.end()) {
                        parsed.isSkipped = it->second.isSkipped;
                        parsed.rating = it->second.rating;
                        parsed.customTags = it->second.customTags;
                        parsed.customTagsLower = it->second.customTagsLower;
                        parsed.customOrderIndex = it->second.customOrderIndex;
                        parsed.addedTimestamp = it->second.addedTimestamp > 0 ? it->second.addedTimestamp : parsed.addedTimestamp;
                        parsed.lastPlayedTimestamp = it->second.lastPlayedTimestamp;
                    } else {
                        parsed.customOrderIndex = ++maxOrder;
                    }

                    existingMap[key] = std::move(parsed);
                    ++newlyAddedOrUpdated;

                    if (newlyAddedOrUpdated == 25 || newlyAddedOrUpdated % 150 == 0) {
                        std::vector<TrackItem> snapshot;
                        snapshot.reserve(existingMap.size());
                        for (const auto& kv : existingMap) {
                            snapshot.push_back(kv.second);
                        }
                        std::sort(snapshot.begin(), snapshot.end(), [](const TrackItem& a, const TrackItem& b) {
                            return a.titleLower < b.titleLower;
                        });
                        {
                            std::lock_guard<std::mutex> lock(dataMutex_);
                            tracks_ = std::move(snapshot);
                        }
                        version_.fetch_add(1);
                        ScheduleSaveIndex(400);
                    }
                }

                // Always persist discovered folder and already-parsed tracks even if cancelled mid-scan,
                // so tracks shown in the UI never vanish after closing/restarting MusicPlayer.exe.
                bool folderAdded = false;
                const std::string cleanRootUtf8 = TextUtil::WideToUtf8(cleanRoot);
                if (!cleanRootUtf8.empty() && (!discovered.empty() || !cancelRequested_.load())) {
                    const std::string normFolder = TextUtil::NormalizePathForCompare(cleanRootUtf8);
                    std::lock_guard<std::mutex> lock(dataMutex_);
                    bool exists = false;
                    for (const auto& f : musicFolders_) {
                        if (TextUtil::NormalizePathForCompare(f) == normFolder) {
                            exists = true;
                            break;
                        }
                    }
                    if (!exists) {
                        musicFolders_.push_back(cleanRootUtf8);
                        folderAdded = true;
                    }
                }

                if (newlyAddedOrUpdated > 0) {
                    std::vector<TrackItem> finalTracks;
                    finalTracks.reserve(existingMap.size());
                    for (auto& kv : existingMap) {
                        finalTracks.push_back(std::move(kv.second));
                    }
                    std::sort(finalTracks.begin(), finalTracks.end(), [](const TrackItem& a, const TrackItem& b) {
                        return a.titleLower < b.titleLower;
                    });
                    {
                        std::lock_guard<std::mutex> lock(dataMutex_);
                        tracks_ = std::move(finalTracks);
                        DeduplicateTracksFastLocked();
                    }
                    version_.fetch_add(1);
                    SaveIndex();
                    pendingMainThreadSave_.store(true, std::memory_order_release);
                    anyChangesSaved = true;
                } else if (folderAdded) {
                    SaveIndex();
                    pendingMainThreadSave_.store(true, std::memory_order_release);
                    anyChangesSaved = true;
                }
            }
        }

        // Check if more queued folders remain (used by startup multi-folder auto-refresh)
        std::wstring nextFolder;
        {
            std::lock_guard<std::mutex> qlock(scanQueueMutex_);
            if (!pendingScanFolders_.empty()) {
                nextFolder = std::move(pendingScanFolders_.front());
                pendingScanFolders_.erase(pendingScanFolders_.begin());
            }
        }
        if (nextFolder.empty()) break;
        currentFolder = std::move(nextFolder);
    }

    if (!isAutoRefresh && !cancelRequested_.load() && !anyFolderInaccessible) {
        // Detect any tracks whose files were physically deleted from disk (manual refresh only, with anti-wipe guard)
        CheckMissingFilesWorker();
    }
    (void)anyChangesSaved;

    SetStatusText("");
    scanning_.store(false);
}

std::vector<AlbumItem> Library::BuildAlbums(const std::vector<TrackItem>& tracks) {
    struct AlbumAgg {
        AlbumItem item;
    };

    std::unordered_map<std::string, AlbumAgg> map;
    map.reserve(tracks.size() / 6 + 16);
    std::unordered_set<std::string> seenAlbumTrackKeys;
    seenAlbumTrackKeys.reserve(tracks.size());

    for (const auto& t : tracks) {
        if (!IsValidTrackRecord(t)) continue;
        const std::string key = t.artistLower + "\n" + t.albumLower;
        const std::string trackDedup = key + "\n" + TextUtil::NormalizePathForCompare(t.filePath);
        if (!seenAlbumTrackKeys.insert(trackDedup).second) continue;
        auto it = map.find(key);
        if (it == map.end()) {
            AlbumAgg agg;
            agg.item.title = t.album;
            agg.item.artist = t.artist;
            agg.item.titleLower = t.albumLower;
            agg.item.artistLower = t.artistLower;
            agg.item.coverPath = t.coverPath;
            agg.item.year = t.year;
            agg.item.trackCount = 1;
            agg.item.totalDurationSeconds = t.durationSeconds;
            map.emplace(key, std::move(agg));
        } else {
            auto& item = it->second.item;
            item.trackCount += 1;
            item.totalDurationSeconds += t.durationSeconds;
            if (item.coverPath.empty() && !t.coverPath.empty()) {
                item.coverPath = t.coverPath;
            }
            if (item.year == 0 && t.year > 0) {
                item.year = t.year;
            }
        }
    }

    std::vector<AlbumItem> result;
    result.reserve(map.size());
    for (auto& kv : map) {
        auto& item = kv.second.item;
        if (item.year > 0) {
            item.subtitleText = std::to_string(item.year) + u8" • " + TextUtil::FormatTrackCountRu(static_cast<size_t>(item.trackCount));
        } else {
            item.subtitleText = TextUtil::FormatTrackCountRu(static_cast<size_t>(item.trackCount));
        }
        result.push_back(std::move(item));
    }

    std::sort(result.begin(), result.end(), [](const AlbumItem& a, const AlbumItem& b) {
        if (a.titleLower != b.titleLower) return a.titleLower < b.titleLower;
        return a.artistLower < b.artistLower;
    });

    return result;
}

std::vector<ArtistSummaryItem> Library::BuildArtists(const std::vector<TrackItem>& tracks) {
    struct ArtistAgg {
        ArtistSummaryItem item;
        std::unordered_set<std::string> albumKeys;
    };

    std::unordered_map<std::string, ArtistAgg> map;
    map.reserve(tracks.size() / 12 + 16);

    for (const auto& t : tracks) {
        if (!IsValidTrackRecord(t)) continue;
        // Split joint/feat. artist strings so each participating artist gets this track on their own card
        const std::vector<std::string> participants = TextUtil::SplitArtists(t.artist);
        for (const auto& artistName : participants) {
            const std::string artistLower = TextUtil::ToLowerUtf8(artistName);
            auto it = map.find(artistLower);
            if (it == map.end()) {
                ArtistAgg agg;
                agg.item.name = artistName;
                agg.item.nameLower = artistLower;
                agg.item.coverPath.clear(); // Artist cards strictly use official Deezer portraits, never album covers
                agg.item.trackCount = 1;
                agg.item.totalDurationSeconds = t.durationSeconds;
                agg.albumKeys.insert(t.albumLower);
                map.emplace(artistLower, std::move(agg));
            } else {
                auto& agg = it->second;
                agg.item.trackCount += 1;
                agg.item.totalDurationSeconds += t.durationSeconds;
                agg.albumKeys.insert(t.albumLower);
                // Prefer exact casing from solo tracks
                if (t.artistLower == artistLower && agg.item.name != t.artist) {
                    agg.item.name = t.artist;
                }
            }
        }
    }

    std::vector<ArtistSummaryItem> result;
    result.reserve(map.size());
    for (auto& kv : map) {
        auto& agg = kv.second;
        agg.item.albumCount = static_cast<int>(agg.albumKeys.size());
        agg.item.subtitleText = TextUtil::FormatAlbumCountRu(static_cast<size_t>(agg.item.albumCount));
        result.push_back(std::move(agg.item));
    }

    std::sort(result.begin(), result.end(), [](const ArtistSummaryItem& a, const ArtistSummaryItem& b) {
        return a.nameLower < b.nameLower;
    });

    return result;
}

void Library::GetTabsSnapshot(std::vector<CustomTabItem>& out) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    out = tabs_;
}

void Library::SetTabs(std::vector<CustomTabItem> tabs) {
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        tabs_ = std::move(tabs);
        EnsureDefaultTabsLocked();
    }
    version_.fetch_add(1);
    SaveIndex();
}

void Library::AddTrackToCustomTab(const std::string& tabId, const std::string& utf8FilePath) {
    if (tabId.empty() || utf8FilePath.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& tab : tabs_) {
            if (tab.id != tabId) continue;
            if (std::find(tab.trackPaths.begin(), tab.trackPaths.end(), utf8FilePath) == tab.trackPaths.end()) {
                tab.trackPaths.push_back(utf8FilePath);
                changed = true;
            }
            break;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::RemoveTrackFromCustomTab(const std::string& tabId, const std::string& utf8FilePath) {
    if (tabId.empty() || utf8FilePath.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& tab : tabs_) {
            if (tab.id != tabId) continue;
            const auto before = tab.trackPaths.size();
            tab.trackPaths.erase(std::remove(tab.trackPaths.begin(), tab.trackPaths.end(), utf8FilePath), tab.trackPaths.end());
            changed = (tab.trackPaths.size() != before);
            break;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::AddAlbumToCustomTab(const std::string& tabId, const SavedAlbumRef& albumRef) {
    if (tabId.empty() || albumRef.titleLower.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& tab : tabs_) {
            if (tab.id != tabId) continue;
            const bool exists = std::any_of(tab.albums.begin(), tab.albums.end(), [&](const SavedAlbumRef& a) {
                return a.titleLower == albumRef.titleLower && a.artistLower == albumRef.artistLower;
            });
            if (!exists) {
                tab.albums.push_back(albumRef);
                changed = true;
            }
            break;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::RemoveAlbumFromCustomTab(const std::string& tabId, const std::string& titleLower, const std::string& artistLower) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& tab : tabs_) {
            if (tab.id != tabId) continue;
            const auto before = tab.albums.size();
            tab.albums.erase(std::remove_if(tab.albums.begin(), tab.albums.end(), [&](const SavedAlbumRef& a) {
                return a.titleLower == titleLower && a.artistLower == artistLower;
            }), tab.albums.end());
            changed = (tab.albums.size() != before);
            break;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::ClearCustomTab(const std::string& tabId) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        for (auto& tab : tabs_) {
            if (tab.id != tabId) continue;
            if (!tab.trackPaths.empty() || !tab.albums.empty()) {
                tab.trackPaths.clear();
                tab.albums.clear();
                changed = true;
            }
            break;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::GetListenLaterSnapshot(std::vector<std::string>& outTracks, std::vector<SavedAlbumRef>& outAlbums) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    outTracks = listenLaterTracks_;
    outAlbums = listenLaterAlbums_;
}

void Library::GetListenLaterListenedSnapshot(std::unordered_set<std::string>& outListenedTracks, std::unordered_set<std::string>& outListenedAlbums) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    outListenedTracks = listenLaterListenedTracks_;
    outListenedAlbums = listenLaterListenedAlbums_;
}

void Library::AddTrackToListenLater(const std::string& utf8FilePath) {
    if (utf8FilePath.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (std::find(listenLaterTracks_.begin(), listenLaterTracks_.end(), utf8FilePath) == listenLaterTracks_.end()) {
            listenLaterTracks_.push_back(utf8FilePath);
            changed = true;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::RemoveTrackFromListenLater(const std::string& utf8FilePath) {
    bool changed = false;
    const std::string norm = TextUtil::NormalizePathForCompare(utf8FilePath);
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        const auto before = listenLaterTracks_.size();
        listenLaterTracks_.erase(std::remove(listenLaterTracks_.begin(), listenLaterTracks_.end(), utf8FilePath), listenLaterTracks_.end());
        changed = (listenLaterTracks_.size() != before);
        if (!norm.empty()) {
            listenLaterListenedTracks_.erase(norm);
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::AddAlbumToListenLater(const SavedAlbumRef& albumRef) {
    if (albumRef.titleLower.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        const bool exists = std::any_of(listenLaterAlbums_.begin(), listenLaterAlbums_.end(), [&](const SavedAlbumRef& a) {
            return a.titleLower == albumRef.titleLower && a.artistLower == albumRef.artistLower;
        });
        if (!exists) {
            listenLaterAlbums_.push_back(albumRef);
            changed = true;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::RemoveAlbumFromListenLater(const std::string& titleLower, const std::string& artistLower) {
    bool changed = false;
    const std::string key = artistLower + "\n" + titleLower;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        const auto before = listenLaterAlbums_.size();
        listenLaterAlbums_.erase(std::remove_if(listenLaterAlbums_.begin(), listenLaterAlbums_.end(), [&](const SavedAlbumRef& a) {
            return a.titleLower == titleLower && a.artistLower == artistLower;
        }), listenLaterAlbums_.end());
        changed = (listenLaterAlbums_.size() != before);
        listenLaterListenedAlbums_.erase(key);
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::MarkListenLaterTrackListened(const std::string& utf8FilePath, bool listened) {
    if (utf8FilePath.empty()) return;
    const std::string norm = TextUtil::NormalizePathForCompare(utf8FilePath);
    if (norm.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (listened) {
            changed = listenLaterListenedTracks_.insert(norm).second;
        } else {
            changed = (listenLaterListenedTracks_.erase(norm) > 0);
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::MarkListenLaterAlbumListened(const std::string& titleLower, const std::string& artistLower, bool listened) {
    if (titleLower.empty()) return;
    const std::string key = artistLower + "\n" + titleLower;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (listened) {
            changed = listenLaterListenedAlbums_.insert(key).second;
        } else {
            changed = (listenLaterListenedAlbums_.erase(key) > 0);
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

bool Library::IsListenLaterTrackListened(const std::string& utf8FilePath) const {
    if (utf8FilePath.empty()) return false;
    const std::string norm = TextUtil::NormalizePathForCompare(utf8FilePath);
    std::lock_guard<std::mutex> lock(dataMutex_);
    return listenLaterListenedTracks_.find(norm) != listenLaterListenedTracks_.end();
}

bool Library::IsListenLaterAlbumListened(const std::string& titleLower, const std::string& artistLower) const {
    if (titleLower.empty()) return false;
    const std::string key = artistLower + "\n" + titleLower;
    std::lock_guard<std::mutex> lock(dataMutex_);
    return listenLaterListenedAlbums_.find(key) != listenLaterListenedAlbums_.end();
}

void Library::ClearListenLater() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (!listenLaterTracks_.empty() || !listenLaterAlbums_.empty() ||
            !listenLaterListenedTracks_.empty() || !listenLaterListenedAlbums_.empty()) {
            listenLaterTracks_.clear();
            listenLaterAlbums_.clear();
            listenLaterListenedTracks_.clear();
            listenLaterListenedAlbums_.clear();
            changed = true;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

AppSettings Library::GetSettings() const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    return settings_;
}

void Library::SetSettings(const AppSettings& settings, bool forceSave) {
    AppSettings sanitized = settings;
    sanitized.listenCountMode = std::clamp(sanitized.listenCountMode, 0, 1);
    sanitized.minListenPercent = std::clamp(sanitized.minListenPercent, 10, 100);
    sanitized.minListenSeconds = std::clamp(sanitized.minListenSeconds, 5, 180);
    sanitized.uiScale = std::clamp(sanitized.uiScale, 0, 2);
    sanitized.tracksRowScale = sanitized.uiScale;
    sanitized.ratingsScale = sanitized.uiScale;
    sanitized.statsCardSize = sanitized.uiScale;
    sanitized.volume = std::clamp(sanitized.volume, 0.0f, 1.0f);
    sanitized.currentlyListeningMode = std::clamp(sanitized.currentlyListeningMode, 0, 2);
    sanitized.directCutSaveAction = std::clamp(sanitized.directCutSaveAction, 0, 2);
    bool changed = forceSave;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (settings_.autoRemoveListenLaterOnComplete != sanitized.autoRemoveListenLaterOnComplete ||
            settings_.enableStatsCounting != sanitized.enableStatsCounting ||
            settings_.listenCountMode != sanitized.listenCountMode ||
            settings_.minListenPercent != sanitized.minListenPercent ||
            settings_.minListenSeconds != sanitized.minListenSeconds ||
            settings_.uiScale != sanitized.uiScale ||
            settings_.statsCardSize != sanitized.statsCardSize ||
            settings_.tracksRowScale != sanitized.tracksRowScale ||
            settings_.ratingsScale != sanitized.ratingsScale ||
            settings_.enableVolumeNormalization != sanitized.enableVolumeNormalization ||
            settings_.enableSpekTab != sanitized.enableSpekTab ||
            settings_.enableDirectCutTab != sanitized.enableDirectCutTab ||
            settings_.enableTrashTab != sanitized.enableTrashTab ||
            settings_.directCutSaveAction != sanitized.directCutSaveAction ||
            settings_.completedYearReviews != sanitized.completedYearReviews ||
            settings_.showCurrentlyListening != sanitized.showCurrentlyListening ||
            settings_.currentlyListeningInListenLater != sanitized.currentlyListeningInListenLater ||
            settings_.currentlyListeningInDiscography != sanitized.currentlyListeningInDiscography ||
            settings_.currentlyListeningMode != sanitized.currentlyListeningMode ||
            std::fabs(settings_.volume - sanitized.volume) > 0.0005f) {
            changed = true;
        }
        settings_ = sanitized;
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::GetListeningProgressSnapshot(std::vector<ListeningProgressItem>& out) const {
    out.clear();
    std::lock_guard<std::mutex> lock(dataMutex_);
    out.reserve(listeningProgress_.size());
    for (const auto& kv : listeningProgress_) {
        out.push_back(kv.second);
    }
}

void Library::UpdateListeningProgress(const ListeningProgressItem& item, bool forceSave) {
    if (item.filePath.empty()) return;
    const std::string key = TextUtil::NormalizePathForCompare(item.filePath);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        auto it = listeningProgress_.find(key);
        if (it == listeningProgress_.end()) {
            listeningProgress_.emplace(key, item);
            changed = true;
        } else {
            auto& cur = it->second;
            if (cur.completed != item.completed ||
                std::fabs(cur.positionSeconds - item.positionSeconds) >= 1.5 ||
                (forceSave && std::fabs(cur.positionSeconds - item.positionSeconds) >= 0.25)) {
                cur.filePath = item.filePath;
                if (!item.title.empty()) cur.title = item.title;
                if (!item.artist.empty()) cur.artist = item.artist;
                if (!item.album.empty()) cur.album = item.album;
                if (!item.coverPath.empty()) cur.coverPath = item.coverPath;
                cur.positionSeconds = item.positionSeconds;
                if (item.durationSeconds > 0.0) cur.durationSeconds = item.durationSeconds;
                cur.completed = item.completed;
                cur.lastUpdated = item.lastUpdated;
                changed = true;
            }
        }
    }
    if (changed && forceSave) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::MarkListeningTrackCompleted(const std::string& utf8FilePath) {
    if (utf8FilePath.empty()) return;
    const std::string key = TextUtil::NormalizePathForCompare(utf8FilePath);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        auto it = listeningProgress_.find(key);
        if (it != listeningProgress_.end()) {
            listeningProgress_.erase(it);
            changed = true;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

void Library::ClearListeningProgress() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (!listeningProgress_.empty()) {
            listeningProgress_.clear();
            changed = true;
        }
    }
    if (changed) {
        version_.fetch_add(1);
        SaveIndex();
    }
}

int Library::GetAlbumRating(const std::string& artistLower, const std::string& albumLower) const {
    const std::string key = artistLower + "\n" + albumLower;
    std::lock_guard<std::mutex> lock(dataMutex_);
    auto it = albumRatings_.find(key);
    return (it != albumRatings_.end()) ? it->second : 0;
}

void Library::SetAlbumRating(const std::string& artistLower, const std::string& albumLower, int rating) {
    const int clamped = std::clamp(rating, 0, 10);
    const std::string key = artistLower + "\n" + albumLower;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (clamped <= 0) {
            albumRatings_.erase(key);
        } else {
            albumRatings_[key] = clamped;
        }
        for (auto& t : tracks_) {
            if (t.artistLower == artistLower && t.albumLower == albumLower) {
                t.rating = clamped;
            }
        }
    }
    version_.fetch_add(1);
    SaveIndex();
}

void Library::GetAlbumRatingsSnapshot(std::unordered_map<std::string, int>& out) const {
    std::lock_guard<std::mutex> lock(dataMutex_);
    out = albumRatings_;
}

void Library::LoadStats() {
    EnsureDirectories();
    std::string raw;
    if (!ReadFileToStringWide(statsPathWide_, raw) || raw.empty()) {
        return;
    }

    const nlohmann::json doc = nlohmann::json::parse(raw, nullptr, false);
    if (!doc.is_object()) {
        return;
    }

    std::vector<ListenEvent> loaded;
    if (doc.contains("events") && doc["events"].is_array()) {
        loaded.reserve(doc["events"].size());
        for (const auto& j : doc["events"]) {
            if (!j.is_object()) continue;
            ListenEvent ev;
            ev.trackPath = j.value("trackPath", "");
            ev.title = j.value("title", "");
            ev.artist = j.value("artist", "");
            ev.album = j.value("album", "");
            ev.genre = j.value("genre", "");
            ev.year = j.value("year", 0);
            ev.durationSeconds = j.value("durationSeconds", 0.0);
            ev.actualListenedSeconds = j.value("actualListenedSeconds", 0.0);
            ev.isSoundtrack = !ev.genre.empty()
                ? IsSoundtrackGenre(ev.genre)
                : j.value("isSoundtrack", false);
            ev.timestamp = j.value("timestamp", int64_t{ 0 });
            if (ev.timestamp > 0) {
                loaded.push_back(std::move(ev));
            }
        }
    }

    std::vector<RatingChangeEntry> loadedHistory;
    if (doc.contains("ratingHistory") && doc["ratingHistory"].is_array()) {
        loadedHistory.reserve(doc["ratingHistory"].size());
        for (const auto& j : doc["ratingHistory"]) {
            if (!j.is_object()) continue;
            RatingChangeEntry rh;
            rh.trackPath = j.value("trackPath", "");
            rh.oldRating = std::clamp(j.value("oldRating", 0), 0, 10);
            rh.newRating = std::clamp(j.value("newRating", 0), 0, 10);
            rh.timestamp = j.value("timestamp", int64_t{ 0 });
            if (!rh.trackPath.empty() && rh.oldRating > 0 && rh.newRating > 0 && rh.timestamp > 0) {
                loadedHistory.push_back(std::move(rh));
            }
        }
    }

    std::vector<AchievementRecord> loadedAchievements;
    if (doc.contains("achievements") && doc["achievements"].is_array()) {
        loadedAchievements.reserve(doc["achievements"].size());
        for (const auto& j : doc["achievements"]) {
            if (!j.is_object()) continue;
            AchievementRecord ar;
            ar.id = j.value("id", "");
            ar.unlockedAt = j.value("unlockedAt", int64_t{ 0 });
            if (!ar.id.empty() && ar.unlockedAt > 0) {
                loadedAchievements.push_back(std::move(ar));
            }
        }
    }

    std::vector<LibraryHistoryEvent> loadedLibHist;
    if (doc.contains("libraryHistory") && doc["libraryHistory"].is_array()) {
        loadedLibHist.reserve(doc["libraryHistory"].size());
        for (const auto& j : doc["libraryHistory"]) {
            if (!j.is_object()) continue;
            LibraryHistoryEvent lh;
            lh.action = j.value("action", "added");
            lh.trackPath = j.value("trackPath", "");
            lh.canonicalKey = j.value("canonicalKey", "");
            lh.title = j.value("title", "");
            lh.artist = j.value("artist", "");
            lh.album = j.value("album", "");
            lh.timestamp = j.value("timestamp", int64_t{ 0 });
            if (lh.timestamp > 0 && (!lh.title.empty() || !lh.trackPath.empty())) {
                loadedLibHist.push_back(std::move(lh));
            }
        }
    }

    std::unordered_map<std::string, ArchivedTrackStats> loadedArchived;
    if (doc.contains("archivedTrackStats") && doc["archivedTrackStats"].is_array()) {
        for (const auto& j : doc["archivedTrackStats"]) {
            if (!j.is_object()) continue;
            ArchivedTrackStats arch;
            arch.canonicalKey = j.value("canonicalKey", "");
            arch.title = j.value("title", "");
            arch.artist = j.value("artist", "");
            arch.album = j.value("album", "");
            arch.rating = std::clamp(j.value("rating", 0), 0, 10);
            arch.isSkipped = j.value("isSkipped", false);
            arch.lastPlayedTimestamp = j.value("lastPlayedTimestamp", int64_t{ 0 });
            if (!arch.canonicalKey.empty()) {
                loadedArchived[arch.canonicalKey] = std::move(arch);
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        listenEvents_ = std::move(loaded);
        ratingHistory_ = std::move(loadedHistory);
        achievements_ = std::move(loadedAchievements);
        libraryHistory_ = std::move(loadedLibHist);
        archivedTrackStats_ = std::move(loadedArchived);
    }
    statsVersion_.fetch_add(1);
}

void Library::SaveStats() {
    EnsureDirectories();
    std::vector<ListenEvent> copy;
    std::vector<RatingChangeEntry> histCopy;
    std::vector<AchievementRecord> achCopy;
    std::vector<LibraryHistoryEvent> libHistCopy;
    std::unordered_map<std::string, ArchivedTrackStats> archCopy;
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        copy = listenEvents_;
        histCopy = ratingHistory_;
        achCopy = achievements_;
        libHistCopy = libraryHistory_;
        archCopy = archivedTrackStats_;
    }

    nlohmann::json arr = nlohmann::json::array();
    for (const auto& ev : copy) {
        arr.push_back({
            { "trackPath", ev.trackPath },
            { "title", ev.title },
            { "artist", ev.artist },
            { "album", ev.album },
            { "genre", ev.genre },
            { "year", ev.year },
            { "durationSeconds", ev.durationSeconds },
            { "actualListenedSeconds", ev.actualListenedSeconds },
            { "isSoundtrack", ev.isSoundtrack },
            { "timestamp", ev.timestamp }
        });
    }

    nlohmann::json histArr = nlohmann::json::array();
    for (const auto& rh : histCopy) {
        histArr.push_back({
            { "trackPath", rh.trackPath },
            { "oldRating", rh.oldRating },
            { "newRating", rh.newRating },
            { "timestamp", rh.timestamp }
        });
    }

    nlohmann::json achArr = nlohmann::json::array();
    for (const auto& ar : achCopy) {
        achArr.push_back({
            { "id", ar.id },
            { "unlockedAt", ar.unlockedAt }
        });
    }

    nlohmann::json libHistArr = nlohmann::json::array();
    for (const auto& lh : libHistCopy) {
        libHistArr.push_back({
            { "action", lh.action },
            { "trackPath", lh.trackPath },
            { "canonicalKey", lh.canonicalKey },
            { "title", lh.title },
            { "artist", lh.artist },
            { "album", lh.album },
            { "timestamp", lh.timestamp }
        });
    }

    nlohmann::json archArr = nlohmann::json::array();
    for (const auto& kv : archCopy) {
        const auto& a = kv.second;
        archArr.push_back({
            { "canonicalKey", a.canonicalKey },
            { "title", a.title },
            { "artist", a.artist },
            { "album", a.album },
            { "rating", a.rating },
            { "isSkipped", a.isSkipped },
            { "lastPlayedTimestamp", a.lastPlayedTimestamp }
        });
    }

    nlohmann::json root = {
        { "version", 5 },
        { "events", std::move(arr) },
        { "ratingHistory", std::move(histArr) },
        { "achievements", std::move(achArr) },
        { "libraryHistory", std::move(libHistArr) },
        { "archivedTrackStats", std::move(archArr) }
    };

    const std::string dumped = root.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    std::lock_guard<std::mutex> ioLock(fileWriteMutex_);
    const std::wstring tmpPath = statsPathWide_ + L".tmp";
    FILE* f = _wfopen(tmpPath.c_str(), L"wb");
    if (!f) {
        // Direct write fallback if temp file cannot be opened
        FILE* fDirect = _wfopen(statsPathWide_.c_str(), L"wb");
        if (!fDirect) return;
        if (!dumped.empty()) {
            std::fwrite(dumped.data(), 1, dumped.size(), fDirect);
        }
        std::fflush(fDirect);
        std::fclose(fDirect);
        return;
    }
    bool writeOk = true;
    if (!dumped.empty()) {
        const size_t written = std::fwrite(dumped.data(), 1, dumped.size(), f);
        writeOk = (written == dumped.size());
    }
    if (std::fflush(f) != 0 || std::ferror(f) != 0) {
        writeOk = false;
    }
    std::fclose(f);
    if (!writeOk) {
        return;
    }
    if (!MoveFileExW(tmpPath.c_str(), statsPathWide_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        Sleep(10);
        if (!MoveFileExW(tmpPath.c_str(), statsPathWide_.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            FILE* fDirect = _wfopen(statsPathWide_.c_str(), L"wb");
            if (fDirect) {
                if (!dumped.empty()) {
                    std::fwrite(dumped.data(), 1, dumped.size(), fDirect);
                }
                std::fflush(fDirect);
                std::fclose(fDirect);
            }
        }
    }
}

void Library::RecordListenEvent(const TrackItem& track, int64_t unixTimestampSec, double actualListenedSeconds) {
    ListenEvent ev;
    ev.trackPath = track.filePath;
    ev.title = TextUtil::Trim(track.title);
    ev.artist = TextUtil::NormalizeArtist(track.artist);
    ev.album = TextUtil::NormalizeAlbum(track.album);
    std::string resolvedGenre = TextUtil::Trim(track.genre);
    if (!track.filePath.empty()) {
        std::lock_guard<std::mutex> lock(dataMutex_);
        const std::string normTarget = TextUtil::NormalizePathForCompare(track.filePath);
        for (const auto& t : tracks_) {
            if (TextUtil::NormalizePathForCompare(t.filePath) == normTarget) {
                if (!t.genre.empty()) {
                    resolvedGenre = TextUtil::Trim(t.genre);
                }
                break;
            }
        }
    }

    if (resolvedGenre.empty() && !track.filePath.empty()) {
        const std::wstring wpath = TextUtil::Utf8ToWide(track.filePath);
        if (!wpath.empty()) {
            TagLib::FileRef ref(TagLib::FileName(wpath.c_str()), false);
            if (!ref.isNull() && ref.tag()) {
                const std::string probed = TextUtil::Trim(CleanId3Genre(ref.tag()->genre().to8Bit(true)));
                if (!probed.empty()) {
                    resolvedGenre = probed;
                    bool updatedIndex = false;
                    {
                        std::lock_guard<std::mutex> lock(dataMutex_);
                        const std::string normTarget = TextUtil::NormalizePathForCompare(track.filePath);
                        for (auto& t : tracks_) {
                            if (TextUtil::NormalizePathForCompare(t.filePath) == normTarget) {
                                t.genre = resolvedGenre;
                                PopulateDerivedFields(t);
                                updatedIndex = true;
                                break;
                            }
                        }
                    }
                    if (updatedIndex) {
                        version_.fetch_add(1);
                        SaveIndex();
                    }
                }
            }
        }
    }

    ev.genre = resolvedGenre;
    ev.year = track.year;
    ev.durationSeconds = track.durationSeconds;
    const double clampedActual = (actualListenedSeconds > 0.0)
        ? ((track.durationSeconds > 0.0) ? std::min(actualListenedSeconds, track.durationSeconds) : actualListenedSeconds)
        : track.durationSeconds;
    ev.actualListenedSeconds = std::max(0.0, clampedActual);
    ev.isSoundtrack = IsSoundtrackGenre(ev.genre);
    ev.timestamp = (unixTimestampSec > 0) ? unixTimestampSec : CurrentUnixSeconds();

    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        listenEvents_.push_back(std::move(ev));
        // Keep up to 25000 recent events to keep stats.json fast forever
        if (listenEvents_.size() > 25000) {
            listenEvents_.erase(listenEvents_.begin(), listenEvents_.begin() + static_cast<ptrdiff_t>(listenEvents_.size() - 25000));
        }
    }
    statsVersion_.fetch_add(1);
    ScheduleSaveStats(1500);
}

void Library::GetListenEventsSnapshot(std::vector<ListenEvent>& out) const {
    std::lock_guard<std::mutex> lock(statsMutex_);
    out = listenEvents_;
}

void Library::GetRatingHistorySnapshot(std::vector<RatingChangeEntry>& out) const {
    std::lock_guard<std::mutex> lock(statsMutex_);
    out = ratingHistory_;
}

bool Library::RemoveRatingHistoryEntry(const std::string& trackPath, int64_t timestamp, int oldRating, int newRating) {
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        for (auto it = ratingHistory_.begin(); it != ratingHistory_.end(); ++it) {
            if (it->trackPath == trackPath &&
                it->timestamp == timestamp &&
                it->oldRating == oldRating &&
                it->newRating == newRating) {
                ratingHistory_.erase(it);
                removed = true;
                break;
            }
        }
    }
    if (removed) {
        statsVersion_.fetch_add(1);
        SaveStats();
    }
    return removed;
}

void Library::GetAchievementsSnapshot(std::vector<AchievementRecord>& out) const {
    std::lock_guard<std::mutex> lock(statsMutex_);
    out = achievements_;
}

bool Library::RecordAchievementUnlocked(const std::string& id, int64_t unixTimestampSec) {
    if (id.empty()) return false;
    bool added = false;
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        bool exists = false;
        for (const auto& a : achievements_) {
            if (a.id == id) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            AchievementRecord rec;
            rec.id = id;
            rec.unlockedAt = (unixTimestampSec > 0) ? unixTimestampSec : CurrentUnixSeconds();
            achievements_.push_back(std::move(rec));
            added = true;
        }
    }
    if (added) {
        statsVersion_.fetch_add(1);
        SaveStats();
    }
    return added;
}


void Library::GetLibraryHistorySnapshot(std::vector<LibraryHistoryEvent>& out) const {
    std::lock_guard<std::mutex> lock(statsMutex_);
    out = libraryHistory_;
}

void Library::RecordLibraryHistoryEvent(const std::string& action, const TrackItem& track, int64_t unixTimestampSec) {
    if (action != "added" && action != "removed") return;
    LibraryHistoryEvent ev;
    ev.action = action;
    ev.trackPath = track.filePath;
    ev.canonicalKey = TextUtil::MakeCanonicalTrackKey(track.artist, track.title, track.album);
    ev.title = track.title;
    ev.artist = track.artist;
    ev.album = track.album;
    ev.timestamp = (unixTimestampSec > 0) ? unixTimestampSec : CurrentUnixSeconds();
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        libraryHistory_.push_back(std::move(ev));
    }
    statsVersion_.fetch_add(1);
    SaveStats();
}

void Library::ResetStatistics() {
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        settings_.completedYearReviews.clear();
        for (auto& t : tracks_) {
            t.lastPlayedTimestamp = 0;
        }
    }
    {
        std::lock_guard<std::mutex> slock(statsMutex_);
        listenEvents_.clear();
        ratingHistory_.clear();
        achievements_.clear();
        libraryHistory_.clear();
        archivedTrackStats_.clear();
    }
    statsVersion_.fetch_add(1);
    version_.fetch_add(1);
    SaveStats();
    SaveIndex();
}

