#include "DirectCutPage.h"

#include "AudioEngine.h"
#include "Library.h"

#include <commdlg.h>
#include <imgui.h>
#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

constexpr ImVec4 ColBgCanvas    = ImVec4(0.055f, 0.075f, 0.118f, 1.00f); // #0E131E
constexpr ImVec4 ColBgRuler     = ImVec4(0.067f, 0.094f, 0.145f, 1.00f); // #111825
constexpr ImVec4 ColBgCard      = ImVec4(0.102f, 0.145f, 0.216f, 1.00f); // #1A2537
constexpr ImVec4 ColBgBtn       = ImVec4(0.133f, 0.173f, 0.243f, 1.00f); // #222C3E
constexpr ImVec4 ColBgBtnHover  = ImVec4(0.184f, 0.235f, 0.329f, 1.00f); // #2F3C54
constexpr ImVec4 ColBorder      = ImVec4(0.173f, 0.235f, 0.337f, 1.00f); // #2C3C56
constexpr ImVec4 ColBlue        = ImVec4(0.145f, 0.514f, 0.965f, 1.00f); // #2583F6
constexpr ImVec4 ColBlueHover   = ImVec4(0.243f, 0.588f, 0.992f, 1.00f); // #3E96FD
constexpr ImVec4 ColAmber       = ImVec4(0.961f, 0.659f, 0.133f, 1.00f); // #F5A822
constexpr ImVec4 ColAmberBg     = ImVec4(0.235f, 0.180f, 0.078f, 0.92f);
constexpr ImVec4 ColAmberBgHov  = ImVec4(0.325f, 0.243f, 0.102f, 0.96f);
constexpr ImVec4 ColGreen       = ImVec4(0.165f, 0.780f, 0.443f, 1.00f);
constexpr ImVec4 ColRed         = ImVec4(0.937f, 0.267f, 0.267f, 1.00f);
constexpr ImVec4 ColTextPrimary = ImVec4(0.945f, 0.961f, 0.980f, 1.00f);
constexpr ImVec4 ColTextSecond  = ImVec4(0.612f, 0.686f, 0.784f, 1.00f);
constexpr ImVec4 ColTextMuted   = ImVec4(0.412f, 0.490f, 0.596f, 1.00f);

inline ImU32 U32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

std::string FormatSecComma(double sec) {
    if (!std::isfinite(sec) || sec < 0.0) sec = 0.0;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.3f s", sec);
    for (char* p = buf; *p; ++p) {
        if (*p == '.') *p = ',';
    }
    return buf;
}

std::string FormatSecShort(double sec) {
    if (!std::isfinite(sec) || sec < 0.0) sec = 0.0;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.2f", sec);
    return buf;
}

std::string FormatRulerTime(double sec) {
    if (!std::isfinite(sec) || sec < 0.0) sec = 0.0;
    const long long total = static_cast<long long>(std::floor(sec));
    const long long mins = total / 60;
    const long long secs = total % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld:%02lld", mins, secs);
    return buf;
}

std::string ExtractFileNameUtf8(const std::string& utf8Path) {
    const size_t pos = utf8Path.find_last_of("\\/");
    if (pos == std::string::npos) return utf8Path;
    return utf8Path.substr(pos + 1);
}

bool IsMp3FilePath(const std::string& utf8Path) {
    std::string lower = TextUtil::ToLowerUtf8(utf8Path);
    return lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".mp3") == 0;
}

uint32_t ReadBitsMSB(const uint8_t* data, size_t dataLen, size_t bitPos, int bitCount) {
    if (bitCount <= 0 || bitCount > 32) return 0;
    uint32_t value = 0;
    for (int i = 0; i < bitCount; ++i) {
        const size_t bIdx = (bitPos + static_cast<size_t>(i)) >> 3;
        if (bIdx >= dataLen) return value << (bitCount - i);
        const int shift = 7 - static_cast<int>((bitPos + static_cast<size_t>(i)) & 7);
        value = (value << 1) | ((data[bIdx] >> shift) & 1U);
    }
    return value;
}

void WriteBitsMSB(uint8_t* data, size_t dataLen, size_t bitPos, int bitCount, uint32_t value) {
    if (bitCount <= 0 || bitCount > 32) return;
    for (int i = 0; i < bitCount; ++i) {
        const size_t bIdx = (bitPos + static_cast<size_t>(i)) >> 3;
        if (bIdx >= dataLen) return;
        const int shift = 7 - static_cast<int>((bitPos + static_cast<size_t>(i)) & 7);
        const uint32_t bit = (value >> (bitCount - 1 - i)) & 1U;
        if (bit) {
            data[bIdx] |= static_cast<uint8_t>(1U << shift);
        } else {
            data[bIdx] &= static_cast<uint8_t>(~(1U << shift));
        }
    }
}

uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void WriteBE32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFU);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFU);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    p[3] = static_cast<uint8_t>(v & 0xFFU);
}

struct ParsedHeader {
    bool valid = false;
    int mpegVersion = 0; // 3=MPEG1, 2=MPEG2, 0=MPEG2.5
    int layer = 0;       // 1=Layer III
    bool protection = false;
    int bitrateKbps = 0;
    int sampleRate = 0;
    int padding = 0;
    int channelMode = 0;
    int channels = 2;
    int samplesPerFrame = 1152;
    size_t frameSize = 0;
    size_t sideInfoSize = 0;
};

ParsedHeader DecodeMp3Header(const uint8_t* p) {
    ParsedHeader h;
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return h;

    const int ver = (p[1] >> 3) & 0x03;
    const int layer = (p[1] >> 1) & 0x03;
    if (ver == 1 || layer != 1) return h; // Require valid MPEG1/2/2.5 Layer III

    const bool hasCrc = ((p[1] & 0x01) == 0);
    const int brIdx = (p[2] >> 4) & 0x0F;
    const int srIdx = (p[2] >> 2) & 0x03;
    const int pad = (p[2] >> 1) & 0x01;
    const int chMode = (p[3] >> 6) & 0x03;

    if (brIdx == 0 || brIdx == 15 || srIdx == 3) return h;

    static constexpr int kBrMpeg1L3[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
    static constexpr int kBrMpeg2L3[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
    static constexpr int kSrMpeg1[4] = { 44100, 48000, 32000, 0 };
    static constexpr int kSrMpeg2[4] = { 22050, 24000, 16000, 0 };
    static constexpr int kSrMpeg25[4] = { 11025, 12000, 8000, 0 };

    const int br = (ver == 3) ? kBrMpeg1L3[brIdx] : kBrMpeg2L3[brIdx];
    const int sr = (ver == 3) ? kSrMpeg1[srIdx] : ((ver == 2) ? kSrMpeg2[srIdx] : kSrMpeg25[srIdx]);
    if (br <= 0 || sr <= 0) return h;

    const int channels = (chMode == 3) ? 1 : 2;
    const int samples = (ver == 3) ? 1152 : 576;
    const size_t frameSize = (ver == 3)
        ? static_cast<size_t>((144 * br * 1000) / sr + pad)
        : static_cast<size_t>((72 * br * 1000) / sr + pad);

    if (frameSize < 24 || frameSize > 2048) return h;

    h.valid = true;
    h.mpegVersion = ver;
    h.layer = layer;
    h.protection = hasCrc;
    h.bitrateKbps = br;
    h.sampleRate = sr;
    h.padding = pad;
    h.channelMode = chMode;
    h.channels = channels;
    h.samplesPerFrame = samples;
    h.frameSize = frameSize;
    if (ver == 3) {
        h.sideInfoSize = (channels == 1) ? 17 : 32;
    } else {
        h.sideInfoSize = (channels == 1) ? 9 : 17;
    }
    return h;
}

size_t FindId3v2End(const std::vector<uint8_t>& buf) {
    if (buf.size() < 10) return 0;
    if (buf[0] == 'I' && buf[1] == 'D' && buf[2] == '3') {
        const size_t tagSize =
            (static_cast<size_t>(buf[6] & 0x7F) << 21) |
            (static_cast<size_t>(buf[7] & 0x7F) << 14) |
            (static_cast<size_t>(buf[8] & 0x7F) << 7) |
            static_cast<size_t>(buf[9] & 0x7F);
        const bool hasFooter = (buf[5] & 0x10) != 0;
        const size_t total = 10 + tagSize + (hasFooter ? 10 : 0);
        return (total <= buf.size()) ? total : 0;
    }
    return 0;
}

size_t FindTailTagStart(const std::vector<uint8_t>& buf, size_t minOffset) {
    size_t tail = buf.size();
    if (tail >= minOffset + 128 &&
        buf[tail - 128] == 'T' && buf[tail - 127] == 'A' && buf[tail - 126] == 'G') {
        tail -= 128;
    }
    // Check APEv2 footer right before ID3v1 (or EOF)
    if (tail >= minOffset + 32) {
        const uint8_t* f = buf.data() + tail - 32;
        if (std::memcmp(f, "APETAGEX", 8) == 0) {
            const uint32_t ver = static_cast<uint32_t>(f[8]) |
                (static_cast<uint32_t>(f[9]) << 8) |
                (static_cast<uint32_t>(f[10]) << 16) |
                (static_cast<uint32_t>(f[11]) << 24);
            const uint32_t size = static_cast<uint32_t>(f[12]) |
                (static_cast<uint32_t>(f[13]) << 8) |
                (static_cast<uint32_t>(f[14]) << 16) |
                (static_cast<uint32_t>(f[15]) << 24);
            if ((ver == 2000 || ver == 1000) && size >= 32 && tail >= minOffset + size) {
                size_t apeStart = tail - size;
                if (apeStart >= minOffset + 32 && std::memcmp(buf.data() + apeStart - 32, "APETAGEX", 8) == 0) {
                    apeStart -= 32;
                }
                tail = apeStart;
            }
        }
    }
    return tail;
}

bool DetectXingFrame(const uint8_t* frameData, size_t frameLen, const ParsedHeader& h, size_t& outTagOffset) {
    const size_t xingOff = 4 + (h.protection ? 2 : 0) + h.sideInfoSize;
    if (xingOff + 16 <= frameLen) {
        if (std::memcmp(frameData + xingOff, "Xing", 4) == 0 ||
            std::memcmp(frameData + xingOff, "Info", 4) == 0) {
            outTagOffset = xingOff;
            return true;
        }
    }
    return false;
}

// Reads exact global_gain bit offsets inside an MPEG Layer III frame's side information
void ExtractGlobalGainFields(
    const uint8_t* frameData,
    size_t frameLen,
    const ParsedHeader& h,
    size_t sideOff,
    int& outCount,
    uint32_t outBitOffsets[4],
    float& outAvgGain) {
    outCount = 0;
    outAvgGain = 0.0f;
    if (sideOff + h.sideInfoSize > frameLen) return;

    const uint8_t* side = frameData + sideOff;
    const size_t sideLen = h.sideInfoSize;
    size_t bit = 0;

    if (h.mpegVersion == 3) {
        // MPEG1: main_data_begin (9) + private_bits (5 mono / 3 stereo) + scfsi (4*ch)
        bit = 9 + ((h.channels == 1) ? 5 : 3) + static_cast<size_t>(h.channels) * 4;
        // 2 granules per frame, each channel has: part2_3_length(12), big_values(9), global_gain(8), ...
        const size_t granuleBits = (h.channels == 1) ? 59 : 59;
        for (int gr = 0; gr < 2; ++gr) {
            for (int ch = 0; ch < h.channels; ++ch) {
                const size_t gainBit = bit + 21;
                if ((gainBit + 8) <= sideLen * 8 && outCount < 4) {
                    const uint32_t gg = ReadBitsMSB(side, sideLen, gainBit, 8);
                    outBitOffsets[outCount++] = static_cast<uint32_t>(gainBit);
                    outAvgGain += static_cast<float>(gg);
                }
                bit += granuleBits;
            }
        }
    } else {
        // MPEG2 / 2.5: 1 granule per frame, main_data_begin(8) + private_bits(1 mono / 2 stereo)
        bit = 8 + ((h.channels == 1) ? 1 : 2);
        const size_t granuleBits = 63;
        for (int ch = 0; ch < h.channels; ++ch) {
            const size_t gainBit = bit + 21;
            if ((gainBit + 8) <= sideLen * 8 && outCount < 4) {
                const uint32_t gg = ReadBitsMSB(side, sideLen, gainBit, 8);
                outBitOffsets[outCount++] = static_cast<uint32_t>(gainBit);
                outAvgGain += static_cast<float>(gg);
            }
            bit += granuleBits;
        }
    }

    if (outCount > 0) {
        outAvgGain /= static_cast<float>(outCount);
    }
}

void UpdateXingHeaderCounts(uint8_t* frameData, size_t frameLen, const ParsedHeader& h, uint32_t audioFrames, uint32_t totalAudioBytes) {
    size_t xingOff = 0;
    if (!DetectXingFrame(frameData, frameLen, h, xingOff)) return;
    if (xingOff + 8 > frameLen) return;
    const uint32_t flags = ReadBE32(frameData + xingOff + 4);
    size_t cursor = xingOff + 8;
    if (flags & 0x0001U) {
        if (cursor + 4 <= frameLen) WriteBE32(frameData + cursor, audioFrames);
        cursor += 4;
    }
    if (flags & 0x0002U) {
        if (cursor + 4 <= frameLen) WriteBE32(frameData + cursor, totalAudioBytes);
        cursor += 4;
    }
    if (flags & 0x0004U) {
        // Keep TOC table linearly valid for clean seeking
        if (cursor + 100 <= frameLen) {
            for (int i = 0; i < 100; ++i) {
                frameData[cursor + static_cast<size_t>(i)] = static_cast<uint8_t>((i * 255) / 99);
            }
        }
    }
}

void ScaleFrameGlobalGain(uint8_t* frameData, size_t frameLen, size_t sideOff, size_t sideLen, int count, const uint32_t offsets[4], float scale) {
    if (count <= 0 || sideOff + sideLen > frameLen) return;
    uint8_t* side = frameData + sideOff;
    // In MPEG Layer III, each step of global_gain is 1.5 dB. Convert linear scale -> step delta.
    const float dbDelta = (scale <= 0.001f) ? -60.0f : (20.0f * std::log10(std::clamp(scale, 0.001f, 1.0f)));
    const int stepDelta = static_cast<int>(std::lround(dbDelta / 1.5f));
    if (stepDelta == 0) return;
    for (int i = 0; i < count; ++i) {
        const uint32_t gg = ReadBitsMSB(side, sideLen, offsets[i], 8);
        const int nextGg = std::clamp(static_cast<int>(gg) + stepDelta, 0, 255);
        WriteBitsMSB(side, sideLen, offsets[i], 8, static_cast<uint32_t>(nextGg));
    }
}

} // namespace

DirectCutPage::DirectCutPage() = default;

DirectCutPage::~DirectCutPage() {
    JoinLoader();
}

void DirectCutPage::JoinLoader() {
    if (loadThread_.joinable()) {
        loadThread_.join();
    }
}

void DirectCutPage::ClearBuffers() {
    loadGeneration_.fetch_add(1);
    JoinLoader();
    loading_.store(false);
    loadReady_.store(false);
    doc_ = {};
    loadedPath_.clear();
    lastAutoSyncedTrackPath_.clear();
    detectedSilence_.clear();
    silenceTrimActive_ = false;
    lastSilenceCount_ = 0;
    lastSilenceRemovedSec_ = 0.0;
    ringtoneMode_ = false;
    ringtoneStartSec_ = 0.0;
    hasSelection_ = false;
    selBeginSec_ = 0.0;
    selEndSec_ = 0.0;
    isDraggingSelection_ = false;
    playheadSec_ = 0.0;
    previewStopSec_ = -1.0;
    previewActive_ = false;
    zoomFactor_ = 1.0f;
    scrollFrac_ = 0.0f;
    saveModalOpen_ = false;
    saveModalOpenRequested_ = false;
    statusMessage_.clear();
}

void DirectCutPage::LoadFile(const std::string& utf8Path, const std::string& displayName) {
    if (utf8Path.empty()) return;
    StartAsyncLoad(utf8Path, displayName.empty() ? ExtractFileNameUtf8(utf8Path) : displayName);
}

void DirectCutPage::SyncCurrentTrackIfEmpty(const std::string& currentTrackPath, const std::string& displayName) {
    if (currentTrackPath.empty()) return;
    const std::string normCur = TextUtil::NormalizePathForCompare(currentTrackPath);
    if (loadedPath_.empty() && !loading_.load() && normCur != lastAutoSyncedTrackPath_) {
        lastAutoSyncedTrackPath_ = normCur;
        StartAsyncLoad(currentTrackPath, displayName);
    }
}

void DirectCutPage::StartAsyncLoad(const std::string& utf8Path, const std::string& displayName) {
    const uint64_t gen = loadGeneration_.fetch_add(1) + 1;
    JoinLoader();
    loading_.store(true);
    loadReady_.store(false);
    loadedPath_ = utf8Path;
    statusMessage_.clear();
    statusIsError_ = false;

    loadThread_ = std::thread([this, utf8Path, displayName, gen]() {
        Mp3Document parsed = ParseMp3FileWorker(utf8Path, displayName);
        if (loadGeneration_.load() != gen) {
            loading_.store(false);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(loadMutex_);
            pendingDoc_ = std::move(parsed);
            pendingGen_ = gen;
        }
        loadReady_.store(true);
        loading_.store(false);
    });
}

void DirectCutPage::PollAsyncLoad() {
    if (!loadReady_.exchange(false)) return;
    Mp3Document incoming;
    uint64_t incomingGen = 0;
    {
        std::lock_guard<std::mutex> lock(loadMutex_);
        incoming = std::move(pendingDoc_);
        incomingGen = pendingGen_;
    }
    if (incomingGen != loadGeneration_.load()) return;

    doc_ = std::move(incoming);
    detectedSilence_.clear();
    silenceTrimActive_ = false;
    lastSilenceCount_ = 0;
    lastSilenceRemovedSec_ = 0.0;
    hasSelection_ = false;
    selBeginSec_ = 0.0;
    selEndSec_ = doc_.totalDuration;
    playheadSec_ = 0.0;
    previewStopSec_ = -1.0;
    previewActive_ = false;
    ringtoneMode_ = false;
    ringtoneStartSec_ = 0.0;
    zoomFactor_ = 1.0f;
    scrollFrac_ = 0.0f;
    saveModalOpen_ = false;
    saveModalOpenRequested_ = false;

    if (autoSilenceAfterLoad_) {
        autoSilenceAfterLoad_ = false;
        if (doc_.validMp3) {
            ringtoneMode_ = false;
            for (auto& f : doc_.frames) f.markedCut = false;
            ApplySilenceDetection();
            if (lastSilenceCount_ > 0) {
                statusMessage_ = u8"Тишина < -42 дБ найдена: " + std::to_string(lastSilenceCount_) +
                    u8" уч. (всего -" + FormatSecShort(lastSilenceRemovedSec_) + u8" с).";
                statusIsError_ = false;
                pendingSilenceSaveModal_ = true;
            } else {
                statusMessage_ = u8"Участков тишины ниже -42 дБ (>= 0.3 с) не обнаружено.";
                statusIsError_ = false;
            }
            statusTimer_ = 5.0f;
        } else if (!doc_.errorText.empty()) {
            statusMessage_ = doc_.errorText;
            statusIsError_ = true;
            statusTimer_ = 4.5f;
        }
    }
}

DirectCutPage::Mp3Document DirectCutPage::ParseMp3FileWorker(const std::string& utf8Path, const std::string& displayName) {
    Mp3Document doc;
    doc.filePath = utf8Path;
    doc.displayName = displayName;

    if (!IsMp3FilePath(utf8Path)) {
        doc.errorText = u8"DirectCut работает напрямую с MP3 без перекодирования. Выберите файл .mp3.";
        return doc;
    }

    const std::wstring widePath = TextUtil::Utf8ToWide(utf8Path);
    if (widePath.empty()) {
        doc.errorText = u8"Не удалось распознать путь к файлу.";
        return doc;
    }

    FILE* f = _wfopen(widePath.c_str(), L"rb");
    if (!f) {
        doc.errorText = u8"Не удалось открыть MP3 файл для чтения.";
        return doc;
    }
    _fseeki64(f, 0, SEEK_END);
    const int64_t fileLen = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    if (fileLen <= 128 || fileLen > 512LL * 1024LL * 1024LL) {
        std::fclose(f);
        doc.errorText = u8"Некорректный или слишком большой размер файла.";
        return doc;
    }
    doc.rawBytes.resize(static_cast<size_t>(fileLen));
    const size_t readBytes = std::fread(doc.rawBytes.data(), 1, doc.rawBytes.size(), f);
    std::fclose(f);
    if (readBytes != doc.rawBytes.size()) {
        doc.errorText = u8"Ошибка чтения данных файла.";
        return doc;
    }

    doc.id3v2End = FindId3v2End(doc.rawBytes);
    doc.tailStart = FindTailTagStart(doc.rawBytes, doc.id3v2End);

    // Find first synchronized sequence of 3 consecutive valid MPEG Layer III frames
    size_t pos = doc.id3v2End;
    size_t syncedPos = doc.tailStart;
    while (pos + 4 < doc.tailStart) {
        const ParsedHeader h1 = DecodeMp3Header(doc.rawBytes.data() + pos);
        if (h1.valid && pos + h1.frameSize + 4 <= doc.tailStart) {
            const ParsedHeader h2 = DecodeMp3Header(doc.rawBytes.data() + pos + h1.frameSize);
            if (h2.valid && pos + h1.frameSize + h2.frameSize + 4 <= doc.tailStart) {
                const ParsedHeader h3 = DecodeMp3Header(doc.rawBytes.data() + pos + h1.frameSize + h2.frameSize);
                if (h3.valid) {
                    syncedPos = pos;
                    break;
                }
            }
        }
        ++pos;
    }

    if (syncedPos >= doc.tailStart) {
        doc.errorText = u8"В файле не найдены корректные MPEG Layer III фреймы.";
        return doc;
    }

    doc.frames.reserve((doc.tailStart - syncedPos) / 417 + 64);
    double curTime = 0.0;
    size_t cursor = syncedPos;
    while (cursor + 4 <= doc.tailStart) {
        const ParsedHeader h = DecodeMp3Header(doc.rawBytes.data() + cursor);
        if (!h.valid || cursor + h.frameSize > doc.tailStart) {
            // Re-sync forward carefully
            ++cursor;
            continue;
        }

        Mp3FrameInfo info;
        info.offset = cursor;
        info.size = h.frameSize;
        info.sampleRate = h.sampleRate;
        info.samplesPerFrame = h.samplesPerFrame;
        info.bitrateKbps = h.bitrateKbps;
        info.channels = h.channels;
        info.mpegVersion = h.mpegVersion;
        info.sideInfoOffset = 4 + (h.protection ? 2 : 0);

        size_t xingOff = 0;
        if (doc.frames.empty() && DetectXingFrame(doc.rawBytes.data() + cursor, h.frameSize, h, xingOff)) {
            info.isXingHeader = true;
            info.startSec = 0.0;
            info.endSec = 0.0;
            doc.hasXingFrame = true;
            doc.xingFrameIndex = doc.frames.size();
        } else {
            const double frameDur = static_cast<double>(h.samplesPerFrame) / static_cast<double>(h.sampleRate);
            info.startSec = curTime;
            curTime += frameDur;
            info.endSec = curTime;

            float avgGain = 0.0f;
            ExtractGlobalGainFields(
                doc.rawBytes.data() + cursor,
                h.frameSize,
                h,
                info.sideInfoOffset,
                info.gainFieldCount,
                info.gainBitOffsets,
                avgGain);

            // Combine global_gain (quantizer loudness scale) with payload byte density for accurate envelope
            const size_t payloadStart = std::min(h.frameSize, info.sideInfoOffset + h.sideInfoSize);
            double byteEnergy = 0.0;
            const size_t pLen = (h.frameSize > payloadStart) ? (h.frameSize - payloadStart) : 0;
            if (pLen > 0) {
                size_t nonZero = 0;
                for (size_t k = payloadStart; k < h.frameSize; k += 2) {
                    if (doc.rawBytes[cursor + k] != 0 && doc.rawBytes[cursor + k] != 0xFF) {
                        ++nonZero;
                    }
                }
                byteEnergy = static_cast<double>(nonZero) / static_cast<double>((pLen + 1) / 2);
            }
            const float gainNorm = std::clamp((avgGain - 60.0f) / 150.0f, 0.0f, 1.0f);
            info.energy = std::clamp(gainNorm * 0.78f + static_cast<float>(byteEnergy) * 0.22f, 0.0f, 1.0f);

            if (doc.primarySampleRate <= 0 || doc.frames.size() <= 1) {
                doc.primarySampleRate = h.sampleRate;
                doc.primaryChannels = h.channels;
            }
        }

        doc.frames.push_back(info);
        cursor += h.frameSize;
    }

    doc.totalDuration = curTime;
    doc.validMp3 = (doc.frames.size() > 8 && doc.totalDuration > 0.2);
    if (!doc.validMp3) {
        doc.errorText = u8"Недостаточно аудиоданных MP3 для редактирования.";
        return doc;
    }

    // Real per-frame amplitude & RMS (dBFS) analysis on background thread via miniaudio decoder.
    // Saving remains 100% lossless raw MP3 frame byte copying with zero re-encoding.
    {
        ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 0, 0);
        ma_decoder decoder{};
        if (ma_decoder_init_file_w(widePath.c_str(), &cfg, &decoder) == MA_SUCCESS) {
            const ma_uint32 ch = std::max<ma_uint32>(1u, decoder.outputChannels);
            const ma_uint32 sr = std::max<ma_uint32>(8000u, decoder.outputSampleRate);
            const size_t nFrames = doc.frames.size();
            std::vector<double> sumSq(nFrames, 0.0);
            std::vector<uint64_t> sampCount(nFrames, 0);
            std::vector<float> peakAbs(nFrames, 0.0f);

            constexpr ma_uint64 kChunkFrames = 4096;
            std::vector<float> pcm(static_cast<size_t>(kChunkFrames) * ch, 0.0f);
            size_t fIdx = 0;
            uint64_t totalRead = 0;
            for (;;) {
                ma_uint64 framesRead = 0;
                const ma_result r = ma_decoder_read_pcm_frames(&decoder, pcm.data(), kChunkFrames, &framesRead);
                if (framesRead == 0) {
                    break;
                }
                for (ma_uint64 s = 0; s < framesRead; ++s) {
                    const double tSec = static_cast<double>(totalRead + s) / static_cast<double>(sr);
                    while (fIdx + 1 < nFrames && (doc.frames[fIdx].isXingHeader || doc.frames[fIdx].endSec <= tSec)) {
                        ++fIdx;
                    }
                    if (fIdx < nFrames && !doc.frames[fIdx].isXingHeader) {
                        double frameSq = 0.0;
                        float framePeak = 0.0f;
                        const size_t base = static_cast<size_t>(s) * ch;
                        for (ma_uint32 c = 0; c < ch; ++c) {
                            const float v = pcm[base + c];
                            frameSq += static_cast<double>(v) * static_cast<double>(v);
                            const float av = std::fabs(v);
                            if (av > framePeak) framePeak = av;
                        }
                        sumSq[fIdx] += frameSq;
                        sampCount[fIdx] += ch;
                        if (framePeak > peakAbs[fIdx]) peakAbs[fIdx] = framePeak;
                    }
                }
                totalRead += framesRead;
                if (r != MA_SUCCESS) {
                    break;
                }
            }
            ma_decoder_uninit(&decoder);

            if (totalRead > 0) {
                for (size_t i = 0; i < nFrames; ++i) {
                    if (doc.frames[i].isXingHeader) {
                        doc.frames[i].energy = 0.0f;
                        doc.frames[i].rmsDb = 0.0f;
                        doc.frames[i].peakDb = 0.0f;
                        doc.frames[i].hasPcm = false;
                        continue;
                    }
                    if (sampCount[i] > 0) {
                        const float rms = static_cast<float>(std::sqrt(sumSq[i] / static_cast<double>(sampCount[i])));
                        doc.frames[i].rmsDb = (rms > 1e-6f) ? (20.0f * std::log10(rms)) : -120.0f;
                        doc.frames[i].peakDb = (peakAbs[i] > 1e-6f) ? (20.0f * std::log10(peakAbs[i])) : -120.0f;
                        doc.frames[i].energy = std::clamp(peakAbs[i], 0.0f, 1.0f);
                        doc.frames[i].hasPcm = true;
                    } else {
                        // Never mark frames without decoded PCM samples as silence
                        doc.frames[i].rmsDb = 0.0f;
                        doc.frames[i].peakDb = 0.0f;
                        doc.frames[i].hasPcm = false;
                    }
                }
                doc.hasPcmAnalysis = true;
            }
        }
    }

    AnalyzeWaveformAndSilence(doc);
    return doc;
}

void DirectCutPage::AnalyzeWaveformAndSilence(Mp3Document& doc) {
    // Normalize waveform envelope gently so quiet and loud masters read clearly
    float maxPeak = 0.01f;
    for (const auto& f : doc.frames) {
        if (!f.isXingHeader && f.energy > maxPeak) maxPeak = f.energy;
    }
    const float invMax = (maxPeak > 0.05f) ? (1.0f / maxPeak) : 1.0f;

    // Smooth energy over a tiny 3-frame window to eliminate isolated single-frame spikes
    const size_t n = doc.frames.size();
    std::vector<float> smooth(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        if (doc.frames[i].isXingHeader) continue;
        float sum = 0.0f;
        int cnt = 0;
        for (int d = -1; d <= 1; ++d) {
            const ptrdiff_t idx = static_cast<ptrdiff_t>(i) + d;
            if (idx >= 0 && static_cast<size_t>(idx) < n && !doc.frames[static_cast<size_t>(idx)].isXingHeader) {
                sum += doc.frames[static_cast<size_t>(idx)].energy * invMax;
                ++cnt;
            }
        }
        smooth[i] = (cnt > 0) ? (sum / static_cast<float>(cnt)) : 0.0f;
    }

    // Strict true-silence detection:
    // - Only frames with real decoded PCM samples may be marked silent.
    // - Both RMS (< -52.0 dBFS) AND peak (< -40.0 dBFS) must be near digital silence so quiet music,
    //   vocals, acoustic intros, breaths, and reverb tails are NEVER captured.
    constexpr float kSilenceRmsDbThreshold = -52.0f;
    constexpr float kSilencePeakDbThreshold = -40.0f;
    for (size_t i = 0; i < n; ++i) {
        if (doc.frames[i].isXingHeader) {
            doc.frames[i].energy = 0.0f;
            doc.frames[i].isSilent = false;
            continue;
        }
        doc.frames[i].energy = std::clamp(doc.hasPcmAnalysis ? (doc.frames[i].energy * invMax) : smooth[i], 0.0f, 1.0f);
        if (doc.hasPcmAnalysis && doc.frames[i].hasPcm) {
            doc.frames[i].isSilent = (doc.frames[i].rmsDb < kSilenceRmsDbThreshold &&
                                      doc.frames[i].peakDb < kSilencePeakDbThreshold);
        } else {
            doc.frames[i].isSilent = false;
        }
    }

    // Guard against MP3 encoder-delay drift: unmark any frame whose immediate neighbor (+/- 2 frames)
    // contains real sound above the silence floor.
    std::vector<bool> strictSilent(n, false);
    for (size_t i = 0; i < n; ++i) {
        if (!doc.frames[i].isSilent) continue;
        bool neighborHasAudio = false;
        const size_t lo = (i > 2) ? (i - 2) : 0;
        const size_t hi = std::min(n - 1, i + 2);
        for (size_t k = lo; k <= hi; ++k) {
            if (doc.frames[k].isXingHeader) continue;
            if (!doc.frames[k].isSilent) {
                neighborHasAudio = true;
                break;
            }
        }
        strictSilent[i] = !neighborHasAudio;
    }
    for (size_t i = 0; i < n; ++i) {
        doc.frames[i].isSilent = strictSilent[i];
    }

    constexpr size_t kBins = 2048;
    doc.waveformPeaks.assign(kBins, 0.0f);
    const double dur = std::max(0.01, doc.totalDuration);
    for (const auto& f : doc.frames) {
        if (f.isXingHeader) continue;
        const size_t bin = std::min(kBins - 1, static_cast<size_t>((f.startSec / dur) * static_cast<double>(kBins)));
        if (f.energy > doc.waveformPeaks[bin]) {
            doc.waveformPeaks[bin] = f.energy;
        }
    }
}

void DirectCutPage::ApplySilenceDetection() {
    detectedSilence_.clear();
    if (!doc_.validMp3 || !doc_.hasPcmAnalysis) {
        lastSilenceCount_ = 0;
        lastSilenceRemovedSec_ = 0.0;
        silenceTrimActive_ = false;
        return;
    }

    const size_t n = doc_.frames.size();
    // Ultra-strict silence detector: ONLY empty digital silence (RMS < -52 dB AND peak < -40 dB)
    // lasting >= 0.50 s. Keeps 3 safety transition MP3 frames (~78 ms) adjacent to useful audio.
    constexpr double kMinSilenceSec = 0.50;
    constexpr size_t kSafetyGuardFrames = 3;

    size_t i = 0;
    while (i < n) {
        if (doc_.frames[i].isXingHeader || !doc_.frames[i].isSilent) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < n && !doc_.frames[j].isXingHeader && doc_.frames[j].isSilent) {
            ++j;
        }
        const bool isLeading = (i <= (doc_.hasXingFrame ? 1 : 0));
        const bool isTrailing = (j >= n);
        const double runStart = doc_.frames[i].startSec;
        const double runEnd = doc_.frames[j - 1].endSec;
        const double runDur = runEnd - runStart;

        if (runDur >= kMinSilenceSec && j > i) {
            size_t cutStart = i;
            size_t cutEnd = j;
            // Preserve 3 safety frames (~78 ms) at every music boundary so zero audible sound is clipped
            if (!isLeading) cutStart = std::min(cutEnd, cutStart + kSafetyGuardFrames);
            if (!isTrailing && cutEnd > cutStart) {
                cutEnd = (cutEnd > cutStart + kSafetyGuardFrames) ? (cutEnd - kSafetyGuardFrames) : cutStart;
            }

            if (cutEnd > cutStart && cutEnd - cutStart >= 2) {
                SilenceSpan sp;
                sp.startFrame = cutStart;
                sp.endFrame = cutEnd;
                sp.startSec = FrameToTime(sp.startFrame);
                sp.endSec = (sp.endFrame < n) ? doc_.frames[sp.endFrame].startSec : doc_.totalDuration;
                detectedSilence_.push_back(sp);
                for (size_t k = sp.startFrame; k < sp.endFrame && k < n; ++k) {
                    if (!doc_.frames[k].isXingHeader) {
                        doc_.frames[k].markedCut = true;
                    }
                }
            }
        }
        i = j;
    }

    // Refresh waveform peak cache immediately so trimmed zones redraw cleanly in the same frame
    constexpr size_t kBins = 2048;
    doc_.waveformPeaks.assign(kBins, 0.0f);
    const double dur = std::max(0.01, doc_.totalDuration);
    for (const auto& f : doc_.frames) {
        if (f.isXingHeader) continue;
        const size_t bin = std::min(kBins - 1, static_cast<size_t>((f.startSec / dur) * static_cast<double>(kBins)));
        if (f.energy > doc_.waveformPeaks[bin]) {
            doc_.waveformPeaks[bin] = f.energy;
        }
    }

    size_t cutFrames = 0;
    double cutSec = 0.0;
    int spans = 0;
    ComputeKeptStats(cutFrames, cutSec, spans);
    lastSilenceCount_ = static_cast<int>(detectedSilence_.size());
    lastSilenceRemovedSec_ = cutSec;
    silenceTrimActive_ = (lastSilenceCount_ > 0);
}

void DirectCutPage::SnapSelectionToQuietBoundary(size_t& startFrame, size_t& endFrame) const {
    const size_t n = doc_.frames.size();
    if (n == 0) return;
    startFrame = std::min(startFrame, n - 1);
    endFrame = std::min(endFrame, n);
    if (endFrame <= startFrame) return;

    // Look within +/- 6 frames (~150 ms) for the lowest-energy frame (quietest zero-crossing-like boundary)
    auto snapOne = [&](size_t idx) -> size_t {
        const size_t lo = (idx > 6) ? (idx - 6) : (doc_.hasXingFrame ? 1 : 0);
        const size_t hi = std::min(n - 1, idx + 6);
        size_t best = idx;
        float bestEnergy = (idx < n && !doc_.frames[idx].isXingHeader) ? doc_.frames[idx].energy : 1.0f;
        for (size_t k = lo; k <= hi; ++k) {
            if (doc_.frames[k].isXingHeader) continue;
            if (doc_.frames[k].energy < bestEnergy) {
                bestEnergy = doc_.frames[k].energy;
                best = k;
            }
        }
        return best;
    };

    startFrame = snapOne(startFrame);
    endFrame = snapOne(std::min(endFrame, n - 1));
    if (endFrame <= startFrame && endFrame + 1 <= n) {
        endFrame = startFrame + 1;
    }
}

size_t DirectCutPage::TimeToFrame(double sec) const {
    if (doc_.frames.empty()) return 0;
    if (sec <= 0.0) return doc_.hasXingFrame ? std::min<size_t>(1, doc_.frames.size() - 1) : 0;
    for (size_t i = 0; i < doc_.frames.size(); ++i) {
        if (doc_.frames[i].isXingHeader) continue;
        if (doc_.frames[i].endSec >= sec) return i;
    }
    return doc_.frames.size();
}

double DirectCutPage::FrameToTime(size_t frameIdx) const {
    if (doc_.frames.empty()) return 0.0;
    if (frameIdx >= doc_.frames.size()) return doc_.totalDuration;
    return doc_.frames[frameIdx].startSec;
}

double DirectCutPage::GetEffectiveDuration() const {
    if (!doc_.validMp3) return 0.0;
    double removed = 0.0;
    for (const auto& f : doc_.frames) {
        if (!f.isXingHeader && f.markedCut) {
            removed += (f.endSec - f.startSec);
        }
    }
    return std::max(0.0, doc_.totalDuration - removed);
}

void DirectCutPage::ComputeKeptStats(size_t& outCutFrames, double& outCutSec, int& outSilenceSpans) const {
    outCutFrames = 0;
    outCutSec = 0.0;
    outSilenceSpans = static_cast<int>(detectedSilence_.size());
    for (const auto& f : doc_.frames) {
        if (!f.isXingHeader && f.markedCut) {
            ++outCutFrames;
            outCutSec += (f.endSec - f.startSec);
        }
    }
}

bool DirectCutPage::SaveCutMp3(
    const Mp3Document& doc,
    const std::vector<bool>& cutMask,
    size_t keepStartFrame,
    size_t keepEndFrame,
    bool gentleBoundaryTaper,
    const std::wstring& outPathWide,
    std::string& outError) {
    outError.clear();
    if (!doc.validMp3 || doc.rawBytes.empty() || doc.frames.empty()) {
        outError = u8"Нет загруженного MP3 файла для сохранения.";
        return false;
    }

    // Collect kept audio frame indices
    std::vector<size_t> keptIndices;
    keptIndices.reserve(doc.frames.size());
    uint32_t totalAudioBytes = 0;

    for (size_t i = 0; i < doc.frames.size(); ++i) {
        const auto& f = doc.frames[i];
        if (f.isXingHeader) continue;
        if (i < keepStartFrame || i >= keepEndFrame) continue;
        if (i < cutMask.size() && cutMask[i]) continue;
        keptIndices.push_back(i);
        totalAudioBytes += static_cast<uint32_t>(f.size);
    }

    if (keptIndices.empty()) {
        outError = u8"Нельзя сохранить пустой трек — все фреймы вырезаны.";
        return false;
    }

    // Copy original buffer slices directly into output without any re-encoding
    std::vector<uint8_t> outBuf;
    outBuf.reserve(doc.id3v2End + totalAudioBytes + 1024 + (doc.rawBytes.size() - doc.tailStart));

    // 1. Preserve original ID3v2 prefix (tags + embedded album artwork)
    if (doc.id3v2End > 0 && doc.id3v2End <= doc.rawBytes.size()) {
        outBuf.insert(outBuf.end(), doc.rawBytes.begin(), doc.rawBytes.begin() + static_cast<ptrdiff_t>(doc.id3v2End));
    }

    // 2. Preserve and update Xing/Info header frame if original had one
    if (doc.hasXingFrame && doc.xingFrameIndex < doc.frames.size()) {
        const auto& xf = doc.frames[doc.xingFrameIndex];
        const size_t xOutOffset = outBuf.size();
        outBuf.insert(
            outBuf.end(),
            doc.rawBytes.begin() + static_cast<ptrdiff_t>(xf.offset),
            doc.rawBytes.begin() + static_cast<ptrdiff_t>(xf.offset + xf.size));
        const ParsedHeader xh = DecodeMp3Header(outBuf.data() + xOutOffset);
        if (xh.valid) {
            UpdateXingHeaderCounts(
                outBuf.data() + xOutOffset,
                xf.size,
                xh,
                static_cast<uint32_t>(keptIndices.size()),
                totalAudioBytes + static_cast<uint32_t>(xf.size));
        }
    }

    // 3. Copy kept audio frames byte-for-byte + micro gain taper strictly on 2-frame splice seams to prevent clicks
    for (size_t idx = 0; idx < keptIndices.size(); ++idx) {
        const size_t fIdx = keptIndices[idx];
        const auto& f = doc.frames[fIdx];
        const size_t outOff = outBuf.size();
        outBuf.insert(
            outBuf.end(),
            doc.rawBytes.begin() + static_cast<ptrdiff_t>(f.offset),
            doc.rawBytes.begin() + static_cast<ptrdiff_t>(f.offset + f.size));

        if (gentleBoundaryTaper && f.gainFieldCount > 0) {
            const bool isEdgeStart = (idx == 0);
            const bool isEdgeEnd = (idx + 1 == keptIndices.size());
            const bool prevWasCut = (idx > 0 && keptIndices[idx - 1] + 1 != fIdx);
            const bool nextIsCut = (idx + 1 < keptIndices.size() && keptIndices[idx + 1] != fIdx + 1);
            const size_t sideLen = (f.mpegVersion == 3)
                ? ((f.channels == 1) ? 17 : 32)
                : ((f.channels == 1) ? 9 : 17);

            // Only soften adjacent splice frame gently (no long audible fade-in!)
            if (isEdgeStart || prevWasCut) {
                ScaleFrameGlobalGain(outBuf.data() + outOff, f.size, f.sideInfoOffset, sideLen, f.gainFieldCount, f.gainBitOffsets, 0.55f);
            } else if (isEdgeEnd || nextIsCut) {
                ScaleFrameGlobalGain(outBuf.data() + outOff, f.size, f.sideInfoOffset, sideLen, f.gainFieldCount, f.gainBitOffsets, 0.55f);
            }
        }
    }

    // 4. Preserve original tail tags (ID3v1 / APEv2)
    if (doc.tailStart < doc.rawBytes.size()) {
        outBuf.insert(outBuf.end(), doc.rawBytes.begin() + static_cast<ptrdiff_t>(doc.tailStart), doc.rawBytes.end());
    }

    // Atomic write via temp file in same folder
    const std::wstring tmpPath = outPathWide + L".dc_tmp";
    FILE* f = _wfopen(tmpPath.c_str(), L"wb");
    if (!f) {
        outError = u8"Не удалось создать файл для записи (проверьте права доступа).";
        return false;
    }
    const size_t written = std::fwrite(outBuf.data(), 1, outBuf.size(), f);
    const bool flushOk = (std::fflush(f) == 0 && std::ferror(f) == 0);
    std::fclose(f);
    if (written != outBuf.size() || !flushOk) {
        DeleteFileW(tmpPath.c_str());
        outError = u8"Ошибка записи данных на диск.";
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), outPathWide.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        outError = u8"Не удалось заменить целевой файл (возможно он занят другой программой).";
        return false;
    }
    return true;
}

void DirectCutPage::OpenSaveDialogOrExecute(
    HWND hwnd,
    AudioEngine& audio,
    const AppSettings& settings,
    const DirectCutCallbacks& callbacks) {
    if (!doc_.validMp3) return;

    size_t cutFrames = 0;
    double cutSec = 0.0;
    int silSpans = 0;
    ComputeKeptStats(cutFrames, cutSec, silSpans);

    saveModalIsRingtone_ = ringtoneMode_;
    saveModalIsSilence_ = silenceTrimActive_ && !ringtoneMode_;
    modalSilenceCount_ = silSpans;
    modalRemovedSec_ = ringtoneMode_ ? std::max(0.0, doc_.totalDuration - kRingtoneDurationSec) : cutSec;

    if (settings.directCutSaveAction == 1) {
        ExecuteSave(hwnd, audio, settings, true, false, callbacks);
    } else if (settings.directCutSaveAction == 2) {
        ExecuteSave(hwnd, audio, settings, false, false, callbacks);
    } else {
        rememberSaveChoice_ = false;
        saveModalOpen_ = true;
        saveModalOpenRequested_ = true;
    }
}

void DirectCutPage::ExecuteSave(
    HWND hwnd,
    AudioEngine& audio,
    const AppSettings& settings,
    bool replaceOriginal,
    bool rememberChoice,
    const DirectCutCallbacks& callbacks) {
    (void)settings;
    if (!doc_.validMp3) return;

    std::string targetUtf8 = doc_.filePath;
    if (!replaceOriginal) {
        targetUtf8 = PickSaveCopyFileWin32(hwnd, doc_.filePath);
        if (targetUtf8.empty()) return;
    }

    if (rememberChoice && callbacks.onRememberSaveAction) {
        callbacks.onRememberSaveAction(replaceOriginal ? 1 : 2);
    }

    std::vector<bool> cutMask(doc_.frames.size(), false);
    size_t keepStart = 0;
    size_t keepEnd = doc_.frames.size();

    if (ringtoneMode_) {
        keepStart = TimeToFrame(ringtoneStartSec_);
        keepEnd = TimeToFrame(std::min(doc_.totalDuration, ringtoneStartSec_ + kRingtoneDurationSec));
        SnapSelectionToQuietBoundary(keepStart, keepEnd);
    } else {
        for (size_t i = 0; i < doc_.frames.size(); ++i) {
            cutMask[i] = doc_.frames[i].markedCut;
        }
    }

    if (replaceOriginal) {
        if (callbacks.onBeforeReplaceFile) {
            callbacks.onBeforeReplaceFile(targetUtf8);
        }
        audio.FadeOutAndReleaseFileLock(targetUtf8);
    }

    std::string err;
    const bool ok = SaveCutMp3(doc_, cutMask, keepStart, keepEnd, true, TextUtil::Utf8ToWide(targetUtf8), err);
    saveModalOpen_ = false;
    saveModalOpenRequested_ = false;

    if (!ok) {
        statusMessage_ = err;
        statusIsError_ = true;
        statusTimer_ = 5.0f;
        return;
    }

    statusMessage_ = replaceOriginal
        ? u8"Файл успешно обновлён без перекодирования."
        : (u8"Копия сохранена: " + ExtractFileNameUtf8(targetUtf8));
    statusIsError_ = false;
    statusTimer_ = 4.5f;

    if (callbacks.onFileSaved) {
        callbacks.onFileSaved(targetUtf8);
    }

    if (replaceOriginal) {
        StartAsyncLoad(targetUtf8, doc_.displayName);
    }
}

std::string DirectCutPage::PickAudioFileWin32(HWND hwnd) const {
    wchar_t buf[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"MP3 аудиофайлы (*.mp3)\0*.mp3\0Все файлы (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return TextUtil::WideToUtf8(buf);
    }
    return {};
}

std::string DirectCutPage::PickSaveCopyFileWin32(HWND hwnd, const std::string& sourcePath) const {
    wchar_t buf[MAX_PATH * 2]{};
    const fs::path srcP(TextUtil::Utf8ToWide(sourcePath));
    const std::wstring stem = srcP.stem().wstring();
    const std::wstring suggested = ringtoneMode_
        ? (stem + L" (ringtone 30s).mp3")
        : (stem + L" (cut).mp3");
    wcsncpy_s(buf, suggested.c_str(), _TRUNCATE);

    std::wstring initDir = srcP.parent_path().wstring();
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"MP3 аудиофайлы (*.mp3)\0*.mp3\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrInitialDir = initDir.empty() ? nullptr : initDir.c_str();
    ofn.lpstrDefExt = L"mp3";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) {
        return TextUtil::WideToUtf8(buf);
    }
    return {};
}

void DirectCutPage::Render(
    HWND hwnd,
    AudioEngine& audio,
    Library& library,
    const AppSettings& settings,
    const std::string& currentPlayingPath,
    const std::string& currentTrackDisplay,
    const DirectCutFonts& fonts,
    const DirectCutCallbacks& callbacks) {
    (void)library;
    PollAsyncLoad();

    if (pendingSilenceSaveModal_) {
        pendingSilenceSaveModal_ = false;
        if (doc_.validMp3 && lastSilenceCount_ > 0) {
            saveModalIsRingtone_ = false;
            saveModalIsSilence_ = true;
            modalSilenceCount_ = lastSilenceCount_;
            modalRemovedSec_ = lastSilenceRemovedSec_;
            rememberSaveChoice_ = false;
            saveModalOpen_ = true;
            saveModalOpenRequested_ = true;
        }
    }

    if (statusTimer_ > 0.0f) {
        statusTimer_ = std::max(0.0f, statusTimer_ - ImGui::GetIO().DeltaTime);
        if (statusTimer_ <= 0.0f) {
            statusMessage_.clear();
        }
    }

    // Track preview cursor, continuously loop 30s ringtone range, or auto-stop at end of regular selection
    const bool dcSameFile = (doc_.validMp3 && !currentPlayingPath.empty() &&
        TextUtil::NormalizePathForCompare(currentPlayingPath) == TextUtil::NormalizePathForCompare(doc_.filePath));
    if (dcSameFile) {
        const double curPos = audio.GetCurrentSeconds();
        if (ringtoneMode_) {
            const double rStart = std::clamp(ringtoneStartSec_, 0.0, std::max(0.0, doc_.totalDuration - 0.1));
            const double rEnd = std::min(doc_.totalDuration, rStart + kRingtoneDurationSec);
            audio.SetLoopRange(rStart, rEnd);
            if (curPos >= rEnd - 0.04 && audio.IsPlaying()) {
                audio.SeekSeconds(rStart);
                playheadSec_ = rStart;
            } else {
                playheadSec_ = std::clamp(curPos, 0.0, doc_.totalDuration);
            }
            previewStopSec_ = rEnd;
        } else {
            audio.ClearLoopRange();
            playheadSec_ = std::clamp(curPos, 0.0, doc_.totalDuration);
            if (previewActive_ && previewStopSec_ > 0.0 && curPos >= previewStopSec_) {
                audio.Pause();
                previewActive_ = false;
                previewStopSec_ = -1.0;
            }
        }
    } else {
        if (!ringtoneMode_) {
            audio.ClearLoopRange();
        }
        if (previewActive_) {
            previewActive_ = false;
            previewStopSec_ = -1.0;
        }
    }

    ImFont* fBody = fonts.body ? fonts.body : ImGui::GetFont();
    ImFont* fBold = fonts.bold ? fonts.bold : fBody;
    ImFont* fSmall = fonts.caption ? fonts.caption : fBody;

    const float padX = 16.0f;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.043f, 0.063f, 0.098f, 1.0f));
    ImGui::BeginChild("##DirectCutRoot", ImVec2(availW, availH), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    // =========================================================================
    // TOP TOOLBAR (exact layout matching mp3DirectCut screenshots)
    // =========================================================================
    const float topBarH = 44.0f;
    const float contentW = std::max(300.0f, availW - padX * 2.0f);

    ImGui::SetCursorPos(ImVec2(padX, 8.0f));
    const std::string headerTitle = doc_.validMp3
        ? (silenceTrimActive_
            ? (u8"mp3DirectCut — " + doc_.displayName + u8"  (убрано пауз: " + std::to_string(lastSilenceCount_) + u8", -" + FormatSecShort(lastSilenceRemovedSec_) + u8" с)")
            : (ringtoneMode_
                ? (u8"mp3DirectCut — " + doc_.displayName + u8"  (рингтон 30 с)")
                : (u8"mp3DirectCut — " + doc_.displayName)))
        : (currentTrackDisplay.empty() ? std::string(u8"mp3DirectCut") : (u8"mp3DirectCut — " + currentTrackDisplay));

    // Calculate right-side button strip width
    const float bOpenW = 122.0f;
    const float bCurSilW = 228.0f;
    const float bSilW = 138.0f;
    const float bRingW = 152.0f;
    const float bZoomW = 72.0f;
    const float bFitW = 60.0f;
    const float bClearW = 134.0f;
    const float bGap = 6.0f;
    const float totalBtnsW = bOpenW + bCurSilW + bSilW + bRingW + bZoomW * 2.0f + bFitW + bClearW + bGap * 7.0f;
    const bool compactTopBar = (availW < totalBtnsW + 170.0f);
    const float btnsStartX = compactTopBar ? padX : std::max(padX + 140.0f, availW - padX - totalBtnsW);
    const float btnsY = compactTopBar ? 42.0f : 8.0f;

    ImDrawList* dlTop = ImGui::GetWindowDrawList();
    const ImVec2 winPos = ImGui::GetWindowPos();
    const float titleMaxW = compactTopBar ? contentW : std::max(80.0f, btnsStartX - padX - 14.0f);
    ImGui::PushClipRect(ImVec2(winPos.x + padX, winPos.y), ImVec2(winPos.x + padX + titleMaxW, winPos.y + topBarH), true);
    ImGui::SetCursorPos(ImVec2(padX, 14.0f));
    ImGui::PushFont(fBold);
    ImGui::TextColored(ImVec4(0.45f, 0.72f, 1.0f, 1.0f), "%s", headerTitle.c_str());
    ImGui::PopFont();
    ImGui::PopClipRect();

    auto toolbarBtn = [&](const char* id, const char* label, float w, ImVec4 bg, ImVec4 hov, ImVec4 txt, bool bordered = true) -> bool {
        ImGui::PushStyleColor(ImGuiCol_Button, bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, hov);
        ImGui::PushStyleColor(ImGuiCol_Text, txt);
        ImGui::PushStyleColor(ImGuiCol_Border, bordered ? ColBorder : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, bordered ? 1.0f : 0.0f);
        ImGui::PushFont(fSmall);
        const bool clicked = ImGui::Button((std::string(label) + id).c_str(), ImVec2(w, 30.0f));
        ImGui::PopFont();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(5);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return clicked;
    };

    ImGui::SetCursorPos(ImVec2(btnsStartX, btnsY));
    if (toolbarBtn("##DcOpen", u8"Открыть аудио...", bOpenW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        const std::string picked = PickAudioFileWin32(hwnd);
        if (!picked.empty()) {
            autoSilenceAfterLoad_ = false;
            StartAsyncLoad(picked, ExtractFileNameUtf8(picked));
        }
    }
    ImGui::SameLine(0.0f, bGap);
    if (toolbarBtn("##DcTrimCurrent", u8"Обрезать тишину в текущем аудио", bCurSilW,
            silenceTrimActive_ ? ImVec4(0.14f, 0.44f, 0.84f, 1.0f) : ImVec4(0.12f, 0.24f, 0.38f, 1.0f),
            ImVec4(0.18f, 0.36f, 0.56f, 1.0f), ImVec4(0.92f, 0.96f, 1.0f, 1.0f), true)) {
        if (currentPlayingPath.empty()) {
            statusMessage_ = u8"Нет активного или воспроизводимого трека.";
            statusIsError_ = true;
            statusTimer_ = 4.0f;
        } else if (doc_.validMp3 && doc_.filePath == currentPlayingPath) {
            ringtoneMode_ = false;
            for (auto& f : doc_.frames) f.markedCut = false;
            ApplySilenceDetection();
            if (lastSilenceCount_ > 0) {
                statusMessage_ = u8"Тишина < -52 дБ найдена: " + std::to_string(lastSilenceCount_) +
                    u8" уч. (всего -" + FormatSecShort(lastSilenceRemovedSec_) + u8" с).";
                statusIsError_ = false;
                saveModalIsRingtone_ = false;
                saveModalIsSilence_ = true;
                modalSilenceCount_ = lastSilenceCount_;
                modalRemovedSec_ = lastSilenceRemovedSec_;
                rememberSaveChoice_ = false;
                saveModalOpen_ = true;
                saveModalOpenRequested_ = true;
            } else {
                statusMessage_ = doc_.hasPcmAnalysis
                    ? u8"Участков полной тишины ниже -52 дБ (>= 0.5 с) не обнаружено."
                    : u8"Декодированный анализ PCM недоступен для точного поиска тишины.";
                statusIsError_ = false;
            }
            statusTimer_ = 5.0f;
        } else {
            autoSilenceAfterLoad_ = true;
            statusMessage_ = u8"Загрузка текущего трека и точный анализ тишины (-52 дБ)...";
            statusIsError_ = false;
            statusTimer_ = 8.0f;
            StartAsyncLoad(
                currentPlayingPath,
                currentTrackDisplay.empty() ? ExtractFileNameUtf8(currentPlayingPath) : currentTrackDisplay);
        }
    }
    ImGui::SameLine(0.0f, bGap);
    if (toolbarBtn("##DcSilence", u8"Вырезать тишину", bSilW,
            silenceTrimActive_ ? ImVec4(0.18f, 0.58f, 0.99f, 1.0f) : ColBlue,
            ColBlueHover, ImVec4(1, 1, 1, 1), false)) {
        if (doc_.validMp3) {
            ringtoneMode_ = false;
            for (auto& f : doc_.frames) f.markedCut = false;
            ApplySilenceDetection();
            if (lastSilenceCount_ > 0) {
                statusMessage_ = u8"Найдено пауз (< -52 дБ): " + std::to_string(lastSilenceCount_) +
                    u8" (всего -" + FormatSecShort(lastSilenceRemovedSec_) + u8" с).";
                statusIsError_ = false;
                saveModalIsRingtone_ = false;
                saveModalIsSilence_ = true;
                modalSilenceCount_ = lastSilenceCount_;
                modalRemovedSec_ = lastSilenceRemovedSec_;
                rememberSaveChoice_ = false;
                saveModalOpen_ = true;
                saveModalOpenRequested_ = true;
            } else {
                statusMessage_ = doc_.hasPcmAnalysis
                    ? u8"Длинных пауз полной тишины ниже -52 дБ (>= 0.5 с) не обнаружено."
                    : u8"Декодированный анализ PCM недоступен для точного поиска тишины.";
                statusIsError_ = false;
            }
            statusTimer_ = 4.5f;
        }
    }
    ImGui::SameLine(0.0f, bGap);
    if (toolbarBtn("##DcRing", u8"Сделать рингтон 30 с", bRingW,
            ringtoneMode_ ? ImVec4(0.55f, 0.38f, 0.08f, 1.0f) : ColAmberBg,
            ColAmberBgHov, ColAmber, true)) {
        if (doc_.validMp3) {
            ringtoneMode_ = !ringtoneMode_;
            if (ringtoneMode_) {
                for (auto& f : doc_.frames) f.markedCut = false;
                detectedSilence_.clear();
                silenceTrimActive_ = false;
                ringtoneStartSec_ = std::clamp(playheadSec_, 0.0, std::max(0.0, doc_.totalDuration - kRingtoneDurationSec));
                hasSelection_ = true;
                selBeginSec_ = ringtoneStartSec_;
                selEndSec_ = std::min(doc_.totalDuration, ringtoneStartSec_ + kRingtoneDurationSec);
                playheadSec_ = ringtoneStartSec_;
                previewActive_ = true;
                previewStopSec_ = selEndSec_;
                audio.SetLoopRange(ringtoneStartSec_, selEndSec_);
                if (callbacks.onPreviewRange) {
                    callbacks.onPreviewRange(doc_.filePath, ringtoneStartSec_, selEndSec_);
                }
                statusMessage_ = u8"Режим рингтона: повтор 30 с включён. ПКМ переносит начало, ЛКМ перематывает внутри фрагмента.";
                statusIsError_ = false;
                statusTimer_ = 5.0f;
            } else {
                audio.ClearLoopRange();
                hasSelection_ = false;
                previewActive_ = false;
                previewStopSec_ = -1.0;
            }
        }
    }
    ImGui::SameLine(0.0f, bGap);
    if (toolbarBtn("##DcZoomOut", u8"Зум -", bZoomW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        zoomFactor_ = std::max(1.0f, zoomFactor_ * 0.72f);
        if (zoomFactor_ <= 1.02f) { zoomFactor_ = 1.0f; scrollFrac_ = 0.0f; }
    }
    ImGui::SameLine(0.0f, bGap);
    if (toolbarBtn("##DcZoomIn", u8"Зум +", bZoomW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        zoomFactor_ = std::min(24.0f, zoomFactor_ * 1.4f);
    }
    ImGui::SameLine(0.0f, bGap);
    if (toolbarBtn("##DcZoom100", "100%", bFitW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        zoomFactor_ = 1.0f;
        scrollFrac_ = 0.0f;
    }
    ImGui::SameLine(0.0f, bGap);
    if (toolbarBtn("##DcClearSel", u8"Снять выделения", bClearW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        audio.ClearLoopRange();
        hasSelection_ = false;
        ringtoneMode_ = false;
        silenceTrimActive_ = false;
        detectedSilence_.clear();
        for (auto& f : doc_.frames) f.markedCut = false;
        selBeginSec_ = 0.0;
        selEndSec_ = doc_.totalDuration;
    }

    // Hint bar (and dedicated Ringtone save bar when ringtone mode is active)
    const float hintY = compactTopBar ? 80.0f : 46.0f;
    ImGui::SetCursorPos(ImVec2(padX, hintY));
    ImGui::PushFont(fSmall);
    ImGui::TextColored(ColTextMuted, u8"ЛКМ - перемотать (в рингтоне: строго внутри 30 с)  |  ПКМ - выделить область / перенести начало рингтона  |  Колесо - зум  |  Delete - вырезать");
    ImGui::PopFont();

    float extraRingBarH = 0.0f;
    if (ringtoneMode_ && doc_.validMp3) {
        extraRingBarH = 38.0f;
        const double rStart = std::clamp(ringtoneStartSec_, 0.0, doc_.totalDuration);
        const double rEnd = std::min(doc_.totalDuration, rStart + kRingtoneDurationSec);
        ImGui::SetCursorPos(ImVec2(padX, hintY + 21.0f));
        ImGui::PushFont(fSmall);
        const std::string ringInfo = u8"Выбран рингтон: " + FormatRulerTime(rStart) + u8" — " + FormatRulerTime(rEnd) + u8" (" + FormatSecShort(rEnd - rStart) + u8" с)";
        ImGui::TextColored(ColAmber, "%s", ringInfo.c_str());
        ImGui::PopFont();

        ImGui::SameLine(0.0f, 16.0f);
        ImGui::SetCursorPosY(hintY + 16.0f);
        if (toolbarBtn("##DcSaveRingtoneTop", u8"Сохранить рингтон 30 с...", 202.0f, ColBlue, ColBlueHover, ImVec4(1, 1, 1, 1), false)) {
            saveModalIsRingtone_ = true;
            saveModalIsSilence_ = false;
            modalSilenceCount_ = 0;
            modalRemovedSec_ = std::max(0.0, doc_.totalDuration - (rEnd - rStart));
            rememberSaveChoice_ = false;
            saveModalOpen_ = true;
            saveModalOpenRequested_ = true;
        }
    }

    // =========================================================================
    // MAIN WAVEFORM CANVAS
    // =========================================================================
    const float botBarH = 54.0f;
    const float canvasTopY = (compactTopBar ? 104.0f : 70.0f) + extraRingBarH;
    const float canvasH = std::max(140.0f, availH - canvasTopY - botBarH - 8.0f);
    const float rulerH = 22.0f;

    const ImVec2 cMin(winPos.x + padX, winPos.y + canvasTopY);
    const ImVec2 cMax(cMin.x + contentW, cMin.y + canvasH);
    const ImVec2 waveMin(cMin.x, cMin.y + rulerH);
    const ImVec2 waveMax(cMax.x, cMax.y);
    const float waveW = waveMax.x - waveMin.x;
    const float waveH = std::max(40.0f, waveMax.y - waveMin.y);

    dlTop->AddRectFilled(cMin, cMax, U32(ColBgCanvas), 6.0f);
    dlTop->AddRectFilled(cMin, ImVec2(cMax.x, cMin.y + rulerH), U32(ColBgRuler), 6.0f, ImDrawFlags_RoundCornersTop);
    dlTop->AddRect(cMin, cMax, U32(ColBorder), 6.0f, 0, 1.0f);

    if (loading_.load()) {
        ImGui::SetCursorPos(ImVec2(padX + contentW * 0.5f - 110.0f, canvasTopY + canvasH * 0.5f - 10.0f));
        ImGui::PushFont(fBody);
        ImGui::TextColored(ColTextSecond, u8"Анализ MP3 фреймов...");
        ImGui::PopFont();
    } else if (!doc_.validMp3) {
        const char* msg = doc_.errorText.empty()
            ? u8"Откройте MP3 файл кнопкой «Открыть аудио...» или запустите MP3 в плеере."
            : doc_.errorText.c_str();
        const ImVec2 sz = fBody->CalcTextSizeA(fBody->FontSize, contentW - 40.0f, 0.0f, msg);
        ImGui::SetCursorPos(ImVec2(padX + std::max(12.0f, (contentW - sz.x) * 0.5f), canvasTopY + canvasH * 0.5f - 12.0f));
        ImGui::PushFont(fBody);
        ImGui::TextColored(ColTextSecond, "%s", msg);
        ImGui::PopFont();
    } else {
        const double totalDur = std::max(0.1, doc_.totalDuration);
        const double visibleDur = totalDur / static_cast<double>(zoomFactor_);
        const double maxScrollSec = std::max(0.0, totalDur - visibleDur);
        const double viewStartSec = std::clamp(static_cast<double>(scrollFrac_) * maxScrollSec, 0.0, maxScrollSec);
        const double viewEndSec = viewStartSec + visibleDur;

        auto secToX = [&](double sec) -> float {
            return waveMin.x + static_cast<float>((sec - viewStartSec) / visibleDur) * waveW;
        };
        auto xToSec = [&](float x) -> double {
            const double t = std::clamp(static_cast<double>(x - waveMin.x) / std::max(1.0, static_cast<double>(waveW)), 0.0, 1.0);
            return std::clamp(viewStartSec + t * visibleDur, 0.0, totalDur);
        };

        // Time ruler ticks & vertical grid
        double stepSec = 30.0;
        if (visibleDur <= 15.0) stepSec = 2.0;
        else if (visibleDur <= 45.0) stepSec = 5.0;
        else if (visibleDur <= 120.0) stepSec = 10.0;
        else if (visibleDur <= 240.0) stepSec = 20.0;
        else if (visibleDur > 600.0) stepSec = 60.0;

        const double firstTick = std::ceil(viewStartSec / stepSec) * stepSec;
        for (double t = firstTick; t <= viewEndSec + 0.01; t += stepSec) {
            const float x = secToX(t);
            if (x < waveMin.x - 2.0f || x > waveMax.x + 2.0f) continue;
            dlTop->AddLine(ImVec2(x, waveMin.y), ImVec2(x, waveMax.y), IM_COL32(42, 60, 88, 110), 1.0f);
            dlTop->AddLine(ImVec2(x, cMin.y + rulerH - 5.0f), ImVec2(x, cMin.y + rulerH), IM_COL32(82, 112, 152, 180), 1.0f);
            const std::string lbl = FormatRulerTime(t);
            dlTop->AddText(fSmall, 11.5f, ImVec2(x + 4.0f, cMin.y + 4.0f), U32(ColTextMuted), lbl.c_str());
        }

        // Clip waveform bars cleanly inside wave rectangle
        dlTop->PushClipRect(waveMin, waveMax, true);

        const float midY = waveMin.y + waveH * 0.5f;
        const float maxAmp = waveH * 0.44f;

        // Horizontal subtle dB guide bands
        dlTop->AddLine(ImVec2(waveMin.x, midY), ImVec2(waveMax.x, midY), IM_COL32(68, 112, 182, 65), 1.0f);
        dlTop->AddRectFilled(
            ImVec2(waveMin.x, midY - maxAmp * 0.50f),
            ImVec2(waveMax.x, midY + maxAmp * 0.50f),
            IM_COL32(34, 82, 160, 26));

        // Draw dense blue-cyan vertical waveform bars (exact visual match to screenshot)
        const int barStepPx = 3;
        const int barCount = std::max(1, static_cast<int>(waveW) / barStepPx);
        const size_t peakCount = doc_.waveformPeaks.size();
        for (int b = 0; b < barCount; ++b) {
            const float bx = waveMin.x + static_cast<float>(b * barStepPx) + 1.0f;
            const double t0 = xToSec(bx - 1.0f);
            const double t1 = xToSec(bx + static_cast<float>(barStepPx));
            const size_t bin0 = std::min(peakCount - 1, static_cast<size_t>((t0 / totalDur) * static_cast<double>(peakCount)));
            const size_t bin1 = std::min(peakCount - 1, static_cast<size_t>((t1 / totalDur) * static_cast<double>(peakCount)));
            float peak = 0.0f;
            for (size_t k = bin0; k <= bin1; ++k) {
                if (doc_.waveformPeaks[k] > peak) peak = doc_.waveformPeaks[k];
            }
            const float barHalfH = std::max(1.5f, peak * maxAmp);
            const size_t fMid = TimeToFrame((t0 + t1) * 0.5);
            const bool isCut = (fMid < doc_.frames.size() && doc_.frames[fMid].markedCut);
            const ImU32 barCol = isCut
                ? IM_COL32(238, 72, 72, 160)
                : IM_COL32(66, 152, 255, 232);
            dlTop->AddRectFilled(
                ImVec2(bx, midY - barHalfH),
                ImVec2(bx + 1.9f, midY + barHalfH),
                barCol);
        }

        // Draw cut / silence overlays in red tint
        for (const auto& sp : detectedSilence_) {
            const float sx = secToX(sp.startSec);
            const float ex = secToX(sp.endSec);
            if (ex < waveMin.x || sx > waveMax.x) continue;
            dlTop->AddRectFilled(
                ImVec2(std::max(sx, waveMin.x), waveMin.y),
                ImVec2(std::min(ex, waveMax.x), waveMax.y),
                IM_COL32(220, 60, 60, 58));
        }

        // Draw ringtone 30s window or active selection
        if (ringtoneMode_) {
            const double rEnd = std::min(totalDur, ringtoneStartSec_ + kRingtoneDurationSec);
            const float rx0 = std::max(waveMin.x, secToX(ringtoneStartSec_));
            const float rx1 = std::min(waveMax.x, secToX(rEnd));
            // Dim outside ringtone window
            if (rx0 > waveMin.x) {
                dlTop->AddRectFilled(waveMin, ImVec2(rx0, waveMax.y), IM_COL32(5, 8, 14, 148));
            }
            if (rx1 < waveMax.x) {
                dlTop->AddRectFilled(ImVec2(rx1, waveMin.y), waveMax, IM_COL32(5, 8, 14, 148));
            }
            dlTop->AddRectFilled(ImVec2(rx0, waveMin.y), ImVec2(rx1, waveMax.y), IM_COL32(245, 168, 34, 40));
            dlTop->AddRect(ImVec2(rx0, waveMin.y), ImVec2(rx1, waveMax.y), U32(ColAmber), 0.0f, 0, 2.0f);
        } else if (hasSelection_ && selEndSec_ > selBeginSec_ + 0.02) {
            const float sx0 = std::max(waveMin.x, secToX(selBeginSec_));
            const float sx1 = std::min(waveMax.x, secToX(selEndSec_));
            dlTop->AddRectFilled(ImVec2(sx0, waveMin.y), ImVec2(sx1, waveMax.y), IM_COL32(59, 130, 246, 56));
            dlTop->AddLine(ImVec2(sx0, waveMin.y), ImVec2(sx0, waveMax.y), U32(ColBlueHover), 1.8f);
            dlTop->AddLine(ImVec2(sx1, waveMin.y), ImVec2(sx1, waveMax.y), U32(ColBlueHover), 1.8f);
        }

        // Playhead line
        const float px = secToX(playheadSec_);
        if (px >= waveMin.x && px <= waveMax.x) {
            dlTop->AddLine(ImVec2(px, waveMin.y), ImVec2(px, waveMax.y), IM_COL32(255, 255, 255, 225), 1.8f);
            dlTop->AddTriangleFilled(
                ImVec2(px - 5.0f, waveMin.y),
                ImVec2(px + 5.0f, waveMin.y),
                ImVec2(px, waveMin.y + 7.0f),
                IM_COL32(255, 255, 255, 240));
        }

        dlTop->PopClipRect();

        // Interactive invisible button covering waveform
        ImGui::SetCursorPos(ImVec2(padX, canvasTopY + rulerH));
        ImGui::InvisibleButton("##DcWaveHit", ImVec2(waveW, waveH));
        const bool hovWave = ImGui::IsItemHovered();
        const ImVec2 mousePos = ImGui::GetIO().MousePos;

        if (hovWave) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
            const float wheel = ImGui::GetIO().MouseWheel;
            if (std::fabs(wheel) > 0.01f) {
                const double cursorSec = xToSec(mousePos.x);
                const float nextZoom = std::clamp(zoomFactor_ * (wheel > 0.0f ? 1.25f : 0.80f), 1.0f, 24.0f);
                zoomFactor_ = nextZoom;
                const double nextVis = totalDur / static_cast<double>(zoomFactor_);
                const double nextMaxScroll = std::max(0.0, totalDur - nextVis);
                if (nextMaxScroll > 0.001) {
                    const double rel = std::clamp((mousePos.x - waveMin.x) / std::max(1.0f, waveW), 0.0f, 1.0f);
                    scrollFrac_ = static_cast<float>(std::clamp((cursorSec - rel * nextVis) / nextMaxScroll, 0.0, 1.0));
                } else {
                    scrollFrac_ = 0.0f;
                }
            }
        }

        // Left click or drag scrub: clickless seek via AudioEngine 10.9 ms declick fade-out/fade-in
        const bool activeWave = ImGui::IsItemActive();
        const bool leftClicked = hovWave && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        const bool leftDragging = activeWave && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f);
        const bool leftReleased = ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
        if (leftClicked || leftDragging || leftReleased) {
            static double sLastDragSeekWall = 0.0;
            static double sLastDragSeekSec = -1.0;
            double clickSec = xToSec(mousePos.x);
            if (ringtoneMode_) {
                const double rEnd = std::min(totalDur, ringtoneStartSec_ + kRingtoneDurationSec);
                clickSec = std::clamp(clickSec, ringtoneStartSec_, rEnd);
            }
            playheadSec_ = clickSec;
            const bool sameTrack = !currentPlayingPath.empty() &&
                TextUtil::NormalizePathForCompare(currentPlayingPath) == TextUtil::NormalizePathForCompare(doc_.filePath);
            if (sameTrack) {
                const double nowWall = ImGui::GetTime();
                const bool movedEnough = (sLastDragSeekSec < 0.0) || (std::fabs(clickSec - sLastDragSeekSec) >= 0.04);
                const bool timeReady = (nowWall - sLastDragSeekWall) >= 0.045;
                if (leftClicked || leftReleased || (movedEnough && timeReady)) {
                    audio.SeekSeconds(clickSec);
                    sLastDragSeekWall = nowWall;
                    sLastDragSeekSec = clickSec;
                }
            }
        }

        if (hovWave) {

            // Right click: drag select region OR move 30s ringtone window and play
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                const double clickSec = xToSec(mousePos.x);
                if (ringtoneMode_) {
                    ringtoneStartSec_ = std::clamp(clickSec, 0.0, std::max(0.0, totalDur - kRingtoneDurationSec));
                    selBeginSec_ = ringtoneStartSec_;
                    selEndSec_ = std::min(totalDur, ringtoneStartSec_ + kRingtoneDurationSec);
                    playheadSec_ = ringtoneStartSec_;
                    previewActive_ = true;
                    previewStopSec_ = selEndSec_;
                    audio.SetLoopRange(ringtoneStartSec_, selEndSec_);
                    if (callbacks.onPreviewRange) {
                        callbacks.onPreviewRange(doc_.filePath, ringtoneStartSec_, selEndSec_);
                    }
                } else {
                    isDraggingSelection_ = true;
                    dragAnchorSec_ = clickSec;
                    hasSelection_ = true;
                    selBeginSec_ = clickSec;
                    selEndSec_ = clickSec;
                }
            }
        }

        if (isDraggingSelection_) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
                const double cur = xToSec(mousePos.x);
                selBeginSec_ = std::min(dragAnchorSec_, cur);
                selEndSec_ = std::max(dragAnchorSec_, cur);
            } else {
                isDraggingSelection_ = false;
                if (selEndSec_ - selBeginSec_ < 0.08) {
                    hasSelection_ = false;
                }
            }
        }

        // Keyboard shortcuts while on DirectCut tab
        if (!ImGui::GetIO().WantTextInput && !saveModalOpen_) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                audio.ClearLoopRange();
                hasSelection_ = false;
                ringtoneMode_ = false;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && hasSelection_ && selEndSec_ > selBeginSec_ + 0.05 && !ringtoneMode_) {
                size_t sf = TimeToFrame(selBeginSec_);
                size_t ef = TimeToFrame(selEndSec_);
                SnapSelectionToQuietBoundary(sf, ef);
                for (size_t k = sf; k < ef && k < doc_.frames.size(); ++k) {
                    if (!doc_.frames[k].isXingHeader) doc_.frames[k].markedCut = true;
                }
                hasSelection_ = false;
            }
        }
    }

    // Status message overlay inside bottom corner of waveform canvas
    if (!statusMessage_.empty()) {
        ImGui::SetCursorPos(ImVec2(padX + 12.0f, canvasTopY + canvasH - 26.0f));
        ImGui::PushFont(fSmall);
        ImGui::TextColored(statusIsError_ ? ColRed : ColGreen, "%s", statusMessage_.c_str());
        ImGui::PopFont();
    }

    // =========================================================================
    // BOTTOM TRANSPORT / EDIT BAR (exact match to screenshots)
    // =========================================================================
    const float botY = canvasTopY + canvasH + 12.0f;
    const float btnH = 34.0f;
    const float slotGap = 10.0f;
    const float slotW = std::max(90.0f, (contentW - slotGap * 7.0f) / 8.0f);

    const double dispBegin = hasSelection_ ? selBeginSec_ : 0.0;
    const double dispEnd = hasSelection_ ? selEndSec_ : GetEffectiveDuration();

    ImGui::SetCursorPos(ImVec2(padX, botY));
    if (toolbarBtn("##DcSetBegin", "[ Set Begin", slotW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        if (doc_.validMp3) {
            hasSelection_ = true;
            selBeginSec_ = playheadSec_;
            if (selEndSec_ <= selBeginSec_) selEndSec_ = doc_.totalDuration;
        }
    }
    ImGui::SameLine(0.0f, slotGap);
    if (toolbarBtn("##DcSetEnd", "Set End ]", slotW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        if (doc_.validMp3) {
            hasSelection_ = true;
            selEndSec_ = std::max(playheadSec_, selBeginSec_ + 0.1);
        }
    }
    ImGui::SameLine(0.0f, slotGap);
    {
        const std::string lbl = "Begin: " + FormatSecComma(dispBegin);
        toolbarBtn("##DcBeginVal", lbl.c_str(), slotW, ColBgCard, ColBgCard, ColTextPrimary);
    }
    ImGui::SameLine(0.0f, slotGap);
    {
        const std::string lbl = "End: " + FormatSecComma(dispEnd);
        toolbarBtn("##DcEndVal", lbl.c_str(), slotW, ColBgCard, ColBgCard, ColTextPrimary);
    }
    ImGui::SameLine(0.0f, slotGap);
    if (toolbarBtn("##DcListen", u8"Слушать", slotW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        if (doc_.validMp3 && callbacks.onPreviewRange) {
            if (ringtoneMode_) {
                const double rStart = std::clamp(ringtoneStartSec_, 0.0, std::max(0.0, doc_.totalDuration - 0.1));
                const double rEnd = std::min(doc_.totalDuration, rStart + kRingtoneDurationSec);
                previewActive_ = true;
                previewStopSec_ = rEnd;
                audio.SetLoopRange(rStart, rEnd);
                const double pos = std::clamp(playheadSec_, rStart, std::max(rStart, rEnd - 0.2));
                callbacks.onPreviewRange(doc_.filePath, pos, rEnd);
            } else {
                audio.ClearLoopRange();
                previewActive_ = false;
                previewStopSec_ = -1.0;
                callbacks.onPreviewRange(doc_.filePath, playheadSec_, doc_.totalDuration);
            }
        }
    }
    ImGui::SameLine(0.0f, slotGap);
    if (toolbarBtn("##DcPlaySel", "Play Selection", slotW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        if (doc_.validMp3 && callbacks.onPreviewRange) {
            const double st = hasSelection_ ? selBeginSec_ : playheadSec_;
            const double en = hasSelection_ ? selEndSec_ : doc_.totalDuration;
            previewActive_ = true;
            previewStopSec_ = en;
            if (ringtoneMode_) {
                audio.SetLoopRange(st, en);
            } else {
                audio.ClearLoopRange();
            }
            callbacks.onPreviewRange(doc_.filePath, st, en);
        }
    }
    ImGui::SameLine(0.0f, slotGap);
    if (toolbarBtn("##DcDelete", u8"Delete (Вырезать)", slotW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
        if (doc_.validMp3 && hasSelection_ && selEndSec_ > selBeginSec_ + 0.05 && !ringtoneMode_) {
            size_t sf = TimeToFrame(selBeginSec_);
            size_t ef = TimeToFrame(selEndSec_);
            SnapSelectionToQuietBoundary(sf, ef);
            for (size_t k = sf; k < ef && k < doc_.frames.size(); ++k) {
                if (!doc_.frames[k].isXingHeader) doc_.frames[k].markedCut = true;
            }
            hasSelection_ = false;
            statusMessage_ = u8"Фрагмент отмечен к вырезанию. Нажмите «Сохранить».";
            statusIsError_ = false;
            statusTimer_ = 4.0f;
        }
    }
    ImGui::SameLine(0.0f, slotGap);
    const float saveW = std::max(90.0f, contentW - (slotW + slotGap) * 7.0f);
    const char* saveLabel = ringtoneMode_ ? u8"Сохранить рингтон" : u8"Сохранить";
    if (toolbarBtn("##DcSave", saveLabel, saveW, ColBlue, ColBlueHover, ImVec4(1, 1, 1, 1), false)) {
        if (ringtoneMode_ && doc_.validMp3) {
            const double rStart = std::clamp(ringtoneStartSec_, 0.0, doc_.totalDuration);
            const double rEnd = std::min(doc_.totalDuration, rStart + kRingtoneDurationSec);
            saveModalIsRingtone_ = true;
            saveModalIsSilence_ = false;
            modalSilenceCount_ = 0;
            modalRemovedSec_ = std::max(0.0, doc_.totalDuration - (rEnd - rStart));
            rememberSaveChoice_ = false;
            saveModalOpen_ = true;
            saveModalOpenRequested_ = true;
        } else {
            OpenSaveDialogOrExecute(hwnd, audio, settings, callbacks);
        }
    }

    (void)btnH;
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // =========================================================================
    // SAVE MODAL: «Куда сохранить файл?» (exact match to 2_75a27506.png)
    // =========================================================================
    if (saveModalOpenRequested_) {
        saveModalOpenRequested_ = false;
        ImGui::OpenPopup(u8"Куда сохранить файл?##DcSaveModal");
    }
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(488.0f, 0.0f), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.094f, 0.125f, 0.176f, 0.99f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.212f, 0.282f, 0.388f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 20.0f));

    bool modalStillOpen = true;
    if (ImGui::BeginPopupModal(u8"Куда сохранить файл?##DcSaveModal", &modalStillOpen,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        if (!modalStillOpen || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            saveModalOpen_ = false;
            saveModalOpenRequested_ = false;
            ImGui::CloseCurrentPopup();
        }

        ImGui::PushFont(fBody);
        if (saveModalIsRingtone_) {
            const double rStart = std::clamp(ringtoneStartSec_, 0.0, doc_.totalDuration);
            const double rEnd = std::min(doc_.totalDuration, rStart + kRingtoneDurationSec);
            ImGui::TextWrapped(u8"Будет сохранён фрагмент рингтона длиной %s с (от %s до %s).",
                FormatSecShort(rEnd - rStart).c_str(),
                FormatRulerTime(rStart).c_str(),
                FormatRulerTime(rEnd).c_str());
        } else if (saveModalIsSilence_) {
            ImGui::TextWrapped(u8"Найдено участков тишины по всему треку: %d (всего -%s с).", modalSilenceCount_, FormatSecShort(modalRemovedSec_).c_str());
        } else {
            ImGui::TextWrapped(u8"Будут вырезаны отмеченные участки (всего -%s с).", FormatSecShort(modalRemovedSec_).c_str());
        }
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ColTextSecond);
        ImGui::TextWrapped(u8"Границы автоматически привязаны к тихому переходу через ноль (без кликов и без fade-in).");
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        ImGui::TextWrapped(u8"Файл: %s", ExtractFileNameUtf8(doc_.filePath).c_str());
        ImGui::TextWrapped(u8"Без перекодирования (потеря качества 0%%), теги и обложка сохраняются.");
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, 12.0f));
        ImGui::TextColored(ColTextPrimary, u8"Выберите действие:");
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        ImGui::Checkbox(u8"Запомнить выбор (можно изменить в Настройках)", &rememberSaveChoice_);
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 16.0f));
        const float availM = ImGui::GetContentRegionAvail().x;
        const float cancelW = 86.0f;
        const float replaceW = 168.0f;
        const float copyW = 178.0f;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, availM - (cancelW + replaceW + copyW + 16.0f)));

        if (toolbarBtn("##DcModCancel", u8"Отмена", cancelW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
            saveModalOpen_ = false;
            saveModalOpenRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (toolbarBtn("##DcModReplace", u8"Сохранить с заменой", replaceW, ColBgBtn, ColBgBtnHover, ColTextPrimary)) {
            ExecuteSave(hwnd, audio, settings, true, rememberSaveChoice_, callbacks);
            saveModalOpen_ = false;
            saveModalOpenRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (toolbarBtn("##DcModCopy", u8"Сохранить как копию...", copyW, ColBlue, ColBlueHover, ImVec4(1, 1, 1, 1), false)) {
            ExecuteSave(hwnd, audio, settings, false, rememberSaveChoice_, callbacks);
            saveModalOpen_ = false;
            saveModalOpenRequested_ = false;
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    } else if (!saveModalOpenRequested_) {
        saveModalOpen_ = false;
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

