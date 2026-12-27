#include "DiscographyPage.h"

#include "AudioEngine.h"
#include "Library.h"
#include "TextureCache.h"

#include <ShObjIdl.h>
#include <ShlObj.h>
#include <commdlg.h>
#include <d3d11.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <fileref.h>
#include <tag.h>
#include <tstring.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace {

constexpr ImVec4 ColBgMain       = ImVec4(0.059f, 0.090f, 0.141f, 1.00f); // #0F1724
constexpr ImVec4 ColBgPanel      = ImVec4(0.082f, 0.125f, 0.188f, 1.00f); // #152030
constexpr ImVec4 ColBgCard       = ImVec4(0.102f, 0.153f, 0.231f, 1.00f); // #1A273B
constexpr ImVec4 ColBgCardHover  = ImVec4(0.137f, 0.204f, 0.302f, 1.00f); // #23344D
constexpr ImVec4 ColBorder       = ImVec4(0.141f, 0.204f, 0.294f, 1.00f); // #24344B
constexpr ImVec4 ColBorderSoft   = ImVec4(0.188f, 0.271f, 0.384f, 1.00f); // #304562
constexpr ImVec4 ColAccent       = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3B82F6
constexpr ImVec4 ColAccentHover  = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60A5FA
constexpr ImVec4 ColTextPrimary  = ImVec4(0.957f, 0.965f, 0.976f, 1.00f); // #F4F6F9
constexpr ImVec4 ColTextSecond   = ImVec4(0.580f, 0.651f, 0.745f, 1.00f); // #94A6BE
constexpr ImVec4 ColTextMuted    = ImVec4(0.392f, 0.471f, 0.573f, 1.00f); // #647892
constexpr ImVec4 ColGreen        = ImVec4(0.133f, 0.773f, 0.369f, 1.00f); // #22C55E
constexpr ImVec4 ColDanger       = ImVec4(0.937f, 0.325f, 0.314f, 1.00f); // #EF5350
constexpr ImVec4 ColBonusBg      = ImVec4(0.220f, 0.165f, 0.051f, 0.85f);
constexpr ImVec4 ColBonusBorder  = ImVec4(0.680f, 0.510f, 0.120f, 0.85f);
constexpr ImVec4 ColBonusText    = ImVec4(0.980f, 0.800f, 0.250f, 1.00f);
constexpr ImVec4 ColInputBg      = ImVec4(0.086f, 0.129f, 0.200f, 1.00f); // #162133

inline ImU32 ToU32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImTextureID SrvToTex(ID3D11ShaderResourceView* srv) {
    return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(srv));
}

void DiscoApplyLinearSampler(const ImDrawList*, const ImDrawCmd* cmd) {
    auto* sampler = static_cast<ID3D11SamplerState*>(cmd->UserCallbackData);
    if (!sampler) return;
    ID3D11Device* dev = nullptr;
    sampler->GetDevice(&dev);
    if (dev) {
        ID3D11DeviceContext* ctx = nullptr;
        dev->GetImmediateContext(&ctx);
        if (ctx) {
            ctx->PSSetSamplers(0, 1, &sampler);
            ctx->Release();
        }
        dev->Release();
    }
}

void DrawVectorNote(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float r = size * 0.14f;
    const float dx = size * 0.18f;
    const float topY = center.y - size * 0.24f;
    const float botY = center.y + size * 0.18f;
    dl->AddCircleFilled(ImVec2(center.x - dx, botY), r, color, 12);
    dl->AddCircleFilled(ImVec2(center.x + dx, botY - size * 0.05f), r, color, 12);
    dl->AddLine(ImVec2(center.x - dx + r * 0.8f, botY), ImVec2(center.x - dx + r * 0.8f, topY + size * 0.05f), color, 1.5f);
    dl->AddLine(ImVec2(center.x + dx + r * 0.8f, botY - size * 0.05f), ImVec2(center.x + dx + r * 0.8f, topY), color, 1.5f);
    dl->AddQuadFilled(
        ImVec2(center.x - dx + r * 0.7f, topY + size * 0.04f),
        ImVec2(center.x + dx + r * 0.9f, topY - size * 0.01f),
        ImVec2(center.x + dx + r * 0.9f, topY + size * 0.09f),
        ImVec2(center.x - dx + r * 0.7f, topY + size * 0.14f),
        color);
}

void DrawCoverRounded(
    TextureCache& textures,
    ImDrawList* dl,
    const std::string& coverPath,
    const std::string& fallbackAudioPath,
    ImVec2 pMin,
    ImVec2 pMax,
    float rounding) {
    ID3D11ShaderResourceView* srv = textures.GetOrRequest(coverPath, fallbackAudioPath);
    if (srv) {
        if (ID3D11SamplerState* samp = textures.GetLinearSampler()) {
            dl->AddCallback(DiscoApplyLinearSampler, samp);
            dl->AddImageRounded(SrvToTex(srv), pMin, pMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, rounding);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImageRounded(SrvToTex(srv), pMin, pMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, rounding);
        }
    } else {
        dl->AddRectFilled(pMin, pMax, IM_COL32(22, 30, 42, 255), rounding);
        const ImVec2 c((pMin.x + pMax.x) * 0.5f, (pMin.y + pMax.y) * 0.5f);
        const float sz = std::min(pMax.x - pMin.x, pMax.y - pMin.y);
        DrawVectorNote(dl, c, sz * 0.52f, IM_COL32(100, 116, 139, 255));
    }
}

void DrawExpandTriangle(ImDrawList* dl, ImVec2 center, bool expanded, ImU32 color) {
    if (expanded) {
        dl->AddTriangleFilled(
            ImVec2(center.x - 4.5f, center.y - 2.5f),
            ImVec2(center.x + 4.5f, center.y - 2.5f),
            ImVec2(center.x, center.y + 4.0f),
            color);
    } else {
        dl->AddTriangleFilled(
            ImVec2(center.x - 2.5f, center.y - 4.5f),
            ImVec2(center.x - 2.5f, center.y + 4.5f),
            ImVec2(center.x + 4.0f, center.y),
            color);
    }
}

void DrawVectorPlaySmall(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddTriangleFilled(
        ImVec2(center.x - r * 0.65f, center.y - r * 0.9f),
        ImVec2(center.x - r * 0.65f, center.y + r * 0.9f),
        ImVec2(center.x + r * 0.95f, center.y),
        color);
}

void DrawVectorClose(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, 1.6f);
    dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y - r), col, 1.6f);
}

void DrawVectorCheck(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    dl->AddLine(ImVec2(c.x - r, c.y + 0.5f), ImVec2(c.x - r * 0.25f, c.y + r * 0.78f), col, 1.8f);
    dl->AddLine(ImVec2(c.x - r * 0.25f, c.y + r * 0.78f), ImVec2(c.x + r, c.y - r * 0.75f), col, 1.8f);
}

void DrawVectorDiscIcon(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    dl->AddCircle(c, r, col, 20, 1.4f);
    dl->AddCircleFilled(c, r * 0.30f, col, 12);
}

void DrawClippedText(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, float maxW, ImU32 col, const char* text) {
    if (!font || !text || maxW <= 2.0f) return;
    const ImVec4 clip(pos.x, pos.y - 2.0f, pos.x + maxW, pos.y + size + 6.0f);
    dl->AddText(font, size, pos, col, text, nullptr, 0.0f, &clip);
}

const char* CategoryToString(ReleaseCategory cat) {
    switch (cat) {
    case ReleaseCategory::Studio:       return "studio";
    case ReleaseCategory::Deluxe:       return "deluxe";
    case ReleaseCategory::EP:           return "ep";
    case ReleaseCategory::Demo:         return "demo";
    case ReleaseCategory::Single:       return "single";
    case ReleaseCategory::Unreleased:   return "unreleased";
    case ReleaseCategory::Live:         return "live";
    case ReleaseCategory::Instrumental: return "instrumental";
    }
    return "studio";
}

ReleaseCategory CategoryFromString(const std::string& s) {
    if (s == "deluxe")       return ReleaseCategory::Deluxe;
    if (s == "ep")           return ReleaseCategory::EP;
    if (s == "demo")         return ReleaseCategory::Demo;
    if (s == "single")       return ReleaseCategory::Single;
    if (s == "unreleased")   return ReleaseCategory::Unreleased;
    if (s == "live")         return ReleaseCategory::Live;
    if (s == "instrumental") return ReleaseCategory::Instrumental;
    return ReleaseCategory::Studio;
}

const char* CategorySectionTitle(ReleaseCategory cat) {
    switch (cat) {
    case ReleaseCategory::Studio:       return u8"Студийные альбомы";
    case ReleaseCategory::Deluxe:       return u8"Deluxe Album (Делюкс-издания)";
    case ReleaseCategory::EP:           return u8"EP";
    case ReleaseCategory::Demo:         return u8"Демо (Demo)";
    case ReleaseCategory::Single:       return u8"Синглы";
    case ReleaseCategory::Unreleased:   return u8"Неизданное (Unreleased)";
    case ReleaseCategory::Live:         return u8"Лайвы";
    case ReleaseCategory::Instrumental: return u8"Инструменталы";
    }
    return u8"Студийные альбомы";
}

struct BadgeStyle {
    const char* label;
    ImU32 bg;
    ImU32 border;
    ImU32 text;
};

BadgeStyle GetCategoryBadge(ReleaseCategory cat) {
    switch (cat) {
    case ReleaseCategory::Studio:
        return { u8"АЛЬБОМ", IM_COL32(34, 45, 62, 240), IM_COL32(67, 84, 108, 220), IM_COL32(203, 213, 225, 255) };
    case ReleaseCategory::Deluxe:
        return { u8"DELUXE", IM_COL32(74, 24, 62, 240), IM_COL32(157, 56, 130, 220), IM_COL32(245, 174, 227, 255) };
    case ReleaseCategory::EP:
        return { u8"EP", IM_COL32(16, 60, 68, 240), IM_COL32(42, 128, 144, 220), IM_COL32(125, 226, 236, 255) };
    case ReleaseCategory::Demo:
        return { u8"ДЕМО", IM_COL32(74, 44, 18, 240), IM_COL32(158, 98, 42, 220), IM_COL32(252, 211, 125, 255) };
    case ReleaseCategory::Single:
        return { u8"СИНГЛ", IM_COL32(24, 49, 96, 240), IM_COL32(59, 130, 246, 220), IM_COL32(147, 197, 253, 255) };
    case ReleaseCategory::Unreleased:
        return { u8"UNRELEASED", IM_COL32(18, 62, 74, 240), IM_COL32(48, 145, 170, 220), IM_COL32(118, 230, 245, 255) };
    case ReleaseCategory::Live:
        return { u8"LIVE", IM_COL32(78, 62, 18, 240), IM_COL32(168, 136, 40, 220), IM_COL32(253, 224, 71, 255) };
    case ReleaseCategory::Instrumental:
        return { u8"ИНСТРУМЕНТАЛ", IM_COL32(44, 38, 92, 240), IM_COL32(106, 90, 205, 220), IM_COL32(186, 178, 255, 255) };
    }
    return { u8"АЛЬБОМ", IM_COL32(34, 45, 62, 240), IM_COL32(67, 84, 108, 220), IM_COL32(203, 213, 225, 255) };
}

bool IsPrimaryCategory(ReleaseCategory cat) {
    return cat == ReleaseCategory::Studio || cat == ReleaseCategory::Deluxe ||
           cat == ReleaseCategory::EP || cat == ReleaseCategory::Demo ||
           cat == ReleaseCategory::Single || cat == ReleaseCategory::Unreleased;
}

std::string PickFolderWin32(HWND owner) {
    std::string result;
    IFileOpenDialog* pfd = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd))) && pfd) {
        DWORD opts = 0;
        pfd->GetOptions(&opts);
        pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        pfd->SetTitle(L"Выберите папку с релизами");
        if (SUCCEEDED(pfd->Show(owner))) {
            IShellItem* psi = nullptr;
            if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
                PWSTR path = nullptr;
                if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    result = TextUtil::WideToUtf8(path);
                    CoTaskMemFree(path);
                }
                psi->Release();
            }
        }
        pfd->Release();
    }
    return result;
}

std::vector<std::string> PickMultipleAudioFilesWin32(HWND owner) {
    std::vector<std::string> results;
    IFileOpenDialog* pfd = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd))) && pfd) {
        DWORD opts = 0;
        pfd->GetOptions(&opts);
        pfd->SetOptions(opts | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR);
        pfd->SetTitle(L"Выберите бонусные треки");
        static const COMDLG_FILTERSPEC filterSpecs[] = {
            { L"Аудиофайлы", L"*.mp3;*.flac;*.wav;*.ogg;*.m4a;*.aac;*.opus;*.wma;*.mp2" },
            { L"Все файлы", L"*.*" }
        };
        pfd->SetFileTypes(2, filterSpecs);
        if (SUCCEEDED(pfd->Show(owner))) {
            IShellItemArray* items = nullptr;
            if (SUCCEEDED(pfd->GetResults(&items)) && items) {
                DWORD count = 0;
                items->GetCount(&count);
                for (DWORD i = 0; i < count; ++i) {
                    IShellItem* psi = nullptr;
                    if (SUCCEEDED(items->GetItemAt(i, &psi)) && psi) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                            results.push_back(TextUtil::WideToUtf8(path));
                            CoTaskMemFree(path);
                        }
                        psi->Release();
                    }
                }
                items->Release();
            }
        }
        pfd->Release();
    }
    return results;
}

std::string PickSingleAudioFileWin32(HWND owner) {
    wchar_t fileBuf[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrTitle = L"Выберите аудиофайл для замены";
    ofn.lpstrFilter = L"Аудиофайлы (*.mp3;*.flac;*.wav;*.ogg;*.m4a)\0*.mp3;*.flac;*.wav;*.ogg;*.m4a\0Все файлы (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return {};
    return TextUtil::WideToUtf8(fileBuf);
}

uint64_t HashFnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

std::string FindLocalFolderCoverPath(const fs::path& dir) {
    static const wchar_t* kNames[] = {
        L"cover.jpg", L"cover.jpeg", L"cover.png",
        L"folder.jpg", L"folder.jpeg", L"folder.png",
        L"front.jpg", L"front.jpeg", L"front.png",
        L"albumart.jpg", L"artwork.jpg", L"artwork.png"
    };
    std::error_code ec;
    auto probeDir = [&](const fs::path& d) -> std::string {
        if (d.empty() || !fs::is_directory(d, ec)) return {};
        for (const wchar_t* name : kNames) {
            fs::path candidate = d / name;
            if (fs::is_regular_file(candidate, ec)) {
                return TextUtil::WideToUtf8(candidate.wstring());
            }
        }
        // Fallback: first JPEG/PNG whose stem contains cover/front/folder/artwork
        for (fs::directory_iterator it(d, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) {
                ec.clear();
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = TextUtil::ToLowerUtf8(TextUtil::WideToUtf8(it->path().extension().wstring()));
            if (ext != ".jpg" && ext != ".jpeg" && ext != ".png") continue;
            const std::string stem = TextUtil::ToLowerUtf8(TextUtil::WideToUtf8(it->path().stem().wstring()));
            if (stem.find("cover") != std::string::npos ||
                stem.find("front") != std::string::npos ||
                stem.find("folder") != std::string::npos ||
                stem.find("artwork") != std::string::npos) {
                return TextUtil::WideToUtf8(it->path().wstring());
            }
        }
        return {};
    };

    if (std::string direct = probeDir(dir); !direct.empty()) {
        return direct;
    }
    // Check parent directory for multi-disc layouts (e.g. "Album/CD1/track.mp3")
    const fs::path parent = dir.parent_path();
    const std::string leafLower = TextUtil::ToLowerUtf8(TextUtil::WideToUtf8(dir.filename().wstring()));
    if (!parent.empty() && parent != dir &&
        (leafLower.rfind("cd", 0) == 0 || leafLower.rfind("disc", 0) == 0 || leafLower.rfind("disk", 0) == 0)) {
        return probeDir(parent);
    }
    return {};
}

std::string TagStrToUtf8(const TagLib::String& s) {
    if (s.isEmpty()) return {};
    return TextUtil::Trim(s.to8Bit(true));
}

DiscographyTrack ReadTrackMetadata(
    const fs::path& filePath,
    const std::unordered_map<std::string, const TrackItem*>& libByNormPath,
    const std::string& fallbackArtist,
    bool isBonus,
    std::string& outAlbumTitle,
    std::string& outAlbumArtist,
    int& outYear,
    std::string& outCoverPath) {
    DiscographyTrack tr;
    tr.filePath = TextUtil::WideToUtf8(filePath.wstring());
    tr.isBonus = isBonus;
    const std::string norm = TextUtil::NormalizePathForCompare(tr.filePath);

    auto libIt = libByNormPath.find(norm);
    if (libIt != libByNormPath.end() && libIt->second) {
        const TrackItem* item = libIt->second;
        tr.title = item->title;
        tr.artist = item->artist;
        tr.durationSeconds = item->durationSeconds;
        tr.durationText = item->durationText;
        outAlbumTitle = item->album;
        outAlbumArtist = item->artist;
        outYear = item->year;
        outCoverPath = item->coverPath;
    }

    // Supplement missing fields or track number from TagLib directly
    if (tr.title.empty() || tr.durationSeconds <= 0.0 || outAlbumTitle.empty() || outYear <= 0 || tr.trackNumber <= 0) {
        TagLib::FileRef ref(filePath.wstring().c_str());
        if (!ref.isNull()) {
            if (ref.tag()) {
                const TagLib::Tag* tag = ref.tag();
                if (tr.title.empty()) tr.title = TagStrToUtf8(tag->title());
                if (tr.artist.empty()) tr.artist = TagStrToUtf8(tag->artist());
                if (outAlbumTitle.empty()) outAlbumTitle = TagStrToUtf8(tag->album());
                if (outAlbumArtist.empty()) outAlbumArtist = TagStrToUtf8(tag->artist());
                if (outYear <= 0 && tag->year() >= 1900 && tag->year() <= 2100) {
                    outYear = static_cast<int>(tag->year());
                }
                if (tr.trackNumber <= 0) {
                    tr.trackNumber = static_cast<int>(tag->track());
                }
            }
            if (tr.durationSeconds <= 0.0 && ref.audioProperties()) {
                tr.durationSeconds = static_cast<double>(ref.audioProperties()->lengthInSeconds());
                tr.durationText = TextUtil::FormatDuration(tr.durationSeconds);
            }
        }
    }

    if (tr.title.empty()) {
        tr.title = TextUtil::WideToUtf8(filePath.stem().wstring());
    }
    if (tr.artist.empty()) {
        tr.artist = fallbackArtist.empty() ? std::string(u8"Неизвестный исполнитель") : fallbackArtist;
    }
    if (tr.durationText.empty()) {
        tr.durationText = TextUtil::FormatDuration(tr.durationSeconds);
    }
    return tr;
}

std::string MakeMetaKey(const std::string& artist, const std::string& title) {
    return TextUtil::ToLowerUtf8(TextUtil::Trim(artist)) + "\n" + TextUtil::ToLowerUtf8(TextUtil::Trim(title));
}

int64_t NowUnixSec() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

void DrawDashedRect(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, ImU32 col, float thickness = 1.0f, float dashLen = 6.0f, float gapLen = 4.0f) {
    auto drawSeg = [&](ImVec2 a, ImVec2 b) {
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len <= 0.1f) return;
        const float ux = dx / len;
        const float uy = dy / len;
        for (float t = 0.0f; t < len; t += dashLen + gapLen) {
            const float tEnd = std::min(len, t + dashLen);
            dl->AddLine(
                ImVec2(a.x + ux * t, a.y + uy * t),
                ImVec2(a.x + ux * tEnd, a.y + uy * tEnd),
                col, thickness);
        }
    };
    drawSeg(ImVec2(pMin.x + 4.0f, pMin.y), ImVec2(pMax.x - 4.0f, pMin.y));
    drawSeg(ImVec2(pMin.x + 4.0f, pMax.y), ImVec2(pMax.x - 4.0f, pMax.y));
    drawSeg(ImVec2(pMin.x, pMin.y + 4.0f), ImVec2(pMin.x, pMax.y - 4.0f));
    drawSeg(ImVec2(pMax.x, pMin.y + 4.0f), ImVec2(pMax.x, pMax.y - 4.0f));
}

} // namespace

DiscographyPage::DiscographyPage() = default;

void DiscographyPage::EnsureStoragePath() {
    if (!storagePathWide_.empty()) return;
    wchar_t localAppData[MAX_PATH]{};
    std::wstring dir;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData)) && localAppData[0] != L'\0') {
        dir = std::wstring(localAppData) + L"\\MusicPlayer";
    } else {
        DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            dir = std::wstring(localAppData) + L"\\MusicPlayer";
        } else {
            dir = L".\\MusicPlayerData";
        }
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    coversDirWide_ = dir + L"\\Covers";
    fs::create_directories(coversDirWide_, ec);
    storagePathWide_ = dir + L"\\discographies.json";
}

std::string DiscographyPage::ResolveCoverPath(const std::string& coverPath, const std::string& fallbackAudioPath) const {
    if (!coverPath.empty()) return coverPath;
    if (fallbackAudioPath.empty() || coversDirWide_.empty()) return {};
    const uint64_t h = HashFnv1a64(TextUtil::NormalizePathForCompare(fallbackAudioPath));
    wchar_t nameBuf[64];
    std::swprintf(nameBuf, 64, L"\\disco_%016llx.jpg", static_cast<unsigned long long>(h));
    return TextUtil::WideToUtf8(coversDirWide_ + nameBuf);
}

void DiscographyPage::Init() {
    if (initialized_) return;
    EnsureStoragePath();
    Load();
    initialized_ = true;
}

void DiscographyPage::Load() {
    EnsureStoragePath();
    discographies_.clear();
    trackMaxPercent_.clear();

    FILE* f = _wfopen(storagePathWide_.c_str(), L"rb");
    if (!f) return;
    std::fseek(f, 0, SEEK_END);
    const long long sz = _ftelli64(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 64LL * 1024 * 1024) {
        std::fclose(f);
        return;
    }
    std::string raw(static_cast<size_t>(sz), '\0');
    const size_t nRead = std::fread(raw.data(), 1, raw.size(), f);
    std::fclose(f);
    if (nRead != raw.size()) return;

    try {
        const auto root = nlohmann::json::parse(raw);
        if (root.contains("trackMaxPercent") && root["trackMaxPercent"].is_object()) {
            for (auto it = root["trackMaxPercent"].begin(); it != root["trackMaxPercent"].end(); ++it) {
                if (it.value().is_number_integer()) {
                    const int pct = std::clamp(it.value().get<int>(), 0, 100);
                    if (pct > 0) {
                        trackMaxPercent_[TextUtil::NormalizePathForCompare(it.key())] = pct;
                    }
                }
            }
        }
        if (!root.contains("discographies") || !root["discographies"].is_array()) return;

        for (const auto& jArt : root["discographies"]) {
            ArtistDiscography disc;
            disc.id = jArt.value("id", "");
            disc.artistName = jArt.value("artistName", "");
            disc.avatarPath = jArt.value("avatarPath", "");
            disc.singlesFolder = jArt.value("singlesFolder", "");
            disc.epFolder = jArt.value("epFolder", "");
            disc.livesFolder = jArt.value("livesFolder", "");
            disc.instrumentalsFolder = jArt.value("instrumentalsFolder", "");
            disc.deluxeFolder = jArt.value("deluxeFolder", "");
            disc.demoFolder = jArt.value("demoFolder", "");
            disc.unreleasedFolder = jArt.value("unreleasedFolder", "");

            if (jArt.contains("studioInputs") && jArt["studioInputs"].is_array()) {
                for (const auto& jSi : jArt["studioInputs"]) {
                    StudioAlbumInput si;
                    si.folderPath = jSi.value("folderPath", "");
                    if (jSi.contains("bonusTrackPaths") && jSi["bonusTrackPaths"].is_array()) {
                        for (const auto& jb : jSi["bonusTrackPaths"]) {
                            if (jb.is_string()) si.bonusTrackPaths.push_back(jb.get<std::string>());
                        }
                    }
                    disc.studioInputs.push_back(std::move(si));
                }
            }

            if (jArt.contains("releases") && jArt["releases"].is_array()) {
                for (const auto& jRel : jArt["releases"]) {
                    DiscographyRelease rel;
                    rel.key = jRel.value("key", "");
                    rel.title = jRel.value("title", "");
                    rel.artist = jRel.value("artist", "");
                    rel.coverPath = jRel.value("coverPath", "");
                    rel.folderPath = jRel.value("folderPath", "");
                    rel.year = jRel.value("year", 0);
                    rel.category = CategoryFromString(jRel.value("category", "studio"));
                    if (jRel.contains("tracks") && jRel["tracks"].is_array()) {
                        for (const auto& jTr : jRel["tracks"]) {
                            DiscographyTrack tr;
                            tr.filePath = jTr.value("filePath", "");
                            tr.title = jTr.value("title", "");
                            tr.artist = jTr.value("artist", "");
                            tr.durationText = jTr.value("durationText", "0:00");
                            tr.durationSeconds = jTr.value("durationSeconds", 0.0);
                            tr.trackNumber = jTr.value("trackNumber", 0);
                            tr.isBonus = jTr.value("isBonus", false);
                            if (!tr.filePath.empty()) {
                                rel.tracks.push_back(std::move(tr));
                            }
                        }
                    }
                    if (!rel.tracks.empty()) {
                        if (rel.key.empty()) {
                            rel.key = disc.id + "|" + CategoryToString(rel.category) + "|" + rel.title;
                        }
                        disc.releases.push_back(std::move(rel));
                    }
                }
            }

            if (!disc.id.empty() && !disc.releases.empty()) {
                discographies_.push_back(std::move(disc));
            }
        }
    } catch (...) {
        // Ignore malformed discographies.json safely
    }
}

void DiscographyPage::Save() const {
    if (storagePathWide_.empty()) return;
    nlohmann::json root;
    root["version"] = 2;
    root["discographies"] = nlohmann::json::array();

    nlohmann::json jPct = nlohmann::json::object();
    for (const auto& kv : trackMaxPercent_) {
        if (kv.second > 0) {
            jPct[kv.first] = std::clamp(kv.second, 0, 100);
        }
    }
    root["trackMaxPercent"] = std::move(jPct);

    for (const auto& disc : discographies_) {
        nlohmann::json jArt;
        jArt["id"] = disc.id;
        jArt["artistName"] = disc.artistName;
        jArt["avatarPath"] = disc.avatarPath;
        jArt["singlesFolder"] = disc.singlesFolder;
        jArt["epFolder"] = disc.epFolder;
        jArt["livesFolder"] = disc.livesFolder;
        jArt["instrumentalsFolder"] = disc.instrumentalsFolder;
        jArt["deluxeFolder"] = disc.deluxeFolder;
        jArt["demoFolder"] = disc.demoFolder;
        jArt["unreleasedFolder"] = disc.unreleasedFolder;

        jArt["studioInputs"] = nlohmann::json::array();
        for (const auto& si : disc.studioInputs) {
            nlohmann::json jSi;
            jSi["folderPath"] = si.folderPath;
            jSi["bonusTrackPaths"] = si.bonusTrackPaths;
            jArt["studioInputs"].push_back(std::move(jSi));
        }

        jArt["releases"] = nlohmann::json::array();
        for (const auto& rel : disc.releases) {
            nlohmann::json jRel;
            jRel["key"] = rel.key;
            jRel["title"] = rel.title;
            jRel["artist"] = rel.artist;
            jRel["coverPath"] = rel.coverPath;
            jRel["folderPath"] = rel.folderPath;
            jRel["year"] = rel.year;
            jRel["category"] = CategoryToString(rel.category);
            jRel["tracks"] = nlohmann::json::array();
            for (const auto& tr : rel.tracks) {
                nlohmann::json jTr;
                jTr["filePath"] = tr.filePath;
                jTr["title"] = tr.title;
                jTr["artist"] = tr.artist;
                jTr["durationText"] = tr.durationText;
                jTr["durationSeconds"] = tr.durationSeconds;
                jTr["trackNumber"] = tr.trackNumber;
                jTr["isBonus"] = tr.isBonus;
                jRel["tracks"].push_back(std::move(jTr));
            }
            jArt["releases"].push_back(std::move(jRel));
        }

        root["discographies"].push_back(std::move(jArt));
    }

    const std::string serialized = root.dump(2);
    FILE* f = _wfopen(storagePathWide_.c_str(), L"wb");
    if (!f) return;
    std::fwrite(serialized.data(), 1, serialized.size(), f);
    std::fclose(f);
}

void DiscographyPage::RecordTrackProgress(const std::string& filePath, double currentSec, double totalSec, bool forceSave) {
    if (filePath.empty()) return;
    if (!initialized_) Init();
    const std::string norm = TextUtil::NormalizePathForCompare(filePath);
    if (norm.empty()) return;

    if (totalSec > 0.0) {
        const int pct = std::clamp(static_cast<int>(std::floor((currentSec / totalSec) * 100.0 + 0.001)), 0, 100);
        if (pct > 0) {
            auto& stored = trackMaxPercent_[norm];
            if (pct > stored) {
                const bool hitComplete = (pct >= 100 && stored < 100);
                stored = pct;
                trackProgressDirty_ = true;
                if (hitComplete) {
                    forceSave = true;
                }
            }
        }
    }

    if (trackProgressDirty_) {
        const int64_t now = NowUnixSec();
        if (forceSave || lastProgressSaveSec_ == 0 || (now - lastProgressSaveSec_) >= 8) {
            Save();
            trackProgressDirty_ = false;
            lastProgressSaveSec_ = now;
        }
    } else if (forceSave && lastProgressSaveSec_ == 0) {
        lastProgressSaveSec_ = NowUnixSec();
    }
}

int DiscographyPage::GetTrackMaxPercent(const std::string& filePath) const {
    if (filePath.empty()) return 0;
    const std::string norm = TextUtil::NormalizePathForCompare(filePath);
    auto it = trackMaxPercent_.find(norm);
    return (it != trackMaxPercent_.end()) ? std::clamp(it->second, 0, 100) : 0;
}

bool DiscographyPage::LookupTrackInfo(const std::string& filePath, TrackItem& outTrack) const {
    if (filePath.empty()) return false;
    const std::string targetNorm = TextUtil::NormalizePathForCompare(filePath);
    for (const auto& disc : discographies_) {
        for (const auto& rel : disc.releases) {
            for (const auto& tr : rel.tracks) {
                if (TextUtil::NormalizePathForCompare(tr.filePath) == targetNorm) {
                    outTrack = TrackItem{};
                    outTrack.filePath = tr.filePath;
                    outTrack.title = tr.title.empty() ? fs::path(TextUtil::Utf8ToWide(tr.filePath)).stem().u8string() : tr.title;
                    outTrack.artist = !tr.artist.empty() ? tr.artist : (!rel.artist.empty() ? rel.artist : disc.artistName);
                    outTrack.album = rel.title;
                    outTrack.coverPath = !rel.coverPath.empty() ? rel.coverPath : disc.avatarPath;
                    outTrack.durationSeconds = tr.durationSeconds;
                    outTrack.durationText = tr.durationText;
                    outTrack.year = rel.year;
                    outTrack.titleLower = TextUtil::ToLowerUtf8(outTrack.title);
                    outTrack.artistLower = TextUtil::ToLowerUtf8(outTrack.artist);
                    outTrack.albumLower = TextUtil::ToLowerUtf8(outTrack.album);
                    return true;
                }
            }
        }
    }
    return false;
}

bool DiscographyPage::ContainsTrackOrAlbum(const std::string& filePath, const std::string& artistLower, const std::string& albumLower) const {
    if (discographies_.empty()) return false;
    const std::string targetNorm = filePath.empty() ? std::string() : TextUtil::NormalizePathForCompare(filePath);
    for (const auto& disc : discographies_) {
        for (const auto& rel : disc.releases) {
            if (!targetNorm.empty()) {
                for (const auto& tr : rel.tracks) {
                    if (TextUtil::NormalizePathForCompare(tr.filePath) == targetNorm) {
                        return true;
                    }
                }
            }
            if (!albumLower.empty() && TextUtil::ToLowerUtf8(TextUtil::Trim(rel.title)) == albumLower) {
                if (artistLower.empty() ||
                    TextUtil::ToLowerUtf8(TextUtil::Trim(rel.artist)) == artistLower ||
                    TextUtil::ToLowerUtf8(TextUtil::Trim(disc.artistName)) == artistLower) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool DiscographyPage::ReplaceTrackAudioFile(
    HWND hwnd,
    ArtistDiscography& disc,
    DiscographyRelease& rel,
    size_t trackIdx,
    const DiscographyCallbacks& callbacks) {
    if (trackIdx >= rel.tracks.size()) return false;
    const std::string pickedUtf8 = PickSingleAudioFileWin32(hwnd);
    if (pickedUtf8.empty()) return false;

    DiscographyTrack& tr = rel.tracks[trackIdx];
    const std::string oldPath = tr.filePath;
    const std::string oldNorm = TextUtil::NormalizePathForCompare(oldPath);
    const std::string newNorm = TextUtil::NormalizePathForCompare(pickedUtf8);

    if (callbacks.onBeforeReplaceFile && !oldPath.empty()) {
        callbacks.onBeforeReplaceFile(oldPath);
    }

    // Transfer accumulated listen progress percent from old path to new path
    int carriedPct = 0;
    auto oldIt = trackMaxPercent_.find(oldNorm);
    if (oldIt != trackMaxPercent_.end()) {
        carriedPct = oldIt->second;
        if (oldNorm != newNorm) {
            trackMaxPercent_.erase(oldIt);
        }
    }
    if (carriedPct > 0 && !newNorm.empty()) {
        trackMaxPercent_[newNorm] = std::max(trackMaxPercent_[newNorm], carriedPct);
    }

    // Update studio bonus path reference if applicable
    for (auto& si : disc.studioInputs) {
        for (auto& bp : si.bonusTrackPaths) {
            if (TextUtil::NormalizePathForCompare(bp) == oldNorm) {
                bp = pickedUtf8;
            }
        }
    }

    tr.filePath = pickedUtf8;
    tr.title.clear();
    tr.durationSeconds = 0.0;
    tr.durationText.clear();

    const fs::path newFsPath(TextUtil::Utf8ToWide(pickedUtf8));
    TagLib::FileRef ref(newFsPath.wstring().c_str());
    if (!ref.isNull()) {
        if (ref.tag()) {
            const std::string tTitle = TagStrToUtf8(ref.tag()->title());
            const std::string tArtist = TagStrToUtf8(ref.tag()->artist());
            if (!tTitle.empty()) tr.title = tTitle;
            if (!tArtist.empty()) tr.artist = tArtist;
            if (ref.tag()->track() > 0) tr.trackNumber = static_cast<int>(ref.tag()->track());
        }
        if (ref.audioProperties() && ref.audioProperties()->lengthInSeconds() > 0) {
            tr.durationSeconds = static_cast<double>(ref.audioProperties()->lengthInSeconds());
        }
    }
    if (tr.durationSeconds <= 0.0) {
        AudioProbeInfo probe{};
        if (AudioEngine::ProbeAudioInfo(pickedUtf8, probe) && probe.durationSeconds > 0.0) {
            tr.durationSeconds = probe.durationSeconds;
        }
    }
    if (tr.title.empty()) {
        tr.title = TextUtil::WideToUtf8(newFsPath.stem().wstring());
    }
    tr.durationText = TextUtil::FormatDuration(tr.durationSeconds);

    Save();
    trackProgressDirty_ = false;
    lastProgressSaveSec_ = NowUnixSec();

    if (callbacks.onFileReplaced) {
        callbacks.onFileReplaced(oldPath, pickedUtf8);
    }
    return true;
}

void DiscographyPage::SyncListenedCache(Library& library) {
    const uint64_t ver = library.GetStatsVersion();
    if (ver == cachedStatsVersion_) return;
    cachedStatsVersion_ = ver;

    listenedNormPaths_.clear();
    listenedMetaKeys_.clear();
    std::vector<ListenEvent> events;
    library.GetListenEventsSnapshot(events);
    for (const auto& ev : events) {
        if (!ev.trackPath.empty()) {
            listenedNormPaths_.insert(TextUtil::NormalizePathForCompare(ev.trackPath));
        }
        if (!ev.title.empty()) {
            listenedMetaKeys_.insert(MakeMetaKey(ev.artist, ev.title));
        }
    }
}

bool DiscographyPage::IsTrackListened(const DiscographyTrack& tr) const {
    if (!tr.filePath.empty()) {
        const std::string norm = TextUtil::NormalizePathForCompare(tr.filePath);
        if (listenedNormPaths_.find(norm) != listenedNormPaths_.end()) {
            return true;
        }
        auto pit = trackMaxPercent_.find(norm);
        if (pit != trackMaxPercent_.end() && pit->second >= 100) {
            return true;
        }
    }
    if (!tr.title.empty()) {
        if (listenedMetaKeys_.find(MakeMetaKey(tr.artist, tr.title)) != listenedMetaKeys_.end()) {
            return true;
        }
    }
    return false;
}

void DiscographyPage::ScanCategoryFolder(
    const std::string& folderPath,
    ReleaseCategory category,
    const std::unordered_map<std::string, const TrackItem*>& libByNormPath,
    const std::string& fallbackArtist,
    std::vector<DiscographyRelease>& outReleases) const {
    const std::string trimmed = TextUtil::Trim(folderPath);
    if (trimmed.empty()) return;

    const fs::path rootDir(TextUtil::Utf8ToWide(trimmed));
    std::error_code ec;
    if (!fs::is_directory(rootDir, ec)) return;

    // Group audio files by album tag (fallback: parent directory name)
    struct GroupBucket {
        DiscographyRelease release;
    };
    std::map<std::string, GroupBucket> buckets;

    for (fs::recursive_directory_iterator it(rootDir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        const std::string extLower = TextUtil::ToLowerUtf8(TextUtil::WideToUtf8(it->path().extension().wstring()));
        if (!TextUtil::IsSupportedAudioExtension(extLower)) continue;

        std::string albumTitle;
        std::string albumArtist;
        int year = 0;
        std::string coverPath;
        DiscographyTrack tr = ReadTrackMetadata(it->path(), libByNormPath, fallbackArtist, false, albumTitle, albumArtist, year, coverPath);

        if (albumTitle.empty()) {
            albumTitle = TextUtil::WideToUtf8(it->path().parent_path().filename().wstring());
        }
        if (albumTitle.empty()) {
            albumTitle = TextUtil::GetFolderBaseName(trimmed);
        }
        if (albumArtist.empty()) {
            albumArtist = fallbackArtist;
        }

        const std::string bucketKey = TextUtil::ToLowerUtf8(albumTitle);
        auto& b = buckets[bucketKey];
        if (b.release.title.empty()) {
            b.release.title = albumTitle;
            b.release.artist = albumArtist;
            b.release.folderPath = TextUtil::WideToUtf8(it->path().parent_path().wstring());
            b.release.category = category;
        }
        if (b.release.year <= 0 && year > 0) b.release.year = year;
        if (b.release.coverPath.empty()) {
            if (!coverPath.empty()) {
                b.release.coverPath = coverPath;
            } else {
                b.release.coverPath = FindLocalFolderCoverPath(it->path().parent_path());
            }
        }
        b.release.tracks.push_back(std::move(tr));
    }

    for (auto& kv : buckets) {
        auto& rel = kv.second.release;
        if (rel.tracks.empty()) continue;
        std::sort(rel.tracks.begin(), rel.tracks.end(), [](const DiscographyTrack& a, const DiscographyTrack& b) {
            if (a.isBonus != b.isBonus) return !a.isBonus;
            if (a.trackNumber > 0 && b.trackNumber > 0 && a.trackNumber != b.trackNumber) {
                return a.trackNumber < b.trackNumber;
            }
            return TextUtil::ToLowerUtf8(a.title) < TextUtil::ToLowerUtf8(b.title);
        });
        outReleases.push_back(std::move(rel));
    }
}

void DiscographyPage::RebuildArtistReleases(ArtistDiscography& disc, const std::vector<TrackItem>& libraryTracks) {
    std::unordered_map<std::string, const TrackItem*> libByNormPath;
    libByNormPath.reserve(libraryTracks.size());
    for (const auto& t : libraryTracks) {
        libByNormPath[TextUtil::NormalizePathForCompare(t.filePath)] = &t;
    }

    std::vector<DiscographyRelease> allReleases;
    std::unordered_map<std::string, int> artistVotes;

    // 1. Studio albums with attached bonus tracks
    for (const auto& si : disc.studioInputs) {
        std::vector<DiscographyRelease> studioGroup;
        ScanCategoryFolder(si.folderPath, ReleaseCategory::Studio, libByNormPath, disc.artistName, studioGroup);

        // Attach bonus tracks to the end of the album (if multiple sub-albums in one folder, attach to the last)
        if (!si.bonusTrackPaths.empty()) {
            if (studioGroup.empty()) {
                DiscographyRelease bonusOnly;
                bonusOnly.title = TextUtil::GetFolderBaseName(si.folderPath);
                if (bonusOnly.title.empty()) bonusOnly.title = u8"Студийный альбом";
                bonusOnly.artist = disc.artistName;
                bonusOnly.folderPath = si.folderPath;
                bonusOnly.category = ReleaseCategory::Studio;
                studioGroup.push_back(std::move(bonusOnly));
            }
            DiscographyRelease& target = studioGroup.back();
            std::unordered_set<std::string> existingPaths;
            for (const auto& t : target.tracks) {
                existingPaths.insert(TextUtil::NormalizePathForCompare(t.filePath));
            }
            for (const auto& bPath : si.bonusTrackPaths) {
                const std::string norm = TextUtil::NormalizePathForCompare(bPath);
                if (!existingPaths.insert(norm).second) continue;
                std::string albTitle, albArtist, coverPath;
                int year = 0;
                DiscographyTrack bTr = ReadTrackMetadata(fs::path(TextUtil::Utf8ToWide(bPath)), libByNormPath, disc.artistName, true, albTitle, albArtist, year, coverPath);
                if (target.coverPath.empty() && !coverPath.empty()) target.coverPath = coverPath;
                if (target.year <= 0 && year > 0) target.year = year;
                target.tracks.push_back(std::move(bTr));
            }
        }

        for (auto& r : studioGroup) {
            if (!r.artist.empty()) artistVotes[r.artist]++;
            allReleases.push_back(std::move(r));
        }
    }

    // 2. Optional additional categories
    auto scanOpt = [&](const std::string& folder, ReleaseCategory cat) {
        std::vector<DiscographyRelease> grp;
        ScanCategoryFolder(folder, cat, libByNormPath, disc.artistName, grp);
        for (auto& r : grp) {
            if (!r.artist.empty()) artistVotes[r.artist]++;
            allReleases.push_back(std::move(r));
        }
    };
    scanOpt(disc.deluxeFolder, ReleaseCategory::Deluxe);
    scanOpt(disc.epFolder, ReleaseCategory::EP);
    scanOpt(disc.demoFolder, ReleaseCategory::Demo);
    scanOpt(disc.singlesFolder, ReleaseCategory::Single);
    scanOpt(disc.unreleasedFolder, ReleaseCategory::Unreleased);
    scanOpt(disc.livesFolder, ReleaseCategory::Live);
    scanOpt(disc.instrumentalsFolder, ReleaseCategory::Instrumental);

    // Choose dominant artist name if missing
    if (disc.artistName.empty()) {
        int bestVotes = 0;
        for (const auto& kv : artistVotes) {
            if (kv.second > bestVotes) {
                bestVotes = kv.second;
                disc.artistName = kv.first;
            }
        }
        if (disc.artistName.empty()) disc.artistName = u8"Исполнитель";
    }

    // Sort releases by category order, then year asc, then title asc
    std::sort(allReleases.begin(), allReleases.end(), [](const DiscographyRelease& a, const DiscographyRelease& b) {
        if (a.category != b.category) return static_cast<int>(a.category) < static_cast<int>(b.category);
        if (a.year != b.year) {
            if (a.year > 0 && b.year > 0) return a.year < b.year;
            return a.year > 0;
        }
        return TextUtil::ToLowerUtf8(a.title) < TextUtil::ToLowerUtf8(b.title);
    });

    std::unordered_map<std::string, std::string> libAlbumCoverByKey;
    for (const auto& t : libraryTracks) {
        if (!t.coverPath.empty() && !t.albumLower.empty()) {
            const std::string ak = t.artistLower + "\n" + t.albumLower;
            if (libAlbumCoverByKey.find(ak) == libAlbumCoverByKey.end()) {
                libAlbumCoverByKey[ak] = t.coverPath;
            }
        }
    }

    disc.avatarPath.clear();
    for (size_t i = 0; i < allReleases.size(); ++i) {
        auto& rel = allReleases[i];
        rel.key = disc.id + "|" + CategoryToString(rel.category) + "|" + TextUtil::ToLowerUtf8(rel.title) + "|" + std::to_string(i);
        if (rel.coverPath.empty() && !rel.folderPath.empty()) {
            rel.coverPath = FindLocalFolderCoverPath(fs::path(TextUtil::Utf8ToWide(rel.folderPath)));
        }
        if (rel.coverPath.empty()) {
            const std::string ak = TextUtil::ToLowerUtf8(rel.artist) + "\n" + TextUtil::ToLowerUtf8(rel.title);
            auto cit = libAlbumCoverByKey.find(ak);
            if (cit != libAlbumCoverByKey.end()) {
                rel.coverPath = cit->second;
            }
        }
        if (rel.coverPath.empty() && !rel.tracks.empty()) {
            rel.coverPath = ResolveCoverPath(std::string{}, rel.tracks.front().filePath);
        }
        if (disc.avatarPath.empty() && !rel.coverPath.empty()) {
            disc.avatarPath = rel.coverPath;
        }
    }

    disc.releases = std::move(allReleases);
}

void DiscographyPage::RefreshAll(const std::vector<TrackItem>& libraryTracks) {
    for (auto& disc : discographies_) {
        RebuildArtistReleases(disc, libraryTracks);
    }
    Save();
}

void DiscographyPage::OpenAddModal() {
    modalStudioInputs_.clear();
    modalStudioInputs_.push_back(StudioAlbumInput{});
    modalSinglesFolder_.clear();
    modalEpFolder_.clear();
    modalLivesFolder_.clear();
    modalInstrumentalsFolder_.clear();
    modalDeluxeFolder_.clear();
    modalDemoFolder_.clear();
    modalUnreleasedFolder_.clear();
    modalErrorText_.clear();
    openModalRequested_ = true;
}

void DiscographyPage::BuildDiscographyFromModal(const std::vector<TrackItem>& libraryTracks) {
    ArtistDiscography disc;
    static uint64_t sIdSeq = 1;
    disc.id = "disco_" + std::to_string(NowUnixSec()) + "_" + std::to_string(sIdSeq++);
    for (const auto& si : modalStudioInputs_) {
        if (!TextUtil::Trim(si.folderPath).empty() || !si.bonusTrackPaths.empty()) {
            disc.studioInputs.push_back(si);
        }
    }
    disc.singlesFolder = TextUtil::Trim(modalSinglesFolder_);
    disc.epFolder = TextUtil::Trim(modalEpFolder_);
    disc.livesFolder = TextUtil::Trim(modalLivesFolder_);
    disc.instrumentalsFolder = TextUtil::Trim(modalInstrumentalsFolder_);
    disc.deluxeFolder = TextUtil::Trim(modalDeluxeFolder_);
    disc.demoFolder = TextUtil::Trim(modalDemoFolder_);
    disc.unreleasedFolder = TextUtil::Trim(modalUnreleasedFolder_);

    RebuildArtistReleases(disc, libraryTracks);
    if (disc.releases.empty()) {
        modalErrorText_ = u8"В указанных папках не найдено аудиофайлов.";
        return;
    }

    discographies_.push_back(std::move(disc));
    Save();
    modalErrorText_.clear();
    modalOpen_ = false;
    ImGui::CloseCurrentPopup();
}

void DiscographyPage::RenderAddModal(HWND hwnd, const std::vector<TrackItem>& libraryTracks, const DiscographyFonts& fonts) {
    constexpr const char* kModalId = "AddDiscographyModal";
    if (openModalRequested_) {
        openModalRequested_ = false;
        modalOpen_ = true;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float modalW = std::min(720.0f, vp->Size.x - 40.0f);
    const float modalH = std::min(760.0f, vp->Size.y - 44.0f);
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(modalW, modalH), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.067f, 0.090f, 0.122f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    if (ImGui::BeginPopupModal(kModalId, &open, flags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 winPos = ImGui::GetWindowPos();
        const float winW = ImGui::GetWindowWidth();
        const float winH = ImGui::GetWindowHeight();

        // Modal title bar (fixed)
        constexpr float kHdrH = 44.0f;
        dl->AddRectFilled(winPos, ImVec2(winPos.x + winW, winPos.y + kHdrH), IM_COL32(20, 27, 36, 255), 10.0f, ImDrawFlags_RoundCornersTop);
        dl->AddLine(ImVec2(winPos.x, winPos.y + kHdrH), ImVec2(winPos.x + winW, winPos.y + kHdrH), ToU32(ColBorder), 1.0f);
        DrawVectorDiscIcon(dl, ImVec2(winPos.x + 22.0f, winPos.y + kHdrH * 0.5f), 7.5f, ToU32(ColAccentHover));

        ImGui::SetCursorPos(ImVec2(38.0f, 12.0f));
        ImGui::PushFont(fonts.bold ? fonts.bold : ImGui::GetFont());
        ImGui::TextColored(ColTextPrimary, u8"Добавить дискографию исполнителя");
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(winW - 36.0f, 9.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##CloseAddDiscoModal", ImVec2(26.0f, 26.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            modalOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        DrawVectorClose(dl, ImVec2(winPos.x + winW - 23.0f, winPos.y + 22.0f), 4.8f, ToU32(ColTextSecond));

        // Scrollable central content area strictly between fixed header and fixed footer
        constexpr float kFooterH = 58.0f;
        const float bodyH = std::max(120.0f, winH - kHdrH - kFooterH);
        ImGui::SetCursorPos(ImVec2(1.0f, kHdrH));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 16.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 6.0f));
        ImGui::BeginChild(
            "##AddDiscoBody",
            ImVec2(std::max(280.0f, winW - 2.0f), bodyH),
            ImGuiChildFlags_None,
            ImGuiWindowFlags_AlwaysVerticalScrollbar);

        const float innerW = std::max(260.0f, ImGui::GetContentRegionAvail().x - 4.0f);
        ImFont* fSmall = fonts.caption ? fonts.caption : ImGui::GetFont();
        ImFont* fBody = fonts.body ? fonts.body : ImGui::GetFont();
        ImFont* fBold = fonts.bold ? fonts.bold : ImGui::GetFont();
        ImFont* fSub = fonts.subHeader ? fonts.subHeader : fBold;

        const float smallLineH = std::ceil(fSmall->FontSize * 1.25f);
        const float inputH = std::max(36.0f, std::ceil(fBody->FontSize + 18.0f));
        const float inputPadY = std::max(5.0f, std::floor((inputH - fBody->FontSize) * 0.5f));
        const float browseW = 108.0f;

        ImGui::PushFont(fSub);
        ImGui::TextColored(ColTextPrimary, u8"Укажите студийные альбомы и папки релизов исполнителя");
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        // Studio album cards — automatic ImGui vertical sizing, zero overlapping coordinates
        int removeStudioIdx = -1;
        for (int i = 0; i < static_cast<int>(modalStudioInputs_.size()); ++i) {
            auto& si = modalStudioInputs_[static_cast<size_t>(i)];
            ImGui::PushID(1000 + i);

            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.075f, 0.102f, 0.137f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 8.0f));
            ImGui::BeginChild(
                "##StudioAlbumCard",
                ImVec2(innerW, 0.0f),
                ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

            const float cInnerW = std::max(220.0f, ImGui::GetContentRegionAvail().x);

            // Header row: title + optional remove "X" button
            if (ImGui::BeginTable("##StdHdrTbl", 2, ImGuiTableFlags_SizingStretchProp, ImVec2(cInnerW, 0.0f))) {
                ImGui::TableSetupColumn("title", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("rm", ImGuiTableColumnFlags_WidthFixed, 28.0f);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                ImGui::PushFont(fBold);
                ImGui::TextColored(ColTextPrimary, u8"Студийный альбом #%d", i + 1);
                ImGui::PopFont();

                ImGui::TableSetColumnIndex(1);
                if (modalStudioInputs_.size() > 1) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.9f, 0.3f, 0.3f, 0.22f));
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
                    if (ImGui::Button("X##RmStudio", ImVec2(24.0f, 24.0f))) {
                        removeStudioIdx = i;
                    }
                    ImGui::PopStyleVar(3);
                    ImGui::PopStyleColor(2);
                }
                ImGui::EndTable();
            }

            // Folder input + Browse button row
            const float inputW = std::max(120.0f, cInnerW - browseW - 10.0f);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ColInputBg);
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, inputPadY));
            ImGui::PushFont(fBody);
            ImGui::SetNextItemWidth(inputW);
            ImGui::InputTextWithHint("##StudioFolder", u8"Выберите папку со студийным альбомом (или основную папку)...", &si.folderPath);
            ImGui::PopFont();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(2);

            ImGui::SameLine(0.0f, 10.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.165f, 0.215f, 0.285f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, inputPadY));
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
            ImGui::PushFont(fBody);
            if (ImGui::Button(u8"Обзор...##StdBr", ImVec2(browseW, inputH))) {
                const std::string picked = PickFolderWin32(hwnd);
                if (!picked.empty()) si.folderPath = picked;
            }
            ImGui::PopFont();
            ImGui::PopStyleVar(4);
            ImGui::PopStyleColor(3);

            ImGui::Dummy(ImVec2(0.0f, 4.0f));

            // Bonus tracks nested box — pure table alignment & AutoResizeY
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.088f, 0.100f, 0.106f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.450f, 0.360f, 0.130f, 0.65f));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 6.0f));
            ImGui::BeginChild(
                "##BonusBox",
                ImVec2(cInnerW, 0.0f),
                ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

            const float bInnerW = std::max(180.0f, ImGui::GetContentRegionAvail().x);
            const char* kBonusBtnLbl = u8"Выбрать бонусные треки...";
            const float bBtnW = std::min(bInnerW * 0.52f, std::max(232.0f, fBody->CalcTextSizeA(fBody->FontSize, 600.0f, 0.0f, kBonusBtnLbl).x + 32.0f));
            const float bBtnH = std::max(36.0f, std::ceil(fBody->FontSize + 18.0f));

            if (ImGui::BeginTable("##BonusHeaderTbl", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings)) {
                ImGui::TableSetupColumn("Lbl", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Btn", ImGuiTableColumnFlags_WidthFixed, bBtnW);
                ImGui::TableNextRow();

                // Column 0: 2 lines of text cleanly stacked
                ImGui::TableSetColumnIndex(0);
                ImGui::PushFont(fBold);
                ImGui::TextColored(ColBonusText, u8"Бонусные треки к этому альбому");
                ImGui::PopFont();
                ImGui::Dummy(ImVec2(0.0f, 2.0f));
                ImGui::PushFont(fSmall);
                ImGui::TextWrapped(u8"Прикрепятся в конец именно этого альбома с меткой БОНУС.");
                if (!si.bonusTrackPaths.empty()) {
                    ImGui::Dummy(ImVec2(0.0f, 2.0f));
                    ImGui::TextColored(ColBonusText, u8"Выбрано бонусных треков: %zu", si.bonusTrackPaths.size());
                    ImGui::SameLine(0.0f, 12.0f);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                    ImGui::PushStyleColor(ImGuiCol_Text, ColDanger);
                    if (ImGui::SmallButton(u8"Очистить##ClrBonus")) {
                        si.bonusTrackPaths.clear();
                    }
                    ImGui::PopStyleColor(2);
                }
                ImGui::PopFont();

                // Column 1: yellow button strictly vertically centered inside table cell and frame
                ImGui::TableSetColumnIndex(1);
                const float leftBlockH = fBold->FontSize + 4.0f + smallLineH;
                const float centerPadY = std::max(0.0f, (leftBlockH - bBtnH) * 0.5f);
                if (centerPadY > 0.5f) {
                    ImGui::Dummy(ImVec2(0.0f, centerPadY));
                }
                const float bPadY = std::max(0.0f, std::floor((bBtnH - fBody->FontSize) * 0.5f));
                ImGui::PushStyleColor(ImGuiCol_Button, ColBonusBg);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.08f, 0.95f));
                ImGui::PushStyleColor(ImGuiCol_Border, ColBonusBorder);
                ImGui::PushStyleColor(ImGuiCol_Text, ColBonusText);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, bPadY));
                ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
                ImGui::PushFont(fBody);
                if (ImGui::Button(u8"Выбрать бонусные треки...##PickBonus", ImVec2(bBtnW, bBtnH))) {
                    const auto pickedFiles = PickMultipleAudioFilesWin32(hwnd);
                    for (const auto& f : pickedFiles) {
                        if (std::find(si.bonusTrackPaths.begin(), si.bonusTrackPaths.end(), f) == si.bonusTrackPaths.end()) {
                            si.bonusTrackPaths.push_back(f);
                        }
                    }
                }
                ImGui::PopFont();
                ImGui::PopStyleVar(4);
                ImGui::PopStyleColor(4);

                ImGui::EndTable();
            }

            ImGui::EndChild();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(2);

            ImGui::EndChild();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(2);

            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ImGui::PopID();
        }
        if (removeStudioIdx >= 0 && static_cast<size_t>(removeStudioIdx) < modalStudioInputs_.size()) {
            modalStudioInputs_.erase(modalStudioInputs_.begin() + removeStudioIdx);
        }

        // Standard centered "+ Добавить ещё студийный альбом" button (32px height, normal FramePadding)
        {
            const float addAlbH = 32.0f;
            const ImVec2 dMin = ImGui::GetCursorScreenPos();
            const ImVec2 dMax(dMin.x + innerW, dMin.y + addAlbH);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.082f, 0.114f, 0.157f, 0.65f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.118f, 0.173f, 0.255f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.150f, 0.220f, 0.320f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_Text, ColAccentHover);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
            ImGui::PushFont(fSmall);
            if (ImGui::Button(u8"+ Добавить ещё студийный альбом", ImVec2(innerW, addAlbH))) {
                modalStudioInputs_.push_back(StudioAlbumInput{});
            }
            ImGui::PopFont();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(4);
            DrawDashedRect(ImGui::GetWindowDrawList(), dMin, dMax, IM_COL32(72, 108, 158, 185), 1.0f, 5.0f, 4.0f);
        }

        ImGui::Dummy(ImVec2(0.0f, 16.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 12.0f));

        // Optional categories container: ZERO fixed height! Border drawn strictly from real group bounds.
        const float optInnerW = std::max(200.0f, innerW - 28.0f);
        ImDrawList* bdl = ImGui::GetWindowDrawList();
        const int bgSlot = bdl->VtxBuffer.Size;
        bdl->ChannelsSplit(2);
        bdl->ChannelsSetCurrent(1);

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 14.0f);
        ImGui::BeginGroup();
        ImGui::Dummy(ImVec2(0.0f, 12.0f));

        ImGui::PushFont(fBold);
        ImGui::TextColored(ColTextSecond, u8"Дополнительные категории релизов (необязательно)");
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        auto renderOptFolderRow = [&](const char* id, const char* title, const char* hint, std::string& field) {
            ImGui::PushID(id);
            ImGui::PushFont(fBody);
            ImGui::TextColored(ColTextPrimary, "%s", title);
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0.0f, 6.0f));

            const float inputW = std::max(120.0f, optInnerW - browseW - 10.0f);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ColInputBg);
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, inputPadY));
            ImGui::PushFont(fBody);
            ImGui::SetNextItemWidth(inputW);
            ImGui::InputTextWithHint("##OptFolder", hint, &field);
            ImGui::PopFont();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(2);

            ImGui::SameLine(0.0f, 10.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.165f, 0.215f, 0.285f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, inputPadY));
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
            ImGui::PushFont(fBody);
            if (ImGui::Button(u8"Обзор...##OptBr", ImVec2(browseW, inputH))) {
                const std::string picked = PickFolderWin32(hwnd);
                if (!picked.empty()) field = picked;
            }
            ImGui::PopFont();
            ImGui::PopStyleVar(4);
            ImGui::PopStyleColor(3);

            ImGui::Dummy(ImVec2(0.0f, 12.0f));
            ImGui::PopID();
        };

        renderOptFolderRow("cat_singles", u8"Синглы", u8"Опциональная папка с синглами...", modalSinglesFolder_);
        renderOptFolderRow("cat_ep", u8"EP", u8"Опциональная папка с мини-альбомами (EP)...", modalEpFolder_);
        renderOptFolderRow("cat_lives", u8"Лайвы", u8"Опциональная папка с концертными записями (Live)...", modalLivesFolder_);
        renderOptFolderRow("cat_inst", u8"Инструменталы", u8"Опциональная папка с инструменталами и минусами...", modalInstrumentalsFolder_);
        renderOptFolderRow("cat_deluxe", u8"Deluxe Album (Делюкс-издания)", u8"Опциональная папка с Deluxe / расширенными изданиями...", modalDeluxeFolder_);
        renderOptFolderRow("cat_demo", u8"Демо (Demo)", u8"Опциональная папка с демо-записями (Demo)...", modalDemoFolder_);
        renderOptFolderRow("cat_unrel", u8"Неизданное (Unreleased)", u8"Опциональная папка с неизданными треками (Unreleased)...", modalUnreleasedFolder_);

        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        ImGui::EndGroup();

        const ImVec2 grpMin = ImGui::GetItemRectMin();
        const ImVec2 grpMax = ImGui::GetItemRectMax();
        const ImVec2 frameMin(grpMin.x - 14.0f, grpMin.y);
        const ImVec2 frameMax(frameMin.x + innerW, grpMax.y);

        (void)bgSlot;
        bdl->ChannelsSetCurrent(0);
        bdl->AddRectFilled(frameMin, frameMax, IM_COL32(19, 26, 35, 255), 8.0f);
        bdl->AddRect(frameMin, frameMax, ToU32(ColBorder), 8.0f, 0, 1.0f);
        bdl->ChannelsMerge();

        if (!modalErrorText_.empty()) {
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ImGui::PushFont(fSmall);
            ImGui::TextColored(ColDanger, "%s", modalErrorText_.c_str());
            ImGui::PopFont();
        }
        ImGui::Dummy(ImVec2(0.0f, 18.0f));

        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        // Modal footer bar with solid opaque background so scrolled content never overlaps buttons
        const ImVec2 footMin(winPos.x + 1.0f, winPos.y + winH - kFooterH);
        const ImVec2 footMax(winPos.x + winW - 1.0f, winPos.y + winH - 1.0f);
        dl->AddRectFilled(footMin, footMax, IM_COL32(17, 23, 31, 255), 10.0f, ImDrawFlags_RoundCornersBottom);
        dl->AddLine(ImVec2(winPos.x, winPos.y + winH - kFooterH), ImVec2(winPos.x + winW, winPos.y + winH - kFooterH), ToU32(ColBorder), 1.0f);
        const float cancelW = 92.0f;
        const float addW = 112.0f;
        ImGui::SetCursorPos(ImVec2(winW - 22.0f - addW - cancelW - 10.0f, winH - kFooterH + 12.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.165f, 0.215f, 0.285f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(u8"Отмена##DiscoCancel", ImVec2(cancelW, 34.0f))) {
            modalOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);

        ImGui::SameLine(0.0f, 10.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(u8"Добавить##DiscoSave", ImVec2(addW, 34.0f))) {
            BuildDiscographyFromModal(libraryTracks);
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        ImGui::EndPopup();
    } else {
        modalOpen_ = false;
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void DiscographyPage::Render(
    HWND hwnd,
    Library& library,
    TextureCache& textures,
    const std::vector<TrackItem>& libraryTracks,
    const std::unordered_map<std::string, size_t>& pathToIndex,
    const std::string& currentPlayingPath,
    const DiscographyFonts& fonts,
    const DiscographyCallbacks& callbacks) {
    (void)pathToIndex;
    if (!initialized_) Init();
    SyncListenedCache(library);

    ImFont* fBody = fonts.body ? fonts.body : ImGui::GetFont();
    ImFont* fBold = fonts.bold ? fonts.bold : fBody;
    ImFont* fHeader = fonts.header ? fonts.header : fBold;
    ImFont* fSmall = fonts.caption ? fonts.caption : fBody;
    ImFont* fSub = fonts.subHeader ? fonts.subHeader : fBold;

    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.05f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 16.0f));
    ImGui::BeginChild("##DiscographyScrollPage", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    const float padX = 22.0f;
    const float pageW = std::max(460.0f, ImGui::GetContentRegionAvail().x - padX * 2.0f);

    // Header row
    ImGui::SetCursorPos(ImVec2(padX, 14.0f));
    ImGui::PushFont(fHeader);
    ImGui::TextColored(ColTextPrimary, u8"ДИСКОГРАФИИ");
    ImGui::PopFont();
    ImGui::SetCursorPos(ImVec2(padX, 44.0f));
    ImGui::PushFont(fSmall);
    ImGui::TextColored(ColTextMuted, u8"Прогресс прослушивания по артистам и альбомам с привязкой к вечной статистике");
    ImGui::PopFont();

    const float refreshW = 98.0f;
    const float addBtnW = 246.0f;
    const float btnRight = padX + pageW;
    ImGui::SetCursorPos(ImVec2(btnRight - refreshW, 18.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushFont(fSmall);
    if (ImGui::Button(u8"Обновить##DiscoRefresh", ImVec2(refreshW, 34.0f))) {
        RefreshAll(libraryTracks);
    }
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);

    ImGui::SetCursorPos(ImVec2(btnRight - refreshW - 10.0f - addBtnW, 18.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushFont(fBold);
    if (ImGui::Button(u8"Добавить дискографию исполнителя", ImVec2(addBtnW, 34.0f))) {
        OpenAddModal();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);

    float contentTopY = 74.0f;
    if (callbacks.renderCurrentlyListening) {
        const float addedH = callbacks.renderCurrentlyListening(padX, pageW, contentTopY);
        if (addedH > 0.0f) {
            contentTopY += addedH + 12.0f;
        }
    }
    ImGui::SetCursorPos(ImVec2(padX, contentTopY));
    if (discographies_.empty()) {
        ImGui::Dummy(ImVec2(0.0f, 60.0f));
        ImGui::SetCursorPosX(padX);
        ImGui::PushFont(fSub);
        ImGui::TextColored(ColTextSecond, u8"Дискографии пока не добавлены");
        ImGui::PopFont();
        ImGui::SetCursorPosX(padX);
        ImGui::PushFont(fSmall);
        ImGui::TextColored(ColTextMuted, u8"Нажмите «Добавить дискографию исполнителя», чтобы указать папки альбомов, бонусные треки и категории.");
        ImGui::PopFont();
    } else {
        for (size_t di = 0; di < discographies_.size(); ++di) {
            auto& disc = discographies_[di];
            ImGui::PushID(disc.id.c_str());

            // Compute aggregate progress synced to eternal stats.json
            size_t totalTracks = 0, totalListened = 0;
            size_t primaryTracks = 0, primaryListened = 0;
            size_t extraTracks = 0, extraListened = 0;
            std::string firstUnlistenedPath;
            std::vector<std::string> firstUnlistenedCtx;

            for (const auto& rel : disc.releases) {
                for (const auto& tr : rel.tracks) {
                    const bool done = IsTrackListened(tr);
                    totalTracks++;
                    if (done) totalListened++;
                    if (IsPrimaryCategory(rel.category)) {
                        primaryTracks++;
                        if (done) primaryListened++;
                    } else {
                        extraTracks++;
                        if (done) extraListened++;
                    }
                    if (!done && firstUnlistenedPath.empty()) {
                        firstUnlistenedPath = tr.filePath;
                        firstUnlistenedCtx.reserve(rel.tracks.size());
                        for (const auto& ct : rel.tracks) firstUnlistenedCtx.push_back(ct.filePath);
                    }
                }
            }

            const int pctAll = totalTracks > 0 ? static_cast<int>(std::llround(100.0 * totalListened / totalTracks)) : 0;
            const int pctMain = primaryTracks > 0 ? static_cast<int>(std::llround(100.0 * primaryListened / primaryTracks)) : 0;
            const int pctExtra = extraTracks > 0 ? static_cast<int>(std::llround(100.0 * extraListened / extraTracks)) : 0;

            // Compute card height dynamically
            static const ReleaseCategory kOrder[] = {
                ReleaseCategory::Studio, ReleaseCategory::Deluxe, ReleaseCategory::EP,
                ReleaseCategory::Demo, ReleaseCategory::Single, ReleaseCategory::Unreleased,
                ReleaseCategory::Live, ReleaseCategory::Instrumental
            };

            float cardBodyH = 66.0f; // artist header
            for (ReleaseCategory cat : kOrder) {
                bool hasAny = false;
                for (const auto& rel : disc.releases) {
                    if (rel.category != cat) continue;
                    if (!hasAny) {
                        cardBodyH += 28.0f;
                        hasAny = true;
                    }
                    cardBodyH += 66.0f;
                    if (expandedReleaseKeys_.count(rel.key)) {
                        cardBodyH += static_cast<float>(rel.tracks.size()) * 38.0f + 10.0f;
                    }
                }
            }
            cardBodyH += 18.0f;

            ImGui::SetCursorPosX(padX);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgPanel);
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 12.0f));
            ImGui::BeginChild("##ArtistDiscoCard", ImVec2(pageW, cardBodyH), ImGuiChildFlags_Border,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(2);

            ImDrawList* cdl = ImGui::GetWindowDrawList();
            const ImVec2 cPos = ImGui::GetWindowPos();
            const float cW = pageW - 32.0f;

            // Artist header: avatar + name + summary stats + continue button
            const float avSz = 40.0f;
            const ImVec2 avMin(cPos.x + 16.0f, cPos.y + 12.0f);
            const ImVec2 avMax(avMin.x + avSz, avMin.y + avSz);
            const std::string fallbackAudio = (!disc.releases.empty() && !disc.releases.front().tracks.empty())
                ? disc.releases.front().tracks.front().filePath : std::string{};
            const std::string resolvedAvatar = ResolveCoverPath(disc.avatarPath, fallbackAudio);
            DrawCoverRounded(textures, cdl, resolvedAvatar, fallbackAudio, avMin, avMax, avSz * 0.5f);

            const float nameFontSz = fSub->FontSize;
            const ImVec2 namePos(avMax.x + 14.0f, cPos.y + 12.0f + (avSz - nameFontSz) * 0.5f);
            const ImVec2 nameSz = fSub->CalcTextSizeA(nameFontSz, FLT_MAX, 0.0f, disc.artistName.c_str());
            cdl->AddText(fSub, nameFontSz, namePos, ToU32(ColTextPrimary), disc.artistName.c_str());

            char statsBuf[256];
            std::snprintf(statsBuf, sizeof(statsBuf),
                u8"Общий: %d%% • %zu/%zu   |   Основные: %d%% (%zu/%zu)   |   Лайвы/инструм.: %d%% (%zu/%zu)",
                pctAll, totalListened, totalTracks,
                pctMain, primaryListened, primaryTracks,
                pctExtra, extraListened, extraTracks);
            const float contBtnW = 264.0f;
            const float statsX = namePos.x + nameSz.x + 16.0f;
            const float statsMaxW = std::max(80.0f, cPos.x + 16.0f + cW - contBtnW - 14.0f - statsX);
            const float smallSz = fSmall->FontSize;
            DrawClippedText(cdl, fSmall, smallSz, ImVec2(statsX, cPos.y + 12.0f + (avSz - smallSz) * 0.5f), statsMaxW, ToU32(ColTextSecond), statsBuf);

            // Continue from first unlistened track
            const float contX = 16.0f + cW - contBtnW;
            ImGui::SetCursorPos(ImVec2(contX, 18.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_Text, firstUnlistenedPath.empty() ? ColTextMuted : ColTextPrimary);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushFont(fSmall);
            if (ImGui::Button(u8"   Продолжить с непрослушанного##ContBtn", ImVec2(contBtnW, 28.0f)) && !firstUnlistenedPath.empty()) {
                if (callbacks.onPlayTrack) {
                    callbacks.onPlayTrack(firstUnlistenedPath, firstUnlistenedCtx);
                }
            }
            ImGui::PopFont();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            DrawVectorPlaySmall(cdl, ImVec2(cPos.x + contX + 14.0f, cPos.y + 32.0f), 4.6f,
                ToU32(firstUnlistenedPath.empty() ? ColTextMuted : ColTextPrimary));

            // Right-click menu on header area
            ImGui::SetCursorPos(ImVec2(16.0f, 10.0f));
            ImGui::InvisibleButton("##ArtistHdrCtxArea", ImVec2(std::max(120.0f, cW - contBtnW - 20.0f), 44.0f));
            if (ImGui::BeginPopupContextItem("##ArtistDiscoCtx")) {
                if (ImGui::MenuItem(u8"Обновить дискографию")) {
                    pendingRefreshArtistId_ = disc.id;
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ColDanger);
                if (ImGui::MenuItem(u8"Удалить дискографию")) {
                    pendingDeleteArtistId_ = disc.id;
                }
                ImGui::PopStyleColor();
                ImGui::EndPopup();
            }

            // Category sections
            float curY = 66.0f;
            for (ReleaseCategory cat : kOrder) {
                bool headerDrawn = false;
                for (const auto& rel : disc.releases) {
                    if (rel.category != cat) continue;
                    if (!headerDrawn) {
                        ImGui::SetCursorPos(ImVec2(16.0f, curY + 4.0f));
                        ImGui::PushFont(fSmall);
                        ImGui::TextColored(ColTextSecond, "%s", CategorySectionTitle(cat));
                        ImGui::PopFont();
                        curY += 28.0f;
                        headerDrawn = true;
                    }

                    const bool isExp = expandedReleaseKeys_.count(rel.key) > 0;
                    size_t relListened = 0;
                    for (const auto& tr : rel.tracks) {
                        if (IsTrackListened(tr)) relListened++;
                    }
                    const size_t relTotal = rel.tracks.size();
                    const int relPct = relTotal > 0 ? static_cast<int>(std::llround(100.0 * relListened / relTotal)) : 0;

                    ImGui::PushID(rel.key.c_str());
                    const float relRowH = 60.0f;
                    const ImVec2 rMin(cPos.x + 16.0f, cPos.y + curY);
                    const ImVec2 rMax(rMin.x + cW, rMin.y + relRowH);

                    ImGui::SetCursorPos(ImVec2(16.0f, curY));
                    if (ImGui::InvisibleButton("##RelRowBtn", ImVec2(cW, relRowH))) {
                        if (isExp) expandedReleaseKeys_.erase(rel.key);
                        else expandedReleaseKeys_.insert(rel.key);
                    }
                    const bool rHov = ImGui::IsItemHovered();
                    if (rHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    float& hAnim = rowHoverAnim_[rel.key];
                    hAnim = ImLerp(hAnim, rHov ? 1.0f : 0.0f, std::clamp(dt * 14.0f, 0.0f, 1.0f));

                    const ImU32 rowBg = ImGui::ColorConvertFloat4ToU32(ImVec4(
                        ImLerp(ColBgCard.x, ColBgCardHover.x, hAnim * 0.75f),
                        ImLerp(ColBgCard.y, ColBgCardHover.y, hAnim * 0.75f),
                        ImLerp(ColBgCard.z, ColBgCardHover.z, hAnim * 0.75f),
                        1.0f));
                    cdl->AddRectFilled(rMin, rMax, rowBg, 7.0f);
                    cdl->AddRect(rMin, rMax, ToU32(isExp ? ColBorderSoft : ColBorder), 7.0f, 0, 1.0f);

                    // Expand chevron centered vertically
                    DrawExpandTriangle(cdl, ImVec2(rMin.x + 16.0f, rMin.y + relRowH * 0.5f), isExp, ToU32(ColTextSecond));

                    // 46x46 rounded cover (rounding 6px) with guaranteed embedded-cover extraction fallback
                    const std::string relAudioFallback = rel.tracks.empty() ? std::string{} : rel.tracks.front().filePath;
                    const std::string resolvedRelCover = ResolveCoverPath(rel.coverPath, relAudioFallback);
                    const ImVec2 covMin(rMin.x + 32.0f, rMin.y + 7.0f);
                    const ImVec2 covMax(covMin.x + 46.0f, covMin.y + 46.0f);
                    DrawCoverRounded(textures, cdl, resolvedRelCover, relAudioFallback, covMin, covMax, 6.0f);

                    // Right progress cluster: crisp unscaled fonts (badge | year | bar | X% (a/b))
                    const float badgeFontSz = fSmall->FontSize;
                    const float infoFontSz = fSmall->FontSize;
                    const float relTitleSz = fBold->FontSize;
                    const BadgeStyle bs = GetCategoryBadge(rel.category);
                    const float progTextW = 92.0f;
                    const float barW = std::clamp(cW * 0.14f, 84.0f, 150.0f);
                    const float yearW = 48.0f;
                    const float badgeTextW = fSmall->CalcTextSizeA(badgeFontSz, 240.0f, 0.0f, bs.label).x;
                    const float badgeW = badgeTextW + 20.0f;

                    const float progTextRight = rMax.x - 14.0f;
                    const float barRight = progTextRight - progTextW - 10.0f;
                    const float barLeft = barRight - barW;
                    const float yearLeft = barLeft - yearW - 8.0f;
                    const float badgeLeft = yearLeft - badgeW - 12.0f;

                    // Album title (crisp unscaled bold font)
                    const float titleX = covMax.x + 14.0f;
                    const float titleMaxW = std::max(80.0f, badgeLeft - titleX - 12.0f);
                    DrawClippedText(cdl, fBold, relTitleSz, ImVec2(titleX, rMin.y + (relRowH - relTitleSz) * 0.5f), titleMaxW, ToU32(ColTextPrimary), rel.title.c_str());

                    // Type badge (crisp unscaled small font)
                    const float badgeH = badgeFontSz + 10.0f;
                    const ImVec2 bMin(badgeLeft, rMin.y + (relRowH - badgeH) * 0.5f);
                    const ImVec2 bMax(badgeLeft + badgeW, bMin.y + badgeH);
                    cdl->AddRectFilled(bMin, bMax, bs.bg, 4.0f);
                    cdl->AddRect(bMin, bMax, bs.border, 4.0f, 0, 1.0f);
                    cdl->AddText(fSmall, badgeFontSz, ImVec2(bMin.x + 10.0f, bMin.y + (badgeH - badgeFontSz) * 0.5f - 0.5f), bs.text, bs.label);

                    // Release year
                    if (rel.year > 0) {
                        char yBuf[16];
                        std::snprintf(yBuf, sizeof(yBuf), "%d", rel.year);
                        cdl->AddText(fSmall, infoFontSz, ImVec2(yearLeft, rMin.y + (relRowH - infoFontSz) * 0.5f), ToU32(ColTextMuted), yBuf);
                    }

                    // Horizontal progress bar
                    const float barY = rMin.y + (relRowH - 6.0f) * 0.5f;
                    cdl->AddRectFilled(ImVec2(barLeft, barY), ImVec2(barRight, barY + 6.0f), IM_COL32(31, 41, 55, 255), 3.0f);
                    if (relTotal > 0 && relListened > 0) {
                        const float fillFrac = std::clamp(static_cast<float>(relListened) / static_cast<float>(relTotal), 0.0f, 1.0f);
                        const ImU32 fillCol = (relListened >= relTotal) ? ToU32(ColGreen) : ToU32(ColAccent);
                        cdl->AddRectFilled(ImVec2(barLeft, barY), ImVec2(barLeft + barW * fillFrac, barY + 6.0f), fillCol, 3.0f);
                    }

                    // Progress text "X% (listened/total)"
                    char pBuf[48];
                    std::snprintf(pBuf, sizeof(pBuf), "%d%% (%zu/%zu)", relPct, relListened, relTotal);
                    const ImVec2 pSz = fSmall->CalcTextSizeA(infoFontSz, progTextW + 16.0f, 0.0f, pBuf);
                    cdl->AddText(fSmall, infoFontSz, ImVec2(progTextRight - pSz.x, rMin.y + (relRowH - infoFontSz) * 0.5f),
                        ToU32(relListened >= relTotal && relTotal > 0 ? ColGreen : ColTextSecond), pBuf);

                    curY += 66.0f;

                    // Expanded tracks list
                    if (isExp) {
                        std::vector<std::string> relCtx;
                        relCtx.reserve(rel.tracks.size());
                        for (const auto& ct : rel.tracks) relCtx.push_back(ct.filePath);

                        for (size_t ti = 0; ti < rel.tracks.size(); ++ti) {
                            const auto& tr = rel.tracks[ti];
                            const bool isDone = IsTrackListened(tr);
                            const bool isPlaying = (!currentPlayingPath.empty() &&
                                TextUtil::NormalizePathForCompare(currentPlayingPath) == TextUtil::NormalizePathForCompare(tr.filePath));

                            ImGui::PushID(static_cast<int>(ti));
                            const float trRowH = 36.0f;
                            const ImVec2 tMin(cPos.x + 36.0f, cPos.y + curY);
                            const ImVec2 tMax(cPos.x + 16.0f + cW - 8.0f, tMin.y + trRowH);
                            const float tw = tMax.x - tMin.x;

                            ImGui::SetCursorPos(ImVec2(36.0f, curY));
                            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.231f, 0.510f, 0.965f, 0.18f));
                            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
                            ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.231f, 0.510f, 0.965f, 0.25f));
                            ImGui::Selectable("##DiscoTrackRow", isPlaying, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(tw, trRowH));
                            ImGui::PopStyleColor(3);

                            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                                if (callbacks.onPlayTrack) callbacks.onPlayTrack(tr.filePath, relCtx);
                            }
                            if (ImGui::BeginPopupContextItem("##DiscoTrackCtx")) {
                                if (ImGui::MenuItem(u8"Слушать")) {
                                    if (callbacks.onPlayTrack) callbacks.onPlayTrack(tr.filePath, relCtx);
                                }
                                if (ImGui::MenuItem(u8"Заменить аудиофайл...")) {
                                    pendingReplaceArtistId_ = disc.id;
                                    pendingReplaceReleaseKey_ = rel.key;
                                    pendingReplaceTrackIdx_ = ti;
                                    hasPendingReplace_ = true;
                                }
                                if (ImGui::MenuItem(u8"Показать файл в папке")) {
                                    if (callbacks.onRevealInExplorer) callbacks.onRevealInExplorer(tr.filePath);
                                }
                                ImGui::Separator();
                                if (ImGui::MenuItem(u8"Добавить трек в плейлист")) {
                                    if (callbacks.onEnqueueTrack) callbacks.onEnqueueTrack(tr.filePath);
                                }
                                if (ImGui::MenuItem(u8"Оценить трек")) {
                                    if (callbacks.onOpenRating) callbacks.onOpenRating(tr.filePath);
                                }
                                ImGui::EndPopup();
                            }

                            const int trackPct = isDone ? 100 : GetTrackMaxPercent(tr.filePath);
                            const float trMidY = tMin.y + trRowH * 0.5f;
                            const float trSmallSz = fSmall->FontSize;
                            const float trBodySz = fBody->FontSize;

                            // Listened status dot/check
                            if (isDone) {
                                DrawVectorCheck(cdl, ImVec2(tMin.x + 12.0f, trMidY), 4.8f, ToU32(ColGreen));
                            } else if (trackPct > 0) {
                                cdl->AddCircleFilled(ImVec2(tMin.x + 12.0f, trMidY), 4.2f, ToU32(ColAccent), 12);
                            } else {
                                cdl->AddCircle(ImVec2(tMin.x + 12.0f, trMidY), 4.2f, ToU32(ColTextMuted), 12, 1.3f);
                            }

                            // Track number (crisp unscaled small font)
                            char nBuf[16];
                            std::snprintf(nBuf, sizeof(nBuf), "%zu.", ti + 1);
                            cdl->AddText(fSmall, trSmallSz, ImVec2(tMin.x + 28.0f, trMidY - trSmallSz * 0.5f), ToU32(ColTextMuted), nBuf);

                            // Duration right-aligned (crisp unscaled small font)
                            const ImVec2 dSz = fSmall->CalcTextSizeA(trSmallSz, 96.0f, 0.0f, tr.durationText.c_str());
                            cdl->AddText(fSmall, trSmallSz, ImVec2(tMax.x - 10.0f - dSz.x, trMidY - trSmallSz * 0.5f), ToU32(ColTextSecond), tr.durationText.c_str());

                            float rightLimit = tMax.x - 18.0f - dSz.x;

                            // Per-track honest listen progress indicator (crisp unscaled small font)
                            const float pillH = trSmallSz + 8.0f;
                            const float pillTop = trMidY - pillH * 0.5f;
                            if (trackPct >= 100) {
                                const char* doneLbl = u8"100% / Прослушано";
                                const float dw = fSmall->CalcTextSizeA(trSmallSz, 220.0f, 0.0f, doneLbl).x + 16.0f;
                                const ImVec2 dbMin(rightLimit - dw - 8.0f, pillTop);
                                const ImVec2 dbMax(rightLimit - 8.0f, pillTop + pillH);
                                cdl->AddRectFilled(dbMin, dbMax, IM_COL32(20, 83, 45, 220), 4.0f);
                                cdl->AddRect(dbMin, dbMax, IM_COL32(34, 197, 94, 210), 4.0f, 0, 1.0f);
                                cdl->AddText(fSmall, trSmallSz, ImVec2(dbMin.x + 8.0f, pillTop + (pillH - trSmallSz) * 0.5f - 0.5f), IM_COL32(134, 239, 172, 255), doneLbl);
                                rightLimit = dbMin.x - 8.0f;
                            } else if (trackPct > 0) {
                                char pctLbl[16];
                                std::snprintf(pctLbl, sizeof(pctLbl), "%d%%", trackPct);
                                const float pctTxtW = fSmall->CalcTextSizeA(trSmallSz, 60.0f, 0.0f, pctLbl).x;
                                const float miniBarW = 48.0f;
                                const float pillW = miniBarW + pctTxtW + 20.0f;
                                const ImVec2 pbMin(rightLimit - pillW - 8.0f, pillTop);
                                const ImVec2 pbMax(rightLimit - 8.0f, pillTop + pillH);
                                cdl->AddRectFilled(pbMin, pbMax, IM_COL32(23, 37, 64, 225), 4.0f);
                                cdl->AddRect(pbMin, pbMax, IM_COL32(59, 130, 246, 175), 4.0f, 0, 1.0f);
                                const float bx0 = pbMin.x + 7.0f;
                                const float by0 = trMidY - 2.5f;
                                cdl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + miniBarW, by0 + 5.0f), IM_COL32(30, 41, 59, 255), 2.5f);
                                const float fillW = miniBarW * std::clamp(static_cast<float>(trackPct) / 100.0f, 0.05f, 1.0f);
                                cdl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + fillW, by0 + 5.0f), IM_COL32(56, 189, 248, 255), 2.5f);
                                cdl->AddText(fSmall, trSmallSz, ImVec2(bx0 + miniBarW + 6.0f, pillTop + (pillH - trSmallSz) * 0.5f - 0.5f), IM_COL32(147, 197, 253, 255), pctLbl);
                                rightLimit = pbMin.x - 8.0f;
                            }

                            if (tr.isBonus) {
                                const char* bLbl = u8"БОНУС";
                                const float bw = fSmall->CalcTextSizeA(trSmallSz, 120.0f, 0.0f, bLbl).x + 14.0f;
                                const ImVec2 bbMin(rightLimit - bw - 8.0f, pillTop);
                                const ImVec2 bbMax(rightLimit - 8.0f, pillTop + pillH);
                                cdl->AddRectFilled(bbMin, bbMax, ToU32(ColBonusBg), 4.0f);
                                cdl->AddRect(bbMin, bbMax, ToU32(ColBonusBorder), 4.0f, 0, 1.0f);
                                cdl->AddText(fSmall, trSmallSz, ImVec2(bbMin.x + 7.0f, pillTop + (pillH - trSmallSz) * 0.5f - 0.5f), ToU32(ColBonusText), bLbl);
                                rightLimit = bbMin.x - 8.0f;
                            }

                            const float ttX = tMin.x + 58.0f;
                            DrawClippedText(cdl, fBody, trBodySz, ImVec2(ttX, trMidY - trBodySz * 0.5f),
                                std::max(40.0f, rightLimit - ttX),
                                ToU32(isPlaying ? ColAccentHover : (isDone ? ColTextPrimary : ColTextSecond)),
                                tr.title.c_str());

                            curY += 38.0f;
                            ImGui::PopID();
                        }
                        curY += 10.0f;
                    }

                    ImGui::PopID();
                }
            }

            ImGui::EndChild();
            ImGui::Dummy(ImVec2(0.0f, 14.0f));
            ImGui::PopID();
        }
    }

    if (!pendingRefreshArtistId_.empty()) {
        for (auto& d : discographies_) {
            if (d.id == pendingRefreshArtistId_) {
                RebuildArtistReleases(d, libraryTracks);
                Save();
                break;
            }
        }
        pendingRefreshArtistId_.clear();
    }
    if (!pendingDeleteArtistId_.empty()) {
        discographies_.erase(std::remove_if(discographies_.begin(), discographies_.end(),
            [&](const ArtistDiscography& d) { return d.id == pendingDeleteArtistId_; }),
            discographies_.end());
        Save();
        pendingDeleteArtistId_.clear();
    }

    if (hasPendingReplace_) {
        hasPendingReplace_ = false;
        for (auto& d : discographies_) {
            if (d.id == pendingReplaceArtistId_) {
                for (auto& r : d.releases) {
                    if (r.key == pendingReplaceReleaseKey_) {
                        ReplaceTrackAudioFile(hwnd, d, r, pendingReplaceTrackIdx_, callbacks);
                        break;
                    }
                }
                break;
            }
        }
        pendingReplaceArtistId_.clear();
        pendingReplaceReleaseKey_.clear();
        pendingReplaceTrackIdx_ = 0;
    }

    RenderAddModal(hwnd, libraryTracks, fonts);

    ImGui::EndChild();
}
