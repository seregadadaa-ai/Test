#include "UI.h"

#include "ArtistPhotoService.h"
#include "AudioEngine.h"
#include "Library.h"
#include "TextureCache.h"

#include <ShObjIdl.h>
#include <ShlObj.h>
#include <commdlg.h>
#include <shellapi.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <unordered_set>

namespace {

bool DeleteAudioFileFromDisk(const std::string& utf8Path, bool sendToRecycleBin) {
    if (utf8Path.empty()) return false;
    std::wstring widePath = TextUtil::Utf8ToWide(utf8Path);
    if (widePath.empty()) return false;
    const DWORD attrs = GetFileAttributesW(widePath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    if (sendToRecycleBin) {
        std::wstring dblNull = widePath;
        dblNull.push_back(L'\0');
        dblNull.push_back(L'\0');
        SHFILEOPSTRUCTW op{};
        op.wFunc = FO_DELETE;
        op.pFrom = dblNull.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
        return SHFileOperationW(&op) == 0;
    }
    if (attrs & FILE_ATTRIBUTE_READONLY) {
        SetFileAttributesW(widePath.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    }
    return DeleteFileW(widePath.c_str()) != 0;
}

bool IsDisplayableTrack(const TrackItem& t) {
    const std::string cleanPath = TextUtil::Trim(t.filePath);
    if (cleanPath.empty()) return false;
    const std::wstring wpath = TextUtil::Utf8ToWide(cleanPath);
    if (wpath.empty()) return false;
    const size_t slashPos = wpath.find_last_of(L"\\/");
    const size_t dotPos = wpath.find_last_of(L'.');
    if (dotPos == std::wstring::npos || (slashPos != std::wstring::npos && dotPos < slashPos)) {
        return false;
    }
    const std::string lowerExt = TextUtil::ToLowerUtf8(TextUtil::WideToUtf8(wpath.substr(dotPos)));
    if (!TextUtil::IsSupportedAudioExtension(lowerExt)) return false;
    const std::string cleanTitle = TextUtil::Trim(t.title);
    if (cleanTitle.empty()) return false;
    return true;
}

// Deep slate-navy palette (#0F1724 / #152030 / #1A273B / #23344D / #24344B / #3B82F6)
constexpr ImVec4 ColBgMain      = ImVec4(0.059f, 0.090f, 0.141f, 1.00f); // #0F1724
constexpr ImVec4 ColBgPanel     = ImVec4(0.082f, 0.125f, 0.188f, 1.00f); // #152030
constexpr ImVec4 ColBgCard      = ImVec4(0.102f, 0.153f, 0.231f, 1.00f); // #1A273B
constexpr ImVec4 ColBgCardHover = ImVec4(0.137f, 0.204f, 0.302f, 1.00f); // #23344D
constexpr ImVec4 ColBorder      = ImVec4(0.141f, 0.204f, 0.294f, 1.00f); // #24344B
constexpr ImVec4 ColAccent      = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3B82F6
constexpr ImVec4 ColAccentHover = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60A5FA
constexpr ImVec4 ColAccentDim   = ImVec4(0.098f, 0.176f, 0.290f, 1.00f); // #192D4A
constexpr ImVec4 ColTextPrimary = ImVec4(0.957f, 0.965f, 0.976f, 1.00f); // #F4F6F9
constexpr ImVec4 ColTextSecond  = ImVec4(0.580f, 0.651f, 0.745f, 1.00f); // #94A6BE
constexpr ImVec4 ColTextMuted   = ImVec4(0.392f, 0.471f, 0.573f, 1.00f); // #647892
constexpr ImVec4 ColDanger      = ImVec4(0.937f, 0.325f, 0.314f, 1.00f); // #EF5350
constexpr ImVec4 ColSkipOffBg   = ImVec4(0.118f, 0.165f, 0.235f, 1.00f); // #1E2A3C
constexpr ImVec4 ColSkipOffHov  = ImVec4(0.165f, 0.227f, 0.314f, 1.00f); // #2A3A50
constexpr ImVec4 ColSkipOffTxt  = ImVec4(0.729f, 0.776f, 0.843f, 1.00f); // #BAC6D7
constexpr ImVec4 ColSkipOnBg    = ImVec4(0.863f, 0.149f, 0.149f, 1.00f); // #DC2626
constexpr ImVec4 ColSkipOnHov   = ImVec4(0.937f, 0.267f, 0.267f, 1.00f); // #EF4444
constexpr ImVec4 ColBgBanner    = ImVec4(0.082f, 0.125f, 0.188f, 1.00f); // #152030
constexpr ImVec4 ColBorderSoft  = ImVec4(0.188f, 0.271f, 0.384f, 1.00f); // #304562

constexpr float kTopTier1Height = 42.0f;
constexpr float kTopTier2Height = 54.0f;
constexpr float kTopTier3Height = 44.0f;
constexpr float kBottomBarHeight = 86.0f;
constexpr float kQueueSidebarWidth = 268.0f;

inline ImU32 ToCol32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImTextureID SrvToImTex(ID3D11ShaderResourceView* srv) {
    return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(srv));
}

void UiApplyLinearSamplerCallback(const ImDrawList*, const ImDrawCmd* cmd) {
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

struct AlbumDragPayload {
    char titleLower[256];
    char artistLower[256];
};

struct ArtistDragPayload {
    char artistLower[256];
};

int64_t NowUnixSeconds() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::seconds>(now).count();
}

constexpr ImVec4 ColComboBg = ImVec4(0.086f, 0.129f, 0.200f, 1.00f); // #162133

// Crisp procedural vector icons via ImDrawList (no missing Unicode glyphs)
void DrawIconNote(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float r = size * 0.14f;
    const float dx = size * 0.18f;
    const float topY = center.y - size * 0.24f;
    const float botY = center.y + size * 0.18f;
    dl->AddCircleFilled(ImVec2(center.x - dx, botY), r, color, 12);
    dl->AddCircleFilled(ImVec2(center.x + dx, botY - size * 0.05f), r, color, 12);
    const float thick = std::max(1.5f, size * 0.075f);
    dl->AddLine(ImVec2(center.x - dx + r * 0.8f, botY), ImVec2(center.x - dx + r * 0.8f, topY + size * 0.05f), color, thick);
    dl->AddLine(ImVec2(center.x + dx + r * 0.8f, botY - size * 0.05f), ImVec2(center.x + dx + r * 0.8f, topY), color, thick);
    dl->AddQuadFilled(
        ImVec2(center.x - dx + r * 0.7f, topY + size * 0.04f),
        ImVec2(center.x + dx + r * 0.9f, topY - size * 0.01f),
        ImVec2(center.x + dx + r * 0.9f, topY + size * 0.09f),
        ImVec2(center.x - dx + r * 0.7f, topY + size * 0.14f),
        color);
}

void DrawIconPlay(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const ImVec2 p1(center.x - r * 0.55f, center.y - r * 0.82f);
    const ImVec2 p2(center.x + r * 0.88f, center.y);
    const ImVec2 p3(center.x - r * 0.55f, center.y + r * 0.82f);
    dl->AddTriangleFilled(p1, p2, p3, color);
}

void DrawIconPause(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float w = std::max(2.6f, r * 0.36f);
    const float gap = r * 0.28f;
    const float h = r * 0.78f;
    dl->AddRectFilled(ImVec2(center.x - gap - w, center.y - h), ImVec2(center.x - gap, center.y + h), color, 1.5f);
    dl->AddRectFilled(ImVec2(center.x + gap, center.y - h), ImVec2(center.x + gap + w, center.y + h), color, 1.5f);
}

void DrawIconPrev(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float barW = std::max(2.0f, r * 0.22f);
    dl->AddRectFilled(ImVec2(center.x - r * 0.78f, center.y - r * 0.68f), ImVec2(center.x - r * 0.78f + barW, center.y + r * 0.68f), color, 1.0f);
    dl->AddTriangleFilled(
        ImVec2(center.x + r * 0.78f, center.y - r * 0.68f),
        ImVec2(center.x - r * 0.42f, center.y),
        ImVec2(center.x + r * 0.78f, center.y + r * 0.68f),
        color);
}

void DrawIconNext(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float barW = std::max(2.0f, r * 0.22f);
    dl->AddTriangleFilled(
        ImVec2(center.x - r * 0.78f, center.y - r * 0.68f),
        ImVec2(center.x + r * 0.42f, center.y),
        ImVec2(center.x - r * 0.78f, center.y + r * 0.68f),
        color);
    dl->AddRectFilled(ImVec2(center.x + r * 0.78f - barW, center.y - r * 0.68f), ImVec2(center.x + r * 0.78f, center.y + r * 0.68f), color, 1.0f);
}

void DrawIconSearch(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const ImVec2 c(center.x - r * 0.14f, center.y - r * 0.14f);
    dl->AddCircle(c, r * 0.58f, color, 16, 1.6f);
    dl->AddLine(
        ImVec2(c.x + r * 0.42f, c.y + r * 0.42f),
        ImVec2(center.x + r * 0.78f, center.y + r * 0.78f),
        color, 1.8f);
}

void DrawIconSpeaker(ImDrawList* dl, ImVec2 center, float r, ImU32 color, bool muted) {
    const ImVec2 pts[6] = {
        { center.x - r * 0.85f, center.y - r * 0.34f },
        { center.x - r * 0.42f, center.y - r * 0.34f },
        { center.x + r * 0.08f, center.y - r * 0.76f },
        { center.x + r * 0.08f, center.y + r * 0.76f },
        { center.x - r * 0.42f, center.y + r * 0.34f },
        { center.x - r * 0.85f, center.y + r * 0.34f }
    };
    dl->AddConvexPolyFilled(pts, 6, color);
    if (muted) {
        dl->AddLine(ImVec2(center.x + r * 0.28f, center.y - r * 0.34f), ImVec2(center.x + r * 0.86f, center.y + r * 0.34f), color, 1.8f);
        dl->AddLine(ImVec2(center.x + r * 0.86f, center.y - r * 0.34f), ImVec2(center.x + r * 0.28f, center.y + r * 0.34f), color, 1.8f);
    } else {
        dl->PathArcTo(ImVec2(center.x + r * 0.12f, center.y), r * 0.42f, -0.75f, 0.75f, 8);
        dl->PathStroke(color, 0, 1.5f);
        dl->PathArcTo(ImVec2(center.x + r * 0.12f, center.y), r * 0.72f, -0.75f, 0.75f, 10);
        dl->PathStroke(color, 0, 1.5f);
    }
}

void DrawIconClose(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddLine(ImVec2(center.x - r, center.y - r), ImVec2(center.x + r, center.y + r), color, 1.6f);
    dl->AddLine(ImVec2(center.x + r, center.y - r), ImVec2(center.x - r, center.y + r), color, 1.6f);
}

void DrawIconBack(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddLine(ImVec2(center.x - r * 0.7f, center.y), ImVec2(center.x + r * 0.8f, center.y), color, 1.8f);
    dl->AddLine(ImVec2(center.x - r * 0.7f, center.y), ImVec2(center.x - r * 0.12f, center.y - r * 0.58f), color, 1.8f);
    dl->AddLine(ImVec2(center.x - r * 0.7f, center.y), ImVec2(center.x - r * 0.12f, center.y + r * 0.58f), color, 1.8f);
}

void DrawIconRepeat(ImDrawList* dl, ImVec2 center, float r, ImU32 color, bool crossedOut) {
    const float w = r * 0.92f;
    const float h = r * 0.56f;
    const float thick = 1.6f;

    // Top horizontal bar with right-pointing arrowhead
    const float topY = center.y - h;
    const float botY = center.y + h;
    const float leftX = center.x - w;
    const float rightX = center.x + w;

    // Top path: curve up on left -> right across top
    dl->AddLine(ImVec2(leftX, center.y - h * 0.15f), ImVec2(leftX, topY + r * 0.18f), color, thick);
    dl->AddLine(ImVec2(leftX, topY + r * 0.18f), ImVec2(leftX + r * 0.22f, topY), color, thick);
    dl->AddLine(ImVec2(leftX + r * 0.22f, topY), ImVec2(rightX - r * 0.12f, topY), color, thick);
    dl->AddTriangleFilled(
        ImVec2(rightX + r * 0.16f, topY),
        ImVec2(rightX - r * 0.26f, topY - r * 0.30f),
        ImVec2(rightX - r * 0.26f, topY + r * 0.30f),
        color);

    // Bottom path: curve down on right -> left across bottom
    dl->AddLine(ImVec2(rightX, center.y + h * 0.15f), ImVec2(rightX, botY - r * 0.18f), color, thick);
    dl->AddLine(ImVec2(rightX, botY - r * 0.18f), ImVec2(rightX - r * 0.22f, botY), color, thick);
    dl->AddLine(ImVec2(rightX - r * 0.22f, botY), ImVec2(leftX + r * 0.12f, botY), color, thick);
    dl->AddTriangleFilled(
        ImVec2(leftX - r * 0.16f, botY),
        ImVec2(leftX + r * 0.26f, botY - r * 0.30f),
        ImVec2(leftX + r * 0.26f, botY + r * 0.30f),
        color);

    if (crossedOut) {
        // Subtle dark backing line for crisp readability across loop strokes
        dl->AddLine(
            ImVec2(center.x - r * 0.96f, center.y + r * 0.86f),
            ImVec2(center.x + r * 0.96f, center.y - r * 0.86f),
            ToCol32(ColBgPanel), 3.4f);
        dl->AddLine(
            ImVec2(center.x - r * 0.96f, center.y + r * 0.86f),
            ImVec2(center.x + r * 0.96f, center.y - r * 0.86f),
            color, 1.85f);
    }
}

void DrawIconArrowDown(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float topY = center.y - r * 0.82f;
    const float tipY = center.y + r * 0.82f;
    dl->AddLine(ImVec2(center.x, topY), ImVec2(center.x, tipY - r * 0.20f), color, 1.9f);
    dl->AddLine(ImVec2(center.x - r * 0.56f, tipY - r * 0.58f), ImVec2(center.x, tipY), color, 1.9f);
    dl->AddLine(ImVec2(center.x + r * 0.56f, tipY - r * 0.58f), ImVec2(center.x, tipY), color, 1.9f);
}

void DrawIconShuffle(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float lx = center.x - r * 0.88f;
    const float rx = center.x + r * 0.72f;
    const float ty = center.y - r * 0.52f;
    const float by = center.y + r * 0.52f;
    const float mx1 = center.x - r * 0.28f;
    const float mx2 = center.x + r * 0.28f;
    const float thick = 1.65f;

    // Lower-left -> upper-right crossing path
    dl->AddLine(ImVec2(lx, by), ImVec2(mx1, by), color, thick);
    dl->AddLine(ImVec2(mx1, by), ImVec2(mx2, ty), color, thick);
    dl->AddLine(ImVec2(mx2, ty), ImVec2(rx, ty), color, thick);
    dl->AddTriangleFilled(
        ImVec2(rx + r * 0.28f, ty),
        ImVec2(rx - r * 0.14f, ty - r * 0.29f),
        ImVec2(rx - r * 0.14f, ty + r * 0.29f),
        color);

    // Upper-left -> lower-right crossing path (subtle gap at center)
    dl->AddLine(ImVec2(lx, ty), ImVec2(mx1, ty), color, thick);
    dl->AddLine(ImVec2(mx1, ty), ImVec2(center.x - r * 0.08f, center.y - r * 0.15f), color, thick);
    dl->AddLine(ImVec2(center.x + r * 0.08f, center.y + r * 0.15f), ImVec2(mx2, by), color, thick);
    dl->AddLine(ImVec2(mx2, by), ImVec2(rx, by), color, thick);
    dl->AddTriangleFilled(
        ImVec2(rx + r * 0.28f, by),
        ImVec2(rx - r * 0.14f, by - r * 0.29f),
        ImVec2(rx - r * 0.14f, by + r * 0.29f),
        color);
}

ImVec4 RatingAccentColor(int rating) {
    if (rating >= 8) return ImVec4(0.133f, 0.773f, 0.369f, 1.00f); // #22C55E green
    if (rating >= 5) return ImVec4(0.961f, 0.620f, 0.043f, 1.00f); // #F59E0B amber/orange
    if (rating >= 1) return ImVec4(0.937f, 0.267f, 0.267f, 1.00f); // #EF4444 red
    return ColTextMuted;
}

void GetRatingButtonColors(int r, bool active, ImVec4& outBg, ImVec4& outHov, ImVec4& outBrd, ImVec4& outTxt) {
    if (r >= 8) {
        // Green (8-10)
        outBg  = active ? ImVec4(0.086f, 0.639f, 0.290f, 1.00f) : ImVec4(0.078f, 0.220f, 0.145f, 1.00f);
        outHov = active ? ImVec4(0.133f, 0.773f, 0.369f, 1.00f) : ImVec4(0.106f, 0.345f, 0.208f, 1.00f);
        outBrd = active ? ImVec4(0.290f, 0.871f, 0.502f, 1.00f) : ImVec4(0.133f, 0.420f, 0.255f, 0.65f);
        outTxt = active ? ImVec4(1.00f, 1.00f, 1.00f, 1.00f)    : ImVec4(0.525f, 0.937f, 0.675f, 1.00f);
    } else if (r >= 5) {
        // Yellow-orange (5-7)
        outBg  = active ? ImVec4(0.851f, 0.467f, 0.024f, 1.00f) : ImVec4(0.245f, 0.165f, 0.055f, 1.00f);
        outHov = active ? ImVec4(0.961f, 0.620f, 0.043f, 1.00f) : ImVec4(0.380f, 0.245f, 0.070f, 1.00f);
        outBrd = active ? ImVec4(0.988f, 0.827f, 0.302f, 1.00f) : ImVec4(0.680f, 0.430f, 0.080f, 0.65f);
        outTxt = active ? ImVec4(1.00f, 1.00f, 1.00f, 1.00f)    : ImVec4(0.992f, 0.878f, 0.478f, 1.00f);
    } else {
        // Reddish (1-4)
        outBg  = active ? ImVec4(0.863f, 0.149f, 0.149f, 1.00f) : ImVec4(0.235f, 0.095f, 0.110f, 1.00f);
        outHov = active ? ImVec4(0.937f, 0.267f, 0.267f, 1.00f) : ImVec4(0.365f, 0.130f, 0.150f, 1.00f);
        outBrd = active ? ImVec4(0.988f, 0.647f, 0.647f, 1.00f) : ImVec4(0.600f, 0.200f, 0.220f, 0.65f);
        outTxt = active ? ImVec4(1.00f, 1.00f, 1.00f, 1.00f)    : ImVec4(0.988f, 0.647f, 0.647f, 1.00f);
    }
}

void DrawIconStar(ImDrawList* dl, ImVec2 center, float outerR, ImU32 color, bool filled) {
    constexpr int kPts = 10;
    ImVec2 pts[kPts];
    const float innerR = outerR * 0.45f;
    constexpr float kPi = 3.14159265358979f;
    for (int i = 0; i < kPts; ++i) {
        const float angle = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.0f);
        const float rad = (i % 2 == 0) ? outerR : innerR;
        pts[i] = ImVec2(center.x + std::cos(angle) * rad, center.y + std::sin(angle) * rad);
    }
    if (filled) {
        for (int i = 0; i < kPts; ++i) {
            dl->AddTriangleFilled(center, pts[i], pts[(i + 1) % kPts], color);
        }
    } else {
        dl->AddPolyline(pts, kPts, color, ImDrawFlags_Closed, 1.35f);
    }
}

void DrawIconCheck(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const ImVec2 p0(center.x - size * 0.55f, center.y + size * 0.05f);
    const ImVec2 p1(center.x - size * 0.12f, center.y + size * 0.48f);
    const ImVec2 p2(center.x + size * 0.62f, center.y - size * 0.42f);
    dl->AddLine(p0, p1, color, 1.85f);
    dl->AddLine(p1, p2, color, 1.85f);
}

void ComputeTextureAspectFillUv(ID3D11ShaderResourceView* srv, float dstW, float dstH, ImVec2& outUv0, ImVec2& outUv1) {
    outUv0 = ImVec2(0.0f, 0.0f);
    outUv1 = ImVec2(1.0f, 1.0f);
    if (!srv || dstW <= 1.0f || dstH <= 1.0f) return;

    float texAspect = 1.0f;
    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    if (res) {
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
            D3D11_TEXTURE2D_DESC desc{};
            tex->GetDesc(&desc);
            if (desc.Width > 0 && desc.Height > 0) {
                texAspect = static_cast<float>(desc.Width) / static_cast<float>(desc.Height);
            }
            tex->Release();
        }
        res->Release();
    }

    const float dstAspect = dstW / dstH;
    if (dstAspect < texAspect) {
        const float frac = std::clamp(dstAspect / texAspect, 0.01f, 1.0f);
        outUv0.x = 0.5f - frac * 0.5f;
        outUv1.x = 0.5f + frac * 0.5f;
    } else if (dstAspect > texAspect) {
        const float frac = std::clamp(texAspect / dstAspect, 0.01f, 1.0f);
        outUv0.y = 0.5f - frac * 0.5f;
        outUv1.y = 0.5f + frac * 0.5f;
    }
}

void DrawIconMinimize(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddLine(ImVec2(center.x - r * 0.78f, center.y), ImVec2(center.x + r * 0.78f, center.y), color, 1.6f);
}

void DrawIconQueue(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float lx = center.x - r * 0.86f;
    const float rx = center.x + r * 0.86f;
    const float dy = r * 0.56f;
    dl->AddLine(ImVec2(lx, center.y - dy), ImVec2(rx, center.y - dy), color, 1.6f);
    dl->AddLine(ImVec2(lx, center.y),      ImVec2(rx, center.y),      color, 1.6f);
    dl->AddLine(ImVec2(lx, center.y + dy), ImVec2(rx - r * 0.42f, center.y + dy), color, 1.6f);
}

void DrawIconMiniPlayer(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    // Outer window frame + small inset mini rectangle bottom-right
    const ImVec2 a(center.x - r * 0.92f, center.y - r * 0.72f);
    const ImVec2 b(center.x + r * 0.92f, center.y + r * 0.72f);
    dl->AddRect(a, b, color, 2.0f, 0, 1.45f);
    const ImVec2 ma(center.x + r * 0.05f, center.y - r * 0.02f);
    const ImVec2 mb(center.x + r * 0.72f, center.y + r * 0.52f);
    dl->AddRectFilled(ma, mb, color, 1.2f);
}

void DrawIconExpand(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float s = r * 0.76f;
    // Diagonal arrow top-right + bottom-left
    dl->AddLine(ImVec2(center.x - s, center.y + s), ImVec2(center.x + s, center.y - s), color, 1.6f);
    dl->AddLine(ImVec2(center.x + s, center.y - s), ImVec2(center.x + s * 0.25f, center.y - s), color, 1.6f);
    dl->AddLine(ImVec2(center.x + s, center.y - s), ImVec2(center.x + s, center.y - s * 0.25f), color, 1.6f);
    dl->AddLine(ImVec2(center.x - s, center.y + s), ImVec2(center.x - s * 0.25f, center.y + s), color, 1.6f);
    dl->AddLine(ImVec2(center.x - s, center.y + s), ImVec2(center.x - s, center.y + s * 0.25f), color, 1.6f);
}

void DrawIconPin(ImDrawList* dl, ImVec2 center, float r, ImU32 color, bool filled) {
    // Clean upright thumbtack icon
    const ImVec2 topL(center.x - r * 0.50f, center.y - r * 0.78f);
    const ImVec2 topR(center.x + r * 0.50f, center.y - r * 0.78f);
    const ImVec2 bodyL(center.x - r * 0.36f, center.y - r * 0.08f);
    const ImVec2 bodyR(center.x + r * 0.36f, center.y - r * 0.08f);
    const ImVec2 lipL(center.x - r * 0.68f, center.y + r * 0.14f);
    const ImVec2 lipR(center.x + r * 0.68f, center.y + r * 0.14f);
    if (filled) {
        const ImVec2 poly[4] = { topL, topR, bodyR, bodyL };
        dl->AddConvexPolyFilled(poly, 4, color);
        dl->AddLine(lipL, lipR, color, 2.0f);
    } else {
        dl->AddLine(topL, topR, color, 1.5f);
        dl->AddLine(topL, bodyL, color, 1.5f);
        dl->AddLine(topR, bodyR, color, 1.5f);
        dl->AddLine(bodyL, lipL, color, 1.5f);
        dl->AddLine(bodyR, lipR, color, 1.5f);
        dl->AddLine(lipL, lipR, color, 1.5f);
    }
    dl->AddLine(ImVec2(center.x, center.y + r * 0.14f), ImVec2(center.x, center.y + r * 0.90f), color, 1.6f);
}

void DrawTruncatedText(const char* text, float maxWidth, ImU32 color, ImFont* font = nullptr, float fontSize = 0.0f) {
    if (!text) return;
    ImFont* f = font ? font : ImGui::GetFont();
    const float fs = fontSize > 0.0f ? fontSize : ImGui::GetFontSize();
    const float availW = std::max(4.0f, maxWidth);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const ImVec2 fullSz = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, text);
    if (fullSz.x <= availW) {
        dl->AddText(f, fs, pos, color, text);
    } else {
        const char* ellipsis = "...";
        const float elW = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, ellipsis).x;
        const float targetW = std::max(0.0f, availW - elW);
        const char* textEnd = text + std::strlen(text);
        const char* fitEnd = nullptr;
        f->CalcTextSizeA(fs, targetW, 0.0f, text, textEnd, &fitEnd);

        // Prefer cutting cleanly at the last word boundary when reasonable
        const char* cut = fitEnd ? fitEnd : text;
        if (cut > text && cut < textEnd) {
            const char* back = cut;
            while (back > text && *back != ' ' && *back != '-') {
                --back;
            }
            if (back > text && (static_cast<float>(back - text) / static_cast<float>(cut - text)) >= 0.55f) {
                cut = back;
                while (cut > text && (* (cut - 1) == ' ')) --cut;
            }
        }
        std::string truncated(text, static_cast<size_t>(cut - text));
        truncated += ellipsis;
        const ImVec4 clip(pos.x, pos.y, pos.x + availW, pos.y + fs + 4.0f);
        dl->AddText(f, fs, pos, color, truncated.c_str(), nullptr, 0.0f, &clip);
    }
    ImGui::Dummy(ImVec2(std::max(1.0f, maxWidth), fs + 2.0f));
}

void DrawTruncatedTextAt(ImDrawList* dl, ImFont* font, float fontSize, ImVec2 pos, float maxWidth, ImU32 color, const char* text) {
    if (!dl || !text) return;
    ImFont* f = font ? font : ImGui::GetFont();
    const float fs = fontSize > 0.0f ? fontSize : ImGui::GetFontSize();
    const float availW = std::max(4.0f, maxWidth);

    const ImVec2 fullSz = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, text);
    if (fullSz.x <= availW) {
        dl->AddText(f, fs, pos, color, text);
    } else {
        const char* ellipsis = "...";
        const float elW = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, ellipsis).x;
        const float targetW = std::max(0.0f, availW - elW);
        const char* textEnd = text + std::strlen(text);
        const char* fitEnd = nullptr;
        f->CalcTextSizeA(fs, targetW, 0.0f, text, textEnd, &fitEnd);

        const char* cut = fitEnd ? fitEnd : text;
        if (cut > text && cut < textEnd) {
            const char* back = cut;
            while (back > text && *back != ' ' && *back != '-') {
                --back;
            }
            if (back > text && (static_cast<float>(back - text) / static_cast<float>(cut - text)) >= 0.55f) {
                cut = back;
                while (cut > text && *(cut - 1) == ' ') --cut;
            }
        }
        std::string truncated(text, static_cast<size_t>(cut - text));
        truncated += ellipsis;
        const ImVec4 clip(pos.x, pos.y, pos.x + availW, pos.y + fs + 4.0f);
        dl->AddText(f, fs, pos, color, truncated.c_str(), nullptr, 0.0f, &clip);
    }
}

bool CustomSlider(const char* id, float* value, float minVal, float maxVal, float width, float trackHeight, float thumbRadius) {
    const float interactH = std::max(20.0f, thumbRadius * 2.0f + 6.0f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, interactH));

    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    bool changed = false;

    const float range = std::max(0.0001f, maxVal - minVal);
    if (active) {
        const float t = std::clamp((ImGui::GetIO().MousePos.x - pos.x) / std::max(1.0f, width), 0.0f, 1.0f);
        const float nextVal = minVal + t * range;
        if (nextVal != *value) {
            *value = nextVal;
            changed = true;
        }
    }

    const float norm = std::clamp((*value - minVal) / range, 0.0f, 1.0f);
    const float cy = pos.y + interactH * 0.5f;
    const float fillX = pos.x + norm * width;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(
        ImVec2(pos.x, cy - trackHeight * 0.5f),
        ImVec2(pos.x + width, cy + trackHeight * 0.5f),
        ToCol32(ColBorder), trackHeight * 0.5f);
    if (fillX > pos.x + 0.5f) {
        dl->AddRectFilled(
            ImVec2(pos.x, cy - trackHeight * 0.5f),
            ImVec2(fillX, cy + trackHeight * 0.5f),
            ToCol32(hovered || active ? ColAccentHover : ColAccent), trackHeight * 0.5f);
    }
    if (hovered || active) {
        dl->AddCircleFilled(ImVec2(fillX, cy), thumbRadius, ToCol32(ColTextPrimary), 16);
    } else if (thumbRadius >= 5.0f) {
        dl->AddCircleFilled(ImVec2(fillX, cy), thumbRadius * 0.78f, ToCol32(ColAccentHover), 14);
    }
    return changed;
}

const char* SortModeLabel(SortMode mode) {
    switch (mode) {
    case SortMode::Custom:             return u8"Своя сортировка";
    case SortMode::TitleAsc:           return u8"По названию (А-Я)";
    case SortMode::ArtistAsc:          return u8"По исполнителю";
    case SortMode::QualityDesc:        return u8"По названию (А-Я)";
    case SortMode::SizeDesc:           return u8"По размеру";
    case SortMode::RecentlyAddedDesc:  return u8"Недавно добавленные";
    case SortMode::RecentlyPlayedDesc: return u8"Недавно прослушанные";
    }
    return u8"По названию (А-Я)";
}

const char* ActiveViewLabel(ActiveTab tab) {
    switch (tab) {
    case ActiveTab::Tracks:       return u8"Треки";
    case ActiveTab::Artists:      return u8"Исполнители";
    case ActiveTab::Albums:       return u8"Альбомы";
    case ActiveTab::Stats:        return u8"Статистика";
    case ActiveTab::Ratings:      return u8"Оценки";
    case ActiveTab::AlbumDetail:  return u8"Альбомы";
    case ActiveTab::ArtistDetail: return u8"Исполнители";
    case ActiveTab::ListenLater:  return u8"Слушать позже";
    case ActiveTab::Trash:        return u8"Корзина";
    case ActiveTab::Settings:     return u8"Настройки";
    case ActiveTab::CustomTab:    return u8"Вкладка";
    }
    return u8"Треки";
}

const char* SearchFieldLabel(SearchField field) {
    switch (field) {
    case SearchField::All:        return u8"Всё";
    case SearchField::Title:      return u8"Название";
    case SearchField::Artist:     return u8"Исполнитель";
    case SearchField::Album:      return u8"Альбом";
    case SearchField::CustomTags: return u8"По своим тегам";
    }
    return u8"Всё";
}

} // namespace

MusicPlayerUI::MusicPlayerUI(AudioEngine& audio, Library& library, TextureCache& textures, ArtistPhotoService& artistPhotos)
    : audio_(audio), library_(library), textures_(textures), artistPhotos_(artistPhotos), rng_(std::random_device{}()) {
    volume_ = audio_.GetVolume();
    lastNonZeroVolume_ = volume_ > 0.01f ? volume_ : 0.75f;
}

MusicPlayerUI::~MusicPlayerUI() {
    Shutdown();
}

void MusicPlayerUI::Shutdown() {
    if (volumeSaveDirty_) {
        PersistVolumeSetting(true);
    }
    if (!currentPlayingPath_.empty()) {
        discographyPage_.RecordTrackProgress(
            currentPlayingPath_,
            audio_.GetCurrentSeconds(),
            audio_.GetTotalSeconds(),
            true);
    }
    spekPage_.Shutdown();
    statsPage_.Shutdown();
    tagEditor_.Shutdown();
}

void MusicPlayerUI::SetWindowCallbacks(
    std::function<void()> onMinimizeWindow,
    std::function<void()> onCloseWindow) {
    onMinimizeWindow_ = std::move(onMinimizeWindow);
    onCloseWindow_ = std::move(onCloseWindow);
}

void MusicPlayerUI::SetMiniPlayerCallbacks(
    std::function<void()> onEnterMiniMode,
    std::function<void()> onExitMiniMode,
    std::function<void()> onMinimizeMini,
    std::function<void()> onToggleAlwaysOnTop,
    std::function<bool()> onIsAlwaysOnTop,
    std::function<void()> onResetMiniSize) {
    onEnterMiniMode_ = std::move(onEnterMiniMode);
    onExitMiniMode_ = std::move(onExitMiniMode);
    onMinimizeMini_ = std::move(onMinimizeMini);
    onToggleAlwaysOnTop_ = std::move(onToggleAlwaysOnTop);
    onIsAlwaysOnTop_ = std::move(onIsAlwaysOnTop);
    onResetMiniSize_ = std::move(onResetMiniSize);
}

void MusicPlayerUI::Init(HWND hwnd) {
    hwnd_ = hwnd;
    LoadFonts();
    ApplyTheme();
    discographyPage_.Init();
    SyncLibraryIfNeeded();
}

void MusicPlayerUI::LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    // Include Cyrillic PLUS typographic punctuation (no star glyph in text — stars are vector-drawn via ImDrawList)
    static ImVector<ImWchar> glyphRanges;
    glyphRanges.clear();
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    builder.AddText(u8"•–—«»·…№„“”’‘×←→");
    builder.BuildRanges(&glyphRanges);

    ImFontConfig cfg{};
    cfg.OversampleH = 3;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = true;

    const char* regularPath = "C:\\Windows\\Fonts\\segoeui.ttf";
    const char* boldPath = "C:\\Windows\\Fonts\\segoeuib.ttf";
    const char* statPath = "C:\\Windows\\Fonts\\bahnschrift.ttf";

    const bool hasRegular = (GetFileAttributesA(regularPath) != INVALID_FILE_ATTRIBUTES);
    const bool hasBold = (GetFileAttributesA(boldPath) != INVALID_FILE_ATTRIBUTES);
    const bool hasBahn = (GetFileAttributesA(statPath) != INVALID_FILE_ATTRIBUTES);

    if (hasRegular) {
        fontBody_ = io.Fonts->AddFontFromFileTTF(regularPath, 17.5f, &cfg, glyphRanges.Data);
        fontSmall_ = io.Fonts->AddFontFromFileTTF(regularPath, 13.5f, &cfg, glyphRanges.Data);
    } else if (hasBahn) {
        fontBody_ = io.Fonts->AddFontFromFileTTF(statPath, 17.5f, &cfg, glyphRanges.Data);
        fontSmall_ = io.Fonts->AddFontFromFileTTF(statPath, 13.5f, &cfg, glyphRanges.Data);
    }

    if (hasBold) {
        fontBold_ = io.Fonts->AddFontFromFileTTF(boldPath, 17.0f, &cfg, glyphRanges.Data);
        fontSubHeader_ = io.Fonts->AddFontFromFileTTF(boldPath, 20.0f, &cfg, glyphRanges.Data);
        fontHeader_ = io.Fonts->AddFontFromFileTTF(boldPath, 26.0f, &cfg, glyphRanges.Data);
        fontStat_ = io.Fonts->AddFontFromFileTTF(hasBahn ? statPath : boldPath, 28.0f, &cfg, glyphRanges.Data);
    } else if (hasRegular) {
        fontBold_ = fontBody_;
        fontSubHeader_ = io.Fonts->AddFontFromFileTTF(regularPath, 20.0f, &cfg, glyphRanges.Data);
        fontHeader_ = io.Fonts->AddFontFromFileTTF(regularPath, 26.0f, &cfg, glyphRanges.Data);
        fontStat_ = io.Fonts->AddFontFromFileTTF(hasBahn ? statPath : regularPath, 28.0f, &cfg, glyphRanges.Data);
    } else if (hasBahn) {
        fontBold_ = fontBody_;
        fontSubHeader_ = io.Fonts->AddFontFromFileTTF(statPath, 20.0f, &cfg, glyphRanges.Data);
        fontHeader_ = io.Fonts->AddFontFromFileTTF(statPath, 26.0f, &cfg, glyphRanges.Data);
        fontStat_ = io.Fonts->AddFontFromFileTTF(statPath, 28.0f, &cfg, glyphRanges.Data);
    }

    if (!fontBody_) {
        fontBody_ = io.Fonts->AddFontDefault();
    }
    if (!fontSmall_) fontSmall_ = fontBody_;
    if (!fontBold_) fontBold_ = fontBody_;
    if (!fontSubHeader_) fontSubHeader_ = fontBold_;
    if (!fontHeader_) fontHeader_ = fontSubHeader_;
    if (!fontStat_) fontStat_ = fontHeader_;

    io.FontDefault = fontBody_;
}

void MusicPlayerUI::ApplyTheme() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 10.0f;
    style.FrameRounding = 6.0f;
    style.PopupRounding = 8.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 6.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.ScrollbarSize = 9.0f;
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.AntiAliasedLines = true;
    style.AntiAliasedLinesUseTex = true;
    style.AntiAliasedFill = true;
    style.CurveTessellationTol = 0.5f;

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = ColBgMain;
    c[ImGuiCol_ChildBg] = ColBgPanel;
    c[ImGuiCol_PopupBg] = ImVec4(0.086f, 0.129f, 0.200f, 0.99f);
    c[ImGuiCol_Border] = ColBorder;
    c[ImGuiCol_FrameBg] = ColBgCard;
    c[ImGuiCol_FrameBgHovered] = ColBgCardHover;
    c[ImGuiCol_FrameBgActive] = ColAccentDim;
    c[ImGuiCol_Button] = ColBgCard;
    c[ImGuiCol_ButtonHovered] = ColBgCardHover;
    c[ImGuiCol_ButtonActive] = ColAccent;
    c[ImGuiCol_Header] = ColAccentDim;
    c[ImGuiCol_HeaderHovered] = ColBgCardHover;
    c[ImGuiCol_HeaderActive] = ColAccentDim;
    c[ImGuiCol_Text] = ColTextPrimary;
    c[ImGuiCol_TextDisabled] = ColTextMuted;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = ColBorder;
    c[ImGuiCol_ScrollbarGrabHovered] = ColTextMuted;
    c[ImGuiCol_ScrollbarGrabActive] = ColAccent;
    c[ImGuiCol_Separator] = ColBorder;
    c[ImGuiCol_TableHeaderBg] = ColBgMain;
    c[ImGuiCol_TableBorderStrong] = ColBorder;
    c[ImGuiCol_TableBorderLight] = ImVec4(0.188f, 0.271f, 0.384f, 0.45f);
    c[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.015f);
    c[ImGuiCol_DragDropTarget] = ImVec4(0.231f, 0.510f, 0.965f, 0.55f); // #3B82F6 subtle blue highlight
}

void MusicPlayerUI::SyncLibraryIfNeeded() {
    if (library_.ConsumePendingMainThreadSave()) {
        library_.SaveIndex();
    }
    const uint64_t ver = library_.GetVersion();
    if (ver == libraryVersion_) return;
    libraryVersion_ = ver;

    library_.GetTracksSnapshot(allTracks_);
    allTracks_.erase(
        std::remove_if(allTracks_.begin(), allTracks_.end(), [](const TrackItem& t) {
            return !IsDisplayableTrack(t);
        }),
        allTracks_.end());
    library_.GetTabsSnapshot(tabs_);
    library_.GetListenLaterSnapshot(listenLaterTracks_, listenLaterAlbums_);
    library_.GetListenLaterListenedSnapshot(listenLaterListenedTracks_, listenLaterListenedAlbums_);
    library_.GetAlbumRatingsSnapshot(albumRatings_);
    library_.GetListeningProgressSnapshot(listeningProgress_);
    appSettings_ = library_.GetSettings();
    if (!initialVolumeApplied_) {
        volume_ = std::clamp(appSettings_.volume, 0.0f, 1.0f);
        lastNonZeroVolume_ = volume_ > 0.01f ? volume_ : 0.75f;
        muted_ = (volume_ <= 0.001f);
        audio_.SetVolume(volume_);
        initialVolumeApplied_ = true;
    }
    const int unifiedScale = std::clamp(appSettings_.uiScale, 0, 2);
    rowScale_ = static_cast<RowScale>(unifiedScale);
    audio_.SetNormalizationEnabled(appSettings_.enableVolumeNormalization);
    if (!appSettings_.enableSpekTab) {
        spekPage_.ReleaseResources();
        if (activeTab_ == ActiveTab::Spek) {
            activeTab_ = ActiveTab::Tracks;
        }
    }
    if (!appSettings_.enableDirectCutTab) {
        directCutPage_.ClearBuffers();
        if (activeTab_ == ActiveTab::DirectCut) {
            activeTab_ = ActiveTab::Tracks;
        }
    }
    if (!appSettings_.enableTrashTab && activeTab_ == ActiveTab::Trash) {
        activeTab_ = ActiveTab::Tracks;
    }
    if (!pendingSettingsInitialized_) {
        pendingSettings_ = appSettings_;
        pendingSettingsInitialized_ = true;
    }
    clCacheDirtyListenLater_ = true;
    clCacheDirtyDisco_ = true;
    allAlbums_ = Library::BuildAlbums(allTracks_);
    allArtists_ = Library::BuildArtists(allTracks_);
    RebuildLookupMap();
    RebuildFilteredTracks(true);
    if (artistPage_.IsOpen()) {
        artistPage_.Open(artistPage_.GetArtistName(), allTracks_);
    }
}

void MusicPlayerUI::ApplyUnifiedScale(int scaleVal) {
    const int clamped = std::clamp(scaleVal, 0, 2);
    rowScale_ = static_cast<RowScale>(clamped);
    appSettings_.uiScale = clamped;
    appSettings_.tracksRowScale = clamped;
    appSettings_.ratingsScale = clamped;
    appSettings_.statsCardSize = clamped;
    pendingSettings_.uiScale = clamped;
    pendingSettings_.tracksRowScale = clamped;
    pendingSettings_.ratingsScale = clamped;
    pendingSettings_.statsCardSize = clamped;
    library_.SetSettings(appSettings_, true);
}

void MusicPlayerUI::RebuildLookupMap() {
    pathToIndex_.clear();
    pathToIndex_.reserve(allTracks_.size());
    for (size_t i = 0; i < allTracks_.size(); ++i) {
        pathToIndex_[allTracks_[i].filePath] = i;
    }
}

void MusicPlayerUI::RebuildFilteredTracks(bool force) {
    // Only include detail/custom context in cache key so switching top-level tabs (Tracks/Artists/Albums/etc.) is O(1).
    std::string nextKey;
    nextKey.reserve(128);
    nextKey += std::to_string(libraryVersion_);
    nextKey.push_back('|');
    nextKey += searchLower_;
    nextKey.push_back('|');
    nextKey += std::to_string(static_cast<int>(searchField_));
    nextKey.push_back('|');
    nextKey += std::to_string(static_cast<int>(sortMode_));
    nextKey.push_back('|');
    if (activeTab_ == ActiveTab::CustomTab) {
        nextKey += "C:";
        nextKey += activeCustomTabId_;
    } else if (activeTab_ == ActiveTab::AlbumDetail) {
        nextKey += "A:";
        nextKey += activeAlbumArtistLower_;
        nextKey.push_back(':');
        nextKey += activeAlbumTitleLower_;
    } else if (activeTab_ == ActiveTab::ArtistDetail) {
        nextKey += "R:";
        nextKey += activeArtistLower_;
    } else {
        nextKey += "G";
    }
    if (!force && nextKey == tracksCacheKey_) {
        return;
    }
    tracksCacheKey_ = std::move(nextKey);

    auto matchesTrackSearch = [&](const TrackItem& t) -> bool {
        if (searchLower_.empty()) return true;
        switch (searchField_) {
        case SearchField::All:
            return (t.titleLower.find(searchLower_) != std::string::npos ||
                    t.artistLower.find(searchLower_) != std::string::npos ||
                    t.albumLower.find(searchLower_) != std::string::npos ||
                    t.customTagsLower.find(searchLower_) != std::string::npos);
        case SearchField::Title:
            return (t.titleLower.find(searchLower_) != std::string::npos);
        case SearchField::Artist:
            return (t.artistLower.find(searchLower_) != std::string::npos);
        case SearchField::Album:
            return (t.albumLower.find(searchLower_) != std::string::npos);
        case SearchField::CustomTags:
            return (t.customTagsLower.find(searchLower_) != std::string::npos);
        }
        return true;
    };

    filteredTrackIndices_.clear();
    filteredTotalBytes_ = 0;
    filteredTotalDuration_ = 0.0;

    filteredTrackIndices_.reserve(allTracks_.size());
    for (size_t i = 0; i < allTracks_.size(); ++i) {
        const auto& t = allTracks_[i];
        if (!IsDisplayableTrack(t)) continue;
        if (!matchesTrackSearch(t)) continue;
        filteredTrackIndices_.push_back(i);
        filteredTotalBytes_ += t.fileSizeBytes;
        filteredTotalDuration_ += t.durationSeconds;
    }

    // Rebuild custom tab dataset (folder tracks + manual tracks + tracks from added albums)
    customTabTrackIndices_.clear();
    customTabAlbums_.clear();
    customTabArtists_.clear();
    customTabTotalBytes_ = 0;
    customTabTotalDuration_ = 0.0;
    if (const CustomTabItem* ct = FindActiveCustomTab()) {
        std::vector<TrackItem> matchedTracks;
        std::unordered_map<std::string, bool> seenPaths;

        auto tryAddIndex = [&](size_t idx) {
            if (idx >= allTracks_.size()) return;
            const auto& tr = allTracks_[idx];
            if (seenPaths.find(tr.filePath) != seenPaths.end()) return;
            seenPaths[tr.filePath] = true;
            if (!matchesTrackSearch(tr)) return;
            customTabTrackIndices_.push_back(idx);
            customTabTotalBytes_ += tr.fileSizeBytes;
            customTabTotalDuration_ += tr.durationSeconds;
            matchedTracks.push_back(tr);
        };

        if (!ct->folderPath.empty()) {
            for (size_t i = 0; i < allTracks_.size(); ++i) {
                if (TextUtil::IsPathInsideFolder(allTracks_[i].filePath, ct->folderPath)) {
                    tryAddIndex(i);
                }
            }
        }
        for (const auto& p : ct->trackPaths) {
            auto it = pathToIndex_.find(p);
            if (it != pathToIndex_.end()) {
                tryAddIndex(it->second);
            }
        }
        for (const auto& ref : ct->albums) {
            for (size_t i = 0; i < allTracks_.size(); ++i) {
                if (allTracks_[i].albumLower == ref.titleLower && allTracks_[i].artistLower == ref.artistLower) {
                    tryAddIndex(i);
                }
            }
        }

        customTabAlbums_ = Library::BuildAlbums(matchedTracks);
        customTabArtists_ = Library::BuildArtists(matchedTracks);
    }

    SortFilteredTracks();

    filteredAlbumIndices_.clear();
    filteredAlbumIndices_.reserve(allAlbums_.size());
    for (size_t i = 0; i < allAlbums_.size(); ++i) {
        const auto& a = allAlbums_[i];
        if (!searchLower_.empty()) {
            bool match = false;
            switch (searchField_) {
            case SearchField::All:
                match = (a.titleLower.find(searchLower_) != std::string::npos ||
                         a.artistLower.find(searchLower_) != std::string::npos);
                if (!match) {
                    for (size_t idx : filteredTrackIndices_) {
                        if (allTracks_[idx].albumLower == a.titleLower &&
                            allTracks_[idx].artistLower == a.artistLower) {
                            match = true;
                            break;
                        }
                    }
                }
                break;
            case SearchField::Title:
            case SearchField::Album:
                match = (a.titleLower.find(searchLower_) != std::string::npos);
                break;
            case SearchField::Artist:
                match = (a.artistLower.find(searchLower_) != std::string::npos);
                break;
            case SearchField::CustomTags:
                for (size_t idx : filteredTrackIndices_) {
                    if (allTracks_[idx].albumLower == a.titleLower &&
                        allTracks_[idx].artistLower == a.artistLower) {
                        match = true;
                        break;
                    }
                }
                break;
            }
            if (!match) continue;
        }
        filteredAlbumIndices_.push_back(i);
    }

    filteredArtistIndices_.clear();
    filteredArtistIndices_.reserve(allArtists_.size());
    for (size_t i = 0; i < allArtists_.size(); ++i) {
        const auto& ar = allArtists_[i];
        if (!searchLower_.empty()) {
            if (searchField_ == SearchField::CustomTags) {
                bool match = false;
                for (size_t idx : filteredTrackIndices_) {
                    if (allTracks_[idx].artistLower == ar.nameLower) {
                        match = true;
                        break;
                    }
                }
                if (!match) continue;
            } else if (ar.nameLower.find(searchLower_) == std::string::npos) {
                continue;
            }
        }
        filteredArtistIndices_.push_back(i);
    }

    // Refresh active detail view if open
    if (activeTab_ == ActiveTab::AlbumDetail) {
        detailTrackIndices_.clear();
        for (size_t i = 0; i < allTracks_.size(); ++i) {
            if (allTracks_[i].albumLower == activeAlbumTitleLower_ &&
                allTracks_[i].artistLower == activeAlbumArtistLower_) {
                detailTrackIndices_.push_back(i);
            }
        }
    } else if (activeTab_ == ActiveTab::ArtistDetail) {
        detailTrackIndices_.clear();
        detailArtistAlbums_.clear();
        for (size_t i = 0; i < allTracks_.size(); ++i) {
            if (allTracks_[i].artistLower == activeArtistLower_) {
                detailTrackIndices_.push_back(i);
            }
        }
        for (const auto& a : allAlbums_) {
            if (a.artistLower == activeArtistLower_) {
                detailArtistAlbums_.push_back(a);
            }
        }
    }

    // Cache artists list once per filter/library change (zero per-frame allocations on tab render)
    cachedVisibleArtists_.clear();
    cachedVisibleArtists_.reserve(filteredArtistIndices_.size());
    for (size_t idx : filteredArtistIndices_) {
        if (idx < allArtists_.size()) {
            cachedVisibleArtists_.push_back(allArtists_[idx]);
        }
    }

    // Keep filtered albums ordered consistently with active sortMode_
    SortFilteredTracks();
}

void MusicPlayerUI::SortFilteredTracks() {
    auto comparator = [&](size_t ia, size_t ib) {
        const auto& a = allTracks_[ia];
        const auto& b = allTracks_[ib];
        switch (sortMode_) {
        case SortMode::Custom:
            if (a.customOrderIndex != b.customOrderIndex) return a.customOrderIndex < b.customOrderIndex;
            return a.titleLower < b.titleLower;
        case SortMode::TitleAsc:
            return a.titleLower < b.titleLower;
        case SortMode::ArtistAsc:
            if (a.artistLower != b.artistLower) return a.artistLower < b.artistLower;
            if (a.albumLower != b.albumLower) return a.albumLower < b.albumLower;
            return a.titleLower < b.titleLower;
        case SortMode::QualityDesc:
            return a.titleLower < b.titleLower;
        case SortMode::SizeDesc:
            if (a.fileSizeBytes != b.fileSizeBytes) return a.fileSizeBytes > b.fileSizeBytes;
            return a.titleLower < b.titleLower;
        case SortMode::RecentlyAddedDesc:
            if (a.addedTimestamp != b.addedTimestamp) return a.addedTimestamp > b.addedTimestamp;
            return a.titleLower < b.titleLower;
        case SortMode::RecentlyPlayedDesc:
            if (a.lastPlayedTimestamp != b.lastPlayedTimestamp) return a.lastPlayedTimestamp > b.lastPlayedTimestamp;
            return a.titleLower < b.titleLower;
        }
        return a.titleLower < b.titleLower;
    };
    std::sort(filteredTrackIndices_.begin(), filteredTrackIndices_.end(), comparator);
    std::sort(customTabTrackIndices_.begin(), customTabTrackIndices_.end(), comparator);

    // Precompute aggregate metrics for albums so all 6 album sort modes work accurately
    struct AlbumSortStats {
        uint64_t totalBytes = 0;
        int64_t maxAdded = 0;
        int64_t maxPlayed = 0;
        int minOrder = INT_MAX;
    };
    std::unordered_map<std::string, AlbumSortStats> albStats;
    albStats.reserve(allAlbums_.size() + 8);
    for (const auto& t : allTracks_) {
        const std::string key = t.artistLower + "\n" + t.albumLower;
        auto& st = albStats[key];
        st.totalBytes += t.fileSizeBytes;
        if (t.addedTimestamp > st.maxAdded) st.maxAdded = t.addedTimestamp;
        if (t.lastPlayedTimestamp > st.maxPlayed) st.maxPlayed = t.lastPlayedTimestamp;
        if (t.customOrderIndex < st.minOrder) st.minOrder = t.customOrderIndex;
    }

    auto compareAlbums = [&](const AlbumItem& a, const AlbumItem& b) {
        const std::string ka = a.artistLower + "\n" + a.titleLower;
        const std::string kb = b.artistLower + "\n" + b.titleLower;
        const auto ita = albStats.find(ka);
        const auto itb = albStats.find(kb);
        const AlbumSortStats sa = (ita != albStats.end()) ? ita->second : AlbumSortStats{};
        const AlbumSortStats sb = (itb != albStats.end()) ? itb->second : AlbumSortStats{};

        switch (sortMode_) {
        case SortMode::Custom:
            if (sa.minOrder != sb.minOrder) return sa.minOrder < sb.minOrder;
            return a.titleLower < b.titleLower;
        case SortMode::TitleAsc:
        case SortMode::QualityDesc: // Hidden in album view; safe fallback
            if (a.titleLower != b.titleLower) return a.titleLower < b.titleLower;
            return a.artistLower < b.artistLower;
        case SortMode::ArtistAsc:
            if (a.artistLower != b.artistLower) return a.artistLower < b.artistLower;
            return a.titleLower < b.titleLower;
        case SortMode::SizeDesc:
            if (sa.totalBytes != sb.totalBytes) return sa.totalBytes > sb.totalBytes;
            return a.titleLower < b.titleLower;
        case SortMode::RecentlyAddedDesc:
            if (sa.maxAdded != sb.maxAdded) return sa.maxAdded > sb.maxAdded;
            return a.titleLower < b.titleLower;
        case SortMode::RecentlyPlayedDesc:
            if (sa.maxPlayed != sb.maxPlayed) return sa.maxPlayed > sb.maxPlayed;
            return a.titleLower < b.titleLower;
        }
        return a.titleLower < b.titleLower;
    };

    std::sort(filteredAlbumIndices_.begin(), filteredAlbumIndices_.end(), [&](size_t ia, size_t ib) {
        return compareAlbums(allAlbums_[ia], allAlbums_[ib]);
    });
    std::sort(customTabAlbums_.begin(), customTabAlbums_.end(), compareAlbums);

    cachedVisibleAlbums_.clear();
    cachedVisibleAlbums_.reserve(filteredAlbumIndices_.size());
    for (size_t idx : filteredAlbumIndices_) {
        if (idx < allAlbums_.size()) {
            cachedVisibleAlbums_.push_back(allAlbums_[idx]);
        }
    }
}

const TrackItem* MusicPlayerUI::FindTrackByPath(const std::string& utf8Path) const {
    auto it = pathToIndex_.find(utf8Path);
    if (it == pathToIndex_.end()) return nullptr;
    return &allTracks_[it->second];
}

void MusicPlayerUI::NavigateTo(const NavEntry& entry) {
    NavEntry prev;
    prev.tab = activeTab_;
    prev.albumTitleLower = activeAlbumTitleLower_;
    prev.albumArtistLower = activeAlbumArtistLower_;
    prev.artistLower = activeArtistLower_;
    prev.customTabId = activeCustomTabId_;
    backStack_.push_back(std::move(prev));
    if (backStack_.size() > 32) {
        backStack_.erase(backStack_.begin());
    }

    activeTab_ = entry.tab;
    activeAlbumTitleLower_ = entry.albumTitleLower;
    activeAlbumArtistLower_ = entry.albumArtistLower;
    activeArtistLower_ = entry.artistLower;
    if (!entry.customTabId.empty()) {
        activeCustomTabId_ = entry.customTabId;
    }
    RebuildFilteredTracks();
}

void MusicPlayerUI::NavigateToAlbum(const std::string& albumTitle, const std::string& artistName) {
    activeAlbumDisplayTitle_ = albumTitle;
    activeAlbumDisplayArtist_ = artistName;
    pendingAlbumDetailScroll_ = true;
    NavEntry e;
    e.tab = ActiveTab::AlbumDetail;
    e.albumTitleLower = TextUtil::ToLowerUtf8(albumTitle);
    e.albumArtistLower = TextUtil::ToLowerUtf8(artistName);
    NavigateTo(e);
}

void MusicPlayerUI::NavigateToArtist(const std::string& artistName) {
    activeArtistDisplayName_ = artistName;
    activeArtistLower_ = TextUtil::ToLowerUtf8(artistName);
    artistPage_.Open(artistName, allTracks_);
    NavEntry e;
    e.tab = ActiveTab::ArtistDetail;
    e.artistLower = activeArtistLower_;
    NavigateTo(e);
}

void MusicPlayerUI::NavigateBack() {
    if (backStack_.empty()) {
        activeTab_ = ActiveTab::Tracks;
        return;
    }
    const NavEntry prev = backStack_.back();
    backStack_.pop_back();
    activeTab_ = prev.tab;
    activeAlbumTitleLower_ = prev.albumTitleLower;
    activeAlbumArtistLower_ = prev.albumArtistLower;
    activeArtistLower_ = prev.artistLower;
    if (prev.tab == ActiveTab::CustomTab && !prev.customTabId.empty()) {
        activeCustomTabId_ = prev.customTabId;
    }
    RebuildFilteredTracks();
}

std::string MusicPlayerUI::GetAlbumBackButtonLabel() const {
    return u8"<- Назад";
}

bool MusicPlayerUI::DoesTrackQualifyForStats(const TrackItem& tr, double realSec, bool atNaturalEnd) const {
    if (!appSettings_.enableStatsCounting) return false;
    const double dur = (tr.durationSeconds > 0.0) ? tr.durationSeconds : audio_.GetTotalSeconds();
    if (appSettings_.listenCountMode == 1) {
        const double minSecReq = static_cast<double>(std::clamp(appSettings_.minListenSeconds, 5, 180));
        const double eps = atNaturalEnd ? 0.5 : 0.0;
        return realSec >= std::max(0.5, minSecReq - eps);
    }
    const double pctFrac = static_cast<double>(std::clamp(appSettings_.minListenPercent, 10, 100)) / 100.0;
    if (dur <= 0.0) return realSec >= 5.0;
    double eps = 0.0;
    if (atNaturalEnd) {
        eps = (appSettings_.minListenPercent >= 95) ? 1.5 : 0.5;
    } else if (appSettings_.minListenPercent >= 100) {
        eps = 0.25;
    }
    return realSec >= std::max(0.5, dur * pctFrac - eps);
}

void MusicPlayerUI::HandleListenLaterTrackCompleted(const std::string& filePath, double listenedSec, double durationSec, bool reachedNaturalEnd) {
    if (filePath.empty()) return;
    const double pctFrac = static_cast<double>(std::clamp(appSettings_.minListenPercent, 10, 100)) / 100.0;
    const bool honestComplete = reachedNaturalEnd
        ? (listenedSec > 0.0 && (durationSec <= 0.0 || listenedSec >= durationSec * std::min(pctFrac, 0.90) || (durationSec <= 5.0 && listenedSec >= 0.5)))
        : (durationSec > 0.0 && listenedSec >= durationSec * 0.98);
    if (!honestComplete) return;

    const std::string normPath = TextUtil::NormalizePathForCompare(filePath);
    bool inListenLaterTracks = false;
    for (const auto& lp : listenLaterTracks_) {
        if (TextUtil::NormalizePathForCompare(lp) == normPath) {
            inListenLaterTracks = true;
            break;
        }
    }

    if (inListenLaterTracks) {
        if (appSettings_.autoRemoveListenLaterOnComplete) {
            library_.RemoveTrackFromListenLater(filePath);
        } else {
            library_.MarkListenLaterTrackListened(filePath, true);
        }
    }

    const TrackItem* curTr = FindTrackByPath(filePath);
    if (!curTr || curTr->albumLower.empty()) return;

    // Check if any Listen Later album matches this track
    for (const auto& ref : listenLaterAlbums_) {
        if (ref.titleLower != curTr->albumLower || ref.artistLower != curTr->artistLower) continue;

        if (!appSettings_.autoRemoveListenLaterOnComplete) {
            library_.MarkListenLaterTrackListened(filePath, true);
        }

        // Check whether every track of this album in the library has been listened
        size_t totalAlbTracks = 0;
        size_t listenedAlbTracks = 0;
        for (const auto& t : allTracks_) {
            if (t.albumLower != ref.titleLower || t.artistLower != ref.artistLower) continue;
            ++totalAlbTracks;
            const std::string tn = TextUtil::NormalizePathForCompare(t.filePath);
            if (tn == normPath ||
                listenLaterListenedTracks_.find(tn) != listenLaterListenedTracks_.end() ||
                discographyPage_.GetTrackMaxPercent(t.filePath) >= 100) {
                ++listenedAlbTracks;
            }
        }
        if (totalAlbTracks > 0 && listenedAlbTracks >= totalAlbTracks) {
            if (appSettings_.autoRemoveListenLaterOnComplete) {
                library_.RemoveAlbumFromListenLater(ref.titleLower, ref.artistLower);
            } else {
                library_.MarkListenLaterAlbumListened(ref.titleLower, ref.artistLower, true);
            }
        }
    }
}

const TrackItem* MusicPlayerUI::GetCurrentTrackItem() const {
    if (currentPlayingPath_.empty()) return nullptr;
    if (const TrackItem* found = FindTrackByPath(currentPlayingPath_)) {
        return found;
    }
    if (hasFallbackCurrentTrack_ &&
        TextUtil::NormalizePathForCompare(fallbackCurrentTrack_.filePath) == TextUtil::NormalizePathForCompare(currentPlayingPath_)) {
        return &fallbackCurrentTrack_;
    }
    return nullptr;
}

void MusicPlayerUI::UpdateFallbackCurrentTrack(const std::string& filePath, const TrackItem* hint) {
    if (filePath.empty()) {
        hasFallbackCurrentTrack_ = false;
        return;
    }
    if (hint) {
        fallbackCurrentTrack_ = *hint;
        if (fallbackCurrentTrack_.filePath.empty()) fallbackCurrentTrack_.filePath = filePath;
        hasFallbackCurrentTrack_ = true;
        return;
    }
    TrackItem discoInfo;
    if (discographyPage_.LookupTrackInfo(filePath, discoInfo)) {
        fallbackCurrentTrack_ = std::move(discoInfo);
        hasFallbackCurrentTrack_ = true;
        return;
    }
    fallbackCurrentTrack_ = TrackItem{};
    fallbackCurrentTrack_.filePath = filePath;
    const std::wstring wide = TextUtil::Utf8ToWide(filePath);
    const size_t slash = wide.find_last_of(L"\\/");
    std::wstring name = (slash == std::wstring::npos) ? wide : wide.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) name = name.substr(0, dot);
    fallbackCurrentTrack_.title = TextUtil::WideToUtf8(name);
    if (fallbackCurrentTrack_.title.empty()) fallbackCurrentTrack_.title = filePath;
    fallbackCurrentTrack_.artist = u8"Неизвестный исполнитель";
    fallbackCurrentTrack_.durationSeconds = audio_.GetTotalSeconds();
    fallbackCurrentTrack_.durationText = TextUtil::FormatDuration(fallbackCurrentTrack_.durationSeconds);
    hasFallbackCurrentTrack_ = true;
}

std::string MusicPlayerUI::CurrentSearchScopeKey() const {
    if (activeTab_ == ActiveTab::CustomTab) {
        return std::string("custom:") + activeCustomTabId_;
    }
    return std::string("tab:") + std::to_string(static_cast<int>(activeTab_));
}

void MusicPlayerUI::SyncSearchScopeIfNeeded() {
    const std::string curKey = CurrentSearchScopeKey();
    if (lastSearchScopeKey_.empty()) {
        lastSearchScopeKey_ = curKey;
        return;
    }
    if (curKey == lastSearchScopeKey_) return;

    perTabSearchText_[lastSearchScopeKey_] = searchText_;
    lastSearchScopeKey_ = curKey;
    auto it = perTabSearchText_.find(curKey);
    searchText_ = (it != perTabSearchText_.end()) ? it->second : std::string{};
    searchLower_ = TextUtil::ToLowerUtf8(TextUtil::Trim(searchText_));
    RebuildFilteredTracks();
}

void MusicPlayerUI::PersistVolumeSetting(bool immediate) {
    const float clamped = std::clamp(volume_, 0.0f, 1.0f);
    appSettings_.volume = clamped;
    pendingSettings_.volume = clamped;
    if (immediate) {
        volumeSaveDirty_ = false;
        volumeSaveDebounceTimer_ = 0.0f;
        library_.SetSettings(appSettings_, false);
    } else {
        volumeSaveDirty_ = true;
        volumeSaveDebounceTimer_ = 0.35f;
    }
}

bool MusicPlayerUI::StartPlaybackFile(const std::string& filePath, PlaySource source, int queueIdx) {
    if (filePath.empty()) return false;

    // Save discography & Currently Listening progress for previous track & record honest listen event per user thresholds
    if (!currentPlayingPath_.empty()) {
        discographyPage_.RecordTrackProgress(
            currentPlayingPath_,
            audio_.GetCurrentSeconds(),
            audio_.GetTotalSeconds(),
            true);
        SaveCurrentListeningProgress(true);
    }
    if (!currentTrackPlayRecorded_ && !currentPlayingPath_.empty()) {
        if (const TrackItem* prevTr = FindTrackByPath(currentPlayingPath_)) {
            if (DoesTrackQualifyForStats(*prevTr, currentTrackPlayAccumSec_)) {
                currentTrackPlayRecorded_ = true;
                library_.RecordListenEvent(*prevTr, NowUnixSeconds(), currentTrackPlayAccumSec_);
                statsPage_.MarkDirty();
            }
        }
    }

    if (!audio_.PlayFile(filePath)) return false;

    currentPlayingPath_ = filePath;
    if (!FindTrackByPath(filePath)) {
        UpdateFallbackCurrentTrack(filePath, nullptr);
    }
    playSource_ = source;
    currentQueueIndex_ = (source == PlaySource::Queue) ? queueIdx : -1;
    isSeeking_ = false;
    currentTrackPlayAccumSec_ = 0.0;
    currentTrackPlayRecorded_ = false;
    lastPlayTick_ = std::chrono::steady_clock::now();
    hasLastPlayTick_ = true;

    const int64_t nowTs = NowUnixSeconds();
    auto it = pathToIndex_.find(filePath);
    if (it != pathToIndex_.end() && it->second < allTracks_.size()) {
        allTracks_[it->second].lastPlayedTimestamp = nowTs;
    }
    library_.MarkTrackPlayed(filePath, nowTs);
    if (sortMode_ == SortMode::RecentlyPlayedDesc) {
        SortFilteredTracks();
    }
    return true;
}

void MusicPlayerUI::PlayTrackByIndex(size_t allTracksIdx, const std::vector<size_t>* newContext) {
    if (allTracksIdx >= allTracks_.size()) return;
    const auto& track = allTracks_[allTracksIdx];
    if (newContext) {
        playbackContextPaths_.clear();
        playbackContextPaths_.reserve(newContext->size());
        for (size_t idx : *newContext) {
            if (idx < allTracks_.size()) {
                playbackContextPaths_.push_back(allTracks_[idx].filePath);
            }
        }
    }
    StartPlaybackFile(track.filePath, PlaySource::MainList, -1);
}

void MusicPlayerUI::PlayQueueItem(int queueIdx) {
    if (queueIdx < 0 || static_cast<size_t>(queueIdx) >= queueItems_.size()) return;
    auto& item = queueItems_[static_cast<size_t>(queueIdx)];
    if (item.remainingRepeats <= 0) {
        item.remainingRepeats = std::max(1, item.repeatCount);
    }
    StartPlaybackFile(item.filePath, PlaySource::Queue, queueIdx);
}

bool MusicPlayerUI::IsTrackSkipped(const std::string& utf8FilePath) const {
    auto it = pathToIndex_.find(utf8FilePath);
    if (it != pathToIndex_.end() && it->second < allTracks_.size()) {
        return allTracks_[it->second].isSkipped;
    }
    return false;
}

void MusicPlayerUI::ToggleTrackSkipped(const std::string& utf8FilePath, bool newSkipped) {
    auto it = pathToIndex_.find(utf8FilePath);
    if (it != pathToIndex_.end() && it->second < allTracks_.size()) {
        allTracks_[it->second].isSkipped = newSkipped;
    }
    library_.SetTrackSkipped(utf8FilePath, newSkipped);
}

int MusicPlayerUI::GetTrackRating(const std::string& utf8FilePath) const {
    auto it = pathToIndex_.find(utf8FilePath);
    if (it != pathToIndex_.end() && it->second < allTracks_.size()) {
        return allTracks_[it->second].rating;
    }
    return 0;
}

void MusicPlayerUI::SetTrackRating(const std::string& utf8FilePath, int rating) {
    const int clamped = std::clamp(rating, 0, 10);
    auto it = pathToIndex_.find(utf8FilePath);
    if (it != pathToIndex_.end() && it->second < allTracks_.size()) {
        allTracks_[it->second].rating = clamped;
    }
    library_.SetTrackRating(utf8FilePath, clamped);
}

void MusicPlayerUI::OpenRatingPopup(const std::string& utf8FilePath) {
    if (utf8FilePath.empty()) return;
    ratingPopupIsAlbum_ = false;
    ratingPopupTrackPath_ = utf8FilePath;
    ratingPopupArtistLower_.clear();
    ratingPopupAlbumLower_.clear();
    openRatingPopupRequested_ = true;
}

void MusicPlayerUI::OpenAlbumRatingPopup(const std::string& artistLower, const std::string& albumLower) {
    if (albumLower.empty()) return;
    ratingPopupIsAlbum_ = true;
    ratingPopupTrackPath_.clear();
    ratingPopupArtistLower_ = artistLower;
    ratingPopupAlbumLower_ = albumLower;
    openRatingPopupRequested_ = true;
}

void MusicPlayerUI::PlayPrev() {
    if (currentPlayingPath_.empty()) return;
    if (audio_.GetCurrentSeconds() > 3.0) {
        audio_.SeekSeconds(0.0);
        return;
    }

    if (playSource_ == PlaySource::Queue && !queueItems_.empty()) {
        const int n = static_cast<int>(queueItems_.size());
        int prevIdx = (currentQueueIndex_ <= 0) ? (n - 1) : (currentQueueIndex_ - 1);
        PlayQueueItem(prevIdx);
        return;
    }

    if (playbackContextPaths_.empty()) return;

    auto it = std::find(playbackContextPaths_.begin(), playbackContextPaths_.end(), currentPlayingPath_);
    const size_t total = playbackContextPaths_.size();
    size_t startIdx = (it == playbackContextPaths_.end() || it == playbackContextPaths_.begin())
        ? total - 1
        : static_cast<size_t>(it - playbackContextPaths_.begin() - 1);

    for (size_t step = 0; step < total; ++step) {
        const size_t candidateIdx = (startIdx + total - (step % total)) % total;
        const std::string& candidate = playbackContextPaths_[candidateIdx];
        if (IsTrackSkipped(candidate) && step + 1 < total) {
            continue;
        }
        if (StartPlaybackFile(candidate, PlaySource::MainList, -1)) {
            return;
        }
    }
}

void MusicPlayerUI::PlayNext() {
    // Strictly isolated right-panel Playlist queue playback: NEVER reads/writes MainList repeat or jumps back to MainList.
    if (playSource_ == PlaySource::Queue && !queueItems_.empty()) {
        const int n = static_cast<int>(queueItems_.size());
        int nextIdx = currentQueueIndex_ + 1;
        while (nextIdx >= 0 && nextIdx < n) {
            const std::string path = queueItems_[static_cast<size_t>(nextIdx)].filePath;
            if (!IsTrackSkipped(path)) {
                PlayQueueItem(nextIdx);
                return;
            }
            ++nextIdx;
        }
        // Reached end of right-panel Playlist: always loop cleanly back to the first playable track
        for (int i = 0; i < n; ++i) {
            const std::string path = queueItems_[static_cast<size_t>(i)].filePath;
            if (!IsTrackSkipped(path) && FindTrackByPath(path) != nullptr) {
                PlayQueueItem(i);
                return;
            }
        }
        PlayQueueItem(0);
        return;
    }

    if (playbackContextPaths_.empty()) {
        if (!queueItems_.empty()) {
            PlayQueueItem(0);
        }
        return;
    }

    const size_t total = playbackContextPaths_.size();

    if (shuffleEnabled_) {
        std::vector<size_t> candidates;
        candidates.reserve(total);
        for (size_t i = 0; i < total; ++i) {
            if (!IsTrackSkipped(playbackContextPaths_[i])) {
                candidates.push_back(i);
            }
        }
        if (candidates.empty()) {
            for (size_t i = 0; i < total; ++i) {
                candidates.push_back(i);
            }
        }
        if (candidates.size() > 1 && !currentPlayingPath_.empty()) {
            candidates.erase(
                std::remove_if(candidates.begin(), candidates.end(), [&](size_t idx) {
                    return playbackContextPaths_[idx] == currentPlayingPath_;
                }),
                candidates.end());
        }
        std::shuffle(candidates.begin(), candidates.end(), rng_);
        for (size_t idx : candidates) {
            if (StartPlaybackFile(playbackContextPaths_[idx], PlaySource::MainList, -1)) {
                return;
            }
        }
        return;
    }

    auto it = std::find(playbackContextPaths_.begin(), playbackContextPaths_.end(), currentPlayingPath_);
    size_t startIdx = (it == playbackContextPaths_.end())
        ? 0
        : static_cast<size_t>((it - playbackContextPaths_.begin() + 1) % total);

    for (size_t step = 0; step < total; ++step) {
        const size_t candidateIdx = (startIdx + step) % total;
        const std::string& candidate = playbackContextPaths_[candidateIdx];
        if (IsTrackSkipped(candidate) && step + 1 < total) {
            continue;
        }
        if (StartPlaybackFile(candidate, PlaySource::MainList, -1)) {
            return;
        }
    }
}

void MusicPlayerUI::OnTrackEnded() {
    // Record 100% progress in Discography, honest stats event, and Listen Later completion
    if (!currentPlayingPath_.empty()) {
        const double audioDur = audio_.GetTotalSeconds();
        const TrackItem* tr = FindTrackByPath(currentPlayingPath_);
        const double dur = (audioDur > 0.0) ? audioDur : (tr ? tr->durationSeconds : 0.0);
        if (currentTrackPlayAccumSec_ > 0.0) {
            discographyPage_.RecordTrackProgress(currentPlayingPath_, dur > 0.0 ? dur : 1.0, dur > 0.0 ? dur : 1.0, true);
        }
        if (!currentTrackPlayRecorded_ && tr && DoesTrackQualifyForStats(*tr, currentTrackPlayAccumSec_, true)) {
            currentTrackPlayRecorded_ = true;
            const double loggedSec = (dur > 0.0) ? std::min(dur, std::max(currentTrackPlayAccumSec_, dur * 0.99)) : currentTrackPlayAccumSec_;
            library_.RecordListenEvent(*tr, NowUnixSeconds(), loggedSec);
            statsPage_.MarkDirty();
        }
        HandleListenLaterTrackCompleted(currentPlayingPath_, currentTrackPlayAccumSec_, dur, true);
        library_.MarkListeningTrackCompleted(currentPlayingPath_);
        const std::string doneNorm = TextUtil::NormalizePathForCompare(currentPlayingPath_);
        listeningProgress_.erase(std::remove_if(listeningProgress_.begin(), listeningProgress_.end(),
            [&](const ListeningProgressItem& lp) {
                return TextUtil::NormalizePathForCompare(lp.filePath) == doneNorm;
            }), listeningProgress_.end());
        clCacheDirtyListenLater_ = true;
        clCacheDirtyDisco_ = true;
    }
    currentTrackPlayAccumSec_ = 0.0;
    currentTrackPlayRecorded_ = false;
    hasLastPlayTick_ = false;

    // STRICTLY INDEPENDENT REPEAT COUNTERS:
    // Queue playback uses ONLY QueueItem::remainingRepeats and NEVER touches main-bar repeatOffActive_/repeatRemaining_.
    if (playSource_ == PlaySource::Queue &&
        currentQueueIndex_ >= 0 &&
        static_cast<size_t>(currentQueueIndex_) < queueItems_.size()) {
        auto& qItem = queueItems_[static_cast<size_t>(currentQueueIndex_)];
        if (qItem.remainingRepeats > 1) {
            --qItem.remainingRepeats;
            isSeeking_ = false;
            lastPlayTick_ = std::chrono::steady_clock::now();
            hasLastPlayTick_ = true;
            if (!audio_.RestartCurrent()) {
                audio_.PlayFile(qItem.filePath);
            }
            return;
        }
        // Finished all repeats for this queue item: restore repeatCount so replaying it later starts fresh
        qItem.remainingRepeats = std::max(1, qItem.repeatCount);
        PlayNext();
        return;
    }

    // Main-list playback uses ONLY bottom-bar repeatOffActive_/repeatRemaining_.
    if (!repeatOffActive_ && repeatRemaining_ > 0 && !currentPlayingPath_.empty()) {
        --repeatRemaining_;
        if (repeatRemaining_ == 0) {
            repeatOffActive_ = true;
        }
        isSeeking_ = false;
        lastPlayTick_ = std::chrono::steady_clock::now();
        hasLastPlayTick_ = true;
        if (!audio_.RestartCurrent()) {
            audio_.PlayFile(currentPlayingPath_);
        }
        return;
    }
    PlayNext();
}

void MusicPlayerUI::EnqueueTrack(const std::string& filePath) {
    if (filePath.empty()) return;
    const std::string normTarget = TextUtil::NormalizePathForCompare(filePath);
    // Deduplicate: dropping the same track again increments its repeat counter instead of duplicating rows.
    for (auto& item : queueItems_) {
        if (TextUtil::NormalizePathForCompare(item.filePath) == normTarget) {
            item.repeatCount = std::min(999, item.repeatCount + 1);
            item.remainingRepeats = std::min(999, item.remainingRepeats + 1);
            return;
        }
    }
    QueueItem entry;
    entry.filePath = filePath;
    entry.repeatCount = 1;
    entry.remainingRepeats = 1;
    queueItems_.push_back(std::move(entry));
}

void MusicPlayerUI::EnqueueAlbum(const std::string& albumTitleLower, const std::string& artistLower) {
    for (const auto& t : allTracks_) {
        if (t.albumLower == albumTitleLower && t.artistLower == artistLower) {
            EnqueueTrack(t.filePath);
        }
    }
}

void MusicPlayerUI::EnqueueTracksByIndices(const std::vector<size_t>& indices) {
    for (size_t idx : indices) {
        if (idx < allTracks_.size()) {
            EnqueueTrack(allTracks_[idx].filePath);
        }
    }
}

void MusicPlayerUI::EnqueueArtist(const std::string& artistLower) {
    for (const auto& t : allTracks_) {
        const auto parts = TextUtil::SplitArtists(t.artist);
        bool match = (t.artistLower == artistLower);
        if (!match) {
            for (const auto& p : parts) {
                if (TextUtil::ToLowerUtf8(p) == artistLower) { match = true; break; }
            }
        }
        if (match) {
            EnqueueTrack(t.filePath);
        }
    }
}

void MusicPlayerUI::HandleDroppedPaths(const std::vector<std::wstring>& pathsWide, POINT clientPt) {
    if (pathsWide.empty()) return;
    const bool droppedOnQueue =
        showQueue_ && (PtInRect(&queuePanelClientRect_, clientPt) != FALSE);

    // Non-blocking background TagLib import so Explorer Drag & Drop never freezes 144 FPS
    library_.QueueImportPaths(pathsWide, droppedOnQueue, !droppedOnQueue);
}

void MusicPlayerUI::OpenStartupFile(const std::wstring& filePathWide) {
    if (filePathWide.empty()) return;
    const std::vector<std::string> imported = library_.AddPathsImmediate({ filePathWide });
    SyncLibraryIfNeeded();
    if (!imported.empty()) {
        playbackContextPaths_ = imported;
        StartPlaybackFile(imported.front(), PlaySource::MainList, -1);
    }

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(filePathWide);
    if (p.has_parent_path()) {
        const fs::path parent = p.parent_path();
        if (fs::exists(parent, ec) && fs::is_directory(parent, ec)) {
            library_.StartScanFolder(TextUtil::WideToUtf8(parent.wstring()));
        }
    }
}

void MusicPlayerUI::PlayAlbumImmediately(const std::string& albumTitleLower, const std::string& artistLower) {
    std::vector<size_t> idxs;
    for (size_t i = 0; i < allTracks_.size(); ++i) {
        if (allTracks_[i].albumLower == albumTitleLower && allTracks_[i].artistLower == artistLower) {
            idxs.push_back(i);
        }
    }
    if (!idxs.empty()) {
        PlayTrackByIndex(idxs.front(), &idxs);
    }
}

void MusicPlayerUI::PlayArtistImmediately(const std::string& artistLower) {
    std::vector<size_t> idxs;
    for (size_t i = 0; i < allTracks_.size(); ++i) {
        const auto parts = TextUtil::SplitArtists(allTracks_[i].artist);
        bool match = (allTracks_[i].artistLower == artistLower);
        if (!match) {
            for (const auto& p : parts) {
                if (TextUtil::ToLowerUtf8(p) == artistLower) { match = true; break; }
            }
        }
        if (match) {
            idxs.push_back(i);
        }
    }
    if (!idxs.empty()) {
        PlayTrackByIndex(idxs.front(), &idxs);
    }
}

std::string MusicPlayerUI::PickFolderDialog() {
    std::string chosen;
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool needUninit = SUCCEEDED(coHr);

    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts))) {
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        dlg->SetTitle(L"Выберите папку с музыкой");
        if (SUCCEEDED(dlg->Show(hwnd_))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    chosen = TextUtil::Trim(TextUtil::WideToUtf8(path));
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    } else {
        // Fallback to classic Shell folder picker if COM IFileOpenDialog is unavailable
        BROWSEINFOW bi{};
        bi.hwndOwner = hwnd_;
        bi.lpszTitle = L"Выберите папку с музыкой";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
        LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t pathBuf[MAX_PATH * 2]{};
            if (SHGetPathFromIDListW(pidl, pathBuf)) {
                chosen = TextUtil::Trim(TextUtil::WideToUtf8(pathBuf));
            }
            CoTaskMemFree(pidl);
        }
    }

    if (needUninit) {
        CoUninitialize();
    }
    return chosen;
}

std::string MusicPlayerUI::PickSavePlaylistDialog() {
    wchar_t fileBuf[MAX_PATH] = L"playlist.m3u8";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"M3U8 Playlist (*.m3u8)\0*.m3u8\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"m3u8";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) {
        return TextUtil::WideToUtf8(fileBuf);
    }
    return {};
}

std::wstring MusicPlayerUI::PickImageFileDialogWide() {
    wchar_t fileBuf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Изображения (*.jpg;*.jpeg;*.png;*.bmp;*.webp)\0*.jpg;*.jpeg;*.png;*.bmp;*.webp\0Все файлы (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        return std::wstring(fileBuf);
    }
    return {};
}

void MusicPlayerUI::DeleteSelectedQueueItems() {
    if (selectedQueueIndices_.empty() || queueItems_.empty()) return;

    std::string activeQueuePath;
    if (playSource_ == PlaySource::Queue && currentQueueIndex_ >= 0 &&
        static_cast<size_t>(currentQueueIndex_) < queueItems_.size()) {
        activeQueuePath = queueItems_[static_cast<size_t>(currentQueueIndex_)].filePath;
    }

    std::vector<int> sorted(selectedQueueIndices_.begin(), selectedQueueIndices_.end());
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    bool activeRemoved = false;
    for (int idx : sorted) {
        if (idx >= 0 && static_cast<size_t>(idx) < queueItems_.size()) {
            if (playSource_ == PlaySource::Queue && idx == currentQueueIndex_) {
                activeRemoved = true;
            }
            queueItems_.erase(queueItems_.begin() + idx);
        }
    }
    selectedQueueIndices_.clear();
    queueSelectionAnchor_ = -1;

    if (playSource_ == PlaySource::Queue) {
        if (queueItems_.empty()) {
            currentQueueIndex_ = -1;
            playSource_ = PlaySource::MainList;
        } else if (activeRemoved) {
            currentQueueIndex_ = -1;
            playSource_ = PlaySource::MainList;
        } else if (!activeQueuePath.empty()) {
            for (int k = 0; k < static_cast<int>(queueItems_.size()); ++k) {
                if (queueItems_[static_cast<size_t>(k)].filePath == activeQueuePath) {
                    currentQueueIndex_ = k;
                    break;
                }
            }
        }
    }
}

void MusicPlayerUI::SaveQueuePlaylistDialog() {
    if (queueItems_.empty()) return;
    const std::string utf8Path = PickSavePlaylistDialog();
    if (utf8Path.empty()) return;

    FILE* f = _wfopen(TextUtil::Utf8ToWide(utf8Path).c_str(), L"wb");
    if (!f) return;
    const char* header = "#EXTM3U\r\n";
    std::fwrite(header, 1, std::strlen(header), f);
    for (const auto& item : queueItems_) {
        const TrackItem* tr = FindTrackByPath(item.filePath);
        const int repeats = std::max(1, item.repeatCount);
        for (int r = 0; r < repeats; ++r) {
            if (tr) {
                char extinf[1024];
                std::snprintf(extinf, sizeof(extinf), "#EXTINF:%d,%s - %s\r\n",
                    static_cast<int>(std::round(tr->durationSeconds)),
                    tr->artist.c_str(), tr->title.c_str());
                std::fwrite(extinf, 1, std::strlen(extinf), f);
            }
            std::fwrite(item.filePath.data(), 1, item.filePath.size(), f);
            std::fwrite("\r\n", 1, 2, f);
        }
    }
    std::fclose(f);
}

void MusicPlayerUI::RevealInExplorer(const std::string& utf8FilePath) {
    const std::wstring wpath = TextUtil::Utf8ToWide(utf8FilePath);
    if (wpath.empty()) return;
    const std::wstring args = L"/select,\"" + wpath + L"\"";
    ShellExecuteW(hwnd_, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void MusicPlayerUI::RenderCoverBox(const std::string& coverPath, float size, float rounding, const char* fallbackId, const std::string& fallbackAudioPath) {
    const ImVec2 rawPos = ImGui::GetCursorScreenPos();
    const ImVec2 pos(std::floor(rawPos.x), std::floor(rawPos.y));
    const float sz = std::floor(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ID3D11ShaderResourceView* srv = textures_.GetOrRequest(coverPath, fallbackAudioPath);

    if (srv) {
        if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
            dl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
            dl->AddImageRounded(SrvToImTex(srv), pos, ImVec2(pos.x + sz, pos.y + sz),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, rounding);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImageRounded(SrvToImTex(srv), pos, ImVec2(pos.x + sz, pos.y + sz),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, rounding);
        }
    } else {
        dl->AddRectFilled(pos, ImVec2(pos.x + sz, pos.y + sz), ToCol32(ColBgCard), rounding);
        dl->AddRect(pos, ImVec2(pos.x + sz, pos.y + sz), ToCol32(ColBorder), rounding, 0, 1.0f);
        DrawIconNote(dl, ImVec2(pos.x + sz * 0.5f, pos.y + sz * 0.5f), sz * 0.56f, ToCol32(ColTextMuted));
    }
    ImGui::Dummy(ImVec2(sz, sz));
    (void)fallbackId;
}

void MusicPlayerUI::RenderCoverBoxFit(const std::string& coverPath, float w, float h, float rounding, uint32_t roundFlags) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ID3D11ShaderResourceView* srv = textures_.GetOrRequest(coverPath);
    const ImDrawFlags rFlags = static_cast<ImDrawFlags>(roundFlags);

    if (srv && w > 1.0f && h > 1.0f) {
        float texW = 1.0f;
        float texH = 1.0f;
        ID3D11Resource* res = nullptr;
        srv->GetResource(&res);
        if (res) {
            ID3D11Texture2D* tex = nullptr;
            if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
                D3D11_TEXTURE2D_DESC desc{};
                tex->GetDesc(&desc);
                if (desc.Width > 0 && desc.Height > 0) {
                    texW = static_cast<float>(desc.Width);
                    texH = static_cast<float>(desc.Height);
                }
                tex->Release();
            }
            res->Release();
        }

        const float boxAspect = w / h;
        const float texAspect = texW / texH;
        ImVec2 uv0(0.0f, 0.0f);
        ImVec2 uv1(1.0f, 1.0f);
        if (boxAspect > texAspect) {
            const float visibleV = texAspect / boxAspect;
            const float padV = (1.0f - visibleV) * 0.5f;
            uv0.y = padV;
            uv1.y = 1.0f - padV;
        } else {
            const float visibleU = boxAspect / texAspect;
            const float padU = (1.0f - visibleU) * 0.5f;
            uv0.x = padU;
            uv1.x = 1.0f - padU;
        }

        if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
            dl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
            dl->AddImageRounded(SrvToImTex(srv), pos, ImVec2(pos.x + w, pos.y + h), uv0, uv1, IM_COL32_WHITE, rounding, rFlags);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImageRounded(SrvToImTex(srv), pos, ImVec2(pos.x + w, pos.y + h), uv0, uv1, IM_COL32_WHITE, rounding, rFlags);
        }
    } else {
        dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ToCol32(ColBgCard), rounding, rFlags);
        dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), ToCol32(ColBorder), rounding, rFlags, 1.0f);
        DrawIconNote(dl, ImVec2(pos.x + w * 0.5f, pos.y + h * 0.5f), std::min(w, h) * 0.42f, ToCol32(ColTextMuted));
    }
    ImGui::Dummy(ImVec2(w, h));
}

void MusicPlayerUI::Render() {
    // Execute deferred folder picker / scan outside ImGui popup modals to prevent Win32 re-entrancy crashes
    if (pendingTabModalBrowse_) {
        pendingTabModalBrowse_ = false;
        const std::string picked = PickFolderDialog();
        if (!picked.empty()) {
            tabModalFolderBuffer_ = picked;
            if (TextUtil::Trim(tabModalBuffer_).empty()) {
                tabModalBuffer_ = TextUtil::GetFolderBaseName(picked);
            }
        }
    }
    if (!pendingTabModalScanFolder_.empty()) {
        const std::string folderToScan = std::move(pendingTabModalScanFolder_);
        pendingTabModalScanFolder_.clear();
        library_.StartScanFolder(folderToScan);
    }

    SyncLibraryIfNeeded();
    SyncSearchScopeIfNeeded();

    // Consume completed background Explorer Drag & Drop import batches without blocking UI thread
    Library::ImportBatchResult dropBatch;
    while (library_.ConsumeImportedBatch(dropBatch)) {
        SyncLibraryIfNeeded();
        if (dropBatch.enqueueToPlaylist) {
            for (const auto& p : dropBatch.importedPaths) {
                EnqueueTrack(p);
            }
            queueDropFlashAnim_ = 1.0f;
        } else if (dropBatch.playFirstImmediately && !dropBatch.importedPaths.empty()) {
            playbackContextPaths_ = dropBatch.importedPaths;
            StartPlaybackFile(dropBatch.importedPaths.front(), PlaySource::MainList, -1);
        }
    }

    ImGuiIO& io = ImGui::GetIO();
    if (volumeSaveDirty_) {
        volumeSaveDebounceTimer_ -= std::clamp(io.DeltaTime, 0.0f, 0.1f);
        if (volumeSaveDebounceTimer_ <= 0.0f) {
            PersistVolumeSetting(true);
        }
    }
    // Keyboard shortcuts
    if (!io.WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            if (audio_.IsPlaying() && !currentPlayingPath_.empty()) {
                discographyPage_.RecordTrackProgress(currentPlayingPath_, audio_.GetCurrentSeconds(), audio_.GetTotalSeconds(), true);
                SaveCurrentListeningProgress(true);
            }
            audio_.TogglePlayPause();
        }
        // Enter toggles right queue/playlist sidebar visibility
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
            showQueue_ = !showQueue_;
        }
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        focusSearchRequested_ = true;
    }

    // Accumulate real active playback seconds using steady_clock (accurate even when minimized or throttled)
    if (!currentPlayingPath_.empty() && audio_.IsPlaying() && !isSeeking_) {
        const auto nowTick = std::chrono::steady_clock::now();
        if (hasLastPlayTick_) {
            const double wallDelta = std::chrono::duration<double>(nowTick - lastPlayTick_).count();
            if (wallDelta > 0.0) {
                const double clampedDelta = std::min(wallDelta, 30.0);
                currentTrackPlayAccumSec_ += clampedDelta;
                const double maxDur = audio_.GetTotalSeconds();
                if (maxDur > 0.0 && currentTrackPlayAccumSec_ > maxDur) {
                    currentTrackPlayAccumSec_ = maxDur;
                }
            }
        }
        lastPlayTick_ = nowTick;
        hasLastPlayTick_ = true;

        discographyPage_.RecordTrackProgress(currentPlayingPath_, audio_.GetCurrentSeconds(), audio_.GetTotalSeconds(), false);
        listeningProgressSaveTimer_ += std::clamp(io.DeltaTime, 0.0f, 0.2f);
        if (listeningProgressSaveTimer_ >= 3.0f) {
            listeningProgressSaveTimer_ = 0.0f;
            SaveCurrentListeningProgress(false);
        }
        if (!currentTrackPlayRecorded_ && appSettings_.enableStatsCounting) {
            const TrackItem* curTr = FindTrackByPath(currentPlayingPath_);
            if (curTr && DoesTrackQualifyForStats(*curTr, currentTrackPlayAccumSec_, false)) {
                currentTrackPlayRecorded_ = true;
                library_.RecordListenEvent(*curTr, NowUnixSeconds(), currentTrackPlayAccumSec_);
                statsPage_.MarkDirty();
            }
        }
    } else {
        hasLastPlayTick_ = false;
    }

    constexpr ImGuiWindowFlags rootFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(std::floor(vp->Pos.x), std::floor(vp->Pos.y)));
    ImGui::SetNextWindowSize(ImVec2(std::floor(vp->Size.x), std::floor(vp->Size.y)));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##MusicPlayerRoot", nullptr, rootFlags);
    ImGui::PopStyleVar(2);

    const float totalW = std::floor(vp->Size.x);
    const float totalH = std::floor(vp->Size.y);

    if (miniModeActive_) {
        RenderMiniPlayer(totalW, totalH);
        RenderRepeatCountModal();
        RenderRatingPopup();
        ImGui::End();
        return;
    }

    const bool showTier2 =
        (activeTab_ == ActiveTab::Tracks || activeTab_ == ActiveTab::Artists ||
         activeTab_ == ActiveTab::Albums || activeTab_ == ActiveTab::ListenLater ||
         activeTab_ == ActiveTab::CustomTab);
    const bool showTier3 =
        (activeTab_ == ActiveTab::Tracks || activeTab_ == ActiveTab::Artists ||
         activeTab_ == ActiveTab::Albums || activeTab_ == ActiveTab::CustomTab);

    // Instant crisp tab switching without black fade-out flicker (alpha locked at 1.0)
    const float dt = std::clamp(io.DeltaTime, 0.001f, 0.05f);
    if (activeTab_ != lastRenderedTab_ || activeCustomTabId_ != lastRenderedCustomTabId_) {
        lastRenderedTab_ = activeTab_;
        lastRenderedCustomTabId_ = activeCustomTabId_;
    }
    pageFadeAlpha_ = 1.0f;

    const float middleH = std::floor(std::max(120.0f, totalH - kTopTier1Height - kBottomBarHeight));
    const bool queueVisible = showQueue_ && (totalW >= 680.0f);
    const float queueW = queueVisible ? std::floor(kQueueSidebarWidth) : 0.0f;
    const float contentW = std::floor(std::max(300.0f, totalW - queueW));

    RenderTopBar(totalW);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##MainArea", ImVec2(contentW, middleH), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    float bodyOffsetY = 0.0f;
    if (showTier2) {
        RenderTier2SearchBar(contentW);
        bodyOffsetY += kTopTier2Height;
    }
    if (showTier3) {
        RenderTier3ControlBar(contentW);
        bodyOffsetY += kTopTier3Height;
    }

    // Always keep ##MainAreaContent mounted so switching tabs with/without Tier2/Tier3 never tears down the child for 1 frame
    ImGui::SetCursorPos(ImVec2(0.0f, bodyOffsetY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##MainAreaContent", ImVec2(contentW, std::max(60.0f, middleH - bodyOffsetY)),
        ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    switch (activeTab_) {
    case ActiveTab::Tracks:       RenderTracksTab(); break;
    case ActiveTab::Discography:  RenderDiscographyTab(); break;
    case ActiveTab::Artists:      RenderArtistsTab(); break;
    case ActiveTab::Albums:       RenderAlbumsTab(); break;
    case ActiveTab::Stats:        RenderStatsTab(); break;
    case ActiveTab::Spek:         RenderSpekTab(); break;
    case ActiveTab::DirectCut:    RenderDirectCutTab(); break;
    case ActiveTab::Ratings:      RenderRatingsTab(); break;
    case ActiveTab::ListenLater:  RenderListenLaterTab(); break;
    case ActiveTab::Trash:        RenderTrashTab(); break;
    case ActiveTab::Settings:     RenderSettingsTab(); break;
    case ActiveTab::CustomTab:    RenderCustomTab(); break;
    case ActiveTab::AlbumDetail:  RenderAlbumDetailTab(); break;
    case ActiveTab::ArtistDetail: RenderArtistDetailTab(); break;
    }

    ImGui::EndChild();
    ImGui::EndChild();

    if (queueVisible) {
        ImGui::SameLine(0.0f, 0.0f);
        RenderQueueSidebar(queueW, middleH);
    } else {
        queuePanelClientRect_ = { 0, 0, 0, 0 };
    }

    RenderBottomBar(totalW, kBottomBarHeight);

    const bool anyModalOpen =
        ImGui::IsPopupOpen("RepeatCountModal") ||
        ImGui::IsPopupOpen("TabNameModal") ||
        ImGui::IsPopupOpen("CustomTagsModal") ||
        ImGui::IsPopupOpen("ClearPlaylistConfirmModal") ||
        ImGui::IsPopupOpen("DeleteQueueSelectedConfirmModal") ||
        ImGui::IsPopupOpen("DeleteFileConfirmModal") ||
        discographyPage_.IsModalOpen() ||
        directCutPage_.IsSaveModalOpen() ||
        openRepeatModalRequested_ ||
        openTabModalRequested_ ||
        openCustomTagsModalRequested_ ||
        openClearPlaylistModalRequested_ ||
        openDeleteQueueSelectedModalRequested_ ||
        openListenLaterConfirmRequested_ ||
        openDeleteFileModalRequested_;
    modalBackdropAlpha_ = ImLerp(modalBackdropAlpha_, anyModalOpen ? 1.0f : 0.0f, std::clamp(dt * 12.0f, 0.0f, 1.0f));
    if (modalBackdropAlpha_ > 0.01f) {
        ImGui::GetBackgroundDrawList()->AddRectFilled(
            vp->Pos,
            ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
            IM_COL32(6, 9, 14, static_cast<int>(modalBackdropAlpha_ * 140.0f)));
    }

    RenderRepeatCountModal();
    RenderRatingPopup();
    RenderTabNameModal();
    RenderCustomTagsModal();
    RenderClearPlaylistConfirmModal();
    RenderDeleteQueueSelectedConfirmModal();
    RenderListenLaterConfirmModal();
    RenderDeleteFileConfirmModal();
    {
        TagEditorFonts teFonts;
        teFonts.body = fontBody_;
        teFonts.bold = fontBold_;
        teFonts.header = fontHeader_;
        teFonts.caption = fontSmall_;
        tagEditor_.Render(
            textures_.GetDevice(),
            textures_,
            library_,
            audio_,
            teFonts,
            [this](const std::string&, const std::string& oldCover, const std::string& newCover) {
                if (!oldCover.empty()) textures_.Invalidate(oldCover);
                if (!newCover.empty()) textures_.Invalidate(newCover);
                SyncLibraryIfNeeded();
            });
    }

    ImGui::End();
}

const CustomTabItem* MusicPlayerUI::FindActiveCustomTab() const {
    if (activeCustomTabId_.empty()) return nullptr;
    for (const auto& t : tabs_) {
        if (t.id == activeCustomTabId_) return &t;
    }
    return nullptr;
}

void MusicPlayerUI::RenderTopBar(float width) {
    // TIER 1: Brand icon + draggable/renameable/deletable tabs + "+" button + "+ Папка"
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgPanel);
    ImGui::BeginChild("##TopBarTier1", ImVec2(width, kTopTier1Height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 winPos = ImGui::GetWindowPos();

    dl->AddLine(
        ImVec2(winPos.x, winPos.y + kTopTier1Height - 1.0f),
        ImVec2(winPos.x + width, winPos.y + kTopTier1Height - 1.0f),
        ToCol32(ColBorder), 1.0f);

    // Brand badge ("d")
    const ImVec2 badgeMin(winPos.x + 14.0f, winPos.y + 6.0f);
    dl->AddRectFilled(badgeMin, ImVec2(badgeMin.x + 26.0f, badgeMin.y + 26.0f), ToCol32(ColAccent), 6.0f);
    ImGui::PushFont(fontBold_);
    const ImVec2 dSize = ImGui::CalcTextSize("d");
    dl->AddText(ImVec2(badgeMin.x + (26.0f - dSize.x) * 0.5f, badgeMin.y + (26.0f - dSize.y) * 0.5f - 1.0f), ToCol32(ColTextPrimary), "d");
    ImGui::PopFont();

    // Right side: scan status + "+ Папка" (Mini-Player entry moved to window Minimize "-" button)
    const float folderBtnW = 98.0f;
    const float folderBtnX = width - folderBtnW - 14.0f;
    const std::string scanStatus = library_.GetStatusText();
    float statusW = 0.0f;
    if (!scanStatus.empty()) {
        ImGui::PushFont(fontSmall_);
        statusW = ImGui::CalcTextSize(scanStatus.c_str()).x + 16.0f;
        ImGui::SetCursorPos(ImVec2(folderBtnX - statusW - 8.0f, 10.0f));
        ImGui::TextColored(ColAccentHover, "%s", scanStatus.c_str());
        ImGui::PopFont();
    }

    int moveSrcIdx = -1;
    int moveDstIdx = -1;
    std::string deleteTabId;
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.05f);
    float targetIndicatorX = activeTabIndicatorX_;
    float targetIndicatorW = activeTabIndicatorW_;
    bool foundSelectedTab = false;

    float nextX = 52.0f;
    const float maxTabsRight = folderBtnX - statusW - 44.0f;

    ImGui::PushFont(fontSmall_);
    for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
        const CustomTabItem& tab = tabs_[static_cast<size_t>(i)];
        if (tab.kind == "spek" && !appSettings_.enableSpekTab) {
            continue;
        }
        if (tab.kind == "directcut" && !appSettings_.enableDirectCutTab) {
            continue;
        }
        if (tab.kind == "trash" && !appSettings_.enableTrashTab) {
            continue;
        }
        const bool selected =
            (tab.kind == "tracks" && (activeTab_ == ActiveTab::Tracks || activeTab_ == ActiveTab::Artists || activeTab_ == ActiveTab::Albums || activeTab_ == ActiveTab::AlbumDetail || activeTab_ == ActiveTab::ArtistDetail)) ||
            (tab.kind == "discography" && activeTab_ == ActiveTab::Discography) ||
            (tab.kind == "stats" && activeTab_ == ActiveTab::Stats) ||
            (tab.kind == "spek" && activeTab_ == ActiveTab::Spek) ||
            (tab.kind == "directcut" && activeTab_ == ActiveTab::DirectCut) ||
            (tab.kind == "ratings" && activeTab_ == ActiveTab::Ratings) ||
            (tab.kind == "listen_later" && activeTab_ == ActiveTab::ListenLater) ||
            (tab.kind == "trash" && activeTab_ == ActiveTab::Trash) ||
            (tab.kind == "settings" && activeTab_ == ActiveTab::Settings) ||
            (tab.kind == "custom" && activeTab_ == ActiveTab::CustomTab && activeCustomTabId_ == tab.id);

        const float textW = ImGui::CalcTextSize(tab.title.c_str()).x;
        const float btnW = textW + 22.0f;
        if (nextX + btnW > maxTabsRight && i > 0) break;

        ImGui::PushID(tab.id.c_str());
        const ImGuiID animId = ImGui::GetID("##TabBtnHover");
        float& hAnim = hoverAnim_[animId];

        ImGui::SetCursorPos(ImVec2(nextX, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 1.0f, 1.0f, 0.05f * hAnim));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.10f));
        const ImVec4 txtCol = selected
            ? ColTextPrimary
            : ImVec4(
                ImLerp(ColTextSecond.x, ColTextPrimary.x, hAnim),
                ImLerp(ColTextSecond.y, ColTextPrimary.y, hAnim),
                ImLerp(ColTextSecond.z, ColTextPrimary.z, hAnim),
                1.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, txtCol);
        const std::string safeBtnLabel = (tab.title.empty() ? std::string(u8"Вкладка") : tab.title) + "##TabBtn";
        if (ImGui::Button(safeBtnLabel.c_str(), ImVec2(btnW, kTopTier1Height - 2.0f))) {
            backStack_.clear();
            if (tab.kind == "tracks") {
                activeTab_ = ActiveTab::Tracks;
            } else if (tab.kind == "discography") {
                activeTab_ = ActiveTab::Discography;
            } else if (tab.kind == "stats") {
                activeTab_ = ActiveTab::Stats;
            } else if (tab.kind == "spek") {
                activeTab_ = ActiveTab::Spek;
            } else if (tab.kind == "directcut") {
                activeTab_ = ActiveTab::DirectCut;
            } else if (tab.kind == "ratings") {
                activeTab_ = ActiveTab::Ratings;
            } else if (tab.kind == "listen_later") {
                activeTab_ = ActiveTab::ListenLater;
            } else if (tab.kind == "trash") {
                activeTab_ = ActiveTab::Trash;
            } else if (tab.kind == "settings") {
                activeTab_ = ActiveTab::Settings;
            } else {
                activeCustomTabId_ = tab.id;
                activeTab_ = ActiveTab::CustomTab;
                RebuildFilteredTracks();
            }
        }
        hAnim = ImLerp(hAnim, ImGui::IsItemHovered() ? 1.0f : 0.0f, std::clamp(dt * 14.0f, 0.0f, 1.0f));
        ImGui::PopStyleColor(4);

        // Drag & Drop to reorder tabs (no preview tooltip)
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
            ImGui::SetDragDropPayload("TOP_TAB_IDX", &i, sizeof(int));
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            auto extractAlbumRefFromTracksPayload = [&](const ImGuiPayload* pTracks, SavedAlbumRef& outRef) -> bool {
                if (!pTracks || !pTracks->Data || pTracks->DataSize < static_cast<int>(sizeof(uint32_t))) return false;
                const uint32_t* words = static_cast<const uint32_t*>(pTracks->Data);
                const uint32_t cnt = words[0];
                if (cnt == 0 || pTracks->DataSize < static_cast<int>((1 + cnt) * sizeof(uint32_t))) return false;
                const size_t firstIdx = static_cast<size_t>(words[1]);
                if (firstIdx >= allTracks_.size()) return false;
                const TrackItem& tr = allTracks_[firstIdx];
                outRef.titleLower = tr.albumLower;
                outRef.artistLower = tr.artistLower;
                outRef.title = tr.album.empty() ? tr.title : tr.album;
                outRef.artist = tr.artist;
                return !outRef.titleLower.empty();
            };

            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("TOP_TAB_IDX")) {
                moveSrcIdx = *static_cast<const int*>(p->Data);
                moveDstIdx = i;
            } else if (tab.kind == "custom") {
                if (const ImGuiPayload* pt = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
                    library_.AddTrackToCustomTab(tab.id, static_cast<const char*>(pt->Data));
                } else if (const ImGuiPayload* pAlbT = ImGui::AcceptDragDropPayload("DND_ALBUM_TRACKS")) {
                    SavedAlbumRef ref;
                    if (extractAlbumRefFromTracksPayload(pAlbT, ref)) {
                        library_.AddAlbumToCustomTab(tab.id, ref);
                    } else if (pAlbT->Data && pAlbT->DataSize >= static_cast<int>(sizeof(uint32_t))) {
                        const uint32_t* words = static_cast<const uint32_t*>(pAlbT->Data);
                        const uint32_t cnt = words[0];
                        if (pAlbT->DataSize >= static_cast<int>((1 + cnt) * sizeof(uint32_t))) {
                            for (uint32_t k = 0; k < cnt; ++k) {
                                const size_t idx = static_cast<size_t>(words[1 + k]);
                                if (idx < allTracks_.size()) {
                                    library_.AddTrackToCustomTab(tab.id, allTracks_[idx].filePath);
                                }
                            }
                        }
                    }
                } else {
                    const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("DND_ALBUM");
                    if (!pa) pa = ImGui::AcceptDragDropPayload("ALBUM_KEY");
                    if (pa && pa->Data && pa->DataSize >= static_cast<int>(sizeof(AlbumDragPayload))) {
                        const auto* ap = static_cast<const AlbumDragPayload*>(pa->Data);
                    SavedAlbumRef ref;
                    ref.titleLower = ap->titleLower;
                    ref.artistLower = ap->artistLower;
                    for (const auto& a : allAlbums_) {
                        if (a.titleLower == ref.titleLower && a.artistLower == ref.artistLower) {
                            ref.title = a.title;
                            ref.artist = a.artist;
                            break;
                        }
                    }
                    if (ref.title.empty()) ref.title = ap->titleLower;
                        library_.AddAlbumToCustomTab(tab.id, ref);
                    }
                }
            } else if (tab.kind == "listen_later") {
                if (const ImGuiPayload* pt = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
                    library_.AddTrackToListenLater(static_cast<const char*>(pt->Data));
                } else if (const ImGuiPayload* pAlbT = ImGui::AcceptDragDropPayload("DND_ALBUM_TRACKS")) {
                    SavedAlbumRef ref;
                    if (extractAlbumRefFromTracksPayload(pAlbT, ref)) {
                        library_.AddAlbumToListenLater(ref);
                    } else if (pAlbT->Data && pAlbT->DataSize >= static_cast<int>(sizeof(uint32_t))) {
                        const uint32_t* words = static_cast<const uint32_t*>(pAlbT->Data);
                        const uint32_t cnt = words[0];
                        if (pAlbT->DataSize >= static_cast<int>((1 + cnt) * sizeof(uint32_t))) {
                            for (uint32_t k = 0; k < cnt; ++k) {
                                const size_t idx = static_cast<size_t>(words[1 + k]);
                                if (idx < allTracks_.size()) {
                                    library_.AddTrackToListenLater(allTracks_[idx].filePath);
                                }
                            }
                        }
                    }
                } else {
                    const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("DND_ALBUM");
                    if (!pa) pa = ImGui::AcceptDragDropPayload("ALBUM_KEY");
                    if (pa && pa->Data && pa->DataSize >= static_cast<int>(sizeof(AlbumDragPayload))) {
                        const auto* ap = static_cast<const AlbumDragPayload*>(pa->Data);
                        SavedAlbumRef ref;
                        ref.titleLower = ap->titleLower;
                        ref.artistLower = ap->artistLower;
                        for (const auto& a : allAlbums_) {
                            if (a.titleLower == ref.titleLower && a.artistLower == ref.artistLower) {
                                ref.title = a.title;
                                ref.artist = a.artist;
                                break;
                            }
                        }
                        if (ref.title.empty()) ref.title = ap->titleLower;
                        library_.AddAlbumToListenLater(ref);
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        // Right-click tab context menu: Rename / Delete
        if (ImGui::BeginPopupContextItem("##TabContextMenu")) {
            if (ImGui::MenuItem(u8"Переименовать")) {
                tabModalIsRename_ = true;
                tabModalTargetId_ = tab.id;
                tabModalBuffer_ = tab.title;
                tabModalFolderBuffer_ = tab.folderPath;
                openTabModalRequested_ = true;
                focusTabModalInput_ = true;
            }
            if (!tab.isBuiltIn) {
                ImGui::PushStyleColor(ImGuiCol_Text, ColDanger);
                if (ImGui::MenuItem(u8"Удалить")) {
                    deleteTabId = tab.id;
                }
                ImGui::PopStyleColor();
            }
            ImGui::EndPopup();
        }

        if (selected) {
            targetIndicatorX = nextX + 8.0f;
            targetIndicatorW = std::max(12.0f, btnW - 16.0f);
            foundSelectedTab = true;
        }

        nextX += btnW + 2.0f;
        ImGui::PopID();
    }

    if (foundSelectedTab) {
        if (!tabIndicatorInitialized_) {
            activeTabIndicatorX_ = targetIndicatorX;
            activeTabIndicatorW_ = targetIndicatorW;
            tabIndicatorInitialized_ = true;
        } else {
            const float lerpT = std::clamp(dt * 16.0f, 0.0f, 1.0f);
            activeTabIndicatorX_ = ImLerp(activeTabIndicatorX_, targetIndicatorX, lerpT);
            activeTabIndicatorW_ = ImLerp(activeTabIndicatorW_, targetIndicatorW, lerpT);
        }
        dl->AddRectFilled(
            ImVec2(winPos.x + activeTabIndicatorX_, winPos.y + kTopTier1Height - 3.0f),
            ImVec2(winPos.x + activeTabIndicatorX_ + activeTabIndicatorW_, winPos.y + kTopTier1Height),
            ToCol32(ColAccent), 1.5f);
    }

    // "+" button to create a new custom folder-based tab ("Свой раздел по папке")
    ImGui::SetCursorPos(ImVec2(nextX + 2.0f, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccentDim);
    ImGui::PushStyleColor(ImGuiCol_Text, ColTextSecond);
    if (ImGui::Button("+##AddCustomTabBtn", ImVec2(26.0f, 26.0f))) {
        tabModalIsRename_ = false;
        tabModalTargetId_.clear();
        tabModalBuffer_.clear();
        tabModalFolderBuffer_.clear();
        openTabModalRequested_ = true;
        focusTabModalInput_ = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(u8"Свой раздел по папке");
    }
    ImGui::PopStyleColor(4);
    ImGui::PopFont();

    // "+ Папка" button on far right
    ImGui::SetCursorPos(ImVec2(folderBtnX, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccentDim);
    ImGui::PushStyleColor(ImGuiCol_Text, ColTextSecond);
    ImGui::PushFont(fontSmall_);
    if (ImGui::Button(u8"+ Папка", ImVec2(folderBtnW, 26.0f))) {
        const std::string picked = PickFolderDialog();
        if (!picked.empty()) {
            library_.StartScanFolder(picked);
        }
    }
    ImGui::PopFont();
    ImGui::PopStyleColor(4);

    ImGui::EndChild();
    ImGui::PopStyleColor();

    if (moveSrcIdx >= 0 && moveDstIdx >= 0 && moveSrcIdx != moveDstIdx &&
        static_cast<size_t>(moveSrcIdx) < tabs_.size() &&
        static_cast<size_t>(moveDstIdx) < tabs_.size()) {
        CustomTabItem moved = std::move(tabs_[static_cast<size_t>(moveSrcIdx)]);
        tabs_.erase(tabs_.begin() + moveSrcIdx);
        const int insertIdx = std::clamp(moveDstIdx, 0, static_cast<int>(tabs_.size()));
        tabs_.insert(tabs_.begin() + insertIdx, std::move(moved));
        std::unordered_set<std::string> seenIds;
        tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(), [&](const CustomTabItem& t) {
            return !seenIds.insert(t.id).second;
        }), tabs_.end());
        library_.SetTabs(tabs_);
    }

    if (!deleteTabId.empty()) {
        tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(), [&](const CustomTabItem& t) {
            return !t.isBuiltIn && t.id == deleteTabId;
        }), tabs_.end());
        if (activeTab_ == ActiveTab::CustomTab && activeCustomTabId_ == deleteTabId) {
            activeTab_ = ActiveTab::Tracks;
            activeCustomTabId_.clear();
            RebuildFilteredTracks();
        }
        library_.SetTabs(tabs_);
    }
}

void MusicPlayerUI::RenderTier2SearchBar(float width) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##TopBarTier2", ImVec2(width, kTopTier2Height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();

    constexpr float padX = 14.0f;
    constexpr float fieldW = 160.0f;
    constexpr float gap = 8.0f;
    constexpr float rowH = 38.0f;
    const float rowY = (kTopTier2Height - rowH) * 0.5f;
    const float searchW = std::max(120.0f, width - padX * 2.0f - fieldW - gap);

    ImGui::SetCursorPos(ImVec2(padX, rowY));
    if (focusSearchRequested_) {
        ImGui::SetKeyboardFocusHere();
        focusSearchRequested_ = false;
    }

    ImGui::PushStyleColor(ImGuiCol_FrameBg, ColComboBg);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f, 10.0f));
    ImGui::PushFont(fontBody_);
    ImGui::SetNextItemWidth(searchW);
    if (ImGui::InputTextWithHint("##Tier2GlobalSearch", u8"Поиск по названию, исполнителю, альбому или своим тегам...", &searchText_)) {
        perTabSearchText_[CurrentSearchScopeKey()] = searchText_;
        searchLower_ = TextUtil::ToLowerUtf8(TextUtil::Trim(searchText_));
        RebuildFilteredTracks();
    }

    // Right filter combo ("Всё", "Название", "Исполнитель", "Альбом", "По своим тегам") matching 38px height
    ImGui::SetCursorPos(ImVec2(padX + searchW + gap, rowY));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColComboBg);
    ImGui::SetNextItemWidth(fieldW);
    if (ImGui::BeginCombo("##SearchFieldCombo", SearchFieldLabel(searchField_))) {
        const SearchField fields[] = {
            SearchField::All,
            SearchField::Title,
            SearchField::Artist,
            SearchField::Album,
            SearchField::CustomTags
        };
        for (SearchField f : fields) {
            const bool sel = (searchField_ == f);
            if (ImGui::Selectable(SearchFieldLabel(f), sel)) {
                searchField_ = f;
                RebuildFilteredTracks();
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleColor(1);
    ImGui::PopFont();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);

    ImGui::EndChild();
}

void MusicPlayerUI::RenderTier3ControlBar(float width) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##TopBarTier3", ImVec2(width, kTopTier3Height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    std::string countText;
    if (activeTab_ == ActiveTab::Artists) {
        countText = TextUtil::FormatArtistCountRu(filteredArtistIndices_.size());
    } else if (activeTab_ == ActiveTab::Albums) {
        countText = TextUtil::FormatAlbumCountRu(filteredAlbumIndices_.size());
    } else if (activeTab_ == ActiveTab::CustomTab) {
        if (customTabViewMode_ == CustomTabViewMode::Artists) {
            countText = TextUtil::FormatArtistCountRu(customTabArtists_.size());
        } else if (customTabViewMode_ == CustomTabViewMode::Albums) {
            countText = TextUtil::FormatAlbumCountRu(customTabAlbums_.size());
        } else {
            countText = TextUtil::FormatTrackCountRu(customTabTrackIndices_.size());
        }
    } else {
        countText = TextUtil::FormatTrackCountRu(filteredTrackIndices_.size());
    }

    ImGui::SetCursorPos(ImVec2(14.0f, 11.0f));
    ImGui::PushFont(fontBold_);
    ImGui::TextColored(ColTextPrimary, "%s", countText.c_str());
    const float countW = ImGui::CalcTextSize(countText.c_str()).x;
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(14.0f + countW + 12.0f, 6.0f));
    RenderViewModeCombo(130.0f);

    const float sortComboW = 196.0f;
    const float scaleGroupW = 228.0f;
    const float rightEdge = width - 14.0f;
    const float sortX = rightEdge - sortComboW;
    const float minLeftSpace = 14.0f + countW + 152.0f;

    if (width >= 700.0f && sortX - scaleGroupW - 74.0f > minLeftSpace) {
        ImGui::SetCursorPos(ImVec2(sortX - scaleGroupW - 72.0f, 12.0f));
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextMuted, u8"Масштаб:");
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(sortX - scaleGroupW - 10.0f, 6.0f));
        auto drawScaleBtn = [&](const char* label, RowScale s, int settingVal, float w) {
            const bool active = (rowScale_ == s);
            ImGui::PushStyleColor(ImGuiCol_Button, active ? ColAccent : ColComboBg);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ColAccentHover : ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(1, 1, 1, 1) : ColTextSecond);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
            ImGui::PushFont(fontSmall_);
            if (ImGui::Button(label, ImVec2(w, 28.0f))) {
                ApplyUnifiedScale(settingVal);
            }
            ImGui::PopFont();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
        };
        drawScaleBtn(u8"Маленький", RowScale::Small, 0, 82.0f);
        ImGui::SameLine(0.0f, 4.0f);
        drawScaleBtn(u8"Средний", RowScale::Medium, 1, 70.0f);
        ImGui::SameLine(0.0f, 4.0f);
        drawScaleBtn(u8"Большой", RowScale::Large, 2, 68.0f);
    }

    ImGui::SetCursorPos(ImVec2(sortX, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ColComboBg);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColComboBg);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 5.0f));
    // QualityDesc ("По качеству") removed completely from UI; fall back safely to TitleAsc.
    const SortMode displayedSortMode = (sortMode_ == SortMode::QualityDesc)
        ? SortMode::TitleAsc
        : sortMode_;

    ImGui::SetNextItemWidth(sortComboW);
    ImGui::PushFont(fontSmall_);
    if (ImGui::BeginCombo("##SortCombo", SortModeLabel(displayedSortMode))) {
        const SortMode modes[] = {
            SortMode::Custom,
            SortMode::TitleAsc,
            SortMode::ArtistAsc,
            SortMode::SizeDesc,
            SortMode::RecentlyAddedDesc,
            SortMode::RecentlyPlayedDesc
        };
        for (SortMode m : modes) {
            const bool sel = (m == displayedSortMode);
            if (ImGui::Selectable(SortModeLabel(m), sel)) {
                sortMode_ = m;
                SortFilteredTracks();
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);

    ImGui::EndChild();
}

void MusicPlayerUI::RenderViewModeCombo(float width) {
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ColComboBg);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ColAccentDim);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColComboBg);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 5.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::SetNextItemWidth(width);

    const bool isCustom = (activeTab_ == ActiveTab::CustomTab);
    const char* currentLabel = ActiveViewLabel(activeTab_);
    if (isCustom) {
        if (customTabViewMode_ == CustomTabViewMode::Artists) currentLabel = u8"Исполнители";
        else if (customTabViewMode_ == CustomTabViewMode::Albums) currentLabel = u8"Альбомы";
        else currentLabel = u8"Треки";
    }

    if (ImGui::BeginCombo("##LeftViewModeCombo", currentLabel)) {
        const struct { const char* label; ActiveTab tab; CustomTabViewMode cm; } items[] = {
            { u8"Треки",       ActiveTab::Tracks,  CustomTabViewMode::Tracks },
            { u8"Исполнители", ActiveTab::Artists, CustomTabViewMode::Artists },
            { u8"Альбомы",     ActiveTab::Albums,  CustomTabViewMode::Albums }
        };
        for (const auto& it : items) {
            const bool sel = isCustom ? (customTabViewMode_ == it.cm) : (activeTab_ == it.tab);
            if (ImGui::Selectable(it.label, sel)) {
                if (isCustom) {
                    customTabViewMode_ = it.cm;
                } else {
                    backStack_.clear();
                    activeTab_ = it.tab;
                }
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(5);
}

void MusicPlayerUI::RenderTracksTab() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    ImGui::BeginChild("##TracksTabInner", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const float availW = ImGui::GetWindowWidth();
    const float availH = ImGui::GetWindowHeight();
    const float summaryH = 28.0f;
    const float tableH = std::max(80.0f, availH - summaryH - 2.0f);

    ImGui::SetCursorPos(ImVec2(8.0f, 2.0f));
    ImGui::BeginChild("##TracksTableScroll", ImVec2(std::max(100.0f, availW - 12.0f), tableH), ImGuiChildFlags_None);

    if (allTracks_.empty()) {
        std::vector<std::string> savedFolders;
        library_.GetMusicFoldersSnapshot(savedFolders);
        const char* msg = library_.IsScanning()
            ? u8"Идёт сканирование выбранной папки..."
            : (savedFolders.empty()
                ? u8"Библиотека пуста. Нажмите «+ Папка» вверху справа или перетащите аудиофайлы."
                : u8"Папка сохранена, но треков в кэше нет. Откройте «Настройки» → «Обновить библиотеку».");
        const ImVec2 sz = ImGui::CalcTextSize(msg);
        ImGui::SetCursorPos(ImVec2(std::max(16.0f, (availW - sz.x) * 0.5f), std::max(40.0f, tableH * 0.38f)));
        ImGui::TextColored(ColTextSecond, "%s", msg);
    } else if (filteredTrackIndices_.empty()) {
        const char* msg = u8"По вашему запросу ничего не найдено.";
        const ImVec2 sz = ImGui::CalcTextSize(msg);
        ImGui::SetCursorPos(ImVec2(std::max(16.0f, (availW - sz.x) * 0.5f), std::max(40.0f, tableH * 0.38f)));
        ImGui::TextColored(ColTextSecond, "%s", msg);
    } else {
        RenderTrackTable("MainTracksTable", filteredTrackIndices_, true, true, sortMode_ == SortMode::Custom);
    }
    ImGui::EndChild();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(
        ImVec2(wp.x, wp.y + availH - summaryH),
        ImVec2(wp.x + availW, wp.y + availH - summaryH),
        ToCol32(ColBorder), 1.0f);

    const std::string summary = TextUtil::FormatSummaryRu(
        filteredTrackIndices_.size(), filteredTotalBytes_, filteredTotalDuration_);
    ImGui::SetCursorPos(ImVec2(14.0f, availH - summaryH + 6.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::TextColored(ColTextMuted, "%s", summary.c_str());
    ImGui::PopFont();

    ImGui::EndChild();
}

void MusicPlayerUI::RenderTrackTable(const char* tableId, const std::vector<size_t>& indices, bool showArtist, bool showAlbum, bool allowCustomReorder) {
    // Unified 3-step row scale ladder (42px / 54px / 68px) with crisp 400px covers
    float rowH = 54.0f;
    float coverSz = 44.0f;
    if (rowScale_ == RowScale::Small) { rowH = 42.0f; coverSz = 34.0f; }
    else if (rowScale_ == RowScale::Large) { rowH = 68.0f; coverSz = 56.0f; }

    int numCols = 4; // Title, Quality, Size, Time
    if (showArtist) ++numCols;
    if (showAlbum) ++numCols;

    constexpr ImGuiTableFlags flags =
        ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg |
        ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_SizingStretchProp |
        ImGuiTableFlags_ScrollY;

    if (!ImGui::BeginTable(tableId, numCols, flags)) return;

    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(u8"Название", ImGuiTableColumnFlags_WidthStretch, 2.2f);
    if (showArtist) ImGui::TableSetupColumn(u8"Исполнитель", ImGuiTableColumnFlags_WidthStretch, 1.3f);
    if (showAlbum)  ImGui::TableSetupColumn(u8"Альбом", ImGuiTableColumnFlags_WidthStretch, 1.6f);
    ImGui::TableSetupColumn(u8"Качество", ImGuiTableColumnFlags_WidthFixed, 92.0f);
    ImGui::TableSetupColumn(u8"Размер", ImGuiTableColumnFlags_WidthFixed, 76.0f);
    ImGui::TableSetupColumn(u8"Время", ImGuiTableColumnFlags_WidthFixed, 56.0f);

    ImGui::PushFont(fontSmall_);
    ImGui::PushStyleColor(ImGuiCol_Text, ColTextMuted);
    ImGui::TableHeadersRow();
    ImGui::PopStyleColor();
    ImGui::PopFont();

    std::string pendingMoveDragged;
    std::string pendingMoveTarget;
    bool pendingMoveAfter = false;

    std::vector<size_t> cleanIndicesStorage;
    const std::vector<size_t>* activeIndices = &indices;
    for (size_t idx : indices) {
        if (idx >= allTracks_.size() || !IsDisplayableTrack(allTracks_[idx])) {
            cleanIndicesStorage.reserve(indices.size());
            for (size_t v : indices) {
                if (v < allTracks_.size() && IsDisplayableTrack(allTracks_[v])) {
                    cleanIndicesStorage.push_back(v);
                }
            }
            activeIndices = &cleanIndicesStorage;
            break;
        }
    }
    if (activeIndices->empty()) {
        ImGui::EndTable();
        return;
    }

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(activeIndices->size()), rowH);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const size_t trackIdx = (*activeIndices)[static_cast<size_t>(row)];
            const TrackItem& track = allTracks_[trackIdx];
            const bool isCurrent = (playSource_ == PlaySource::MainList && !currentPlayingPath_.empty() && track.filePath == currentPlayingPath_);

            ImGui::TableNextRow(ImGuiTableRowFlags_None, rowH);
            if (isCurrent) {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ToCol32(ColAccentDim));
            }

            ImGui::PushID(static_cast<int>(trackIdx));

            ImGui::TableSetColumnIndex(0);
            const ImVec2 cellStart = ImGui::GetCursorScreenPos();
            const float cellW = ImGui::GetContentRegionAvail().x;
            ImDrawList* rowDl = ImGui::GetWindowDrawList();

            bool openContext = false;
            ImGui::Selectable("##RowSel", isCurrent,
                ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                ImVec2(0.0f, rowH));

            const ImVec2 selMin = ImGui::GetItemRectMin();
            const ImVec2 selMax = ImGui::GetItemRectMax();

            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                PlayTrackByIndex(trackIdx, &indices);
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                openContext = true;
            }

            // Drag source works both for Queue drops and Custom Sort reordering (no preview tooltip)
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                ImGui::SetDragDropPayload("TRACK_PATH", track.filePath.c_str(), track.filePath.size() + 1);
                ImGui::EndDragDropSource();
            }

            // Custom sort row Drag & Drop target (only active in "Своя сортировка" mode)
            if (allowCustomReorder && ImGui::BeginDragDropTarget()) {
                const bool insertAfter = (ImGui::GetIO().MousePos.y > (selMin.y + selMax.y) * 0.5f);
                ImDrawList* fdl = ImGui::GetForegroundDrawList();
                const float lineY = insertAfter ? selMax.y : selMin.y;
                fdl->AddLine(
                    ImVec2(selMin.x, lineY),
                    ImVec2(selMin.x + ImGui::GetWindowWidth(), lineY),
                    ToCol32(ColAccent), 2.5f);

                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
                    pendingMoveDragged = static_cast<const char*>(payload->Data);
                    pendingMoveTarget = track.filePath;
                    pendingMoveAfter = insertAfter;
                }
                ImGui::EndDragDropTarget();
            }

            // Draw cover & text directly via ImDrawList with zero manual SetCursorPosY shifts inside ImGuiListClipper
            const float rowTopY = std::floor(cellStart.y);
            const float covX = std::floor(cellStart.x + 4.0f);
            const float covY = std::floor(rowTopY + (rowH - coverSz) * 0.5f);
            const float cSz = std::floor(coverSz);
            const ImVec2 cMin(covX, covY);
            const ImVec2 cMax(covX + cSz, covY + cSz);
            if (ID3D11ShaderResourceView* covSrv = textures_.GetOrRequest(track.coverPath)) {
                if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
                    rowDl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
                    rowDl->AddImageRounded(SrvToImTex(covSrv), cMin, cMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, 5.0f);
                    rowDl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
                } else {
                    rowDl->AddImageRounded(SrvToImTex(covSrv), cMin, cMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, 5.0f);
                }
            } else {
                rowDl->AddRectFilled(cMin, cMax, ToCol32(ColBgCard), 5.0f);
                rowDl->AddRect(cMin, cMax, ToCol32(ColBorder), 5.0f, 0, 1.0f);
                DrawIconNote(rowDl, ImVec2(cMin.x + cSz * 0.5f, cMin.y + cSz * 0.5f), cSz * 0.56f, ToCol32(ColTextMuted));
            }

            const float titleFontSz = 16.5f;
            const float bodyFontSz = 15.5f;
            const float smallFontSz = fontSmall_ ? fontSmall_->FontSize : 12.5f;
            const float titleY = std::floor(rowTopY + (rowH - titleFontSz) * 0.5f);
            const float bodyY = std::floor(rowTopY + (rowH - bodyFontSz) * 0.5f);
            const float smallY = std::floor(rowTopY + (rowH - smallFontSz) * 0.5f);
            const float textX = std::floor(cellStart.x + coverSz + 14.0f);
            DrawTruncatedTextAt(rowDl, fontBody_, titleFontSz, ImVec2(textX, titleY),
                std::max(24.0f, cellW - coverSz - 20.0f),
                ToCol32(isCurrent ? ColAccentHover : (track.isSkipped ? ColTextMuted : ColTextPrimary)),
                track.title.c_str());

            int col = 1;
            if (showArtist) {
                ImGui::TableSetColumnIndex(col++);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float cellMaxW = std::max(24.0f, ImGui::GetContentRegionAvail().x - 6.0f);
                DrawTruncatedTextAt(rowDl, fontBody_, bodyFontSz, ImVec2(std::floor(p.x), bodyY),
                    cellMaxW, ToCol32(ColTextSecond), track.artist.c_str());
            }

            if (showAlbum) {
                ImGui::TableSetColumnIndex(col++);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float cellMaxW = std::max(24.0f, ImGui::GetContentRegionAvail().x - 6.0f);
                DrawTruncatedTextAt(rowDl, fontBody_, bodyFontSz, ImVec2(std::floor(p.x), bodyY),
                    cellMaxW, ToCol32(ColTextSecond), track.album.c_str());
            }

            ImGui::TableSetColumnIndex(col++);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float cellMaxW = std::max(20.0f, ImGui::GetContentRegionAvail().x - 4.0f);
                DrawTruncatedTextAt(rowDl, fontSmall_ ? fontSmall_ : fontBody_, smallFontSz,
                    ImVec2(std::floor(p.x), smallY), cellMaxW, ToCol32(ColTextSecond), track.qualityText.c_str());
            }

            ImGui::TableSetColumnIndex(col++);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float cellMaxW = std::max(20.0f, ImGui::GetContentRegionAvail().x - 4.0f);
                DrawTruncatedTextAt(rowDl, fontSmall_ ? fontSmall_ : fontBody_, smallFontSz,
                    ImVec2(std::floor(p.x), smallY), cellMaxW, ToCol32(ColTextSecond), track.sizeText.c_str());
            }

            ImGui::TableSetColumnIndex(col++);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float cellMaxW = std::max(20.0f, ImGui::GetContentRegionAvail().x - 4.0f);
                DrawTruncatedTextAt(rowDl, fontSmall_ ? fontSmall_ : fontBody_, smallFontSz,
                    ImVec2(std::floor(p.x), smallY), cellMaxW, ToCol32(ColTextSecond), track.durationText.c_str());
            }

            if (openContext) {
                ImGui::OpenPopup("TrackContextMenu");
            }
            const uint64_t verBeforeCtx = libraryVersion_;
            RenderTrackContextMenu(track, indices, trackIdx);
            ImGui::PopID();
            if (libraryVersion_ != verBeforeCtx) {
                ImGui::EndTable();
                return;
            }
        }
    }
    ImGui::EndTable();

    if (!pendingMoveDragged.empty() && !pendingMoveTarget.empty() && pendingMoveDragged != pendingMoveTarget) {
        std::vector<std::string> visibleOrder;
        visibleOrder.reserve(indices.size());
        for (size_t idx : indices) {
            if (idx < allTracks_.size()) {
                visibleOrder.push_back(allTracks_[idx].filePath);
            }
        }
        library_.ReorderTrackCustom(pendingMoveDragged, pendingMoveTarget, pendingMoveAfter, visibleOrder);
    }
}

void MusicPlayerUI::RenderTrackContextMenu(const TrackItem& track, const std::vector<size_t>& contextList, size_t trackIndex) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginPopup("TrackContextMenu")) {
        if (ImGui::MenuItem(u8"Слушать")) {
            PlayTrackByIndex(trackIndex, &contextList);
        }
        ImGui::Separator();
        {
            const std::vector<std::string> splitArtists = TextUtil::SplitArtists(track.artist);
            if (splitArtists.size() > 1) {
                if (ImGui::BeginMenu(u8"Перейти к исполнителю")) {
                    for (const auto& aName : splitArtists) {
                        if (ImGui::MenuItem(aName.c_str())) {
                            NavigateToArtist(aName);
                        }
                    }
                    ImGui::EndMenu();
                }
            } else {
                const std::string target = !splitArtists.empty() ? splitArtists.front() : track.artist;
                if (ImGui::MenuItem(u8"Перейти на страницу исполнителя")) {
                    NavigateToArtist(target);
                }
            }
        }
        if (ImGui::MenuItem(u8"Перейти к альбому")) {
            NavigateToAlbum(track.album, track.artist);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(u8"Добавить трек в плейлист")) {
            EnqueueTrack(track.filePath);
        }
        if (ImGui::MenuItem(u8"Добавить альбом в плейлист")) {
            EnqueueAlbum(track.albumLower, track.artistLower);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(u8"Добавить трек в „Слушать позже“")) {
            library_.AddTrackToListenLater(track.filePath);
        }
        if (ImGui::MenuItem(u8"Добавить альбом в „Слушать позже“")) {
            SavedAlbumRef ref;
            ref.titleLower = track.albumLower;
            ref.artistLower = track.artistLower;
            ref.title = track.album;
            ref.artist = track.artist;
            library_.AddAlbumToListenLater(ref);
        }
        bool hasCustomTab = false;
        for (const auto& t : tabs_) {
            if (t.kind == "custom") { hasCustomTab = true; break; }
        }
        if (hasCustomTab && ImGui::BeginMenu(u8"Добавить в вкладку")) {
            for (const auto& t : tabs_) {
                if (t.kind != "custom") continue;
                if (ImGui::MenuItem(t.title.c_str())) {
                    library_.AddTrackToCustomTab(t.id, track.filePath);
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(u8"Редактор тегов / Поставить обложку...")) {
            tagEditor_.Open(track);
        }
        if (ImGui::MenuItem(u8"Добавить свои теги...")) {
            customTagsModalTrackPath_ = track.filePath;
            customTagsModalTrackTitle_ = track.title;
            customTagsModalBuffer_ = track.customTags;
            openCustomTagsModalRequested_ = true;
            focusCustomTagsInput_ = true;
        }
        if (ImGui::MenuItem(u8"Показать файл в папке")) {
            RevealInExplorer(track.filePath);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ColDanger);
        if (ImGui::MenuItem(u8"Удалить файл")) {
            deleteFileModalIsAlbum_ = false;
            deleteFileModalPaths_.clear();
            deleteFileModalPaths_.push_back(track.filePath);
            deleteFileModalArtistLower_.clear();
            deleteFileModalAlbumLower_.clear();
            const std::filesystem::path fp = std::filesystem::path(TextUtil::Utf8ToWide(track.filePath));
            deleteFileModalTitle_ = TextUtil::WideToUtf8(fp.filename().wstring());
            if (deleteFileModalTitle_.empty()) deleteFileModalTitle_ = track.title;
            openDeleteFileModalRequested_ = true;
        }
        ImGui::PopStyleColor();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void MusicPlayerUI::RenderAlbumCardGrid(const char* id, const std::vector<AlbumItem>& albums, float cardWidth) {
    const float availW = ImGui::GetContentRegionAvail().x;
    const float gap = 16.0f;
    const float minW = std::max(210.0f, cardWidth);
    const int cols = std::max(1, static_cast<int>((availW + gap) / (minW + gap)));
    const float actualCardW = (availW - gap * (cols - 1)) / static_cast<float>(cols);
    const float coverSz = actualCardW - 16.0f;
    const float cardH = coverSz + 76.0f;
    const int numRows = (static_cast<int>(albums.size()) + cols - 1) / cols;

    constexpr ImVec4 ColArtistMeta = ImVec4(0.612f, 0.639f, 0.686f, 1.00f); // #9CA3AF

    ImGui::PushID(id);
    ImGuiListClipper clipper;
    clipper.Begin(numRows, cardH + gap);
    while (clipper.Step()) {
        for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            const float rowY = ImGui::GetCursorPosY();
            for (int c = 0; c < cols; ++c) {
                const size_t idx = static_cast<size_t>(r * cols + c);
                if (idx >= albums.size()) break;
                const AlbumItem& album = albums[idx];

                const float cardX = c * (actualCardW + gap);
                ImGui::SetCursorPos(ImVec2(cardX, rowY));
                ImGui::PushID(static_cast<int>(idx));

                const ImVec2 cardMin = ImGui::GetCursorScreenPos();
                const ImVec2 cardMax(cardMin.x + actualCardW, cardMin.y + cardH);
                char dndBtnId[48];
                std::snprintf(dndBtnId, sizeof(dndBtnId), "##album_dnd_%zu", idx);
                ImGui::InvisibleButton(dndBtnId, ImVec2(actualCardW, cardH));
                const bool hovered = ImGui::IsItemHovered();
                const bool clicked = hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                                     !ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f);

                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                    std::vector<uint32_t> payloadWords;
                    payloadWords.push_back(0);
                    for (size_t ti = 0; ti < allTracks_.size(); ++ti) {
                        if (allTracks_[ti].albumLower == album.titleLower && allTracks_[ti].artistLower == album.artistLower) {
                            payloadWords.push_back(static_cast<uint32_t>(ti));
                        }
                    }
                    payloadWords[0] = static_cast<uint32_t>(payloadWords.size() - 1);
                    ImGui::SetDragDropPayload("DND_ALBUM_TRACKS", payloadWords.data(), payloadWords.size() * sizeof(uint32_t));
                    // Floating visual drag preview card (mini cover + title + track count)
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
                    RenderCoverBox(album.coverPath, 44.0f, 6.0f, "##AlbDragCov");
                    ImGui::SameLine(0.0f, 10.0f);
                    ImGui::BeginGroup();
                    ImGui::PushFont(fontBold_);
                    ImGui::TextColored(ColTextPrimary, "%s", album.title.c_str());
                    ImGui::PopFont();
                    ImGui::PushFont(fontSmall_);
                    ImGui::TextColored(ColTextSecond, "%s", album.artist.c_str());
                    const std::string trackCntLabel = TextUtil::FormatTrackCountRu(static_cast<size_t>(album.trackCount));
                    ImGui::TextColored(ColAccentHover, u8"%s — в плейлист", trackCntLabel.c_str());
                    ImGui::PopFont();
                    ImGui::EndGroup();
                    ImGui::PopStyleVar();
                    ImGui::EndDragDropSource();
                }

                if (ImGui::BeginPopupContextItem("##AlbumCardCtx")) {
                    if (ImGui::MenuItem(u8"Слушать альбом")) {
                        PlayAlbumImmediately(album.titleLower, album.artistLower);
                    }
                    if (ImGui::MenuItem(u8"Добавить альбом в плейлист")) {
                        EnqueueAlbum(album.titleLower, album.artistLower);
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(u8"Добавить альбом в „Слушать позже“")) {
                        SavedAlbumRef ref;
                        ref.titleLower = album.titleLower;
                        ref.artistLower = album.artistLower;
                        ref.title = album.title;
                        ref.artist = album.artist;
                        library_.AddAlbumToListenLater(ref);
                    }
                    bool hasCustomTab = false;
                    for (const auto& t : tabs_) {
                        if (t.kind == "custom") { hasCustomTab = true; break; }
                    }
                    if (hasCustomTab && ImGui::BeginMenu(u8"Добавить в вкладку")) {
                        for (const auto& t : tabs_) {
                            if (t.kind != "custom") continue;
                            if (ImGui::MenuItem(t.title.c_str())) {
                                SavedAlbumRef ref;
                                ref.titleLower = album.titleLower;
                                ref.artistLower = album.artistLower;
                                ref.title = album.title;
                                ref.artist = album.artist;
                                library_.AddAlbumToCustomTab(t.id, ref);
                            }
                        }
                        ImGui::EndMenu();
                    }
                    ImGui::Separator();
                    ImGui::PushStyleColor(ImGuiCol_Text, ColDanger);
                    if (ImGui::MenuItem(u8"Удалить файлы альбома")) {
                        deleteFileModalIsAlbum_ = true;
                        deleteFileModalPaths_.clear();
                        for (const auto& t : allTracks_) {
                            if (t.albumLower == album.titleLower && t.artistLower == album.artistLower) {
                                deleteFileModalPaths_.push_back(t.filePath);
                            }
                        }
                        deleteFileModalArtistLower_ = album.artistLower;
                        deleteFileModalAlbumLower_ = album.titleLower;
                        deleteFileModalTitle_ = album.title;
                        openDeleteFileModalRequested_ = true;
                    }
                    ImGui::PopStyleColor();
                    ImGui::EndPopup();
                }

                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(cardMin, cardMax, ToCol32(hovered ? ColBgCardHover : ColBgCard), 10.0f);
                dl->AddRect(cardMin, cardMax, ToCol32(hovered ? ColAccent : ColBorder), 10.0f, 0, hovered ? 1.5f : 1.0f);

                ImGui::SetCursorScreenPos(ImVec2(std::floor(cardMin.x + 8.0f), std::floor(cardMin.y + 8.0f)));
                RenderCoverBox(album.coverPath, coverSz, 8.0f, "##acov");

                ImGui::SetCursorScreenPos(ImVec2(std::floor(cardMin.x + 10.0f), std::floor(cardMin.y + coverSz + 15.0f)));
                DrawTruncatedText(album.title.c_str(), actualCardW - 20.0f, ToCol32(ColTextPrimary), fontBold_, 16.0f);

                ImGui::SetCursorScreenPos(ImVec2(std::floor(cardMin.x + 10.0f), std::floor(cardMin.y + coverSz + 36.0f)));
                DrawTruncatedText(album.artist.c_str(), actualCardW - 20.0f, ToCol32(ColArtistMeta), fontSmall_, 14.0f);

                const std::string metaLine = (album.year > 0)
                    ? (std::to_string(album.year) + u8" • " + TextUtil::FormatTrackCountRu(static_cast<size_t>(album.trackCount)))
                    : TextUtil::FormatTrackCountRu(static_cast<size_t>(album.trackCount));
                ImGui::SetCursorScreenPos(ImVec2(cardMin.x + 10.0f, cardMin.y + coverSz + 53.0f));
                DrawTruncatedText(metaLine.c_str(), actualCardW - 20.0f, ToCol32(ColTextMuted), fontSmall_, 12.5f);

                if (clicked) {
                    NavigateToAlbum(album.title, album.artist);
                }

                ImGui::PopID();
            }
            ImGui::SetCursorPosY(rowY + cardH + gap);
        }
    }
    ImGui::PopID();
}

void MusicPlayerUI::RenderArtistCardGrid(const char* id, const std::vector<ArtistSummaryItem>& artists, float cardWidth) {
    const float availW = ImGui::GetContentRegionAvail().x;
    const float gap = 14.0f;
    const int cols = std::max(1, static_cast<int>((availW + gap) / (cardWidth + gap)));
    const float actualCardW = (availW - gap * (cols - 1)) / static_cast<float>(cols);
    const float infoH = 54.0f;
    const float cardH = actualCardW + infoH;
    const int numRows = (static_cast<int>(artists.size()) + cols - 1) / cols;

    ImGui::PushID(id);
    ImGuiListClipper clipper;
    clipper.Begin(numRows, cardH + gap);
    while (clipper.Step()) {
        for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            const float rowY = ImGui::GetCursorPosY();
            for (int c = 0; c < cols; ++c) {
                const size_t idx = static_cast<size_t>(r * cols + c);
                if (idx >= artists.size()) break;
                const ArtistSummaryItem& artist = artists[idx];

                const float cardX = c * (actualCardW + gap);
                ImGui::SetCursorPos(ImVec2(cardX, rowY));
                ImGui::PushID(static_cast<int>(idx));

                const ImVec2 cardMin = ImGui::GetCursorScreenPos();
                const ImVec2 cardMax(cardMin.x + actualCardW, cardMin.y + cardH);
                ImGui::InvisibleButton("##ArtistCard", ImVec2(actualCardW, cardH));
                const bool hovered = ImGui::IsItemHovered();
                const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
                if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    ArtistDragPayload payload{};
                    std::snprintf(payload.artistLower, sizeof(payload.artistLower), "%s", artist.nameLower.c_str());
                    ImGui::SetDragDropPayload("ARTIST_KEY", &payload, sizeof(payload));
                    ImGui::EndDragDropSource();
                }

                ImDrawList* dl = ImGui::GetWindowDrawList();
                const std::string onlinePhoto = artistPhotos_.GetOrRequestPhotoPath(artist.name);

                // Top square photo: strictly online artist photo, NEVER album cover fallback
                ImGui::SetCursorScreenPos(cardMin);
                ID3D11ShaderResourceView* artistTex = !onlinePhoto.empty() ? textures_.GetOrRequest(onlinePhoto) : nullptr;
                if (artistTex) {
                    if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
                        dl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
                        dl->AddImageRounded(SrvToImTex(artistTex), cardMin, ImVec2(cardMin.x + actualCardW, cardMin.y + actualCardW),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10.0f, ImDrawFlags_RoundCornersTop);
                        dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
                    } else {
                        dl->AddImageRounded(SrvToImTex(artistTex), cardMin, ImVec2(cardMin.x + actualCardW, cardMin.y + actualCardW),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10.0f, ImDrawFlags_RoundCornersTop);
                    }
                } else {
                    const ImVec2 photoMax(cardMin.x + actualCardW, cardMin.y + actualCardW);
                    dl->AddRectFilled(cardMin, photoMax, IM_COL32(28, 38, 54, 255), 10.0f, ImDrawFlags_RoundCornersTop);
                    const float scx = (cardMin.x + photoMax.x) * 0.5f;
                    const float scy = (cardMin.y + photoMax.y) * 0.44f;
                    const float headR = std::max(14.0f, actualCardW * 0.145f);
                    dl->AddCircleFilled(ImVec2(scx, scy - headR * 0.35f), headR, IM_COL32(84, 102, 128, 220), 28);
                    dl->PushClipRect(cardMin, photoMax, true);
                    dl->AddCircleFilled(ImVec2(scx, scy + headR * 2.55f), headR * 1.95f, IM_COL32(84, 102, 128, 220), 32);
                    dl->PopClipRect();
                }
                ImGui::Dummy(ImVec2(actualCardW, actualCardW));

                // Bottom info strip (#151C24, 54px height, bottom corners rounded 10px)
                const ImVec2 infoMin(cardMin.x, cardMin.y + actualCardW);
                dl->AddRectFilled(
                    infoMin, cardMax,
                    hovered ? IM_COL32(28, 37, 49, 255) : IM_COL32(21, 28, 36, 255),
                    10.0f, ImDrawFlags_RoundCornersBottom);

                // Crisp 1px card border (accent on hover)
                dl->AddRect(cardMin, cardMax, ToCol32(hovered ? ColAccent : ColBorder), 10.0f, 0, hovered ? 1.5f : 1.0f);

                const float textMaxW = std::max(40.0f, actualCardW - 22.0f);
                ImGui::SetCursorScreenPos(ImVec2(infoMin.x + 11.0f, infoMin.y + 9.0f));
                DrawTruncatedText(artist.name.c_str(), textMaxW, ToCol32(ColTextPrimary), fontBold_, 15.0f);

                ImGui::SetCursorScreenPos(ImVec2(infoMin.x + 11.0f, infoMin.y + 30.0f));
                DrawTruncatedText(artist.subtitleText.c_str(), textMaxW, IM_COL32(142, 155, 174, 255), fontSmall_, 12.5f);

                if (clicked) {
                    NavigateToArtist(artist.name);
                }

                ImGui::PopID();
            }
            ImGui::SetCursorPosY(rowY + cardH + gap);
        }
    }
    ImGui::PopID();
}

void MusicPlayerUI::RenderArtistsTab() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 8.0f));
    ImGui::BeginChild("##ArtistsTabInner", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const float availW = ImGui::GetWindowWidth();
    const float availH = ImGui::GetWindowHeight();
    ImGui::SetCursorPos(ImVec2(14.0f, 8.0f));
    if (cachedVisibleArtists_.empty()) {
        ImGui::TextColored(ColTextSecond, u8"Исполнители пока не найдены.");
    } else {
        ImGui::BeginChild("##ArtistsGridScroll",
            ImVec2(std::max(100.0f, availW - 24.0f), std::max(80.0f, availH - 14.0f)),
            ImGuiChildFlags_None);
        RenderArtistCardGrid("ArtistsGrid", cachedVisibleArtists_, 215.0f);
        ImGui::EndChild();
    }
    ImGui::EndChild();
}

void MusicPlayerUI::RenderAlbumsTab() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 8.0f));
    ImGui::BeginChild("##AlbumsTabInner", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const float availW = ImGui::GetWindowWidth();
    const float availH = ImGui::GetWindowHeight();
    ImGui::SetCursorPos(ImVec2(14.0f, 8.0f));
    if (cachedVisibleAlbums_.empty()) {
        ImGui::TextColored(ColTextSecond, u8"Альбомы пока не найдены.");
    } else {
        ImGui::BeginChild("##AlbumGridScroll",
            ImVec2(std::max(100.0f, availW - 24.0f), std::max(80.0f, availH - 14.0f)),
            ImGuiChildFlags_None);
        RenderAlbumCardGrid("AlbumsGrid", cachedVisibleAlbums_, 210.0f);
        ImGui::EndChild();
    }
    ImGui::EndChild();
}

void MusicPlayerUI::RenderAlbumDetailTab() {
    const AlbumItem* meta = nullptr;
    for (const auto& a : allAlbums_) {
        if (a.titleLower == activeAlbumTitleLower_ && a.artistLower == activeAlbumArtistLower_) {
            meta = &a;
            break;
        }
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##AlbumDetailInner", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    const float padX = 20.0f;
    const float padY = 16.0f;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float availH = ImGui::GetContentRegionAvail().y;
    const float innerW = std::max(320.0f, availW - padX * 2.0f);

    const std::string title = meta ? meta->title : activeAlbumDisplayTitle_;
    const std::string artist = meta ? meta->artist : activeAlbumDisplayArtist_;
    const std::string cover = meta ? meta->coverPath : std::string{};
    const int year = meta ? meta->year : 0;
    const std::string albumKey = activeAlbumArtistLower_ + "\n" + activeAlbumTitleLower_;

    double totalAlbumSec = 0.0;
    for (size_t idx : detailTrackIndices_) {
        if (idx < allTracks_.size()) totalAlbumSec += allTracks_[idx].durationSeconds;
    }

    // Atmospheric header card with blurred album cover + dark veil + 156x156 cover
    const float bannerH = 196.0f;
    ImGui::SetCursorPos(ImVec2(padX, padY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgBanner);
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(IM_COL32(255, 255, 255, 28)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
    ImGui::BeginChild("##AlbumDetailBanner", ImVec2(innerW, bannerH), ImGuiChildFlags_Border,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImDrawList* bdl = ImGui::GetWindowDrawList();
    const ImVec2 bPos = ImGui::GetWindowPos();

    // Constant dark album detail banner (#141B24) — no album-color recoloring anywhere.
    const ImVec2 bMax(bPos.x + innerW, bPos.y + bannerH);
    bdl->AddRectFilled(bPos, bMax, IM_COL32(20, 27, 36, 255), 12.0f);
    bdl->AddRect(bPos, bMax, IM_COL32(36, 46, 61, 255), 12.0f, 0, 1.0f);

    const float coverSz = 156.0f;
    const ImVec2 covPos(bPos.x + 20.0f, bPos.y + 20.0f);
    // Soft drop shadow behind 156x156 album cover
    bdl->AddRectFilled(ImVec2(covPos.x + 2.0f, covPos.y + 6.0f), ImVec2(covPos.x + coverSz + 2.0f, covPos.y + coverSz + 6.0f), IM_COL32(0, 0, 0, 110), 10.0f);
    ImGui::SetCursorPos(ImVec2(20.0f, 20.0f));
    RenderCoverBox(cover, coverSz, 10.0f, "##DetailAlbumCover");
    bdl->AddRect(covPos, ImVec2(covPos.x + coverSz, covPos.y + coverSz), IM_COL32(255, 255, 255, 35), 10.0f, 0, 1.0f);

    const float infoX = 20.0f + coverSz + 24.0f;
    const float maxInfoW = std::max(140.0f, innerW - infoX - 160.0f);

    // Album Title
    ImGui::SetCursorPos(ImVec2(infoX, 26.0f));
    DrawTruncatedText(title.c_str(), maxInfoW, ToCol32(ColTextPrimary), fontHeader_, 26.0f);

    // Clickable Artist Name + stats line
    ImGui::SetCursorPos(ImVec2(infoX, 62.0f));
    const ImVec2 artPos = ImGui::GetCursorScreenPos();
    const float artBtnW = std::min(maxInfoW, fontBold_->CalcTextSizeA(15.0f, 1000.0f, 0.0f, artist.c_str()).x + 6.0f);
    if (ImGui::InvisibleButton("##DetailAlbumArtistBtn", ImVec2(std::max(40.0f, artBtnW), 20.0f))) {
        NavigateToArtist(artist);
    }
    const bool artHov = ImGui::IsItemHovered();
    if (artHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetCursorScreenPos(artPos);
    DrawTruncatedText(artist.c_str(), maxInfoW, ToCol32(artHov ? ColAccentHover : ColTextSecond), fontBold_, 15.0f);

    std::string metaLine = TextUtil::FormatTrackCountRu(detailTrackIndices_.size()) + u8" • " + TextUtil::FormatLongDurationRu(totalAlbumSec);
    if (year > 0) metaLine = std::to_string(year) + u8" • " + metaLine;
    ImGui::SetCursorPos(ImVec2(infoX, 88.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::TextColored(ColTextMuted, "%s", metaLine.c_str());
    ImGui::PopFont();

    // Modern 1:1 action buttons (screenshot 2): Play Album | Listen Later toggle | Rate Album (vector star)
    const bool isInListenLater = std::any_of(listenLaterAlbums_.begin(), listenLaterAlbums_.end(),
        [&](const SavedAlbumRef& r) {
            return r.titleLower == activeAlbumTitleLower_ && r.artistLower == activeAlbumArtistLower_;
        });
    const int manualAlbumRating = library_.GetAlbumRating(activeAlbumArtistLower_, activeAlbumTitleLower_);
    const double autoAlbumAvg = (manualAlbumRating <= 0)
        ? library_.ComputeAlbumAutoRating(activeAlbumArtistLower_, activeAlbumTitleLower_)
        : 0.0;
    const int albumRating = manualAlbumRating;

    // 1. Blue "Слушать альбом" (triangle icon is vector-drawn via AddTriangleFilled)
    float btnX = infoX;
    const float playBtnW = 166.0f;
    ImGui::SetCursorPos(ImVec2(btnX, 126.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushFont(fontBold_);
    if (ImGui::Button(u8"    Слушать альбом", ImVec2(playBtnW, 34.0f))) {
        PlayAlbumImmediately(activeAlbumTitleLower_, activeAlbumArtistLower_);
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    bdl->AddTriangleFilled(
        ImVec2(bPos.x + btnX + 16.0f, bPos.y + 137.0f),
        ImVec2(bPos.x + btnX + 24.0f, bPos.y + 143.0f),
        ImVec2(bPos.x + btnX + 16.0f, bPos.y + 149.0f),
        IM_COL32_WHITE);
    btnX += playBtnW + 10.0f;

    // 2. Toggle "В «Слушать позже»" / "Убрать из «Слушать позже»" with vector checkmark
    const char* llLabel = isInListenLater ? u8"     Убрать из «Слушать позже»" : u8"В «Слушать позже»";
    ImGui::PushFont(fontSmall_);
    const float llBtnW = ImGui::CalcTextSize(llLabel).x + 26.0f;
    ImGui::PopFont();
    ImGui::SetCursorPos(ImVec2(btnX, 126.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, isInListenLater ? ColBgCard : ColSkipOffBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, isInListenLater ? ColBgCardHover : ColSkipOffHov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleColor(ImGuiCol_Text, ColTextPrimary);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushFont(fontSmall_);
    if (ImGui::Button(llLabel, ImVec2(llBtnW, 34.0f))) {
        if (isInListenLater) {
            library_.RemoveAlbumFromListenLater(activeAlbumTitleLower_, activeAlbumArtistLower_);
        } else {
            SavedAlbumRef ref;
            ref.titleLower = activeAlbumTitleLower_;
            ref.artistLower = activeAlbumArtistLower_;
            ref.title = title;
            ref.artist = artist;
            library_.AddAlbumToListenLater(ref);
        }
    }
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    if (isInListenLater) {
        DrawIconCheck(bdl, ImVec2(bPos.x + btnX + 18.0f, bPos.y + 143.0f), 8.2f, ToCol32(ColTextSecond));
    }
    btnX += llBtnW + 10.0f;

    // 3. "Оценить альбом" / "Оценка: 9" with crisp vector star (no star glyph in text)
    char rateLabel[64];
    if (albumRating > 0) {
        std::snprintf(rateLabel, sizeof(rateLabel), u8"     Оценка: %d", albumRating);
    } else if (autoAlbumAvg > 0.0) {
        std::snprintf(rateLabel, sizeof(rateLabel), u8"     Средняя: %.1f", autoAlbumAvg);
    } else {
        std::snprintf(rateLabel, sizeof(rateLabel), u8"     Оценить альбом");
    }
    ImGui::PushFont(fontSmall_);
    const float rateBtnW = ImGui::CalcTextSize(rateLabel).x + 26.0f;
    ImGui::PopFont();
    ImVec4 rBg = ColSkipOffBg, rHov = ColSkipOffHov, rBrd = ColBorderSoft, rTxt = ColTextPrimary;
    if (albumRating > 0) {
        GetRatingButtonColors(albumRating, true, rBg, rHov, rBrd, rTxt);
    }
    ImGui::SetCursorPos(ImVec2(btnX, 126.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, rBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rHov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, rHov);
    ImGui::PushStyleColor(ImGuiCol_Border, rBrd);
    ImGui::PushStyleColor(ImGuiCol_Text, rTxt);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushFont(fontSmall_);
    if (ImGui::Button(rateLabel, ImVec2(rateBtnW, 34.0f))) {
        OpenAlbumRatingPopup(activeAlbumArtistLower_, activeAlbumTitleLower_);
    }
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    DrawIconStar(bdl, ImVec2(bPos.x + btnX + 16.0f, bPos.y + 143.0f), 6.0f, ToCol32(rTxt), albumRating > 0);

    // Top-right sleek Back button reflecting the actual origin section
    const std::string backLabel = GetAlbumBackButtonLabel();
    ImGui::PushFont(fontSmall_);
    const float backW = std::max(150.0f, ImGui::CalcTextSize(backLabel.c_str()).x + 28.0f);
    const float backX = innerW - backW - 20.0f;
    ImGui::SetCursorPos(ImVec2(backX, 20.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::Button(backLabel.c_str(), ImVec2(backW, 30.0f))) {
        NavigateBack();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);
        ImGui::PopFont();
        ImGui::EndChild();
        ImGui::EndChild();
        return;
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    ImGui::PopFont();

    ImGui::EndChild();

    // Subtle divider line below header
    const float divY = padY + bannerH + 14.0f;
    ImDrawList* pdl = ImGui::GetWindowDrawList();
    const ImVec2 pWin = ImGui::GetWindowPos();
    pdl->AddLine(
        ImVec2(pWin.x + padX, pWin.y + divY),
        ImVec2(pWin.x + padX + innerW, pWin.y + divY),
        ToCol32(ColBorder), 1.0f);

    // Clean airy tracklist (40px row height, #1A222D hover, Skip + Time + Rating Star)
    const float listY = divY + 12.0f;
    const float listH = std::max(100.0f, availH - listY - 12.0f);
    ImGui::SetCursorPos(ImVec2(padX, listY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
    ImGui::BeginChild("##AlbumDetailTracksList", ImVec2(innerW, listH), ImGuiChildFlags_None);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImDrawList* tdl = ImGui::GetWindowDrawList();
    int rememberedIdx = -1;
    auto rIt = lastSelectedAlbumTrackByKey_.find(albumKey);
    if (rIt != lastSelectedAlbumTrackByKey_.end() &&
        rIt->second >= 0 &&
        rIt->second < static_cast<int>(detailTrackIndices_.size())) {
        rememberedIdx = rIt->second;
    }

    constexpr float kRowH = 42.0f;
    constexpr ImVec4 ColRowHover = ImVec4(0.102f, 0.133f, 0.176f, 1.00f); // #1A222D

    for (int row = 0; row < static_cast<int>(detailTrackIndices_.size()); ++row) {
        const size_t trackIdx = detailTrackIndices_[static_cast<size_t>(row)];
        const TrackItem& tr = allTracks_[trackIdx];
        const bool isPlaying = (playSource_ == PlaySource::MainList && !currentPlayingPath_.empty() && tr.filePath == currentPlayingPath_);
        const bool isRemembered = (row == rememberedIdx);

        ImGui::PushID(static_cast<int>(trackIdx));
        const ImVec2 rMin = ImGui::GetCursorScreenPos();
        const float rW = std::max(160.0f, ImGui::GetContentRegionAvail().x - 4.0f);
        const float rH = 40.0f;

        // Strictly aligned right columns (left-to-right): [Skip: 46px] -> [Duration: 56px] -> [Rating star: 48px]
        const float starW = 48.0f;
        const float starH = 24.0f;
        const float durW = 56.0f;
        const float skipW = 46.0f;
        const float skipH = 24.0f;
        const float starX = rMin.x + rW - starW - 10.0f;
        const float starY = rMin.y + (rH - starH) * 0.5f;
        const float durRightX = starX - 12.0f;
        const float skipX = durRightX - durW - skipW - 10.0f;
        const float skipY = rMin.y + (rH - skipH) * 0.5f;

        const float playHitW = std::max(80.0f, skipX - rMin.x - 10.0f);
        if (ImGui::InvisibleButton("##AlbDetailRowPlay", ImVec2(playHitW, rH))) {
            lastSelectedAlbumTrackByKey_[albumKey] = row;
            PlayTrackByIndex(trackIdx, &detailTrackIndices_);
        }
        const bool rowHov = ImGui::IsItemHovered();
        if (rowHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        const ImVec2 rMax(rMin.x + rW, rMin.y + rH);
        if (isPlaying) {
            tdl->AddRectFilled(rMin, rMax, ToCol32(ColAccentDim), 7.0f);
            tdl->AddRect(rMin, rMax, ToCol32(ImVec4(0.231f, 0.510f, 0.965f, 0.42f)), 7.0f, 0, 1.0f);
        } else if (isRemembered) {
            tdl->AddRectFilled(rMin, rMax, ToCol32(ImVec4(0.094f, 0.133f, 0.192f, 0.95f)), 7.0f);
            tdl->AddRect(rMin, rMax, ToCol32(ImVec4(0.231f, 0.510f, 0.965f, 0.28f)), 7.0f, 0, 1.0f);
        } else if (rowHov) {
            tdl->AddRectFilled(rMin, rMax, ToCol32(ColRowHover), 7.0f);
        }

        // Row number
        char numBuf[16];
        std::snprintf(numBuf, sizeof(numBuf), "%d", row + 1);
        tdl->AddText(fontSmall_, 13.0f, ImVec2(rMin.x + 14.0f, rMin.y + 13.0f),
            ToCol32(isPlaying ? ColAccentHover : ColTextMuted), numBuf);

        // Title + muted Artist inline
        const float tx = rMin.x + 44.0f;
        const float titleW = fontBold_->CalcTextSizeA(14.5f, 1000.0f, 0.0f, tr.title.c_str()).x;
        const float maxTitleW = std::max(40.0f, playHitW - 54.0f);
        const ImVec4 tClip(tx, rMin.y, tx + maxTitleW, rMin.y + rH);
        tdl->AddText(fontBold_, 14.5f, ImVec2(tx, rMin.y + 12.0f),
            ToCol32(isPlaying ? ColAccentHover : (tr.isSkipped ? ColTextMuted : ColTextPrimary)),
            tr.title.c_str(), nullptr, 0.0f, &tClip);

        const float ax = tx + titleW + 12.0f;
        if (ax < tx + maxTitleW - 24.0f) {
            const ImVec4 aClip(ax, rMin.y, tx + maxTitleW, rMin.y + rH);
            tdl->AddText(fontSmall_, 13.5f, ImVec2(ax, rMin.y + 13.0f),
                ToCol32(ColTextMuted), tr.artist.c_str(), nullptr, 0.0f, &aClip);
        }

        // Skip button (#1E2631 off / #DC2626 red on)
        ImGui::SetCursorScreenPos(ImVec2(skipX, skipY));
        ImGui::PushStyleColor(ImGuiCol_Button, tr.isSkipped ? ColSkipOnBg : ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, tr.isSkipped ? ColSkipOnHov : ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, tr.isSkipped ? ColSkipOnBg : ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_Border, tr.isSkipped ? ColSkipOnHov : ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, tr.isSkipped ? ImVec4(1, 1, 1, 1) : ColSkipOffTxt);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
        ImGui::PushFont(fontSmall_);
        if (ImGui::Button("Skip##track_skip", ImVec2(skipW, skipH))) {
            ToggleTrackSkipped(tr.filePath, !tr.isSkipped);
        }
        ImGui::PopFont();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(5);

        // Duration
        const float dW = fontSmall_->CalcTextSizeA(13.0f, 100.0f, 0.0f, tr.durationText.c_str()).x;
        tdl->AddText(fontSmall_, 13.0f, ImVec2(durRightX - dW, rMin.y + 13.0f),
            ToCol32(ColTextSecond), tr.durationText.c_str());

        // Star rating button
        ImGui::SetCursorScreenPos(ImVec2(starX, starY));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColRowHover);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        if (ImGui::Button("##AlbRateStar", ImVec2(starW, starH))) {
            OpenRatingPopup(tr.filePath);
        }
        const bool starHov = ImGui::IsItemHovered();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        const ImVec4 rCol = (tr.rating > 0) ? RatingAccentColor(tr.rating) : (starHov ? ColTextPrimary : ColTextMuted);
        if (tr.rating > 0) {
            DrawIconStar(tdl, ImVec2(starX + 12.0f, starY + starH * 0.5f), 5.8f, ToCol32(rCol), true);
            char rBuf[8];
            std::snprintf(rBuf, sizeof(rBuf), "%d", tr.rating);
            const ImVec2 rSz = fontSmall_->CalcTextSizeA(12.5f, 40.0f, 0.0f, rBuf);
            tdl->AddText(fontSmall_, 12.5f, ImVec2(starX + 22.0f, starY + (starH - rSz.y) * 0.5f), ToCol32(rCol), rBuf);
        } else {
            DrawIconStar(tdl, ImVec2(starX + starW * 0.5f, starY + starH * 0.5f), 6.0f, ToCol32(rCol), false);
        }

        ImGui::SetCursorScreenPos(ImVec2(rMin.x, rMin.y + kRowH));
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
        ImGui::PopID();
    }

    ImGui::EndChild();
    ImGui::EndChild();
}

void MusicPlayerUI::RenderArtistDetailTab() {
    ArtistPageFonts fonts;
    fonts.body = fontBody_;
    fonts.bold = fontBold_;
    fonts.header = fontHeader_;
    fonts.caption = fontSmall_;

    ArtistPageCallbacks callbacks;
    callbacks.onBack = [this]() {
        NavigateBack();
    };
    callbacks.onPlayTrack = [this](const std::string& filePath, const std::vector<std::string>& contextPaths) {
        playbackContextPaths_ = contextPaths;
        StartPlaybackFile(filePath, PlaySource::MainList, -1);
    };
    callbacks.onPlayAll = [this](const std::vector<std::string>& allArtistPaths) {
        if (allArtistPaths.empty()) return;
        playbackContextPaths_ = allArtistPaths;
        StartPlaybackFile(allArtistPaths.front(), PlaySource::MainList, -1);
    };
    callbacks.onEnqueueAll = [this](const std::vector<std::string>& allArtistPaths) {
        for (const auto& p : allArtistPaths) {
            EnqueueTrack(p);
        }
    };
    callbacks.onToggleSkip = [this](const std::string& filePath, bool newSkipped) {
        ToggleTrackSkipped(filePath, newSkipped);
    };
    callbacks.onOpenRating = [this](const std::string& filePath) {
        OpenRatingPopup(filePath);
    };
    callbacks.onAddTrackListenLater = [this](const std::string& filePath) {
        library_.AddTrackToListenLater(filePath);
    };
    callbacks.onAddAlbumListenLater = [this](const SavedAlbumRef& albumRef) {
        library_.AddAlbumToListenLater(albumRef);
    };
    callbacks.onEditTags = [this](const std::string& filePath) {
        if (const TrackItem* tr = FindTrackByPath(filePath)) {
            tagEditor_.Open(*tr);
        }
    };

    const std::string onlineAvatar = artistPhotos_.GetOrRequestPhotoPath(artistPage_.GetArtistName());
    artistPage_.Render(textures_, currentPlayingPath_, onlineAvatar, allTracks_, pathToIndex_, fonts, callbacks);
}

void MusicPlayerUI::RenderStatsTab() {
    StatsPageFonts sf;
    sf.body = fontBody_;
    sf.bold = fontBold_;
    sf.header = fontHeader_;
    sf.stat = fontStat_;
    sf.caption = fontSmall_;

    statsPage_.Render(
        hwnd_,
        library_,
        textures_,
        artistPhotos_,
        allTracks_,
        allAlbums_,
        pathToIndex_,
        sf,
        [this](const std::string& filePath) {
            StartPlaybackFile(filePath, PlaySource::MainList, -1);
        },
        [this](const std::string& albumTitle, const std::string& artistName) {
            NavigateToAlbum(albumTitle, artistName);
        },
        [this](const std::string& artistName) {
            NavigateToArtist(artistName);
        },
        [this](const std::string& filePath, bool openPopup) {
            auto it = pathToIndex_.find(filePath);
            if (it == pathToIndex_.end() || it->second >= allTracks_.size()) return;
            if (openPopup) {
                ImGui::OpenPopup("TrackContextMenu");
            }
            const std::vector<size_t> singleCtx = { it->second };
            RenderTrackContextMenu(allTracks_[it->second], singleCtx, it->second);
        },
        discographyPage_.GetCompletedDiscographyCount(),
        [this](std::vector<CompletedDiscographyInfo>& out) {
            discographyPage_.GetCompletedDiscographiesSnapshot(out);
        },
        [this]() {
            if (audio_.IsPlaying()) audio_.Pause();
        },
        [this](double seconds) {
            if (audio_.HasActiveSound()) audio_.SeekSeconds(seconds);
        },
        [this](std::string& outPath, bool& outPlaying, double& outPosSec, double& outDurSec) {
            outPath = currentPlayingPath_;
            outPlaying = audio_.IsPlaying();
            outPosSec = audio_.GetCurrentSeconds();
            outDurSec = audio_.GetTotalSeconds();
        });
}

void MusicPlayerUI::RenderSpekTab() {
    SpekPageFonts sf;
    sf.body = fontBody_;
    sf.bold = fontBold_;
    sf.header = fontHeader_;
    sf.smallFont = fontSmall_;
    spekPage_.Render(hwnd_, textures_, currentPlayingPath_, sf, &audio_);
}

void MusicPlayerUI::RenderDirectCutTab() {
    DirectCutFonts df;
    df.body = fontBody_;
    df.bold = fontBold_;
    df.subHeader = fontSubHeader_ ? fontSubHeader_ : fontBold_;
    df.caption = fontSmall_;

    std::string curDisplay;
    if (!currentPlayingPath_.empty()) {
        if (const TrackItem* tr = FindTrackByPath(currentPlayingPath_)) {
            curDisplay = tr->artist.empty() ? tr->title : (tr->artist + " - " + tr->title);
        } else if (hasFallbackCurrentTrack_) {
            curDisplay = fallbackCurrentTrack_.artist.empty()
                ? fallbackCurrentTrack_.title
                : (fallbackCurrentTrack_.artist + " - " + fallbackCurrentTrack_.title);
        }
    }

    DirectCutCallbacks callbacks;
    callbacks.onPreviewRange = [this](const std::string& filePath, double startSeconds, double) {
        if (filePath.empty()) return;
        const bool sameFile = (TextUtil::NormalizePathForCompare(filePath) == TextUtil::NormalizePathForCompare(currentPlayingPath_));
        if (!sameFile || !audio_.HasActiveSound()) {
            audio_.PlayFileAtPosition(filePath, startSeconds, true);
            currentPlayingPath_ = filePath;
            playSource_ = PlaySource::MainList;
        } else {
            audio_.SeekSeconds(startSeconds);
            if (!audio_.IsPlaying()) audio_.TogglePlayPause();
        }
    };
    callbacks.onBeforeReplaceFile = [this](const std::string& filePath) {
        if (TextUtil::NormalizePathForCompare(filePath) == TextUtil::NormalizePathForCompare(currentPlayingPath_)) {
            audio_.FadeOutAndReleaseFileLock(filePath);
        }
    };
    callbacks.onFileSaved = [this](const std::string& filePath) {
        if (TextUtil::NormalizePathForCompare(filePath) == TextUtil::NormalizePathForCompare(currentPlayingPath_)) {
            audio_.PlayFileAtPosition(filePath, 0.0, false);
        }
    };
    callbacks.onRememberSaveAction = [this](int saveAction) {
        appSettings_.directCutSaveAction = std::clamp(saveAction, 0, 2);
        pendingSettings_.directCutSaveAction = appSettings_.directCutSaveAction;
        library_.SetSettings(appSettings_, true);
    };

    directCutPage_.Render(hwnd_, audio_, library_, appSettings_, currentPlayingPath_, curDisplay, df, callbacks);
}

void MusicPlayerUI::RenderRatingsTab() {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##RatingsPageScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    ImGui::PopStyleColor();

    struct RatedRow {
        bool isAlbum = false;
        bool isAutoAlbumRating = false;
        std::string title;
        std::string titleLower;
        std::string artist;
        std::string artistLower;
        std::string album;
        std::string albumLower;
        std::string coverPath;
        std::string filePath;
        size_t trackIndex = 0;
        uint64_t fileSizeBytes = 0;
        int rating = 0;
        double ratingValue = 0.0;
    };

    struct AlbumTrackStats {
        uint64_t sizeBytes = 0;
        int totalTracks = 0;
        int ratedTracks = 0;
        int ratingSum = 0;
    };

    std::unordered_map<std::string, AlbumTrackStats> albumStats;
    albumStats.reserve(allAlbums_.size() + 16);
    for (const auto& tr : allTracks_) {
        auto& st = albumStats[tr.artistLower + "\n" + tr.albumLower];
        st.sizeBytes += tr.fileSizeBytes;
        ++st.totalTracks;
        if (tr.rating > 0) {
            ++st.ratedTracks;
            st.ratingSum += tr.rating;
        }
    }

    std::vector<RatedRow> ratedTracks;
    ratedTracks.reserve(64);
    for (size_t i = 0; i < allTracks_.size(); ++i) {
        const TrackItem& tr = allTracks_[i];
        if (tr.rating <= 0) continue;
        RatedRow r;
        r.isAlbum = false;
        r.isAutoAlbumRating = false;
        r.title = tr.title;
        r.titleLower = tr.titleLower;
        r.artist = tr.artist;
        r.artistLower = tr.artistLower;
        r.album = tr.album;
        r.albumLower = tr.albumLower;
        r.coverPath = tr.coverPath;
        r.filePath = tr.filePath;
        r.trackIndex = i;
        r.fileSizeBytes = tr.fileSizeBytes;
        r.rating = tr.rating;
        r.ratingValue = static_cast<double>(tr.rating);
        ratedTracks.push_back(std::move(r));
    }

    std::vector<RatedRow> ratedAlbumsAll;
    std::vector<RatedRow> ratedAlbumsFiltered;
    ratedAlbumsAll.reserve(32);
    ratedAlbumsFiltered.reserve(32);
    for (const auto& al : allAlbums_) {
        const std::string key = al.artistLower + "\n" + al.titleLower;
        auto stIt = albumStats.find(key);
        auto it = albumRatings_.find(key);
        const bool hasManual = (it != albumRatings_.end() && it->second > 0);
        double effectiveRating = 0.0;
        bool isAuto = false;
        if (hasManual) {
            effectiveRating = static_cast<double>(it->second);
            isAuto = false;
        } else if (stIt != albumStats.end() &&
                   stIt->second.totalTracks > 0 &&
                   stIt->second.ratedTracks == stIt->second.totalTracks) {
            effectiveRating = static_cast<double>(stIt->second.ratingSum) / static_cast<double>(stIt->second.totalTracks);
            isAuto = true;
        } else {
            continue;
        }

        RatedRow r;
        r.isAlbum = true;
        r.isAutoAlbumRating = isAuto;
        r.title = al.title;
        r.titleLower = al.titleLower;
        r.artist = al.artist;
        r.artistLower = al.artistLower;
        r.album = al.title;
        r.albumLower = al.titleLower;
        r.coverPath = al.coverPath;
        r.fileSizeBytes = (stIt != albumStats.end()) ? stIt->second.sizeBytes : 0;
        r.rating = std::clamp(static_cast<int>(std::lround(effectiveRating)), 1, 10);
        r.ratingValue = effectiveRating;
        ratedAlbumsAll.push_back(r);

        const bool matchesTypeFilter =
            (ratingsAlbumTypeFilter_ == AlbumRatingTypeFilter::All) ||
            (ratingsAlbumTypeFilter_ == AlbumRatingTypeFilter::Manual && !isAuto) ||
            (ratingsAlbumTypeFilter_ == AlbumRatingTypeFilter::AutoFromTracks && isAuto);
        if (matchesTypeFilter) {
            ratedAlbumsFiltered.push_back(std::move(r));
        }
    }

    const size_t countTracks = ratedTracks.size();
    const size_t countAlbums = ratedAlbumsFiltered.size();
    const size_t countAll = countTracks + countAlbums;

    std::vector<RatedRow> rows;
    if (ratingsFilter_ == RatingsFilter::All) {
        rows.reserve(countAll);
        for (auto& a : ratedAlbumsFiltered) rows.push_back(std::move(a));
        for (auto& t : ratedTracks) rows.push_back(std::move(t));
    } else if (ratingsFilter_ == RatingsFilter::Tracks) {
        rows = std::move(ratedTracks);
    } else {
        rows = std::move(ratedAlbumsFiltered);
    }

    std::sort(rows.begin(), rows.end(), [&](const RatedRow& a, const RatedRow& b) {
        switch (ratingsSort_) {
        case RatingsSort::RatingDesc:
            if (std::fabs(a.ratingValue - b.ratingValue) > 0.001) return a.ratingValue > b.ratingValue;
            if (a.isAlbum != b.isAlbum) return a.isAlbum;
            return a.titleLower < b.titleLower;
        case RatingsSort::RatingAsc:
            if (std::fabs(a.ratingValue - b.ratingValue) > 0.001) return a.ratingValue < b.ratingValue;
            if (a.isAlbum != b.isAlbum) return a.isAlbum;
            return a.titleLower < b.titleLower;
        case RatingsSort::TitleAsc:
            if (a.titleLower != b.titleLower) return a.titleLower < b.titleLower;
            return a.ratingValue > b.ratingValue;
        case RatingsSort::SizeDesc:
            if (a.fileSizeBytes != b.fileSizeBytes) return a.fileSizeBytes > b.fileSizeBytes;
            if (std::fabs(a.ratingValue - b.ratingValue) > 0.001) return a.ratingValue > b.ratingValue;
            return a.titleLower < b.titleLower;
        }
        return a.ratingValue > b.ratingValue;
    });

    const float padX = 22.0f;
    const float pageW = std::max(360.0f, ImGui::GetContentRegionAvail().x - padX * 2.0f);

    // Header
    ImGui::SetCursorPos(ImVec2(padX, 16.0f));
    ImGui::PushFont(fontHeader_);
    ImGui::TextColored(ColTextPrimary, u8"Оценки");
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(padX, 46.0f));
    ImGui::PushFont(fontSmall_);
    const std::string subSummary = TextUtil::FormatTrackCountRu(countTracks) +
        u8"  •  " + TextUtil::FormatAlbumCountRu(ratedAlbumsAll.size());
    ImGui::TextColored(ColTextMuted, "%s", subSummary.c_str());
    ImGui::PopFont();

    // Filter pills ("Все (N)", "Треки (N)", "Альбомы (N)") + Album rating type filter + right-aligned sort combo
    const float barY = 76.0f;
    char lblAll[64];
    char lblTracks[64];
    char lblAlbums[64];
    std::snprintf(lblAll, sizeof(lblAll), u8"Все (%zu)##RtFiltAll", countAll);
    std::snprintf(lblTracks, sizeof(lblTracks), u8"Треки (%zu)##RtFiltTrk", countTracks);
    std::snprintf(lblAlbums, sizeof(lblAlbums), u8"Альбомы (%zu)##RtFiltAlb", countAlbums);

    auto drawFilterPill = [&](const char* label, bool active) -> bool {
        ImGui::PushFont(fontSmall_);
        const char* hashPos = std::strstr(label, "##");
        const char* end = hashPos ? hashPos : (label + std::strlen(label));
        const float w = ImGui::CalcTextSize(label, end).x + 24.0f;
        ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4(0.114f, 0.173f, 0.259f, 1.0f) : ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(0.145f, 0.220f, 0.325f, 1.0f) : ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
        ImGui::PushStyleColor(ImGuiCol_Border, active ? ColAccent : ColBorder);
        ImGui::PushStyleColor(ImGuiCol_Text, active ? ColTextPrimary : ColTextSecond);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        const bool clicked = ImGui::Button(label, ImVec2(w, 30.0f));
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(5);
        ImGui::PopFont();
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return clicked;
    };

    ImGui::SetCursorPos(ImVec2(padX, barY));
    if (drawFilterPill(lblAll, ratingsFilter_ == RatingsFilter::All)) {
        ratingsFilter_ = RatingsFilter::All;
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (drawFilterPill(lblTracks, ratingsFilter_ == RatingsFilter::Tracks)) {
        ratingsFilter_ = RatingsFilter::Tracks;
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (drawFilterPill(lblAlbums, ratingsFilter_ == RatingsFilter::Albums)) {
        ratingsFilter_ = RatingsFilter::Albums;
    }

    auto albumTypeLabel = [](AlbumRatingTypeFilter f) -> const char* {
        switch (f) {
        case AlbumRatingTypeFilter::All:            return u8"Тип альбомов: Все";
        case AlbumRatingTypeFilter::Manual:         return u8"Оценён целиком вручную";
        case AlbumRatingTypeFilter::AutoFromTracks: return u8"По оценкам всех треков";
        }
        return u8"Тип альбомов: Все";
    };

    // Sort dropdown + 4-step scale switcher on the right
    auto sortLabel = [](RatingsSort s) -> const char* {
        switch (s) {
        case RatingsSort::RatingDesc: return u8"По оценке (сначала высокие)";
        case RatingsSort::RatingAsc:  return u8"По оценке (сначала низкие)";
        case RatingsSort::TitleAsc:   return u8"По названию";
        case RatingsSort::SizeDesc:   return u8"По размеру";
        }
        return u8"По оценке (сначала высокие)";
    };
    const float sortComboW = 228.0f;
    const float sortComboX = std::max(padX + 260.0f, padX + pageW - sortComboW);
    const float rScaleGroupW = 224.0f;
    const float rScaleStartX = sortComboX - rScaleGroupW - 12.0f;
    if (rScaleStartX > padX + 310.0f) {
        ImGui::SetCursorPos(ImVec2(rScaleStartX, barY + 1.0f));
        auto drawRScaleBtn = [&](const char* label, int val, float w) {
            const bool active = (appSettings_.uiScale == val);
            ImGui::PushStyleColor(ImGuiCol_Button, active ? ColAccent : ColBgCard);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ColAccentHover : ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_Border, active ? ColAccent : ColBorder);
            ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(1, 1, 1, 1) : ColTextSecond);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushFont(fontSmall_);
            if (ImGui::Button(label, ImVec2(w, 28.0f))) {
                ApplyUnifiedScale(val);
            }
            ImGui::PopFont();
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(4);
        };
        drawRScaleBtn(u8"Маленький##RS0", 0, 80.0f);
        ImGui::SameLine(0.0f, 4.0f);
        drawRScaleBtn(u8"Средний##RS1", 1, 68.0f);
        ImGui::SameLine(0.0f, 4.0f);
        drawRScaleBtn(u8"Большой##RS2", 2, 68.0f);
    }

    ImGui::SetCursorPos(ImVec2(sortComboX, barY));
    ImGui::PushFont(fontSmall_);
    ImGui::SetNextItemWidth(sortComboW);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
    if (ratingsSort_ != RatingsSort::RatingDesc && ratingsSort_ != RatingsSort::RatingAsc) {
        ratingsSort_ = RatingsSort::RatingDesc;
    }
    if (ImGui::BeginCombo("##RatingsSortCombo", sortLabel(ratingsSort_))) {
        const RatingsSort opts[2] = {
            RatingsSort::RatingDesc,
            RatingsSort::RatingAsc
        };
        for (RatingsSort opt : opts) {
            const bool isSel = (ratingsSort_ == opt);
            if (ImGui::Selectable(sortLabel(opt), isSel)) {
                ratingsSort_ = opt;
            }
            if (isSel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);
    ImGui::PopFont();

    // Secondary compact filter row for album rating source ("Все", "Оценён целиком вручную", "По оценкам всех треков")
    float extraFilterRowH = 0.0f;
    if (ratingsFilter_ == RatingsFilter::All || ratingsFilter_ == RatingsFilter::Albums) {
        extraFilterRowH = 38.0f;
        const float typeRowY = barY + 38.0f;
        ImGui::SetCursorPos(ImVec2(padX, typeRowY));
        ImGui::PushFont(fontSmall_);
        ImGui::SetNextItemWidth(226.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 5.0f));
        if (ImGui::BeginCombo("##RatingsAlbumTypeCombo", albumTypeLabel(ratingsAlbumTypeFilter_))) {
            const AlbumRatingTypeFilter tOpts[3] = {
                AlbumRatingTypeFilter::All,
                AlbumRatingTypeFilter::Manual,
                AlbumRatingTypeFilter::AutoFromTracks
            };
            for (AlbumRatingTypeFilter opt : tOpts) {
                const bool isSel = (ratingsAlbumTypeFilter_ == opt);
                if (ImGui::Selectable(albumTypeLabel(opt), isSel)) {
                    ratingsAlbumTypeFilter_ = opt;
                }
                if (isSel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(3);
        ImGui::PopFont();
    }

    // Divider line
    const float listTopY = barY + 42.0f + extraFilterRowH;
    ImDrawList* hdrDl = ImGui::GetWindowDrawList();
    const ImVec2 winOrigin = ImGui::GetWindowPos();
    hdrDl->AddLine(
        ImVec2(winOrigin.x + padX, winOrigin.y + listTopY - 4.0f),
        ImVec2(winOrigin.x + padX + pageW, winOrigin.y + listTopY - 4.0f),
        ToCol32(ColBorder), 1.0f);

    // Virtualized scrollable list
    ImGui::SetCursorPos(ImVec2(padX, listTopY));
    const float listH = std::max(120.0f, ImGui::GetContentRegionAvail().y - 12.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("##RatingsListChild", ImVec2(pageW, listH), ImGuiChildFlags_None);
    ImGui::PopStyleColor();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

    if (rows.empty()) {
        ImGui::SetCursorPos(ImVec2(8.0f, 24.0f));
        ImGui::PushFont(fontBody_);
        ImGui::TextColored(ColTextMuted, u8"Пока нет оценённых треков или альбомов.");
        ImGui::PopFont();
        ImGui::SetCursorPos(ImVec2(8.0f, 52.0f));
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextMuted, u8"Поставьте оценку от 1 до 10 любому треку или альбому, чтобы он появился здесь.");
        ImGui::PopFont();
    } else {
        // Prebuild play context of visible rated tracks so playing a track queues nearby rated tracks
        std::vector<size_t> trackPlayContext;
        trackPlayContext.reserve(rows.size());
        for (const auto& r : rows) {
            if (!r.isAlbum) trackPlayContext.push_back(r.trackIndex);
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int rScale = std::clamp(appSettings_.uiScale, 0, 2);
        float rowH = 58.0f;
        float covSz = 42.0f;
        float rowGap = 4.0f;
        float titleFontSz = 15.5f;
        float subFontSz = 13.0f;
        if (rScale == 0) {
            rowH = 48.0f; covSz = 36.0f; rowGap = 4.0f; titleFontSz = 14.5f; subFontSz = 12.5f;
        } else if (rScale == 2) {
            rowH = 74.0f; covSz = 58.0f; rowGap = 6.0f; titleFontSz = 16.5f; subFontSz = 13.5f;
        }
        const float rowStep = rowH + rowGap;

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()), rowStep);
        while (clipper.Step()) {
            for (int idx = clipper.DisplayStart; idx < clipper.DisplayEnd; ++idx) {
                const RatedRow& item = rows[static_cast<size_t>(idx)];
                const bool isPlaying = (playSource_ == PlaySource::MainList && !item.isAlbum && !currentPlayingPath_.empty() && item.filePath == currentPlayingPath_);

                ImGui::PushID(idx);
                const ImVec2 rMin = ImGui::GetCursorScreenPos();
                const float rW = std::max(240.0f, ImGui::GetContentRegionAvail().x - 6.0f);
                const ImVec2 rMax(rMin.x + rW, rMin.y + rowH);

                // Badge geometry on the right (exact decimal average for auto-rated albums, e.g. 6.1)
                char scoreBuf[16];
                if (item.isAlbum && item.isAutoAlbumRating) {
                    std::snprintf(scoreBuf, sizeof(scoreBuf), "%.1f", item.ratingValue);
                } else {
                    std::snprintf(scoreBuf, sizeof(scoreBuf), "%d", item.rating);
                }
                const ImVec2 scoreSz = fontBold_->CalcTextSizeA(fontBold_->FontSize, 80.0f, 0.0f, scoreBuf);
                const float badgeW = std::max(54.0f, scoreSz.x + 34.0f);
                const float badgeH = (rScale == 0) ? 24.0f : 28.0f;
                const float badgeX = rMax.x - badgeW - 12.0f;
                const float badgeY = rMin.y + (rowH - badgeH) * 0.5f;

                // Row background click area (left of badge)
                const float mainClickW = std::max(80.0f, badgeX - rMin.x - 10.0f);
                if (ImGui::InvisibleButton("##RatedRowHit", ImVec2(mainClickW, rowH))) {
                    if (item.isAlbum) {
                        NavigateToAlbum(item.album, item.artist);
                    } else {
                        PlayTrackByIndex(item.trackIndex, &trackPlayContext);
                    }
                }
                const bool rowHov = ImGui::IsItemHovered();
                if (rowHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

                if (!item.isAlbum && item.trackIndex < allTracks_.size()) {
                    const std::vector<size_t> singleCtx = { item.trackIndex };
                    RenderTrackContextMenu(allTracks_[item.trackIndex], singleCtx, item.trackIndex);
                }

                // Rating badge clickable area (opens rating popup to change/reset rating)
                ImGui::SetCursorScreenPos(ImVec2(badgeX, badgeY));
                if (ImGui::InvisibleButton("##RatedBadgeHit", ImVec2(badgeW, badgeH))) {
                    if (item.isAlbum) {
                        OpenAlbumRatingPopup(item.artistLower, item.albumLower);
                    } else {
                        OpenRatingPopup(item.filePath);
                    }
                }
                const bool badgeHov = ImGui::IsItemHovered();
                if (badgeHov) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    ImGui::SetTooltip(u8"Изменить оценку");
                }

                // Row background & border
                const ImU32 bgCol = isPlaying
                    ? IM_COL32(23, 39, 64, 240)
                    : ((rowHov || badgeHov) ? ToCol32(ColBgCardHover) : ToCol32(ColBgCard));
                const ImU32 brdCol = isPlaying
                    ? ToCol32(ColAccent)
                    : ((rowHov || badgeHov) ? ToCol32(ColBorderSoft) : ToCol32(ColBorder));
                dl->AddRectFilled(rMin, rMax, bgCol, 8.0f);
                dl->AddRect(rMin, rMax, brdCol, 8.0f, 0, isPlaying ? 1.5f : 1.0f);

                // Mini-cover scaled cleanly
                const float covPadX = (rScale == 0) ? 7.0f : 9.0f;
                const ImVec2 cMin(rMin.x + covPadX, rMin.y + (rowH - covSz) * 0.5f);
                const ImVec2 cMax(cMin.x + covSz, cMin.y + covSz);
                ID3D11ShaderResourceView* srv = textures_.GetOrRequest(item.coverPath, item.filePath);
                if (srv) {
                    if (ID3D11SamplerState* samp = textures_.GetLinearSampler()) {
                        dl->AddCallback(UiApplyLinearSamplerCallback, samp);
                        dl->AddImageRounded(SrvToImTex(srv), cMin, cMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6.0f);
                        dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
                    } else {
                        dl->AddImageRounded(SrvToImTex(srv), cMin, cMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6.0f);
                    }
                } else {
                    dl->AddRectFilled(cMin, cMax, IM_COL32(24, 32, 44, 255), 6.0f);
                    DrawIconNote(dl, ImVec2(cMin.x + covSz * 0.5f, cMin.y + covSz * 0.5f), covSz * 0.45f, ToCol32(ColTextMuted));
                }

                // Type pill ("ТРЕК" / "АЛЬБОМ" / "АЛЬБОМ (АВТО)")
                const char* typeLbl = item.isAlbum
                    ? (item.isAutoAlbumRating ? u8"АЛЬБОМ • ПО ТРЕКАМ" : u8"АЛЬБОМ • ВРУЧНУЮ")
                    : u8"ТРЕК";
                const ImVec2 typeSz = fontSmall_->CalcTextSizeA(11.0f, 180.0f, 0.0f, typeLbl);
                const float pillW = typeSz.x + 14.0f;
                const float pillH = 20.0f;
                const float pillX = badgeX - pillW - 12.0f;
                const float pillY = rMin.y + (rowH - pillH) * 0.5f;
                const ImU32 pillBg = item.isAlbum
                    ? (item.isAutoAlbumRating ? IM_COL32(20, 184, 166, 38) : IM_COL32(37, 99, 235, 42))
                    : IM_COL32(148, 163, 184, 28);
                const ImU32 pillBrd = item.isAlbum
                    ? (item.isAutoAlbumRating ? IM_COL32(45, 212, 191, 110) : IM_COL32(96, 165, 250, 110))
                    : IM_COL32(148, 163, 184, 70);
                const ImU32 pillTxt = item.isAlbum
                    ? (item.isAutoAlbumRating ? IM_COL32(94, 234, 212, 240) : IM_COL32(147, 197, 253, 240))
                    : IM_COL32(180, 194, 214, 230);
                if (pillX > rMin.x + 220.0f) {
                    dl->AddRectFilled(ImVec2(pillX, pillY), ImVec2(pillX + pillW, pillY + pillH), pillBg, 4.0f);
                    dl->AddRect(ImVec2(pillX, pillY), ImVec2(pillX + pillW, pillY + pillH), pillBrd, 4.0f, 0, 1.0f);
                    dl->AddText(fontSmall_, 11.0f, ImVec2(pillX + 7.0f, pillY + (pillH - typeSz.y) * 0.5f - 0.5f), pillTxt, typeLbl);
                }

                // File size label left of type pill when sorting by size or wide row
                float textRightLimit = (pillX > rMin.x + 220.0f) ? (pillX - 12.0f) : (badgeX - 12.0f);
                if (item.fileSizeBytes > 0 && pillX > rMin.x + 310.0f) {
                    const std::string szLabel = TextUtil::FormatFileSize(item.fileSizeBytes);
                    const ImVec2 szDim = fontSmall_->CalcTextSizeA(12.0f, 100.0f, 0.0f, szLabel.c_str());
                    const float szX = pillX - szDim.x - 14.0f;
                    dl->AddText(fontSmall_, 12.0f,
                        ImVec2(szX, rMin.y + (rowH - szDim.y) * 0.5f),
                        ToCol32(ColTextMuted), szLabel.c_str());
                    textRightLimit = szX - 12.0f;
                }

                // Title & subtitle centered vertically inside dynamic row height
                const float textX = cMax.x + 12.0f;
                const float maxTextW = std::max(60.0f, textRightLimit - textX);
                const float lineGap = (rScale == 0) ? 1.0f : 3.0f;
                const float totalTextH = titleFontSz + lineGap + subFontSz;
                const float titleY = rMin.y + (rowH - totalTextH) * 0.5f;
                const float subY = titleY + titleFontSz + lineGap;
                const ImVec4 titleClip(textX, rMin.y + 2.0f, textX + maxTextW, subY + 1.0f);
                dl->AddText(fontBold_, titleFontSz, ImVec2(textX, titleY),
                    isPlaying ? ToCol32(ColAccentHover) : ToCol32(ColTextPrimary),
                    item.title.c_str(), nullptr, 0.0f, &titleClip);

                std::string subtitle = item.artist;
                if (!item.isAlbum && !item.album.empty()) {
                    subtitle += u8"  •  " + item.album;
                }
                const ImVec4 subClip(textX, subY - 1.0f, textX + maxTextW, rMax.y - 2.0f);
                dl->AddText(fontSmall_, subFontSz, ImVec2(textX, subY),
                    ToCol32(ColTextSecond), subtitle.c_str(), nullptr, 0.0f, &subClip);

                // Right rating badge with vector star (no rare Unicode glyphs)
                ImVec4 rbBg, rbHov, rbBrd, rbTxt;
                GetRatingButtonColors(item.rating, true, rbBg, rbHov, rbBrd, rbTxt);
                const ImVec2 bMin(badgeX, badgeY);
                const ImVec2 bMax(badgeX + badgeW, badgeY + badgeH);
                dl->AddRectFilled(bMin, bMax, ToCol32(badgeHov ? rbHov : rbBg), 6.0f);
                dl->AddRect(bMin, bMax, ToCol32(rbBrd), 6.0f, 0, 1.0f);
                DrawIconStar(dl, ImVec2(bMin.x + 14.0f, bMin.y + badgeH * 0.5f), (rScale == 0) ? 5.0f : 5.6f, ToCol32(rbTxt), true);
                dl->AddText(fontBold_, fontBold_->FontSize,
                    ImVec2(bMin.x + 25.0f, bMin.y + (badgeH - scoreSz.y) * 0.5f - 0.5f),
                    ToCol32(rbTxt), scoreBuf);

                // Advance cursor cleanly for ImGuiListClipper
                ImGui::SetCursorScreenPos(ImVec2(rMin.x, rMax.y));
                ImGui::Dummy(ImVec2(0.0f, rowGap));
                ImGui::PopID();
            }
        }
    }

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
}

void MusicPlayerUI::RenderDiscographyTab() {
    DiscographyFonts df;
    df.body = fontBody_;
    df.bold = fontBold_;
    df.subHeader = fontSubHeader_;
    df.header = fontHeader_;
    df.caption = fontSmall_;

    DiscographyCallbacks cb;
    cb.onPlayTrack = [this](const std::string& filePath, const std::vector<std::string>& contextPaths) {
        if (!contextPaths.empty()) {
            playbackContextPaths_ = contextPaths;
        } else {
            playbackContextPaths_.clear();
            playbackContextPaths_.push_back(filePath);
        }
        TrackItem discoInfo;
        if (discographyPage_.LookupTrackInfo(filePath, discoInfo)) {
            UpdateFallbackCurrentTrack(filePath, &discoInfo);
        } else {
            UpdateFallbackCurrentTrack(filePath, nullptr);
        }
        StartPlaybackFile(filePath, PlaySource::MainList, -1);
    };
    cb.onEnqueueTrack = [this](const std::string& filePath) {
        EnqueueTrack(filePath);
    };
    cb.onOpenRating = [this](const std::string& filePath) {
        OpenRatingPopup(filePath);
    };
    cb.onBeforeReplaceFile = [this](const std::string& oldPath) {
        audio_.ReleaseFileLock(oldPath);
    };
    cb.onFileReplaced = [this](const std::string& oldPath, const std::string& newPath) {
        if (!oldPath.empty() && TextUtil::NormalizePathForCompare(currentPlayingPath_) == TextUtil::NormalizePathForCompare(oldPath)) {
            currentPlayingPath_ = newPath;
        }
    };
    cb.onRevealInExplorer = [this](const std::string& path) {
        RevealInExplorer(path);
    };
    cb.renderCurrentlyListening = [this](float padX, float availW, float startY) -> float {
        if (!appSettings_.showCurrentlyListening || !appSettings_.currentlyListeningInDiscography) {
            return 0.0f;
        }
        return RenderCurrentlyListeningSection(padX, availW, startY, true);
    };

    discographyPage_.Render(
        hwnd_,
        library_,
        textures_,
        allTracks_,
        pathToIndex_,
        currentPlayingPath_,
        df,
        cb);
}

void MusicPlayerUI::RenderQueueSidebar(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgPanel);
    ImGui::BeginChild("##QueueSidebar", ImVec2(width, height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(wp, ImVec2(wp.x, wp.y + height), ToCol32(ColBorder), 1.0f);

    // Record Win32 client-space bounds for Windows Explorer WM_DROPFILES hit-testing
    queuePanelClientRect_.left = static_cast<LONG>(wp.x);
    queuePanelClientRect_.top = static_cast<LONG>(wp.y);
    queuePanelClientRect_.right = static_cast<LONG>(wp.x + width);
    queuePanelClientRect_.bottom = static_cast<LONG>(wp.y + height);

    // Header (playlist loops back to track 1 automatically — no Repeat button in header)
    ImGui::SetCursorPos(ImVec2(14.0f, 12.0f));
    ImGui::PushFont(fontSubHeader_ ? fontSubHeader_ : fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Плейлист");
    ImGui::PopFont();

    size_t totalPlays = 0;
    for (const auto& q : queueItems_) totalPlays += static_cast<size_t>(std::max(1, q.repeatCount));
    ImGui::SetCursorPos(ImVec2(14.0f, 36.0f));
    ImGui::PushFont(fontSmall_);
    std::string qMeta = TextUtil::FormatTrackCountRu(queueItems_.size());
    if (totalPlays > queueItems_.size()) {
        qMeta += u8"  •  " + std::to_string(totalPlays) + u8" воспр.";
    }
    if (selectedQueueIndices_.size() > 1) {
        qMeta += u8"  •  выбр. " + std::to_string(selectedQueueIndices_.size());
    }
    ImGui::TextColored(ColTextMuted, "%s", qMeta.c_str());
    ImGui::PopFont();

    const float listTop = 62.0f;
    const float footerH = 54.0f;
    const float boxH = std::max(80.0f, height - listTop - footerH);
    const float boxW = width - 20.0f;

    const ImGuiPayload* activeDd = ImGui::GetDragDropPayload();
    const bool draggingTrack = activeDd && activeDd->IsDataType("TRACK_PATH");
    const bool draggingAlbum = activeDd && (activeDd->IsDataType("DND_ALBUM_TRACKS") || activeDd->IsDataType("DND_ALBUM") || activeDd->IsDataType("ALBUM_KEY"));
    const bool draggingArtist = activeDd && activeDd->IsDataType("ARTIST_KEY");
    const bool draggingReorder = activeDd && activeDd->IsDataType("QUEUE_ROW_IDX");
    const bool draggingAddable = draggingTrack || draggingAlbum || draggingArtist;

    const ImVec2 dropMin(wp.x + 10.0f, wp.y + listTop);
    const ImVec2 dropMax(dropMin.x + boxW, dropMin.y + boxH);
    const ImVec2 mpNow = ImGui::GetIO().MousePos;
    const bool cursorInDropZone = draggingAddable &&
        mpNow.x >= dropMin.x && mpNow.x <= dropMax.x &&
        mpNow.y >= dropMin.y && mpNow.y <= dropMax.y;

    const float ddDt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.08f);
    queueDragActiveAnim_ += ((draggingAddable ? 1.0f : 0.0f) - queueDragActiveAnim_) * std::min(1.0f, ddDt * 11.0f);
    queueDropHoverAnim_ += ((cursorInDropZone ? 1.0f : 0.0f) - queueDropHoverAnim_) * std::min(1.0f, ddDt * 13.0f);
    queueDropFlashAnim_ = std::max(0.0f, queueDropFlashAnim_ - ddDt * 2.3f);
    if (queueDragActiveAnim_ > 0.01f) {
        queueDropPulsePhase_ += ddDt * 4.5f;
    }

    ImGui::SetCursorPos(ImVec2(10.0f, listTop));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::PushStyleColor(ImGuiCol_Border,
        (queueDropHoverAnim_ > 0.05f || queueDropFlashAnim_ > 0.05f)
            ? ImVec4(0.231f, 0.510f, 0.965f, std::min(1.0f, 0.45f + queueDropHoverAnim_ * 0.55f + queueDropFlashAnim_ * 0.55f))
            : ColBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::BeginChild("##QueueDropZone", ImVec2(boxW, boxH), ImGuiChildFlags_Border);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImDrawList* qChildDl = ImGui::GetWindowDrawList();

    int removeIdx = -1;
    int playIdx = -1;
    int moveSrcIdx = -1;
    int moveDstIdx = -1;
    bool moveAfter = false;
    bool droppedAddableThisFrame = false;

    if (queueItems_.empty() && queueDragActiveAnim_ < 0.08f) {
        const float wrapW = std::max(120.0f, boxW - 36.0f);
        const char* hintLines[4] = {
            u8"Перетащите треки сюда.",
            u8"Повторный сброс трека увеличит количество его повторов.",
            u8"Сброшенный альбом добавит все свои треки в очередь.",
            u8"Повторы работают в плейлисте отдельно от кнопки Play."
        };
        float totalH = 0.0f;
        float lineHeights[4]{};
        for (int li = 0; li < 4; ++li) {
            const ImVec2 sz = fontSmall_->CalcTextSizeA(13.0f, FLT_MAX, wrapW, hintLines[li]);
            lineHeights[li] = sz.y;
            totalH += sz.y + (li < 3 ? 10.0f : 0.0f);
        }
        const ImVec2 qwp = ImGui::GetWindowPos();
        float curLineY = qwp.y + std::max(24.0f, (boxH - totalH) * 0.5f);
        for (int li = 0; li < 4; ++li) {
            const ImVec2 sz = fontSmall_->CalcTextSizeA(13.0f, FLT_MAX, wrapW, hintLines[li]);
            const float lx = qwp.x + (boxW - sz.x) * 0.5f;
            qChildDl->AddText(
                fontSmall_, 13.0f,
                ImVec2(std::floor(lx), std::floor(curLineY)),
                ToCol32(li == 0 ? ColTextSecond : ColTextMuted),
                hintLines[li], nullptr, wrapW);
            curLineY += lineHeights[li] + 10.0f;
        }
    } else if (!queueItems_.empty()) {
        for (int i = 0; i < static_cast<int>(queueItems_.size()); ++i) {
            auto& qItem = queueItems_[static_cast<size_t>(i)];
            const TrackItem* tr = FindTrackByPath(qItem.filePath);
            if (!tr || !IsDisplayableTrack(*tr)) continue;

            const bool isActiveQ = (playSource_ == PlaySource::Queue && currentQueueIndex_ == i);
            const bool isSelectedQ = (selectedQueueIndices_.count(i) > 0);

            ImGui::PushID(i);
            const ImVec2 rowStart = ImGui::GetCursorScreenPos();
            const float rowW = std::max(120.0f, ImGui::GetContentRegionAvail().x);
            const float rowH = 50.0f;

            ImGui::SetNextItemAllowOverlap();
            const bool rowClicked = ImGui::Selectable("##QRow", isActiveQ || isSelectedQ,
                ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                ImVec2(rowW, rowH - 2.0f));
            const ImVec2 rMin = ImGui::GetItemRectMin();
            const ImVec2 rMax = ImGui::GetItemRectMax();

            const bool rowHovered = ImGui::IsItemHovered();
            if (rowClicked) {
                const ImGuiIO& mio = ImGui::GetIO();
                if (mio.KeyShift && queueSelectionAnchor_ >= 0 &&
                    static_cast<size_t>(queueSelectionAnchor_) < queueItems_.size()) {
                    if (!mio.KeyCtrl) selectedQueueIndices_.clear();
                    const int lo = std::min(queueSelectionAnchor_, i);
                    const int hi = std::max(queueSelectionAnchor_, i);
                    for (int k = lo; k <= hi; ++k) {
                        selectedQueueIndices_.insert(k);
                    }
                } else if (mio.KeyCtrl) {
                    if (selectedQueueIndices_.count(i) > 0) {
                        selectedQueueIndices_.erase(i);
                    } else {
                        selectedQueueIndices_.insert(i);
                    }
                    queueSelectionAnchor_ = i;
                } else {
                    selectedQueueIndices_.clear();
                    selectedQueueIndices_.insert(i);
                    queueSelectionAnchor_ = i;
                }
            }
            if (rowHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                playIdx = i;
            }

            if (ImGui::BeginPopupContextItem("##QRowCtx")) {
                if (!isSelectedQ) {
                    selectedQueueIndices_.clear();
                    selectedQueueIndices_.insert(i);
                    queueSelectionAnchor_ = i;
                }
                if (ImGui::MenuItem(u8"Воспроизвести")) {
                    playIdx = i;
                }
                if (selectedQueueIndices_.size() > 1) {
                    std::string delLbl = u8"Удалить выбранные (" + std::to_string(selectedQueueIndices_.size()) + ")";
                    if (ImGui::MenuItem(delLbl.c_str())) {
                        DeleteSelectedQueueItems();
                    }
                } else {
                    if (ImGui::MenuItem(u8"Удалить из плейлиста")) {
                        removeIdx = i;
                    }
                }
                ImGui::EndPopup();
            }

            // Drag single or multi-selected group to reorder inside queue
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                if (!isSelectedQ) {
                    selectedQueueIndices_.clear();
                    selectedQueueIndices_.insert(i);
                    queueSelectionAnchor_ = i;
                }
                ImGui::SetDragDropPayload("QUEUE_ROW_IDX", &i, sizeof(int));
                ImGui::PushFont(fontSmall_);
                if (selectedQueueIndices_.size() > 1) {
                    ImGui::TextColored(ColAccentHover, u8"Переместить треков: %zu", selectedQueueIndices_.size());
                } else {
                    ImGui::TextColored(ColTextPrimary, "%s", tr->title.c_str());
                }
                ImGui::PopFont();
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                const bool after = (ImGui::GetIO().MousePos.y > (rMin.y + rMax.y) * 0.5f);
                if (draggingReorder) {
                    const float lineY = after ? (rMax.y + 1.0f) : (rMin.y - 1.0f);
                    qChildDl->AddLine(ImVec2(rMin.x + 4.0f, lineY), ImVec2(rMax.x - 4.0f, lineY), IM_COL32(59, 130, 246, 245), 2.2f);
                    qChildDl->AddCircleFilled(ImVec2(rMin.x + 4.0f, lineY), 3.0f, IM_COL32(96, 165, 250, 255));
                }
                if (const ImGuiPayload* pq = ImGui::AcceptDragDropPayload("QUEUE_ROW_IDX")) {
                    moveSrcIdx = *static_cast<const int*>(pq->Data);
                    moveDstIdx = i;
                    moveAfter = after;
                } else if (const ImGuiPayload* pt = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
                    EnqueueTrack(static_cast<const char*>(pt->Data));
                    droppedAddableThisFrame = true;
                } else if (const ImGuiPayload* pAlbT = ImGui::AcceptDragDropPayload("DND_ALBUM_TRACKS")) {
                    if (pAlbT->Data && pAlbT->DataSize >= static_cast<int>(sizeof(uint32_t))) {
                        const uint32_t* words = static_cast<const uint32_t*>(pAlbT->Data);
                        const uint32_t cnt = words[0];
                        if (pAlbT->DataSize >= static_cast<int>((1 + cnt) * sizeof(uint32_t))) {
                            std::vector<size_t> idxs;
                            idxs.reserve(cnt);
                            for (uint32_t k = 0; k < cnt; ++k) idxs.push_back(static_cast<size_t>(words[1 + k]));
                            EnqueueTracksByIndices(idxs);
                        }
                    }
                    droppedAddableThisFrame = true;
                } else if (const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("DND_ALBUM") ? ImGui::AcceptDragDropPayload("DND_ALBUM") : ImGui::AcceptDragDropPayload("ALBUM_KEY")) {
                    const auto* ap = static_cast<const AlbumDragPayload*>(pa->Data);
                    EnqueueAlbum(ap->titleLower, ap->artistLower);
                    droppedAddableThisFrame = true;
                } else if (const ImGuiPayload* par = ImGui::AcceptDragDropPayload("ARTIST_KEY")) {
                    const auto* ar = static_cast<const ArtistDragPayload*>(par->Data);
                    EnqueueArtist(ar->artistLower);
                    droppedAddableThisFrame = true;
                }
                ImGui::EndDragDropTarget();
            }

            if (isActiveQ) {
                qChildDl->AddRect(rMin, rMax, ToCol32(ColAccent), 6.0f, 0, 1.4f);
            } else if (isSelectedQ) {
                qChildDl->AddRectFilled(rMin, rMax, IM_COL32(59, 130, 246, 46), 6.0f);
                qChildDl->AddRect(rMin, rMax, IM_COL32(96, 165, 250, 165), 6.0f, 0, 1.0f);
            }

            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 6.0f, rowStart.y + 7.0f));
            RenderCoverBox(tr->coverPath, 34.0f, 5.0f, "##qcov");

            // Subtle hover Play button on top of the thumbnail
            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 6.0f, rowStart.y + 7.0f));
            if (ImGui::InvisibleButton("##qPlayBtn", ImVec2(34.0f, 34.0f))) {
                playIdx = i;
            }
            if (rowHovered || ImGui::IsItemHovered()) {
                const bool pHov = ImGui::IsItemHovered();
                if (pHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                qChildDl->AddRectFilled(
                    ImVec2(rowStart.x + 6.0f, rowStart.y + 7.0f),
                    ImVec2(rowStart.x + 40.0f, rowStart.y + 41.0f),
                    IM_COL32(10, 14, 20, pHov ? 185 : 130), 5.0f);
                DrawIconPlay(qChildDl, ImVec2(rowStart.x + 24.0f, rowStart.y + 24.0f), 6.8f, IM_COL32_WHITE);
            }

            const float controlsW = 84.0f; // [-] ×N [+] [X]
            const float textW = std::max(40.0f, rowW - 48.0f - controlsW);

            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 46.0f, rowStart.y + 6.0f));
            DrawTruncatedText(tr->title.c_str(), textW,
                ToCol32(isActiveQ ? ColAccentHover : ColTextPrimary), fontBody_, 13.5f);
            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 46.0f, rowStart.y + 24.0f));
            DrawTruncatedText(tr->artist.c_str(), textW, ToCol32(ColTextSecond), fontSmall_, 12.0f);

            // Inline repeat controls: [-] ×N [+] [×]
            const float btnY = rowStart.y + 14.0f;
            float cx = rowStart.x + rowW - controlsW;

            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);

            ImGui::SetCursorScreenPos(ImVec2(cx, btnY));
            ImGui::PushFont(fontSmall_);
            if (ImGui::Button("-##qdec", ImVec2(17.0f, 20.0f))) {
                if (qItem.repeatCount > 1) {
                    --qItem.repeatCount;
                    qItem.remainingRepeats = std::max(1, std::min(qItem.remainingRepeats, qItem.repeatCount));
                }
            }
            cx += 19.0f;

            char badge[16];
            if (isActiveQ && qItem.repeatCount > 1) {
                std::snprintf(badge, sizeof(badge), "%d/%d", qItem.remainingRepeats, qItem.repeatCount);
            } else {
                std::snprintf(badge, sizeof(badge), u8"×%d", qItem.repeatCount);
            }
            const ImVec2 bSz = fontSmall_->CalcTextSizeA(11.5f, 40.0f, 0.0f, badge);
            ImGui::GetWindowDrawList()->AddText(
                fontSmall_, 11.5f,
                ImVec2(cx + (24.0f - bSz.x) * 0.5f, btnY + (20.0f - bSz.y) * 0.5f),
                ToCol32(qItem.repeatCount > 1 ? ColAccentHover : ColTextSecond),
                badge);
            cx += 25.0f;

            ImGui::SetCursorScreenPos(ImVec2(cx, btnY));
            if (ImGui::Button("+##qinc", ImVec2(17.0f, 20.0f))) {
                const int nextRep = std::min(999, qItem.repeatCount + 1);
                qItem.repeatCount = nextRep;
                qItem.remainingRepeats = std::min(999, qItem.remainingRepeats + 1);
                if (nextRep >= 11) {
                    repeatModalTargetQueueIdx_ = i;
                    repeatEditValue_ = nextRep;
                    openRepeatModalRequested_ = true;
                    focusRepeatInput_ = true;
                }
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                repeatModalTargetQueueIdx_ = i;
                repeatEditValue_ = qItem.repeatCount;
                openRepeatModalRequested_ = true;
                focusRepeatInput_ = true;
            }
            cx += 19.0f;
            ImGui::PopFont();
            ImGui::PopStyleColor(2);

            ImGui::SetCursorScreenPos(ImVec2(cx, btnY));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
            if (ImGui::Button("##RmQ", ImVec2(18.0f, 20.0f))) {
                removeIdx = i;
            }
            DrawIconClose(ImGui::GetWindowDrawList(), ImVec2(cx + 9.0f, btnY + 10.0f), 3.6f, ToCol32(ColTextMuted));
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar(2);

            ImGui::SetCursorScreenPos(ImVec2(rowStart.x, rowStart.y + rowH));
            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    // Accept Drag & Drop payloads onto the entire queue drop zone
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
            EnqueueTrack(static_cast<const char*>(p->Data));
            droppedAddableThisFrame = true;
        } else if (const ImGuiPayload* pAlbT = ImGui::AcceptDragDropPayload("DND_ALBUM_TRACKS")) {
            if (pAlbT->Data && pAlbT->DataSize >= static_cast<int>(sizeof(uint32_t))) {
                const uint32_t* words = static_cast<const uint32_t*>(pAlbT->Data);
                const uint32_t cnt = words[0];
                if (pAlbT->DataSize >= static_cast<int>((1 + cnt) * sizeof(uint32_t))) {
                    std::vector<size_t> idxs;
                    idxs.reserve(cnt);
                    for (uint32_t k = 0; k < cnt; ++k) idxs.push_back(static_cast<size_t>(words[1 + k]));
                    EnqueueTracksByIndices(idxs);
                }
            }
            droppedAddableThisFrame = true;
        } else if (const ImGuiPayload* p2 = ImGui::AcceptDragDropPayload("DND_ALBUM") ? ImGui::AcceptDragDropPayload("DND_ALBUM") : ImGui::AcceptDragDropPayload("ALBUM_KEY")) {
            const auto* ap = static_cast<const AlbumDragPayload*>(p2->Data);
            EnqueueAlbum(ap->titleLower, ap->artistLower);
            droppedAddableThisFrame = true;
        } else if (const ImGuiPayload* p3 = ImGui::AcceptDragDropPayload("ARTIST_KEY")) {
            const auto* ar = static_cast<const ArtistDragPayload*>(p3->Data);
            EnqueueArtist(ar->artistLower);
            droppedAddableThisFrame = true;
        }
        ImGui::EndDragDropTarget();
    }

    if (droppedAddableThisFrame) {
        queueDropFlashAnim_ = 1.0f;
    }

    // Animated glowing drop-zone overlay & pulsing dashed border drawn on sidebar draw list
    if (queueDragActiveAnim_ > 0.01f || queueDropFlashAnim_ > 0.01f) {
        const float pulse = 0.65f + 0.35f * std::sin(queueDropPulsePhase_);
        const float washAlpha = queueDragActiveAnim_ * (0.06f + 0.14f * queueDropHoverAnim_) + queueDropFlashAnim_ * 0.22f;
        if (washAlpha > 0.005f) {
            dl->AddRectFilled(dropMin, dropMax, IM_COL32(59, 130, 246, static_cast<int>(std::clamp(washAlpha, 0.0f, 0.36f) * 255.0f)), 8.0f);
        }

        const float borderAlpha = std::clamp(queueDragActiveAnim_ * (0.45f * pulse + 0.55f * queueDropHoverAnim_) + queueDropFlashAnim_ * 0.9f, 0.0f, 1.0f);
        const ImU32 brdCol = IM_COL32(96, 165, 250, static_cast<int>(borderAlpha * 255.0f));
        if (queueDragActiveAnim_ > 0.05f) {
            // Dashed animated border around drop zone
            const float dash = 7.0f;
            const float gap = 5.0f;
            const float step = dash + gap;
            const float thick = 1.5f + queueDropHoverAnim_ * 0.8f;
            for (float x = dropMin.x + 8.0f; x < dropMax.x - 8.0f; x += step) {
                const float x2 = std::min(x + dash, dropMax.x - 8.0f);
                dl->AddLine(ImVec2(x, dropMin.y + 1.0f), ImVec2(x2, dropMin.y + 1.0f), brdCol, thick);
                dl->AddLine(ImVec2(x, dropMax.y - 1.0f), ImVec2(x2, dropMax.y - 1.0f), brdCol, thick);
            }
            for (float y = dropMin.y + 8.0f; y < dropMax.y - 8.0f; y += step) {
                const float y2 = std::min(y + dash, dropMax.y - 8.0f);
                dl->AddLine(ImVec2(dropMin.x + 1.0f, y), ImVec2(dropMin.x + 1.0f, y2), brdCol, thick);
                dl->AddLine(ImVec2(dropMax.x - 1.0f, y), ImVec2(dropMax.x - 1.0f, y2), brdCol, thick);
            }
        }
        if (queueDropFlashAnim_ > 0.02f) {
            dl->AddRect(dropMin, dropMax, IM_COL32(96, 165, 250, static_cast<int>(queueDropFlashAnim_ * 255.0f)), 8.0f, 0, 2.2f);
        }

        // Centered floating drop pill badge when hovering directly (or when playlist is empty during drag)
        const float badgeVis = queueItems_.empty() ? queueDragActiveAnim_ : queueDropHoverAnim_;
        if (badgeVis > 0.06f) {
            const char* dropTxt = draggingAlbum
                ? u8"Отпустите, чтобы добавить альбом"
                : (draggingArtist ? u8"Отпустите, чтобы добавить исполнителя" : u8"Отпустите, чтобы добавить трек");
            const ImVec2 tSz = fontSmall_->CalcTextSizeA(12.5f, boxW - 28.0f, 0.0f, dropTxt);
            const float pillW = std::min(boxW - 18.0f, tSz.x + 30.0f);
            const float pillH = 68.0f;
            const ImVec2 cPos((dropMin.x + dropMax.x) * 0.5f, (dropMin.y + dropMax.y) * 0.5f - (1.0f - badgeVis) * 8.0f);
            const ImVec2 bMin(cPos.x - pillW * 0.5f, cPos.y - pillH * 0.5f);
            const ImVec2 bMax(cPos.x + pillW * 0.5f, cPos.y + pillH * 0.5f);
            const int aBg = static_cast<int>(badgeVis * 232.0f);
            const int aBrd = static_cast<int>(badgeVis * 235.0f);
            const int aTxt = static_cast<int>(badgeVis * 255.0f);
            dl->AddRectFilled(bMin, bMax, IM_COL32(16, 26, 40, aBg), 10.0f);
            dl->AddRect(bMin, bMax, IM_COL32(59, 130, 246, aBrd), 10.0f, 0, 1.5f);

            const ImVec2 plusCenter(cPos.x, bMin.y + 23.0f);
            dl->AddCircleFilled(plusCenter, 12.0f, IM_COL32(59, 130, 246, static_cast<int>(badgeVis * 220.0f)), 24);
            dl->AddLine(ImVec2(plusCenter.x - 5.5f, plusCenter.y), ImVec2(plusCenter.x + 5.5f, plusCenter.y), IM_COL32(255, 255, 255, aTxt), 2.0f);
            dl->AddLine(ImVec2(plusCenter.x, plusCenter.y - 5.5f), ImVec2(plusCenter.x, plusCenter.y + 5.5f), IM_COL32(255, 255, 255, aTxt), 2.0f);

            const ImVec4 tClip(bMin.x + 8.0f, bMax.y - 26.0f, bMax.x - 8.0f, bMax.y - 6.0f);
            dl->AddText(fontSmall_, 12.5f, ImVec2(cPos.x - std::min(tSz.x, pillW - 16.0f) * 0.5f, bMax.y - 24.0f),
                IM_COL32(235, 243, 255, aTxt), dropTxt, nullptr, 0.0f, &tClip);
        }
    }

    // Delete key opens confirmation modal before removing selected items inside the right playlist panel
    if (!selectedQueueIndices_.empty() &&
        !ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
        openDeleteQueueSelectedModalRequested_ = true;
    }

    if (playIdx >= 0 && static_cast<size_t>(playIdx) < queueItems_.size()) {
        PlayQueueItem(playIdx);
    }

    if (moveSrcIdx >= 0 && moveDstIdx >= 0 &&
        static_cast<size_t>(moveSrcIdx) < queueItems_.size() &&
        static_cast<size_t>(moveDstIdx) < queueItems_.size()) {
        std::string curQueuePath = (playSource_ == PlaySource::Queue && currentQueueIndex_ >= 0 &&
            static_cast<size_t>(currentQueueIndex_) < queueItems_.size())
            ? queueItems_[static_cast<size_t>(currentQueueIndex_)].filePath
            : std::string{};

        std::vector<int> movingIndices;
        if (selectedQueueIndices_.count(moveSrcIdx) > 0 && selectedQueueIndices_.size() > 1) {
            for (int k = 0; k < static_cast<int>(queueItems_.size()); ++k) {
                if (selectedQueueIndices_.count(k) > 0) movingIndices.push_back(k);
            }
        } else if (moveSrcIdx != moveDstIdx) {
            movingIndices.push_back(moveSrcIdx);
        }

        if (!movingIndices.empty() &&
            std::find(movingIndices.begin(), movingIndices.end(), moveDstIdx) == movingIndices.end()) {
            std::unordered_set<int> movingSet(movingIndices.begin(), movingIndices.end());
            std::vector<QueueItem> movedItems;
            std::vector<QueueItem> remaining;
            movedItems.reserve(movingIndices.size());
            remaining.reserve(queueItems_.size());

            int insertPos = moveDstIdx + (moveAfter ? 1 : 0);
            int beforeCount = 0;
            for (int k = 0; k < static_cast<int>(queueItems_.size()); ++k) {
                if (movingSet.count(k) > 0) {
                    movedItems.push_back(std::move(queueItems_[static_cast<size_t>(k)]));
                    if (k < insertPos) ++beforeCount;
                } else {
                    remaining.push_back(std::move(queueItems_[static_cast<size_t>(k)]));
                }
            }
            insertPos = std::clamp(insertPos - beforeCount, 0, static_cast<int>(remaining.size()));
            remaining.insert(
                remaining.begin() + insertPos,
                std::make_move_iterator(movedItems.begin()),
                std::make_move_iterator(movedItems.end()));
            queueItems_ = std::move(remaining);

            selectedQueueIndices_.clear();
            for (int k = 0; k < static_cast<int>(movedItems.size()); ++k) {
                selectedQueueIndices_.insert(insertPos + k);
            }
            queueSelectionAnchor_ = insertPos;

            if (!curQueuePath.empty()) {
                for (int k = 0; k < static_cast<int>(queueItems_.size()); ++k) {
                    if (queueItems_[static_cast<size_t>(k)].filePath == curQueuePath) {
                        currentQueueIndex_ = k;
                        break;
                    }
                }
            }
        }
    }

    if (removeIdx >= 0 && static_cast<size_t>(removeIdx) < queueItems_.size()) {
        queueItems_.erase(queueItems_.begin() + removeIdx);
        selectedQueueIndices_.erase(removeIdx);
        std::unordered_set<int> remapped;
        for (int s : selectedQueueIndices_) {
            remapped.insert(s > removeIdx ? s - 1 : s);
        }
        selectedQueueIndices_ = std::move(remapped);
        if (playSource_ == PlaySource::Queue) {
            if (currentQueueIndex_ == removeIdx) {
                currentQueueIndex_ = -1;
                playSource_ = PlaySource::MainList;
            } else if (currentQueueIndex_ > removeIdx) {
                --currentQueueIndex_;
            }
        }
    }

    // Bottom buttons: bright blue "Сохранить плейлист" (#3B82F6) + dark graphite "Очистить" (#1E2631)
    const float btnGap = 8.0f;
    const float innerBtnsW = width - 20.0f;
    const float saveW = std::floor(innerBtnsW * 0.62f);
    const float clearW = innerBtnsW - saveW - btnGap;

    ImGui::SetCursorPos(ImVec2(10.0f, height - footerH + 10.0f));
    ImGui::PushFont(fontBold_);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    if (ImGui::Button(u8"Сохранить плейлист", ImVec2(saveW, 34.0f))) {
        SaveQueuePlaylistDialog();
    }
    ImGui::PopStyleColor(4);
    ImGui::PopFont();

    ImGui::SameLine(0.0f, btnGap);
    ImGui::PushFont(fontSmall_);
    ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleColor(ImGuiCol_Text, ColSkipOffTxt);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::Button(u8"Очистить", ImVec2(clearW, 34.0f)) && !queueItems_.empty()) {
        openClearPlaylistModalRequested_ = true;
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    ImGui::PopFont();

    ImGui::EndChild();
}

void MusicPlayerUI::RenderBottomBar(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgPanel);
    ImGui::BeginChild("##BottomBar", ImVec2(width, height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(wp, ImVec2(wp.x + width, wp.y), ToCol32(ColBorder), 1.0f);

    const TrackItem* current = GetCurrentTrackItem();
    const float volSliderW = 100.0f;
    const float volX = width - volSliderW - 16.0f;
    const float rightZoneStart = volX - 46.0f;
    const float sideW = std::clamp(width * 0.24f, 176.0f, 286.0f);
    const float centerLeft = sideW + 10.0f;
    const float centerRight = std::max(centerLeft + 260.0f, rightZoneStart - 12.0f);
    const float centerW = std::max(260.0f, centerRight - centerLeft);
    const float centerMidX = std::floor((centerLeft + centerRight) * 0.5f);

    // Strictly centered vertically inside bottom bar (equal top & bottom padding)
    const float barMidY = std::floor(height * 0.5f);
    constexpr float kPlaySize = 40.0f;
    constexpr float kPlayHalf = kPlaySize * 0.5f;
    constexpr float kTransportToSeekGap = 6.0f;
    constexpr float kSeekRowH = 18.0f;
    constexpr float kGroupTotalH = kPlaySize + kTransportToSeekGap + kSeekRowH; // 64px
    const float groupTopY = std::floor((height - kGroupTotalH) * 0.5f);         // 11px at 86px bar
    const float rowCY = groupTopY + kPlayHalf;
    const float seekTopY = groupTopY + kPlaySize + kTransportToSeekGap;

    // LEFT: Cover + Title + Artist (vertically centered)
    constexpr float kCoverSz = 54.0f;
    ImGui::SetCursorPos(ImVec2(14.0f, std::floor((height - kCoverSz) * 0.5f)));
    RenderCoverBox(current ? current->coverPath : std::string{}, kCoverSz, 6.0f, "##NowCov");

    const float infoX = 78.0f;
    const float infoMaxW = std::max(40.0f, sideW - infoX - 8.0f);
    if (current) {
        const float textGroupTop = std::floor((height - 38.0f) * 0.5f);
        ImGui::SetCursorPos(ImVec2(infoX, textGroupTop));
        const ImVec2 tPos = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##NowTitleBtn", ImVec2(infoMaxW, 20.0f))) {
            NavigateToAlbum(current->album, current->artist);
        }
        const bool tHover = ImGui::IsItemHovered();
        ImGui::SetCursorScreenPos(tPos);
        DrawTruncatedText(current->title.c_str(), infoMaxW,
            ToCol32(tHover ? ColAccentHover : ColTextPrimary), fontBold_, 15.0f);

        ImGui::SetCursorPos(ImVec2(infoX, textGroupTop + 21.0f));
        const ImVec2 aPos = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##NowArtistBtn", ImVec2(infoMaxW, 18.0f))) {
            NavigateToArtist(current->artist);
        }
        const bool aHover = ImGui::IsItemHovered();
        ImGui::SetCursorScreenPos(aPos);
        DrawTruncatedText(current->artist.c_str(), infoMaxW,
            ToCol32(aHover ? ColTextPrimary : ColTextSecond), fontSmall_, 13.5f);
    } else {
        ImGui::SetCursorPos(ImVec2(infoX, std::floor((height - 16.0f) * 0.5f)));
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextMuted, u8"Ничего не играет");
        ImGui::PopFont();
    }

    // CENTER: STRICTLY MIRROR-SYMMETRIC TRANSPORT
    const bool playing = audio_.HasActiveSound() && audio_.IsPlaying();
    const bool inQueueMode = (playSource_ == PlaySource::Queue);
    const ImVec4 subtleHover(1.0f, 1.0f, 1.0f, 0.07f);
    const ImVec4 subtleActive(1.0f, 1.0f, 1.0f, 0.11f);

    constexpr float kBtnW = 38.0f;
    constexpr float kBtnH = 32.0f;
    constexpr float kInnerGap = 12.0f;
    constexpr float kSideGap = 8.0f;

    const float leftSlot3X = centerMidX - kPlayHalf - kInnerGap - kBtnW;                 // Prev
    const float leftSlot2X = leftSlot3X - kSideGap - kBtnW;                              // Repeat-Count
    const float leftSlot1X = leftSlot2X - kSideGap - kBtnW;                              // Repeat-Off
    const float rightSlot1X = centerMidX + kPlayHalf + kInnerGap;                        // Next
    const float rightSlot2X = rightSlot1X + kBtnW + kSideGap;                            // Order / Shuffle
    const float rightSlot3X = rightSlot2X + kBtnW + kSideGap;                            // Star Rating

    // L1. Repeat-Off (MainList only)
    {
        const bool offActive = !inQueueMode && (repeatOffActive_ || (repeatRemaining_ <= 0));
        ImGui::SetCursorPos(ImVec2(leftSlot1X, rowCY - kBtnH * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, subtleHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, subtleActive);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##RepeatOffBtn", ImVec2(kBtnW, kBtnH))) {
            repeatOffActive_ = true;
            repeatRemaining_ = 0;
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov && inQueueMode) {
            ImGui::SetTooltip(u8"Повтор плейлиста управляется отдельно в панели «Плейлист»");
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        ImVec4 ic = offActive ? ColAccentHover : (hov ? ColTextPrimary : ColTextSecond);
        if (inQueueMode) ic.w *= 0.45f;
        DrawIconRepeat(dl, ImVec2(wp.x + leftSlot1X + kBtnW * 0.5f, wp.y + rowCY), 7.2f, ToCol32(ic), true);
    }

    // L2. Repeat-Count (MainList only — never affects right-panel Playlist)
    {
        const bool countActive = !inQueueMode && (!repeatOffActive_ && repeatRemaining_ > 0);
        ImGui::SetCursorPos(ImVec2(leftSlot2X, rowCY - kBtnH * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, subtleHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, subtleActive);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##RepeatCountBtn", ImVec2(kBtnW, kBtnH))) {
            repeatOffActive_ = false;
            const int nextRep = std::min(999, repeatRemaining_ + 1);
            repeatRemaining_ = nextRep;
            if (nextRep >= 11) {
                repeatModalTargetQueueIdx_ = -1;
                repeatEditValue_ = nextRep;
                openRepeatModalRequested_ = true;
                focusRepeatInput_ = true;
            }
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov && inQueueMode) {
            ImGui::SetTooltip(u8"Повтор плейлиста управляется отдельно в панели «Плейлист»");
        }
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            repeatModalTargetQueueIdx_ = -1;
            repeatEditValue_ = repeatRemaining_;
            openRepeatModalRequested_ = true;
            focusRepeatInput_ = true;
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        ImVec4 ic = countActive ? ColAccentHover : (hov ? ColTextPrimary : ColTextSecond);
        if (inQueueMode) ic.w *= 0.45f;
        DrawIconRepeat(dl, ImVec2(wp.x + leftSlot2X + 12.0f, wp.y + rowCY), 6.2f, ToCol32(ic), false);

        char cntBuf[16];
        std::snprintf(cntBuf, sizeof(cntBuf), "%d", repeatRemaining_);
        const ImVec2 cntSz = fontSmall_->CalcTextSizeA(12.0f, 30.0f, 0.0f, cntBuf);
        dl->AddText(fontSmall_, 12.0f,
            ImVec2(wp.x + leftSlot2X + 22.0f + (14.0f - cntSz.x) * 0.5f, wp.y + rowCY - cntSz.y * 0.5f),
            ToCol32(ic), cntBuf);
    }

    // L3. Prev
    {
        ImGui::SetCursorPos(ImVec2(leftSlot3X, rowCY - kBtnH * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, subtleHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, subtleActive);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##PrevBtn", ImVec2(kBtnW, kBtnH))) {
            PlayPrev();
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        DrawIconPrev(dl, ImVec2(wp.x + leftSlot3X + kBtnW * 0.5f, wp.y + rowCY), 7.4f, ToCol32(ColTextPrimary));
    }

    // CENTER: Circular white Play/Pause button
    ImGui::SetCursorPos(ImVec2(centerMidX - kPlayHalf, rowCY - kPlayHalf));
    if (ImGui::InvisibleButton("##PlayPauseBtn", ImVec2(kPlaySize, kPlaySize))) {
        if (!audio_.HasActiveSound()) {
            if (playSource_ == PlaySource::Queue && !queueItems_.empty()) {
                PlayQueueItem(0);
            } else if (!filteredTrackIndices_.empty()) {
                PlayTrackByIndex(filteredTrackIndices_.front(), &filteredTrackIndices_);
            } else if (!queueItems_.empty()) {
                PlayQueueItem(0);
            }
        } else {
            if (audio_.IsPlaying() && !currentPlayingPath_.empty()) {
                discographyPage_.RecordTrackProgress(currentPlayingPath_, audio_.GetCurrentSeconds(), audio_.GetTotalSeconds(), true);
                SaveCurrentListeningProgress(true);
            }
            audio_.TogglePlayPause();
        }
    }
    const bool ppHover = ImGui::IsItemHovered();
    const ImVec2 ppCenter(wp.x + centerMidX, wp.y + rowCY);
    dl->AddCircleFilled(ppCenter, 19.0f, ToCol32(ppHover ? ColAccentHover : ColTextPrimary), 32);
    if (playing) {
        DrawIconPause(dl, ppCenter, 8.5f, ToCol32(ColBgMain));
    } else {
        DrawIconPlay(dl, ImVec2(ppCenter.x + 1.5f, ppCenter.y), 8.5f, ToCol32(ColBgMain));
    }

    // R1. Next
    {
        ImGui::SetCursorPos(ImVec2(rightSlot1X, rowCY - kBtnH * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, subtleHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, subtleActive);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##NextBtn", ImVec2(kBtnW, kBtnH))) {
            PlayNext();
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        DrawIconNext(dl, ImVec2(wp.x + rightSlot1X + kBtnW * 0.5f, wp.y + rowCY), 7.4f, ToCol32(ColTextPrimary));
    }

    // R2. Order / Shuffle
    {
        ImGui::SetCursorPos(ImVec2(rightSlot2X, rowCY - kBtnH * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, subtleHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, subtleActive);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##OrderShuffleBtn", ImVec2(kBtnW, kBtnH))) {
            shuffleEnabled_ = !shuffleEnabled_;
        }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        const ImVec2 ic(wp.x + rightSlot2X + kBtnW * 0.5f, wp.y + rowCY);
        if (shuffleEnabled_) {
            DrawIconShuffle(dl, ic, 7.4f, ToCol32(ColAccent));
        } else {
            DrawIconArrowDown(dl, ic, 7.2f, ToCol32(hov ? ColTextPrimary : ColTextSecond));
        }
    }

    // R3. Track Rating Star
    {
        const int curRating = current ? current->rating : 0;
        ImGui::SetCursorPos(ImVec2(rightSlot3X, rowCY - kBtnH * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, current ? subtleHover : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, current ? subtleActive : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##BottomRatingBtn", ImVec2(kBtnW, kBtnH)) && current) {
            OpenRatingPopup(current->filePath);
        }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        const ImVec4 starCol = !current
            ? ImVec4(ColTextMuted.x, ColTextMuted.y, ColTextMuted.z, 0.45f)
            : ((curRating > 0) ? RatingAccentColor(curRating) : (hov ? ColTextPrimary : ColTextSecond));

        if (current && curRating > 0) {
            DrawIconStar(dl, ImVec2(wp.x + rightSlot3X + 12.0f, wp.y + rowCY), 5.8f, ToCol32(starCol), true);
            char rBuf[8];
            std::snprintf(rBuf, sizeof(rBuf), "%d", curRating);
            const ImVec2 rSz = fontSmall_->CalcTextSizeA(12.0f, 30.0f, 0.0f, rBuf);
            dl->AddText(fontSmall_, 12.0f,
                ImVec2(wp.x + rightSlot3X + 21.0f + (15.0f - rSz.x) * 0.5f, wp.y + rowCY - rSz.y * 0.5f),
                ToCol32(starCol), rBuf);
        } else {
            DrawIconStar(dl, ImVec2(wp.x + rightSlot3X + kBtnW * 0.5f, wp.y + rowCY), 6.4f, ToCol32(starCol), false);
        }
    }

    // SYMMETRIC SEEK BAR WITH EQUAL FIXED TIME SLOTS (strictly bounded inside center zone)
    const double totalSec = audio_.GetTotalSeconds();
    const double curSec = audio_.GetCurrentSeconds();
    float sliderVal = isSeeking_ ? seekPreviewSec_ : static_cast<float>(curSec);
    const float maxSec = static_cast<float>(std::max(1.0, totalSec));

    constexpr float kTimeSlotW = 54.0f;
    constexpr float kTimeGap = 10.0f;
    const float sliderW = std::max(80.0f, std::min(440.0f, centerW - (kTimeSlotW + kTimeGap) * 2.0f));
    const float sliderX = std::floor(centerMidX - sliderW * 0.5f);

    const std::string curLabel = TextUtil::FormatDuration(isSeeking_ ? static_cast<double>(seekPreviewSec_) : curSec);
    const std::string totLabel = TextUtil::FormatDuration(totalSec);

    const ImVec2 curSz = fontSmall_->CalcTextSizeA(12.5f, kTimeSlotW, 0.0f, curLabel.c_str());
    const float leftTimeX = wp.x + sliderX - kTimeGap - curSz.x;
    dl->AddText(fontSmall_, 12.5f, ImVec2(leftTimeX, wp.y + seekTopY + (kSeekRowH - curSz.y) * 0.5f), ToCol32(ColTextSecond), curLabel.c_str());

    ImGui::SetCursorPos(ImVec2(sliderX, seekTopY));
    CustomSlider("##SeekSlider", &sliderVal, 0.0f, maxSec, sliderW, 4.0f, 6.0f);
    if (ImGui::IsItemActive()) {
        isSeeking_ = true;
        seekPreviewSec_ = sliderVal;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemDeactivated() && isSeeking_)) {
        if (audio_.HasActiveSound()) {
            audio_.SeekSeconds(static_cast<double>(sliderVal));
            if (!currentPlayingPath_.empty()) {
                discographyPage_.RecordTrackProgress(currentPlayingPath_, static_cast<double>(sliderVal), totalSec, true);
                SaveCurrentListeningProgress(true, static_cast<double>(sliderVal), totalSec);
                if (!appSettings_.enableStatsCounting && !currentTrackPlayRecorded_) {
                    if (const TrackItem* curTr = FindTrackByPath(currentPlayingPath_)) {
                        currentTrackPlayRecorded_ = true;
                        library_.RecordListenEvent(*curTr, NowUnixSeconds(), std::max(1.0, static_cast<double>(sliderVal)));
                        statsPage_.MarkDirty();
                    }
                }
            }
        }
        isSeeking_ = false;
    }

    const ImVec2 totSz = fontSmall_->CalcTextSizeA(12.5f, kTimeSlotW, 0.0f, totLabel.c_str());
    const float rightTimeX = wp.x + sliderX + sliderW + kTimeGap;
    dl->AddText(fontSmall_, 12.5f, ImVec2(rightTimeX, wp.y + seekTopY + (kSeekRowH - totSz.y) * 0.5f), ToCol32(ColTextSecond), totLabel.c_str());

    // RIGHT: Mute + Volume slider (vertically centered inside bottom bar)
    ImGui::SetCursorPos(ImVec2(volX - 32.0f, barMidY - 14.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, subtleHover);
    if (ImGui::Button("##MuteBtn", ImVec2(28.0f, 28.0f))) {
        muted_ = !muted_;
        if (muted_) {
            if (volume_ > 0.01f) lastNonZeroVolume_ = volume_;
            volume_ = 0.0f;
        } else {
            volume_ = lastNonZeroVolume_ > 0.01f ? lastNonZeroVolume_ : 0.75f;
        }
        audio_.SetVolume(volume_);
        PersistVolumeSetting(true);
    }
    DrawIconSpeaker(dl, ImVec2(wp.x + volX - 18.0f, wp.y + barMidY), 9.0f, ToCol32(muted_ ? ColDanger : ColTextPrimary), muted_ || volume_ <= 0.001f);
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(volX, barMidY - 9.0f));
    if (CustomSlider("##VolSlider", &volume_, 0.0f, 1.0f, volSliderW, 3.5f, 5.5f)) {
        muted_ = (volume_ <= 0.001f);
        if (!muted_) lastNonZeroVolume_ = volume_;
        audio_.SetVolume(volume_);
        PersistVolumeSetting(false);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        PersistVolumeSetting(true);
    }

    ImGui::EndChild();
}

void MusicPlayerUI::RenderMiniPlayer(float width, float height) {
    miniQueueClientRect_ = { 0, 0, 0, 0 };
    miniVolumeClientRect_ = { 0, 0, 0, 0 };

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.082f, 0.133f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##MiniPlayerRoot", ImVec2(width, height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const ImVec2 wEnd(wp.x + width, wp.y + height);
    const TrackItem* current = GetCurrentTrackItem();

    // Always paint an opaque solid backdrop first to prevent drag/resize/seek transparency flicker
    dl->AddRectFilled(wp, wEnd, IM_COL32(15, 23, 36, 255));

    // 1) Full-bleed Aspect-Fill cover backdrop (entire surface drags natively via WM_NCHITTEST -> HTCAPTION)
    ID3D11ShaderResourceView* coverSrv = nullptr;
    if (current) {
        coverSrv = textures_.GetOriginalCoverTexture(current->filePath);
        if (!coverSrv && !current->coverPath.empty()) {
            coverSrv = textures_.GetOrRequestHD(current->coverPath);
        }
        if (!coverSrv) {
            coverSrv = textures_.GetOrRequest(current->coverPath, current->filePath);
        }
    }

    if (coverSrv) {
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        ComputeTextureAspectFillUv(coverSrv, width, height, uv0, uv1);
        if (ID3D11SamplerState* samp = textures_.GetLinearSampler()) {
            dl->AddCallback(UiApplyLinearSamplerCallback, samp);
            dl->AddImage(SrvToImTex(coverSrv), wp, wEnd, uv0, uv1, IM_COL32_WHITE);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImage(SrvToImTex(coverSrv), wp, wEnd, uv0, uv1, IM_COL32_WHITE);
        }
    } else {
        dl->AddRectFilledMultiColor(
            wp, wEnd,
            IM_COL32(24, 34, 52, 255),
            IM_COL32(18, 24, 36, 255),
            IM_COL32(10, 14, 20, 255),
            IM_COL32(14, 20, 30, 255));
        const float noteR = std::clamp(std::min(width, height) * 0.16f, 24.0f, 52.0f);
        DrawIconNote(dl, ImVec2(wp.x + width * 0.5f, wp.y + height * 0.42f), noteR, IM_COL32(148, 163, 184, 90));
    }

    const float topScrimH = std::clamp(height * 0.22f, 56.0f, 96.0f);
    dl->AddRectFilledMultiColor(
        wp, ImVec2(wEnd.x, wp.y + topScrimH),
        IM_COL32(6, 9, 14, 185),
        IM_COL32(6, 9, 14, 185),
        IM_COL32(6, 9, 14, 0),
        IM_COL32(6, 9, 14, 0));

    const float botMidY = wp.y + height * 0.44f;
    const float botLowY = wp.y + height * 0.72f;
    dl->AddRectFilledMultiColor(
        ImVec2(wp.x, botMidY), ImVec2(wEnd.x, botLowY),
        IM_COL32(6, 8, 12, 0),
        IM_COL32(6, 8, 12, 0),
        IM_COL32(6, 8, 12, 168),
        IM_COL32(6, 8, 12, 168));
    dl->AddRectFilledMultiColor(
        ImVec2(wp.x, botLowY), wEnd,
        IM_COL32(6, 8, 12, 168),
        IM_COL32(6, 8, 12, 168),
        IM_COL32(4, 6, 10, 240),
        IM_COL32(4, 6, 10, 240));

    dl->AddRect(wp, wEnd, IM_COL32(255, 255, 255, 34), 0.0f, 0, 1.0f);

    // 2) 3 circular buttons in top-right corner (x >= clientW - 104 && y <= 36):
    //    "-" (Minimize to taskbar), "□" (Return to full player), and "×" (Close application)
    constexpr float kTopBtnSize = 26.0f;
    constexpr float kTopBtnR = kTopBtnSize * 0.5f;
    constexpr float kTopBtnGap = 6.0f;
    constexpr float topY = 6.0f;
    const float closeX = width - 8.0f - kTopBtnSize;
    const float restoreX = closeX - kTopBtnGap - kTopBtnSize;
    const float minimizeX = restoreX - kTopBtnGap - kTopBtnSize;

    auto drawMiniTopBtn = [&](const char* id, float bx, bool isClose = false) -> std::pair<bool, bool> {
        ImGui::SetCursorPos(ImVec2(bx, topY));
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(kTopBtnSize, kTopBtnSize));
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        const ImVec2 c(wp.x + bx + kTopBtnR, wp.y + topY + kTopBtnR);
        const ImU32 bgCol = (isClose && hov)
            ? IM_COL32(220, 38, 38, 232)
            : IM_COL32(12, 16, 24, hov ? 225 : 165);
        dl->AddCircleFilled(c, kTopBtnR, bgCol, 28);
        dl->AddCircle(c, kTopBtnR,
            (isClose && hov) ? IM_COL32(248, 113, 113, 180) : IM_COL32(255, 255, 255, hov ? 95 : 44),
            28, 1.0f);
        return { clicked, hov };
    };

    {
        auto [clicked, hov] = drawMiniTopBtn("##MiniMinimizeBtn", minimizeX);
        const ImVec2 ic(wp.x + minimizeX + kTopBtnR, wp.y + topY + kTopBtnR);
        DrawIconMinimize(dl, ic, 4.6f, IM_COL32(255, 255, 255, hov ? 255 : 225));
        if (clicked) {
            miniVolumePopupOpen_ = false;
            miniQueuePopupOpen_ = false;
            if (onMinimizeMini_) onMinimizeMini_();
        }
    }
    {
        auto [clicked, hov] = drawMiniTopBtn("##MiniRestoreFullBtn", restoreX);
        const ImVec2 ic(wp.x + restoreX + kTopBtnR, wp.y + topY + kTopBtnR);
        const ImU32 icCol = IM_COL32(255, 255, 255, hov ? 255 : 225);
        dl->AddRect(ImVec2(ic.x - 4.8f, ic.y - 4.8f), ImVec2(ic.x + 4.8f, ic.y + 4.8f), icCol, 1.2f, 0, 1.5f);
        if (clicked) {
            // Defer mode switch cleanly via main.cpp loop outside ImGui::Render() so window never flashes or stretches
            miniVolumePopupOpen_ = false;
            miniQueuePopupOpen_ = false;
            if (onExitMiniMode_) onExitMiniMode_();
        }
    }
    {
        auto [clicked, hov] = drawMiniTopBtn("##MiniCloseAppBtn", closeX, true);
        const ImVec2 ic(wp.x + closeX + kTopBtnR, wp.y + topY + kTopBtnR);
        DrawIconClose(dl, ic, 4.5f, IM_COL32(255, 255, 255, hov ? 255 : 230));
        if (clicked) {
            miniVolumePopupOpen_ = false;
            miniQueuePopupOpen_ = false;
            if (onCloseWindow_) onCloseWindow_();
        }
    }

    // 3) Cover-square layout
    const float padX = std::clamp(width * 0.055f, 14.0f, 24.0f);
    const float innerW = std::max(140.0f, width - padX * 2.0f);

    const std::string titleStr = current ? current->title : std::string(u8"Ничего не играет");
    std::string subStr;
    if (current) {
        subStr = current->artist;
        if (!current->album.empty()) {
            subStr += u8"  •  " + current->album;
        }
    }

    constexpr float kTransportH = 38.0f;
    constexpr float kTextBlockH = 44.0f;
    const float bottomPad = 8.0f;
    const float transportY = height - bottomPad - kTransportH;
    const float sliderBlockY = height - 62.0f;
    const float textBlockY = sliderBlockY - 12.0f - kTextBlockH;
    const float ppSz = 34.0f;
    const float btnSz = 24.0f;

    ImGui::SetCursorPos(ImVec2(padX, textBlockY));
    DrawTruncatedText(titleStr.c_str(), innerW, IM_COL32(255, 255, 255, 255), fontSubHeader_ ? fontSubHeader_ : fontBold_, 18.0f);
    if (!subStr.empty()) {
        ImGui::SetCursorPos(ImVec2(padX, textBlockY + 23.0f));
        DrawTruncatedText(subStr.c_str(), innerW, IM_COL32(226, 232, 240, 215), fontSmall_, 13.0f);
    }

    // 4) Seekbar + current/total times
    const double totalSec = audio_.GetTotalSeconds();
    const double curSec = audio_.GetCurrentSeconds();
    float sliderVal = isSeeking_ ? seekPreviewSec_ : static_cast<float>(curSec);
    const float maxSec = static_cast<float>(std::max(1.0, totalSec));

    ImGui::SetCursorPos(ImVec2(padX, sliderBlockY));
    CustomSlider("##MiniSeekSlider", &sliderVal, 0.0f, maxSec, innerW, 3.5f, 5.5f);
    if (ImGui::IsItemActive()) {
        isSeeking_ = true;
        seekPreviewSec_ = sliderVal;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemDeactivated() && isSeeking_)) {
        if (audio_.HasActiveSound()) {
            audio_.SeekSeconds(static_cast<double>(sliderVal));
            if (!currentPlayingPath_.empty()) {
                discographyPage_.RecordTrackProgress(currentPlayingPath_, static_cast<double>(sliderVal), totalSec, true);
                SaveCurrentListeningProgress(true, static_cast<double>(sliderVal), totalSec);
                if (!appSettings_.enableStatsCounting && !currentTrackPlayRecorded_) {
                    if (const TrackItem* curTr = FindTrackByPath(currentPlayingPath_)) {
                        currentTrackPlayRecorded_ = true;
                        library_.RecordListenEvent(*curTr, NowUnixSeconds(), std::max(1.0, static_cast<double>(sliderVal)));
                        statsPage_.MarkDirty();
                    }
                }
            }
        }
        isSeeking_ = false;
    }

    const std::string curLabel = TextUtil::FormatDuration(isSeeking_ ? static_cast<double>(seekPreviewSec_) : curSec);
    const std::string totLabel = TextUtil::FormatDuration(totalSec);
    constexpr float timeFontSz = 11.0f;
    constexpr float timeOffY = 12.0f;
    const ImVec2 totSz = fontSmall_->CalcTextSizeA(timeFontSz, 80.0f, 0.0f, totLabel.c_str());
    dl->AddText(fontSmall_, timeFontSz, ImVec2(wp.x + padX, wp.y + sliderBlockY + timeOffY), IM_COL32(205, 218, 236, 195), curLabel.c_str());
    dl->AddText(fontSmall_, timeFontSz, ImVec2(wp.x + padX + innerW - totSz.x, wp.y + sliderBlockY + timeOffY), IM_COL32(205, 218, 236, 195), totLabel.c_str());

    // 5) Transport row strictly bound to shared active playback context:
    //    [Volume] [RepeatOff] [RepeatCount] [Prev] [Play/Pause] [Next] [Order/Shuffle] [Queue]
    const bool playing = audio_.IsPlaying();
    const bool inQueueMode = (playSource_ == PlaySource::Queue);
    const float gap = 4.0f;
    const float rowTotalW = btnSz * 7.0f + ppSz + gap * 7.0f;
    float cx = std::floor((width - rowTotalW) * 0.5f);
    const float rowCY = transportY + ppSz * 0.5f;

    auto miniIconBtn = [&](const char* id, float x, float sz) -> std::pair<bool, bool> {
        ImGui::SetCursorPos(ImVec2(x, rowCY - sz * 0.5f));
        const bool clk = ImGui::InvisibleButton(id, ImVec2(sz, sz));
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddCircleFilled(ImVec2(wp.x + x + sz * 0.5f, wp.y + rowCY), sz * 0.5f, IM_COL32(255, 255, 255, 34), 24);
        }
        return { clk, hov };
    };

    const float volBtnX = cx;
    bool volBtnHov = false;
    {
        auto [clk, hov] = miniIconBtn("##MiniVolBtn", cx, btnSz);
        volBtnHov = hov;
        if (clk) {
            miniVolumePopupOpen_ = !miniVolumePopupOpen_;
            if (miniVolumePopupOpen_) miniQueuePopupOpen_ = false;
        }
        DrawIconSpeaker(dl, ImVec2(wp.x + cx + btnSz * 0.5f, wp.y + rowCY), 6.2f,
            ToCol32((muted_ || volume_ <= 0.001f) ? ColDanger : (miniVolumePopupOpen_ ? ColAccentHover : ImVec4(1, 1, 1, hov ? 1.0f : 0.85f))),
            muted_ || volume_ <= 0.001f);
        cx += btnSz + gap;
    }

    {
        const bool hasValidQ = inQueueMode && currentQueueIndex_ >= 0 && static_cast<size_t>(currentQueueIndex_) < queueItems_.size();
        const bool offActive = hasValidQ
            ? (queueItems_[static_cast<size_t>(currentQueueIndex_)].repeatCount <= 1)
            : (repeatOffActive_ || repeatRemaining_ == 0);
        auto [clk, hov] = miniIconBtn("##MiniRepeatOffBtn", cx, btnSz);
        if (clk) {
            if (hasValidQ) {
                auto& qi = queueItems_[static_cast<size_t>(currentQueueIndex_)];
                qi.repeatCount = 1;
                qi.remainingRepeats = 1;
            } else {
                repeatOffActive_ = true;
                repeatRemaining_ = 0;
            }
        }
        const ImVec4 ic = offActive ? ColAccentHover : ImVec4(1, 1, 1, hov ? 1.0f : 0.72f);
        DrawIconRepeat(dl, ImVec2(wp.x + cx + btnSz * 0.5f, wp.y + rowCY), 6.0f, ToCol32(ic), true);
        cx += btnSz + gap;
    }

    {
        const bool hasValidQ = inQueueMode && currentQueueIndex_ >= 0 && static_cast<size_t>(currentQueueIndex_) < queueItems_.size();
        const int activeRepCount = hasValidQ
            ? std::max(0, queueItems_[static_cast<size_t>(currentQueueIndex_)].repeatCount - 1)
            : (repeatOffActive_ ? 0 : repeatRemaining_);
        const bool countActive = (activeRepCount > 0);
        auto [clk, hov] = miniIconBtn("##MiniRepeatCountBtn", cx, btnSz);
        if (clk) {
            if (hasValidQ) {
                auto& qi = queueItems_[static_cast<size_t>(currentQueueIndex_)];
                const int nextRep = std::min(999, qi.repeatCount + 1);
                qi.repeatCount = nextRep;
                qi.remainingRepeats = std::min(999, qi.remainingRepeats + 1);
                if (nextRep >= 11) {
                    repeatModalTargetQueueIdx_ = currentQueueIndex_;
                    repeatEditValue_ = nextRep;
                    openRepeatModalRequested_ = true;
                    focusRepeatInput_ = true;
                }
            } else {
                repeatOffActive_ = false;
                const int nextRep = std::min(999, repeatRemaining_ + 1);
                repeatRemaining_ = nextRep;
                if (nextRep >= 11) {
                    repeatModalTargetQueueIdx_ = -1;
                    repeatEditValue_ = nextRep;
                    openRepeatModalRequested_ = true;
                    focusRepeatInput_ = true;
                }
            }
        }
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (hasValidQ) {
                repeatModalTargetQueueIdx_ = currentQueueIndex_;
                repeatEditValue_ = queueItems_[static_cast<size_t>(currentQueueIndex_)].repeatCount;
            } else {
                repeatModalTargetQueueIdx_ = -1;
                repeatEditValue_ = repeatRemaining_;
            }
            openRepeatModalRequested_ = true;
            focusRepeatInput_ = true;
        }
        const ImVec2 rc(wp.x + cx + btnSz * 0.5f, wp.y + rowCY);
        const ImVec4 ic = countActive ? ColAccentHover : ImVec4(1, 1, 1, hov ? 1.0f : 0.76f);
        DrawIconRepeat(dl, rc, 6.0f, ToCol32(ic), false);
        if (countActive) {
            char badge[16];
            std::snprintf(badge, sizeof(badge), "x%d", hasValidQ ? queueItems_[static_cast<size_t>(currentQueueIndex_)].repeatCount : repeatRemaining_);
            const ImVec2 bSz = fontSmall_->CalcTextSizeA(9.5f, 40.0f, 0.0f, badge);
            const ImVec2 bMin(rc.x + 1.0f, rc.y - btnSz * 0.5f - 2.0f);
            const ImVec2 bMax(bMin.x + bSz.x + 5.0f, bMin.y + 11.0f);
            dl->AddRectFilled(bMin, bMax, IM_COL32(37, 99, 235, 240), 5.0f);
            dl->AddText(fontSmall_, 9.5f, ImVec2(bMin.x + 2.5f, bMin.y + (11.0f - bSz.y) * 0.5f), IM_COL32_WHITE, badge);
        }
        cx += btnSz + gap;
    }

    {
        auto [clk, hov] = miniIconBtn("##MiniPrev", cx, btnSz);
        if (clk) PlayPrev();
        DrawIconPrev(dl, ImVec2(wp.x + cx + btnSz * 0.5f, wp.y + rowCY), 6.2f,
            IM_COL32(255, 255, 255, hov ? 255 : 235));
        cx += btnSz + gap;
    }

    {
        ImGui::SetCursorPos(ImVec2(cx, rowCY - ppSz * 0.5f));
        const bool clk = ImGui::InvisibleButton("##MiniPlayPause", ImVec2(ppSz, ppSz));
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec2 pc(wp.x + cx + ppSz * 0.5f, wp.y + rowCY);
        dl->AddCircleFilled(pc, ppSz * 0.5f, ToCol32(hov ? ColAccentHover : ImVec4(1, 1, 1, 1)), 32);
        if (playing) {
            DrawIconPause(dl, pc, 7.4f, IM_COL32(12, 16, 22, 255));
        } else {
            DrawIconPlay(dl, ImVec2(pc.x + 1.0f, pc.y), 7.4f, IM_COL32(12, 16, 22, 255));
        }
        if (clk) {
            if (!audio_.HasActiveSound()) {
                if (playSource_ == PlaySource::Queue && !queueItems_.empty()) {
                    PlayQueueItem(0);
                } else if (!filteredTrackIndices_.empty()) {
                    PlayTrackByIndex(filteredTrackIndices_.front(), &filteredTrackIndices_);
                } else if (!queueItems_.empty()) {
                    PlayQueueItem(0);
                }
            } else {
                if (audio_.IsPlaying() && !currentPlayingPath_.empty()) {
                    discographyPage_.RecordTrackProgress(currentPlayingPath_, audio_.GetCurrentSeconds(), audio_.GetTotalSeconds(), true);
                    SaveCurrentListeningProgress(true);
                }
                audio_.TogglePlayPause();
            }
        }
        cx += ppSz + gap;
    }

    {
        auto [clk, hov] = miniIconBtn("##MiniNext", cx, btnSz);
        if (clk) PlayNext();
        DrawIconNext(dl, ImVec2(wp.x + cx + btnSz * 0.5f, wp.y + rowCY), 6.2f,
            IM_COL32(255, 255, 255, hov ? 255 : 235));
        cx += btnSz + gap;
    }

    {
        auto [clk, hov] = miniIconBtn("##MiniShuffle", cx, btnSz);
        if (clk) shuffleEnabled_ = !shuffleEnabled_;
        const ImVec2 ic(wp.x + cx + btnSz * 0.5f, wp.y + rowCY);
        if (shuffleEnabled_) {
            DrawIconShuffle(dl, ic, 6.2f, ToCol32(ColAccentHover));
        } else {
            DrawIconArrowDown(dl, ic, 6.2f, IM_COL32(255, 255, 255, hov ? 255 : 200));
        }
        cx += btnSz + gap;
    }

    {
        auto [clk, hov] = miniIconBtn("##MiniQueueBtn", cx, btnSz);
        if (clk) {
            miniQueuePopupOpen_ = !miniQueuePopupOpen_;
            if (miniQueuePopupOpen_) miniVolumePopupOpen_ = false;
        }
        DrawIconQueue(dl, ImVec2(wp.x + cx + btnSz * 0.5f, wp.y + rowCY), 5.8f,
            ToCol32(miniQueuePopupOpen_ ? ColAccentHover : ImVec4(1, 1, 1, hov ? 1.0f : 0.82f)));
    }

    ImGui::EndChild();

    // 6) Floating Volume Overlay (client rect exposed for WM_NCHITTEST)
    bool volOverlayHovered = false;
    if (miniVolumePopupOpen_) {
        const float popW = 166.0f;
        const float popH = 42.0f;
        const float popX = std::clamp(wp.x + volBtnX + btnSz * 0.5f - popW * 0.5f, wp.x + 10.0f, wp.x + width - popW - 10.0f);
        const float popY = std::max(wp.y + 36.0f, wp.y + transportY - popH - 6.0f);
        miniVolumeClientRect_ = {
            static_cast<LONG>(popX), static_cast<LONG>(popY),
            static_cast<LONG>(popX + popW), static_cast<LONG>(popY + popH)
        };

        ImGui::SetNextWindowPos(ImVec2(popX, popY), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(popW, popH), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.063f, 0.086f, 0.125f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.22f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 7.0f));
        constexpr ImGuiWindowFlags kPopFlags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##MiniVolOverlay", nullptr, kPopFlags)) {
            volOverlayHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_ChildWindows);
            ImDrawList* vdl = ImGui::GetWindowDrawList();
            const ImVec2 vpMin = ImGui::GetWindowPos();
            ImGui::SetCursorPos(ImVec2(8.0f, 8.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.10f));
            if (ImGui::Button("##MiniMuteToggle", ImVec2(26.0f, 26.0f))) {
                muted_ = !muted_;
                if (muted_) {
                    if (volume_ > 0.01f) lastNonZeroVolume_ = volume_;
                    volume_ = 0.0f;
                } else {
                    volume_ = lastNonZeroVolume_ > 0.01f ? lastNonZeroVolume_ : 0.75f;
                }
                audio_.SetVolume(volume_);
                PersistVolumeSetting(true);
            }
            DrawIconSpeaker(vdl, ImVec2(vpMin.x + 21.0f, vpMin.y + 21.0f), 6.8f,
                ToCol32((muted_ || volume_ <= 0.001f) ? ColDanger : ColTextPrimary),
                muted_ || volume_ <= 0.001f);
            ImGui::PopStyleColor(2);

            ImGui::SetCursorPos(ImVec2(40.0f, 12.0f));
            if (CustomSlider("##MiniVolSlider", &volume_, 0.0f, 1.0f, popW - 54.0f, 4.0f, 6.0f)) {
                muted_ = (volume_ <= 0.001f);
                if (!muted_) lastNonZeroVolume_ = volume_;
                audio_.SetVolume(volume_);
                PersistVolumeSetting(false);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                PersistVolumeSetting(true);
            }
            if (ImGui::IsItemActive()) volOverlayHovered = true;
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !volOverlayHovered && !volBtnHov) {
            miniVolumePopupOpen_ = false;
        }
    }

    if (miniVolumePopupOpen_ || volBtnHov || volOverlayHovered) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (std::abs(wheel) > 0.001f) {
            volume_ = std::clamp(volume_ + wheel * 0.05f, 0.0f, 1.0f);
            muted_ = (volume_ <= 0.001f);
            if (!muted_) lastNonZeroVolume_ = volume_;
            audio_.SetVolume(volume_);
            PersistVolumeSetting(false);
        }
    }

    // 7) Floating "Очередь воспроизведения" overlay bound strictly to shared playback context
    //    (WM_NCHITTEST handles header drag when y <= qr.top + 34 && x < qr.right - 36, scroll area returns HTCLIENT)
    if (miniQueuePopupOpen_) {
        const float qW = std::min(std::max(236.0f, width - 20.0f), 320.0f);
        const float qH = std::min(std::max(140.0f, height - 110.0f), 320.0f);
        const float qX = std::clamp(wp.x + (width - qW) * 0.5f, wp.x + 10.0f, wp.x + width - qW - 10.0f);
        const float qY = std::max(wp.y + 38.0f, wp.y + sliderBlockY - qH - 10.0f);
        miniQueueClientRect_ = {
            static_cast<LONG>(qX), static_cast<LONG>(qY),
            static_cast<LONG>(qX + qW), static_cast<LONG>(qY + qH)
        };

        ImGui::SetNextWindowPos(ImVec2(qX, qY), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(qW, qH), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.086f, 0.145f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.24f, 0.34f, 0.50f, 0.45f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
        constexpr ImGuiWindowFlags kQFlags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##MiniQueueOverlay", nullptr, kQFlags)) {
            ImDrawList* odl = ImGui::GetWindowDrawList();
            const ImVec2 oPos = ImGui::GetWindowPos();

            ImGui::SetCursorPos(ImVec2(12.0f, 10.0f));
            ImGui::PushFont(fontBold_);
            ImGui::TextColored(ColTextPrimary, u8"Очередь воспроизведения");
            ImGui::PopFont();
            ImGui::SetCursorPos(ImVec2(qW - 34.0f, 6.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.10f));
            if (ImGui::Button("##MiniQCloseBtn", ImVec2(24.0f, 24.0f))) {
                miniQueuePopupOpen_ = false;
            }
            DrawIconClose(odl, ImVec2(oPos.x + qW - 22.0f, oPos.y + 18.0f), 4.4f, ToCol32(ColTextSecond));
            ImGui::PopStyleColor(2);

            const bool showExplicitQueue = (playSource_ == PlaySource::Queue && !queueItems_.empty());
            const float listH = std::max(60.0f, qH - 44.0f);

            ImGui::SetCursorPos(ImVec2(10.0f, 36.0f));
            ImGui::BeginChild("##MiniQueueListScroll", ImVec2(qW - 20.0f, listH), ImGuiChildFlags_None);

            const std::string normCur = TextUtil::NormalizePathForCompare(currentPlayingPath_);
            auto drawQueueEntry = [&](int rowId, const TrackItem* meta, const std::string& path, bool isCur, int repCnt, const std::function<void()>& onClick) {
                ImGui::PushID(rowId);
                const float rW = ImGui::GetContentRegionAvail().x;
                const float rH = 40.0f;
                const ImVec2 rMin = ImGui::GetCursorScreenPos();
                const ImVec2 rMax(rMin.x + rW, rMin.y + rH);
                if (ImGui::Selectable("##MiniQRow", isCur, ImGuiSelectableFlags_None, ImVec2(rW, rH))) {
                    onClick();
                }
                ImDrawList* qdl = ImGui::GetWindowDrawList();
                const std::string durTxt = (meta && meta->durationSeconds > 0.0) ? TextUtil::FormatDuration(meta->durationSeconds) : std::string("0:00");
                const ImVec2 dSz = fontSmall_->CalcTextSizeA(11.5f, 48.0f, 0.0f, durTxt.c_str());
                const float durX = rMax.x - 6.0f - dSz.x;
                qdl->AddText(fontSmall_, 11.5f, ImVec2(durX, rMin.y + (rH - dSz.y) * 0.5f), ToCol32(ColTextSecond), durTxt.c_str());

                float rightCursorX = durX - 8.0f;
                if (repCnt > 1) {
                    char repBuf[16];
                    std::snprintf(repBuf, sizeof(repBuf), "x%d", repCnt);
                    const ImVec2 rbSz = fontSmall_->CalcTextSizeA(11.0f, 42.0f, 0.0f, repBuf);
                    const float pillW = rbSz.x + 12.0f;
                    const float pillH = 20.0f;
                    const ImVec2 pMin(rightCursorX - pillW, rMin.y + (rH - pillH) * 0.5f);
                    const ImVec2 pMax(rightCursorX, pMin.y + pillH);
                    qdl->AddRectFilled(pMin, pMax, IM_COL32(30, 88, 168, 225), 6.0f);
                    qdl->AddText(fontSmall_, 11.0f, ImVec2(pMin.x + 6.0f, pMin.y + (pillH - rbSz.y) * 0.5f), IM_COL32(235, 246, 255, 255), repBuf);
                    rightCursorX = pMin.x - 8.0f;
                }

                const float textMaxW = std::max(40.0f, rightCursorX - (rMin.x + 8.0f));
                if (meta && !meta->title.empty()) {
                    DrawTruncatedTextAt(qdl, fontBold_, 13.0f, ImVec2(rMin.x + 8.0f, rMin.y + 4.0f), textMaxW,
                        ToCol32(isCur ? ColAccentHover : ColTextPrimary), meta->title.c_str());
                    DrawTruncatedTextAt(qdl, fontSmall_, 11.5f, ImVec2(rMin.x + 8.0f, rMin.y + 21.0f), textMaxW,
                        ToCol32(ColTextSecond), meta->artist.c_str());
                } else {
                    const std::string fn = TextUtil::WideToUtf8(std::filesystem::path(TextUtil::Utf8ToWide(path)).stem().wstring());
                    DrawTruncatedTextAt(qdl, fontBold_, 13.0f, ImVec2(rMin.x + 8.0f, rMin.y + 11.0f), textMaxW,
                        ToCol32(isCur ? ColAccentHover : ColTextPrimary), fn.c_str());
                }
                ImGui::PopID();
            };

            if (showExplicitQueue) {
                for (size_t qi = 0; qi < queueItems_.size(); ++qi) {
                    const auto& qItem = queueItems_[qi];
                    const TrackItem* tr = FindTrackByPath(qItem.filePath);
                    TrackItem discoTmp;
                    const bool hasDisco = (!tr && discographyPage_.LookupTrackInfo(qItem.filePath, discoTmp));
                    const TrackItem* meta = tr ? tr : (hasDisco ? &discoTmp : nullptr);
                    const bool isCur = (currentQueueIndex_ == static_cast<int>(qi));
                    drawQueueEntry(static_cast<int>(qi), meta, qItem.filePath, isCur, qItem.repeatCount, [&]() {
                        if (hasDisco) UpdateFallbackCurrentTrack(qItem.filePath, &discoTmp);
                        PlayQueueItem(static_cast<int>(qi));
                    });
                }
            } else if (!playbackContextPaths_.empty()) {
                for (size_t ci = 0; ci < playbackContextPaths_.size(); ++ci) {
                    const std::string& p = playbackContextPaths_[ci];
                    const TrackItem* tr = FindTrackByPath(p);
                    TrackItem discoTmp;
                    const bool hasDisco = (!tr && discographyPage_.LookupTrackInfo(p, discoTmp));
                    const TrackItem* meta = tr ? tr : (hasDisco ? &discoTmp : nullptr);
                    const bool isCur = (!normCur.empty() && TextUtil::NormalizePathForCompare(p) == normCur);
                    drawQueueEntry(static_cast<int>(10000 + ci), meta, p, isCur, 1, [&]() {
                        if (hasDisco) UpdateFallbackCurrentTrack(p, &discoTmp);
                        StartPlaybackFile(p, PlaySource::MainList, -1);
                    });
                }
            } else if (!queueItems_.empty()) {
                for (size_t qi = 0; qi < queueItems_.size(); ++qi) {
                    const auto& qItem = queueItems_[qi];
                    const TrackItem* tr = FindTrackByPath(qItem.filePath);
                    TrackItem discoTmp;
                    const bool hasDisco = (!tr && discographyPage_.LookupTrackInfo(qItem.filePath, discoTmp));
                    const TrackItem* meta = tr ? tr : (hasDisco ? &discoTmp : nullptr);
                    const bool isCur = (!normCur.empty() && TextUtil::NormalizePathForCompare(qItem.filePath) == normCur);
                    drawQueueEntry(static_cast<int>(20000 + qi), meta, qItem.filePath, isCur, qItem.repeatCount, [&]() {
                        if (hasDisco) UpdateFallbackCurrentTrack(qItem.filePath, &discoTmp);
                        PlayQueueItem(static_cast<int>(qi));
                    });
                }
            } else {
                ImGui::Dummy(ImVec2(0.0f, 12.0f));
                ImGui::PushFont(fontSmall_);
                ImGui::TextColored(ColTextMuted, u8"Список воспроизведения пуст.");
                ImGui::PopFont();
            }
            ImGui::EndChild();
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
    }
}

void MusicPlayerUI::RenderRepeatCountModal() {
    constexpr const char* kModalId = "RepeatCountModal";
    if (openRepeatModalRequested_) {
        openRepeatModalRequested_ = false;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const bool compactMini = miniModeActive_;
    const float targetW = compactMini
        ? std::max(228.0f, std::min(308.0f, vp->Size.x - 16.0f))
        : 360.0f;
    const float padX = compactMini ? 14.0f : 20.0f;
    ImGui::SetNextWindowPos(vp->GetCenter(), compactMini ? ImGuiCond_Always : ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(targetW, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleColor(ImGuiCol_TitleBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ColBgPanel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padX, compactMini ? 12.0f : 16.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags modalFlags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    repeatModalOpen_ = false;
    if (ImGui::BeginPopupModal(kModalId, &open, modalFlags)) {
        repeatModalOpen_ = true;
        const ImVec2 winPos = ImGui::GetWindowPos();
        const float winW = ImGui::GetWindowWidth();
        const bool isQueueTarget = (repeatModalTargetQueueIdx_ >= 0 && repeatModalTargetQueueIdx_ < static_cast<int>(queueItems_.size()));

        ImGui::PushFont(fontBold_);
        ImGui::TextColored(ColTextPrimary, u8"Настройка повторов");
        ImGui::PopFont();
        const float afterTitleY = ImGui::GetCursorPosY();

        // Top-right close X button
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + winW - (padX + 18.0f), winPos.y + (compactMini ? 9.0f : 12.0f)));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        if (ImGui::Button("##CloseRepeatModal", ImVec2(24.0f, 24.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            repeatModalTargetQueueIdx_ = -1;
            ImGui::CloseCurrentPopup();
        }
        DrawIconClose(ImGui::GetWindowDrawList(),
            ImVec2(winPos.x + winW - (padX + 6.0f), winPos.y + (compactMini ? 21.0f : 24.0f)), 4.5f, ToCol32(ColTextSecond));
        ImGui::PopStyleColor(2);

        ImGui::SetCursorPosY(std::max(afterTitleY, compactMini ? 34.0f : 40.0f));

        ImGui::Dummy(ImVec2(0.0f, 3.0f));
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextSecond,
            isQueueTarget ? u8"Повторов для трека в очереди (минимум 1):"
                          : u8"Введите число повторов (0 — без повтора):");
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        const int minVal = isQueueTarget ? 1 : 0;
        const float innerW = std::max(180.0f, winW - padX * 2.0f);
        const float stepBtnW = compactMini ? 32.0f : 36.0f;
        const float stepGap = 6.0f;

        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button("-##RepeatStepMinus", ImVec2(stepBtnW, 32.0f))) {
            repeatEditValue_ = std::clamp(repeatEditValue_ - 1, minVal, 999);
        }
        ImGui::SameLine(0.0f, stepGap);

        if (focusRepeatInput_) {
            ImGui::SetKeyboardFocusHere();
            focusRepeatInput_ = false;
        }
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ColBgCard);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
        ImGui::SetNextItemWidth(std::max(70.0f, innerW - (stepBtnW + stepGap) * 2.0f));
        const bool enterPressed = ImGui::InputInt(
            "##RepeatCountInput", &repeatEditValue_, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue);
        repeatEditValue_ = std::clamp(repeatEditValue_, minVal, 999);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        ImGui::SameLine(0.0f, stepGap);
        if (ImGui::Button("+##RepeatStepPlus", ImVec2(stepBtnW, 32.0f))) {
            repeatEditValue_ = std::clamp(repeatEditValue_ + 1, minVal, 999);
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);

        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        // Quick preset buttons: 0, 5, 10, 20, 50
        constexpr int kPresets[5] = { 0, 5, 10, 20, 50 };
        const float presetGap = compactMini ? 4.0f : 6.0f;
        const float presetW = (innerW - presetGap * 4.0f) / 5.0f;
        ImGui::PushFont(fontSmall_);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        for (int pIdx = 0; pIdx < 5; ++pIdx) {
            if (pIdx > 0) ImGui::SameLine(0.0f, presetGap);
            const int pv = kPresets[pIdx];
            const bool activePreset = (repeatEditValue_ == pv);
            const bool disabledPreset = (isQueueTarget && pv == 0);
            ImGui::BeginDisabled(disabledPreset);
            ImGui::PushStyleColor(ImGuiCol_Button, activePreset ? ColAccent : ColBgCard);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, activePreset ? ColAccentHover : ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_Border, activePreset ? ColAccentHover : ColBorderSoft);
            char pLabel[16];
            std::snprintf(pLabel, sizeof(pLabel), "%d##repPreset%d", pv, pv);
            if (ImGui::Button(pLabel, ImVec2(presetW, 28.0f))) {
                repeatEditValue_ = pv;
            }
            ImGui::PopStyleColor(3);
            ImGui::EndDisabled();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        auto applyAndClose = [&]() {
            const int clampedVal = std::clamp(repeatEditValue_, minVal, 999);
            if (isQueueTarget) {
                QueueItem& qi = queueItems_[repeatModalTargetQueueIdx_];
                qi.repeatCount = clampedVal;
                qi.remainingRepeats = clampedVal;
            } else {
                repeatRemaining_ = clampedVal;
                repeatOffActive_ = (repeatRemaining_ == 0);
            }
            repeatModalTargetQueueIdx_ = -1;
            ImGui::CloseCurrentPopup();
        };

        const float btnGap = 8.0f;
        const float saveW = compactMini ? 104.0f : 116.0f;
        const float cancelW = compactMini ? 82.0f : 92.0f;
        const float rightStart = winW - padX - saveW - cancelW - btnGap;
        ImGui::SetCursorPosX(std::max(padX, rightStart));

        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена", ImVec2(cancelW, 30.0f))) {
            repeatModalTargetQueueIdx_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);

        ImGui::SameLine(0.0f, btnGap);

        ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontBold_);
        if (ImGui::Button(u8"Применить", ImVec2(saveW, 30.0f)) || enterPressed) {
            applyAndClose();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);
}

void MusicPlayerUI::RenderRatingPopup() {
    constexpr const char* kPopupId = "TrackRatingPopup";
    if (openRatingPopupRequested_) {
        openRatingPopupRequested_ = false;
        ImGui::OpenPopup(kPopupId);
    }

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.086f, 0.114f, 0.149f, 0.99f));
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 12.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);

    if (ImGui::BeginPopup(kPopupId)) {
        const int currentRating = ratingPopupIsAlbum_
            ? library_.GetAlbumRating(ratingPopupArtistLower_, ratingPopupAlbumLower_)
            : GetTrackRating(ratingPopupTrackPath_);
        const float cellW = 34.0f;
        const float cellH = 32.0f;
        const float gap = 6.0f;

        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushFont(fontBold_);

        for (int row = 0; row < 2; ++row) {
            for (int col = 0; col < 5; ++col) {
                const int val = row * 5 + col + 1;
                if (col > 0) ImGui::SameLine(0.0f, gap);

                ImVec4 bg, hov, brd, txt;
                GetRatingButtonColors(val, val == currentRating, bg, hov, brd, txt);
                ImGui::PushStyleColor(ImGuiCol_Button, bg);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hov);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, hov);
                ImGui::PushStyleColor(ImGuiCol_Border, brd);
                ImGui::PushStyleColor(ImGuiCol_Text, txt);

                char label[16];
                std::snprintf(label, sizeof(label), "%d##rate_%d", val, val);
                if (ImGui::Button(label, ImVec2(cellW, cellH))) {
                    if (ratingPopupIsAlbum_) {
                        library_.SetAlbumRating(ratingPopupArtistLower_, ratingPopupAlbumLower_, val);
                        SyncLibraryIfNeeded();
                    } else {
                        SetTrackRating(ratingPopupTrackPath_, val);
                    }
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleColor(5);
            }
        }

        ImGui::PopFont();

        // Compact reset button (0)
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        const float totalW = cellW * 5.0f + gap * 4.0f;
        ImGui::PushStyleColor(ImGuiCol_Button, currentRating == 0 ? ColBgCardHover : ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, ColTextSecond);
        ImGui::PushFont(fontSmall_);
        if (ImGui::Button(u8"Сбросить оценку", ImVec2(totalW, 28.0f))) {
            if (ratingPopupIsAlbum_) {
                library_.SetAlbumRating(ratingPopupArtistLower_, ratingPopupAlbumLower_, 0);
                SyncLibraryIfNeeded();
            } else {
                SetTrackRating(ratingPopupTrackPath_, 0);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopFont();
        ImGui::PopStyleColor(5);
        ImGui::PopStyleVar(2);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void MusicPlayerUI::RenderListenLaterTab() {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##ListenLaterScroll", ImVec2(0, 0), ImGuiChildFlags_None);
    ImGui::PopStyleColor();

    // Accept drag & drop of tracks or albums directly into Listen Later
    const std::string titleText = u8"Слушать позже";
    const float padX = 20.0f;
    const float availW = std::max(240.0f, ImGui::GetContentRegionAvail().x);

    // Header row
    ImGui::SetCursorPos(ImVec2(padX, 16.0f));
    ImGui::PushFont(fontHeader_);
    ImGui::TextColored(ColTextPrimary, "%s", titleText.c_str());
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(padX, 46.0f));
    ImGui::PushFont(fontSmall_);
    const std::string meta = TextUtil::FormatAlbumCountRu(listenLaterAlbums_.size()) +
        u8"  •  " + TextUtil::FormatTrackCountRu(listenLaterTracks_.size());
    ImGui::TextColored(ColTextMuted, "%s", meta.c_str());
    ImGui::PopFont();

    std::vector<size_t> tabTrackIndices;
    tabTrackIndices.reserve(listenLaterTracks_.size());
    for (const auto& p : listenLaterTracks_) {
        auto it = pathToIndex_.find(p);
        if (it != pathToIndex_.end()) {
            tabTrackIndices.push_back(it->second);
        }
    }

    ImGui::SetCursorPos(ImVec2(padX, 74.0f));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(wp.x + padX, wp.y + 72.0f), ImVec2(wp.x + availW - padX, wp.y + 72.0f), ToCol32(ColBorder), 1.0f);

    float curY = 88.0f;
    if (appSettings_.showCurrentlyListening && appSettings_.currentlyListeningInListenLater) {
        curY += RenderCurrentlyListeningSection(padX, std::max(200.0f, availW - padX * 2.0f), curY);
    }

    if (listenLaterAlbums_.empty() && tabTrackIndices.empty()) {
        ImGui::SetCursorPos(ImVec2(padX, curY + 24.0f));
        ImGui::PushFont(fontBody_);
        ImGui::TextColored(ColTextMuted,
            u8"Список «Слушать позже» пока пуст.\n\nНажмите ПКМ по любому треку или альбому и выберите «Добавить в „Слушать позже“»\nили перетащите трек/альбом прямо на вкладку «СЛУШАТЬ ПОЗЖЕ».");
        ImGui::PopFont();
        ImGui::EndChild();
        return;
    }

    // Saved albums section
    if (!listenLaterAlbums_.empty()) {
        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImGui::PushFont(fontBold_);
        ImGui::TextColored(ColTextSecond, u8"АЛЬБОМЫ (%zu)", listenLaterAlbums_.size());
        ImGui::PopFont();
        curY += 28.0f;

        const float cardW = 156.0f;
        const float cardH = cardW + 62.0f;
        const float gap = 14.0f;
        const int cols = std::max(1, static_cast<int>((availW - padX * 2.0f + gap) / (cardW + gap)));

        std::string removeAlbumTitleLower;
        std::string removeAlbumArtistLower;

        for (int i = 0; i < static_cast<int>(listenLaterAlbums_.size()); ++i) {
            const SavedAlbumRef& ref = listenLaterAlbums_[static_cast<size_t>(i)];
            const AlbumItem* found = nullptr;
            for (const auto& a : allAlbums_) {
                if (a.titleLower == ref.titleLower && a.artistLower == ref.artistLower) {
                    found = &a;
                    break;
                }
            }

            const int col = i % cols;
            const int row = i / cols;
            const float cx = padX + col * (cardW + gap);
            const float cy = curY + row * (cardH + gap);

            ImGui::PushID(10000 + i);
            ImGui::SetCursorPos(ImVec2(cx, cy));
            const ImVec2 cardMin = ImGui::GetCursorScreenPos();
            const ImVec2 cardMax(cardMin.x + cardW, cardMin.y + cardH);

            ImGui::SetNextItemAllowOverlap();
            ImGui::InvisibleButton("##LLAlbCard", ImVec2(cardW, cardH));
            const bool hov = ImGui::IsItemHovered();
            const bool dbl = hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            const bool clk = ImGui::IsItemClicked(ImGuiMouseButton_Left);

            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                std::vector<uint32_t> payloadWords;
                payloadWords.push_back(0);
                for (size_t ti = 0; ti < allTracks_.size(); ++ti) {
                    if (allTracks_[ti].albumLower == ref.titleLower && allTracks_[ti].artistLower == ref.artistLower) {
                        payloadWords.push_back(static_cast<uint32_t>(ti));
                    }
                }
                payloadWords[0] = static_cast<uint32_t>(payloadWords.size() - 1);
                ImGui::SetDragDropPayload("DND_ALBUM_TRACKS", payloadWords.data(), payloadWords.size() * sizeof(uint32_t));
                const std::string pTitle = found ? found->title : (ref.title.empty() ? ref.titleLower : ref.title);
                const std::string pArtist = found ? found->artist : ref.artist;
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
                RenderCoverBox(found ? found->coverPath : std::string{}, 44.0f, 6.0f, "##LLAlbDragCov");
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::BeginGroup();
                ImGui::PushFont(fontBold_);
                ImGui::TextColored(ColTextPrimary, "%s", pTitle.c_str());
                ImGui::PopFont();
                ImGui::PushFont(fontSmall_);
                ImGui::TextColored(ColTextSecond, "%s", pArtist.c_str());
                ImGui::TextColored(ColAccentHover, u8"%s — в плейлист",
                    TextUtil::FormatTrackCountRu(payloadWords.size() - 1).c_str());
                ImGui::PopFont();
                ImGui::EndGroup();
                ImGui::PopStyleVar();
                ImGui::EndDragDropSource();
            }

            dl->AddRectFilled(cardMin, cardMax, ToCol32(hov ? ColBgCardHover : ColBgCard), 10.0f);
            dl->AddRect(cardMin, cardMax, ToCol32(hov ? ColAccent : ColBorder), 10.0f, 0, hov ? 1.4f : 1.0f);

            ImGui::SetCursorPos(ImVec2(cx + 8.0f, cy + 8.0f));
            RenderCoverBox(found ? found->coverPath : std::string{}, cardW - 16.0f, 8.0f, "##llacov");

            // Green "Прослушано" badge on album cover when completed and kept in Listen Later
            const std::string albKey = ref.artistLower + "\n" + ref.titleLower;
            if (listenLaterListenedAlbums_.find(albKey) != listenLaterListenedAlbums_.end()) {
                const char* badgeTxt = u8"Прослушано";
                const ImVec2 bSz = fontSmall_->CalcTextSizeA(11.5f, 120.0f, 0.0f, badgeTxt);
                const ImVec2 bMin(cardMin.x + 12.0f, cardMin.y + 12.0f);
                const ImVec2 bMax(bMin.x + bSz.x + 14.0f, bMin.y + 20.0f);
                dl->AddRectFilled(bMin, bMax, IM_COL32(20, 83, 45, 238), 5.0f);
                dl->AddRect(bMin, bMax, IM_COL32(34, 197, 94, 225), 5.0f, 0, 1.0f);
                dl->AddText(fontSmall_, 11.5f, ImVec2(bMin.x + 7.0f, bMin.y + 3.0f), IM_COL32(134, 239, 172, 255), badgeTxt);
            }

            // Remove X button on top-right of album card
            ImGui::SetCursorPos(ImVec2(cx + cardW - 30.0f, cy + 12.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.05f, 0.07f, 0.10f, 0.78f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOnBg);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 11.0f);
            const bool rmClicked = ImGui::Button("##LLAlbRm", ImVec2(22.0f, 22.0f));
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            DrawIconClose(dl, ImVec2(cardMin.x + cardW - 19.0f, cardMin.y + 23.0f), 3.6f, IM_COL32_WHITE);
            if (rmClicked) {
                removeAlbumTitleLower = ref.titleLower;
                removeAlbumArtistLower = ref.artistLower;
            }

            const std::string dispTitle = found ? found->title : (ref.title.empty() ? ref.titleLower : ref.title);
            const std::string dispArtist = found ? found->artist : ref.artist;
            ImGui::SetCursorPos(ImVec2(cx + 10.0f, cy + cardW + 4.0f));
            DrawTruncatedText(dispTitle.c_str(), cardW - 20.0f, ToCol32(ColTextPrimary), fontBold_, 14.0f);
            ImGui::SetCursorPos(ImVec2(cx + 10.0f, cy + cardW + 24.0f));
            DrawTruncatedText(dispArtist.c_str(), cardW - 20.0f, ToCol32(ColTextSecond), fontSmall_, 12.5f);
            if (found) {
                ImGui::SetCursorPos(ImVec2(cx + 10.0f, cy + cardW + 41.0f));
                DrawTruncatedText(found->subtitleText.c_str(), cardW - 20.0f, ToCol32(ColTextMuted), fontSmall_, 11.5f);
            }

            if (!rmClicked && dbl) {
                PlayAlbumImmediately(ref.titleLower, ref.artistLower);
            } else if (!rmClicked && clk && !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                (void)0;
            }
            ImGui::PopID();
        }

        if (!removeAlbumTitleLower.empty()) {
            std::string dispName = removeAlbumTitleLower;
            for (const auto& r : listenLaterAlbums_) {
                if (r.titleLower == removeAlbumTitleLower && r.artistLower == removeAlbumArtistLower) {
                    dispName = !r.title.empty() ? r.title : r.titleLower;
                    break;
                }
            }
            listenLaterConfirmAction_ = ListenLaterConfirmAction::RemoveAlbum;
            listenLaterConfirmTitle_ = dispName;
            listenLaterConfirmAlbumTitleLower_ = removeAlbumTitleLower;
            listenLaterConfirmAlbumArtistLower_ = removeAlbumArtistLower;
            listenLaterConfirmTrackPath_.clear();
            openListenLaterConfirmRequested_ = true;
        }

        const int rows = (static_cast<int>(listenLaterAlbums_.size()) + cols - 1) / cols;
        curY += rows * (cardH + gap) + 12.0f;
    }

    // Saved tracks section
    if (!tabTrackIndices.empty()) {
        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImGui::PushFont(fontBold_);
        ImGui::TextColored(ColTextSecond, u8"ТРЕКИ (%zu)", tabTrackIndices.size());
        ImGui::PopFont();
        curY += 28.0f;

        std::string removeTrackPath;
        const float rowW = std::max(220.0f, availW - padX * 2.0f);
        const float rowH = 52.0f;

        for (size_t i = 0; i < tabTrackIndices.size(); ++i) {
            const size_t tIdx = tabTrackIndices[i];
            const TrackItem& tr = allTracks_[tIdx];
            const bool isPlaying = (playSource_ == PlaySource::MainList && !currentPlayingPath_.empty() && tr.filePath == currentPlayingPath_);

            ImGui::PushID(15000 + static_cast<int>(i));
            ImGui::SetCursorPos(ImVec2(padX, curY + static_cast<float>(i) * (rowH + 4.0f)));
            const ImVec2 rMin = ImGui::GetCursorScreenPos();
            const ImVec2 rMax(rMin.x + rowW, rMin.y + rowH);

            ImGui::SetNextItemAllowOverlap();
            ImGui::Selectable("##LLTrackRow", isPlaying,
                ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                ImVec2(rowW, rowH));
            const bool hov = ImGui::IsItemHovered();
            if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                PlayTrackByIndex(tIdx, &tabTrackIndices);
            }
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                ImGui::SetDragDropPayload("TRACK_PATH", tr.filePath.c_str(), tr.filePath.size() + 1);
                ImGui::EndDragDropSource();
            }

            dl->AddRectFilled(rMin, rMax, ToCol32(isPlaying ? ColAccentDim : (hov ? ColBgCardHover : ColBgCard)), 8.0f);
            dl->AddRect(rMin, rMax, ToCol32(isPlaying ? ColAccent : ColBorder), 8.0f, 0, 1.0f);

            ImGui::SetCursorScreenPos(ImVec2(rMin.x + 8.0f, rMin.y + 7.0f));
            RenderCoverBox(tr.coverPath, 38.0f, 6.0f, "##lltc");

            const std::string trNorm = TextUtil::NormalizePathForCompare(tr.filePath);
            const bool isTrListened = (listenLaterListenedTracks_.find(trNorm) != listenLaterListenedTracks_.end());
            const float badgeReserve = isTrListened ? 104.0f : 0.0f;
            const float textAvail = std::max(80.0f, rowW - 220.0f - badgeReserve);
            ImGui::SetCursorScreenPos(ImVec2(rMin.x + 56.0f, rMin.y + 8.0f));
            DrawTruncatedText(tr.title.c_str(), textAvail, ToCol32(isPlaying ? ColAccentHover : ColTextPrimary), fontBold_, 14.5f);
            ImGui::SetCursorScreenPos(ImVec2(rMin.x + 56.0f, rMin.y + 27.0f));
            const std::string sub = tr.artist + u8" — " + tr.album;
            DrawTruncatedText(sub.c_str(), textAvail, ToCol32(ColTextSecond), fontSmall_, 12.5f);

            if (isTrListened) {
                const char* badgeTxt = u8"Прослушано";
                const ImVec2 bSz = fontSmall_->CalcTextSizeA(11.5f, 120.0f, 0.0f, badgeTxt);
                const float bw = bSz.x + 14.0f;
                const ImVec2 bMax(rMax.x - 160.0f, rMin.y + 36.0f);
                const ImVec2 bMin(bMax.x - bw, rMin.y + 16.0f);
                dl->AddRectFilled(bMin, bMax, IM_COL32(20, 83, 45, 238), 5.0f);
                dl->AddRect(bMin, bMax, IM_COL32(34, 197, 94, 225), 5.0f, 0, 1.0f);
                dl->AddText(fontSmall_, 11.5f, ImVec2(bMin.x + 7.0f, bMin.y + 3.0f), IM_COL32(134, 239, 172, 255), badgeTxt);
            }

            dl->AddText(fontSmall_, 12.0f, ImVec2(rMax.x - 148.0f, rMin.y + 18.0f), ToCol32(ColTextMuted), tr.qualityText.c_str());
            dl->AddText(fontSmall_, 12.5f, ImVec2(rMax.x - 76.0f, rMin.y + 18.0f), ToCol32(ColTextSecond), tr.durationText.c_str());

            ImGui::SetCursorScreenPos(ImVec2(rMax.x - 36.0f, rMin.y + 13.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOnBg);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            if (ImGui::Button("##LLTrRm", ImVec2(26.0f, 26.0f))) {
                removeTrackPath = tr.filePath;
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            DrawIconClose(dl, ImVec2(rMax.x - 23.0f, rMin.y + 26.0f), 4.0f, ToCol32(ColTextSecond));

            ImGui::PopID();
        }

        if (!removeTrackPath.empty()) {
            const TrackItem* rmTr = FindTrackByPath(removeTrackPath);
            listenLaterConfirmAction_ = ListenLaterConfirmAction::RemoveTrack;
            listenLaterConfirmTitle_ = rmTr ? rmTr->title : removeTrackPath;
            listenLaterConfirmTrackPath_ = removeTrackPath;
            listenLaterConfirmAlbumTitleLower_.clear();
            listenLaterConfirmAlbumArtistLower_.clear();
            openListenLaterConfirmRequested_ = true;
        }
        curY += static_cast<float>(tabTrackIndices.size()) * (rowH + 4.0f) + 20.0f;
    }

    ImGui::SetCursorPos(ImVec2(padX, curY));
    ImGui::Dummy(ImVec2(1.0f, 12.0f));
    ImGui::EndChild();
}

void MusicPlayerUI::RenderCustomTab() {
    const CustomTabItem* tab = FindActiveCustomTab();
    if (!tab) {
        activeTab_ = ActiveTab::Tracks;
        return;
    }
    const std::string tabId = tab->id;
    const std::string tabFolder = tab->folderPath;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    ImGui::BeginChild("##CustomTabInner", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const float availW = ImGui::GetWindowWidth();
    const float availH = ImGui::GetWindowHeight();
    const float summaryH = 28.0f;
    const float bodyH = std::max(80.0f, availH - summaryH - 2.0f);

    if (customTabViewMode_ == CustomTabViewMode::Tracks) {
        ImGui::SetCursorPos(ImVec2(8.0f, 2.0f));
        ImGui::BeginChild("##CustomTracksTableScroll", ImVec2(std::max(100.0f, availW - 12.0f), bodyH), ImGuiChildFlags_None);
        if (customTabTrackIndices_.empty()) {
            const char* msg = !searchLower_.empty()
                ? u8"По вашему запросу ничего не найдено."
                : (!tabFolder.empty()
                    ? u8"В выбранной папке пока не найдено аудиофайлов (или идёт фоновое сканирование)."
                    : u8"В этой вкладке пока пусто. Перетащите трек или альбом сюда или на название вкладки сверху.");
            const ImVec2 sz = ImGui::CalcTextSize(msg);
            ImGui::SetCursorPos(ImVec2(std::max(16.0f, (availW - sz.x) * 0.5f), std::max(40.0f, bodyH * 0.38f)));
            ImGui::TextColored(ColTextSecond, "%s", msg);
        } else {
            RenderTrackTable("CustomTracksTable", customTabTrackIndices_, true, true, sortMode_ == SortMode::Custom);
        }
        ImGui::EndChild();
    } else if (customTabViewMode_ == CustomTabViewMode::Artists) {
        ImGui::SetCursorPos(ImVec2(14.0f, 8.0f));
        ImGui::BeginChild("##CustomArtistsGridScroll", ImVec2(std::max(100.0f, availW - 24.0f), bodyH - 6.0f), ImGuiChildFlags_None);
        if (customTabArtists_.empty()) {
            ImGui::TextColored(ColTextSecond, u8"Исполнители пока не найдены.");
        } else {
            RenderArtistCardGrid("CustomArtistsGrid", customTabArtists_, 215.0f);
        }
        ImGui::EndChild();
    } else {
        ImGui::SetCursorPos(ImVec2(14.0f, 8.0f));
        ImGui::BeginChild("##CustomAlbumsGridScroll", ImVec2(std::max(100.0f, availW - 24.0f), bodyH - 6.0f), ImGuiChildFlags_None);
        if (customTabAlbums_.empty()) {
            ImGui::TextColored(ColTextSecond, u8"Альбомы пока не найдены.");
        } else {
            RenderAlbumCardGrid("CustomAlbumsGrid", customTabAlbums_, 210.0f);
        }
        ImGui::EndChild();
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(
        ImVec2(wp.x, wp.y + availH - summaryH),
        ImVec2(wp.x + availW, wp.y + availH - summaryH),
        ToCol32(ColBorder), 1.0f);

    const std::string summary = TextUtil::FormatSummaryRu(
        customTabTrackIndices_.size(), customTabTotalBytes_, customTabTotalDuration_);
    ImGui::SetCursorPos(ImVec2(14.0f, availH - summaryH + 6.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::TextColored(ColTextMuted, "%s", summary.c_str());
    ImGui::PopFont();

    ImGui::EndChild();

    // Allow dropping tracks/albums directly onto the custom tab area
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pt = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
            library_.AddTrackToCustomTab(tabId, static_cast<const char*>(pt->Data));
            SyncLibraryIfNeeded();
            RebuildFilteredTracks();
        } else {
            const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("DND_ALBUM");
            if (!pa) pa = ImGui::AcceptDragDropPayload("ALBUM_KEY");
            if (pa && pa->Data && pa->DataSize >= static_cast<int>(sizeof(AlbumDragPayload))) {
                const auto* ap = static_cast<const AlbumDragPayload*>(pa->Data);
                SavedAlbumRef ref;
                ref.titleLower = ap->titleLower;
                ref.artistLower = ap->artistLower;
                for (const auto& a : allAlbums_) {
                    if (a.titleLower == ref.titleLower && a.artistLower == ref.artistLower) {
                        ref.title = a.title;
                        ref.artist = a.artist;
                        break;
                    }
                }
                if (ref.title.empty()) ref.title = ap->titleLower;
                library_.AddAlbumToCustomTab(tabId, ref);
                SyncLibraryIfNeeded();
                RebuildFilteredTracks();
            }
        }
        ImGui::EndDragDropTarget();
    }
}

void MusicPlayerUI::RenderSettingsTab() {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##SettingsTabScroll", ImVec2(0, 0), ImGuiChildFlags_None);
    ImGui::PopStyleColor();

    const float padX = 24.0f;
    const float cardW = std::min(720.0f, std::max(320.0f, ImGui::GetContentRegionAvail().x - padX * 2.0f));

    ImGui::SetCursorPos(ImVec2(padX, 20.0f));
    ImGui::PushFont(fontHeader_);
    ImGui::TextColored(ColTextPrimary, u8"Настройки");
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(padX, 58.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##SettingsCardLib", ImVec2(cardW, 138.0f), ImGuiChildFlags_Border);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(18.0f, 16.0f));
    ImGui::PushFont(fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Медиатека");
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(18.0f, 44.0f));
    ImGui::PushFont(fontSmall_);
    const std::string stats = TextUtil::FormatTrackCountRu(allTracks_.size()) +
        u8"  •  " + TextUtil::FormatAlbumCountRu(allAlbums_.size()) +
        u8"  •  " + TextUtil::FormatArtistCountRu(allArtists_.size());
    ImGui::TextColored(ColTextSecond, "%s", stats.c_str());
    const std::string scanStatus = library_.GetStatusText();
    if (!scanStatus.empty()) {
        ImGui::SetCursorPos(ImVec2(18.0f, 64.0f));
        ImGui::TextColored(ColAccentHover, "%s", scanStatus.c_str());
    } else {
        std::vector<std::string> savedFolders;
        library_.GetMusicFoldersSnapshot(savedFolders);
        const std::string persistStatus = library_.GetPersistenceStatusText();
        ImGui::SetCursorPos(ImVec2(18.0f, 64.0f));
        if (savedFolders.empty()) {
            if (!persistStatus.empty()) {
                std::string label = std::string(u8"Папка с музыкой ещё не выбрана  •  ") + persistStatus;
                ImGui::TextColored(ColTextMuted, "%s", label.c_str());
            } else {
                ImGui::TextColored(ColTextMuted, u8"Папка с музыкой ещё не выбрана");
            }
        } else if (savedFolders.size() == 1) {
            std::string label = std::string(u8"Папка: ") + savedFolders[0];
            if (!persistStatus.empty()) label += u8"  •  " + persistStatus;
            ImGui::TextColored(ColTextMuted, "%s", label.c_str());
        } else {
            std::string label = std::string(u8"Папок сохранено: ") + std::to_string(savedFolders.size()) +
                u8" (" + savedFolders[0] + u8", …)";
            if (!persistStatus.empty()) label += u8"  •  " + persistStatus;
            ImGui::TextColored(ColTextMuted, "%s", label.c_str());
        }
    }
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(18.0f, 92.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    if (ImGui::Button(u8"+ Сканировать папку с музыкой", ImVec2(230.0f, 32.0f))) {
        const std::string picked = PickFolderDialog();
        if (!picked.empty()) library_.StartScanFolder(picked);
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SameLine(0.0f, 10.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::Button(u8"Обновить библиотеку", ImVec2(186.0f, 32.0f))) {
        library_.StartManualRefreshSavedFolders();
    }
    ImGui::SameLine(0.0f, 10.0f);
    if (ImGui::Button(u8"Обновить кэш обложек (400px)", ImVec2(230.0f, 32.0f))) {
        textures_.Clear();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    ImGui::EndChild();

    if (settingsSavedFeedbackTimer_ > 0.0f) {
        settingsSavedFeedbackTimer_ = std::max(0.0f, settingsSavedFeedbackTimer_ - ImGui::GetIO().DeltaTime);
    }

    // Listen Later settings card
    ImGui::SetCursorPos(ImVec2(padX, 212.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##SettingsCardListenLater", ImVec2(cardW, 106.0f), ImGuiChildFlags_Border);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(18.0f, 16.0f));
    ImGui::PushFont(fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Слушать позже");
    ImGui::PopFont();
    ImGui::SetCursorPos(ImVec2(18.0f, 48.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::Checkbox(u8"Убирать трек / альбом из «Слушать позже» после 100% прослушивания", &pendingSettings_.autoRemoveListenLaterOnComplete);
    ImGui::SetCursorPos(ImVec2(18.0f, 76.0f));
    ImGui::TextColored(ColTextMuted, u8"Если выключено, прослушанные треки и альбомы остаются с зелёной меткой «Прослушано».");
    ImGui::PopFont();
    ImGui::EndChild();

    // Listening Statistics threshold & anti-cheat settings card
    ImGui::SetCursorPos(ImVec2(padX, 334.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##SettingsCardStats", ImVec2(cardW, 282.0f), ImGuiChildFlags_Border);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(18.0f, 16.0f));
    ImGui::PushFont(fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Статистика прослушиваний");
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(18.0f, 48.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::Checkbox(u8"Засчитывать прослушивания в статистику", &pendingSettings_.enableStatsCounting);
    ImGui::SetCursorPos(ImVec2(18.0f, 74.0f));
    ImGui::TextColored(ColTextMuted, u8"Если выключено: учёт по таймеру отключён, но трек засчитывается при ручной перемотке.");

    ImGui::BeginDisabled(!pendingSettings_.enableStatsCounting);
    ImGui::SetCursorPos(ImVec2(18.0f, 102.0f));
    ImGui::TextColored(ColTextSecond, u8"Режим засчитывания прослушивания:");
    ImGui::SetCursorPos(ImVec2(18.0f, 126.0f));
    if (ImGui::RadioButton(u8"По проценту прослушивания", &pendingSettings_.listenCountMode, 0)) {
        pendingSettings_.listenCountMode = 0;
    }
    ImGui::SameLine(0.0f, 18.0f);
    if (ImGui::RadioButton(u8"По минимальному времени (сек)", &pendingSettings_.listenCountMode, 1)) {
        pendingSettings_.listenCountMode = 1;
    }

    ImGui::BeginDisabled(pendingSettings_.listenCountMode != 0);
    ImGui::SetCursorPos(ImVec2(18.0f, 158.0f));
    ImGui::TextColored(ColTextSecond, u8"Минимальный процент прослушивания");
    ImGui::SetCursorPos(ImVec2(18.0f, 180.0f));
    ImGui::SetNextItemWidth(std::max(180.0f, cardW - 140.0f));
    if (ImGui::SliderInt("##MinListenPercent", &pendingSettings_.minListenPercent, 10, 100, "%d%%")) {
        pendingSettings_.minListenPercent = std::clamp(pendingSettings_.minListenPercent, 10, 100);
    }
    ImGui::EndDisabled();

    ImGui::BeginDisabled(pendingSettings_.listenCountMode != 1);
    ImGui::SetCursorPos(ImVec2(18.0f, 214.0f));
    ImGui::TextColored(ColTextSecond, u8"Минимальное время прослушивания (сек)");
    ImGui::SetCursorPos(ImVec2(18.0f, 236.0f));
    ImGui::SetNextItemWidth(std::max(180.0f, cardW - 140.0f));
    if (ImGui::SliderInt("##MinListenSeconds", &pendingSettings_.minListenSeconds, 5, 180, u8"%d сек")) {
        pendingSettings_.minListenSeconds = std::clamp(pendingSettings_.minListenSeconds, 5, 180);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::PopFont();
    ImGui::EndChild();

    // Currently Listening settings card
    ImGui::SetCursorPos(ImVec2(padX, 632.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##SettingsCardCurrentlyListening", ImVec2(cardW, 188.0f), ImGuiChildFlags_Border);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(18.0f, 16.0f));
    ImGui::PushFont(fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Сейчас слушаю");
    ImGui::PopFont();

    ImGui::PushFont(fontSmall_);
    bool clSettingsChanged = false;
    ImGui::SetCursorPos(ImVec2(18.0f, 48.0f));
    clSettingsChanged |= ImGui::Checkbox(u8"Показывать блок «Сейчас слушаю»", &pendingSettings_.showCurrentlyListening);
    ImGui::BeginDisabled(!pendingSettings_.showCurrentlyListening);
    ImGui::SetCursorPos(ImVec2(32.0f, 78.0f));
    clSettingsChanged |= ImGui::Checkbox(u8"В разделе \"Слушать позже\"", &pendingSettings_.currentlyListeningInListenLater);
    ImGui::SameLine(0.0f, 22.0f);
    clSettingsChanged |= ImGui::Checkbox(u8"В разделе \"Дискографии\"", &pendingSettings_.currentlyListeningInDiscography);

    ImGui::SetCursorPos(ImVec2(18.0f, 114.0f));
    ImGui::TextColored(ColTextSecond, u8"Что отображать:");
    ImGui::SetCursorPos(ImVec2(18.0f, 140.0f));
    clSettingsChanged |= ImGui::RadioButton(u8"Только альбомы", &pendingSettings_.currentlyListeningMode, 0);
    ImGui::SameLine(0.0f, 18.0f);
    clSettingsChanged |= ImGui::RadioButton(u8"Только треки", &pendingSettings_.currentlyListeningMode, 1);
    ImGui::SameLine(0.0f, 18.0f);
    clSettingsChanged |= ImGui::RadioButton(u8"Всё вместе (альбомы и треки)", &pendingSettings_.currentlyListeningMode, 2);
    ImGui::EndDisabled();
    if (clSettingsChanged) {
        pendingSettings_.currentlyListeningMode = std::clamp(pendingSettings_.currentlyListeningMode, 0, 2);
        appSettings_.showCurrentlyListening = pendingSettings_.showCurrentlyListening;
        appSettings_.currentlyListeningInListenLater = pendingSettings_.currentlyListeningInListenLater;
        appSettings_.currentlyListeningInDiscography = pendingSettings_.currentlyListeningInDiscography;
        appSettings_.currentlyListeningMode = pendingSettings_.currentlyListeningMode;
        library_.SetSettings(appSettings_, true);
        clCacheDirtyListenLater_ = true;
        clCacheDirtyDisco_ = true;
    }
    ImGui::PopFont();
    ImGui::EndChild();

    // Audio & Quality Analyzer (Volume Normalization + SPEK toggle)
    ImGui::SetCursorPos(ImVec2(padX, 836.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##SettingsCardAudioSpek", ImVec2(cardW, 296.0f), ImGuiChildFlags_Border);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(18.0f, 16.0f));
    ImGui::PushFont(fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Звук и анализ качества");
    ImGui::PopFont();

    ImGui::PushFont(fontSmall_);
    ImGui::SetCursorPos(ImVec2(18.0f, 48.0f));
    ImGui::Checkbox(u8"Нормализация громкости (выравнивание RMS / AGC)", &pendingSettings_.enableVolumeNormalization);
    ImGui::SetCursorPos(ImVec2(18.0f, 74.0f));
    ImGui::TextColored(ColTextMuted, u8"По умолчанию выключена. Автоматически выравнивает громкость тихих и громких треков с мягким лимитером.");

    ImGui::SetCursorPos(ImVec2(18.0f, 102.0f));
    ImGui::Checkbox(u8"Раздел SPEK (анализатор качества аудио)", &pendingSettings_.enableSpekTab);
    ImGui::SetCursorPos(ImVec2(18.0f, 126.0f));
    ImGui::TextColored(ColTextMuted, u8"Если выключено, вкладка скрывается из верхней панели и не расходует память.");

    ImGui::SetCursorPos(ImVec2(18.0f, 154.0f));
    ImGui::Checkbox(u8"Раздел DIRECTCUT (резка MP3 без перекодирования)", &pendingSettings_.enableDirectCutTab);
    ImGui::SetCursorPos(ImVec2(18.0f, 178.0f));
    ImGui::TextColored(ColTextMuted, u8"По умолчанию выключено. Позволяет вырезать тишину и делать рингтоны 30 с без потери качества.");
    ImGui::SetCursorPos(ImVec2(18.0f, 206.0f));
    ImGui::TextColored(ColTextSecond, u8"Сохранение DirectCut:");
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::SetNextItemWidth(190.0f);
    const char* dcSaveModes[] = { u8"Спрашивать", u8"Заменять оригинал", u8"Сохранять копию" };
    ImGui::Combo("##DirectCutSaveMode", &pendingSettings_.directCutSaveAction, dcSaveModes, 3);

    ImGui::SetCursorPos(ImVec2(18.0f, 238.0f));
    ImGui::Checkbox(u8"Раздел \"Корзина\"", &pendingSettings_.enableTrashTab);
    ImGui::SetCursorPos(ImVec2(18.0f, 262.0f));
    ImGui::TextColored(ColTextMuted, u8"По умолчанию выключено. Когда включено, удалённые треки и альбомы попадают в Корзину с возможностью восстановления.");
    ImGui::PopFont();
    ImGui::EndChild();

    // Explicit Apply / Reset action bar
    const bool hasUnsaved =
        (pendingSettings_.autoRemoveListenLaterOnComplete != appSettings_.autoRemoveListenLaterOnComplete) ||
        (pendingSettings_.enableStatsCounting != appSettings_.enableStatsCounting) ||
        (pendingSettings_.listenCountMode != appSettings_.listenCountMode) ||
        (pendingSettings_.minListenPercent != appSettings_.minListenPercent) ||
        (pendingSettings_.minListenSeconds != appSettings_.minListenSeconds) ||
        (pendingSettings_.enableVolumeNormalization != appSettings_.enableVolumeNormalization) ||
        (pendingSettings_.enableSpekTab != appSettings_.enableSpekTab) ||
        (pendingSettings_.enableDirectCutTab != appSettings_.enableDirectCutTab) ||
        (pendingSettings_.enableTrashTab != appSettings_.enableTrashTab) ||
        (pendingSettings_.directCutSaveAction != appSettings_.directCutSaveAction) ||
        (pendingSettings_.showCurrentlyListening != appSettings_.showCurrentlyListening) ||
        (pendingSettings_.currentlyListeningInListenLater != appSettings_.currentlyListeningInListenLater) ||
        (pendingSettings_.currentlyListeningInDiscography != appSettings_.currentlyListeningInDiscography) ||
        (pendingSettings_.currentlyListeningMode != appSettings_.currentlyListeningMode);

    ImGui::SetCursorPos(ImVec2(padX, 1150.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushFont(fontBold_);
    if (ImGui::Button(u8"Применить##ApplySettingsBtn", ImVec2(150.0f, 36.0f))) {
        pendingSettings_.minListenPercent = std::clamp(pendingSettings_.minListenPercent, 10, 100);
        pendingSettings_.minListenSeconds = std::clamp(pendingSettings_.minListenSeconds, 5, 180);
        pendingSettings_.currentlyListeningMode = std::clamp(pendingSettings_.currentlyListeningMode, 0, 2);
        pendingSettings_.directCutSaveAction = std::clamp(pendingSettings_.directCutSaveAction, 0, 2);
        appSettings_ = pendingSettings_;
        audio_.SetNormalizationEnabled(appSettings_.enableVolumeNormalization);
        if (!appSettings_.enableSpekTab) {
            spekPage_.ReleaseResources();
            if (activeTab_ == ActiveTab::Spek) {
                activeTab_ = ActiveTab::Tracks;
            }
        }
        if (!appSettings_.enableDirectCutTab) {
            directCutPage_.ClearBuffers();
            if (activeTab_ == ActiveTab::DirectCut) {
                activeTab_ = ActiveTab::Tracks;
            }
        }
        if (!appSettings_.enableTrashTab && activeTab_ == ActiveTab::Trash) {
            activeTab_ = ActiveTab::Tracks;
        }
        statsPage_.MarkDirty();
        library_.SetSettings(appSettings_, true);
        settingsSavedFeedbackTimer_ = 2.5f;
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);

    if (hasUnsaved) {
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushFont(fontSmall_);
        if (ImGui::Button(u8"Сбросить##ResetSettingsBtn", ImVec2(110.0f, 36.0f))) {
            pendingSettings_ = appSettings_;
        }
        ImGui::PopFont();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
    }

    if (settingsSavedFeedbackTimer_ > 0.0f) {
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::SetCursorPosY(1159.0f);
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ImVec4(0.30f, 0.85f, 0.48f, std::min(1.0f, settingsSavedFeedbackTimer_)), u8"Настройки применены");
        ImGui::PopFont();
    } else if (hasUnsaved) {
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::SetCursorPosY(1159.0f);
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColAccentHover, u8"Есть несохранённые изменения");
        ImGui::PopFont();
    }

    ImGui::SetCursorPos(ImVec2(padX, 1154.0f));
    ImGui::Dummy(ImVec2(1.0f, 16.0f));

    ImGui::EndChild();
}

void MusicPlayerUI::RenderTabNameModal() {
    constexpr const char* kModalId = "TabNameModal";
    if (openTabModalRequested_) {
        openTabModalRequested_ = false;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(452.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel); // #151C24
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags modalFlags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kModalId, &open, modalFlags)) {
        const ImVec2 winPos = ImGui::GetWindowPos();
        const float winW = ImGui::GetWindowWidth();
        const float innerW = winW - 44.0f;

        ImGui::PushFont(fontBold_);
        ImGui::TextColored(ColTextPrimary, "%s", tabModalIsRename_ ? u8"Переименовать вкладку" : u8"Свой раздел по папке");
        ImGui::PopFont();
        const float afterTitleY = ImGui::GetCursorPosY();

        ImGui::SetCursorScreenPos(ImVec2(winPos.x + winW - 38.0f, winPos.y + 14.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        if (ImGui::Button("##CloseTabModal", ImVec2(24.0f, 24.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        DrawIconClose(ImGui::GetWindowDrawList(),
            ImVec2(winPos.x + winW - 26.0f, winPos.y + 26.0f), 4.5f, ToCol32(ColTextSecond));
        ImGui::PopStyleColor(2);

        ImGui::SetCursorPosY(std::max(afterTitleY, 46.0f));

        // 1) Folder picker row (shown for new folder-based sections and custom tabs)
        bool showFolderRow = !tabModalIsRename_;
        if (tabModalIsRename_) {
            for (const auto& t : tabs_) {
                if (t.id == tabModalTargetId_ && !t.isBuiltIn) {
                    showFolderRow = true;
                    break;
                }
            }
        }

        if (showFolderRow) {
            ImGui::PushFont(fontSmall_);
            ImGui::TextColored(ColTextSecond, u8"Папка:");
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0.0f, 4.0f));

            const float browseW = 92.0f;
            const float inputW = std::max(140.0f, innerW - browseW - 8.0f);

            ImGui::PushStyleColor(ImGuiCol_FrameBg, ColComboBg);
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
            ImGui::SetNextItemWidth(inputW);
            ImGui::InputTextWithHint("##TabFolderInput", u8"Укажите путь к папке...", &tabModalFolderBuffer_);
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(2);

            ImGui::SameLine(0.0f, 8.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
            ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            if (ImGui::Button(u8"Обзор...", ImVec2(browseW, 33.0f))) {
                // Defer Win32 modal folder picker outside ImGui BeginPopupModal to avoid re-entrancy crashes
                pendingTabModalBrowse_ = true;
            }
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(3);

            ImGui::Dummy(ImVec2(0.0f, 10.0f));
        }

        // 2) Section name input row
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextSecond, u8"Название раздела:");
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 4.0f));

        if (focusTabModalInput_) {
            ImGui::SetKeyboardFocusHere();
            focusTabModalInput_ = false;
        }

        ImGui::PushStyleColor(ImGuiCol_FrameBg, ColComboBg);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
        ImGui::SetNextItemWidth(innerW);
        const bool enterPressed = ImGui::InputTextWithHint(
            "##TabNameInput", u8"Например: Саундтреки", &tabModalBuffer_, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        ImGui::Dummy(ImVec2(0.0f, 14.0f));

        auto commitAndClose = [&]() {
            const std::string folderTrimmed = TextUtil::Trim(tabModalFolderBuffer_);
            std::string nameTrimmed = TextUtil::Trim(tabModalBuffer_);
            if (nameTrimmed.empty() && !folderTrimmed.empty()) {
                nameTrimmed = TextUtil::GetFolderBaseName(folderTrimmed);
            }
            if (nameTrimmed.empty()) return;

            if (tabModalIsRename_) {
                for (auto& t : tabs_) {
                    if (t.id == tabModalTargetId_) {
                        t.title = nameTrimmed;
                        if (!t.isBuiltIn) {
                            t.folderPath = folderTrimmed;
                        }
                        break;
                    }
                }
                library_.SetTabs(tabs_);
                if (!folderTrimmed.empty()) {
                    pendingTabModalScanFolder_ = folderTrimmed;
                }
            } else {
                static uint64_t sTabCounter = 1;
                CustomTabItem nt;
                nt.id = "tab_" + std::to_string(NowUnixSeconds()) + "_" + std::to_string(sTabCounter++);
                nt.title = nameTrimmed;
                nt.kind = "custom";
                nt.folderPath = folderTrimmed;
                nt.isBuiltIn = false;
                tabs_.push_back(nt);
                library_.SetTabs(tabs_);
                if (!folderTrimmed.empty()) {
                    pendingTabModalScanFolder_ = folderTrimmed;
                }
                activeTab_ = ActiveTab::CustomTab;
                activeCustomTabId_ = nt.id;
                RebuildFilteredTracks(true);
            }
            ImGui::CloseCurrentPopup();
        };

        // 3) Bottom-right buttons: gray "Отмена" + bright blue "Сохранить" (#3B82F6)
        const float btnGap = 10.0f;
        const float saveW = 114.0f;
        const float cancelW = 94.0f;
        ImGui::SetCursorPosX(std::max(22.0f, winW - 22.0f - saveW - cancelW - btnGap));

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, ColSkipOffTxt);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена##TabCancel", ImVec2(cancelW, 34.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);

        ImGui::SameLine(0.0f, btnGap);

        ImGui::PushStyleColor(ImGuiCol_Button, ColAccent); // #3B82F6
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontBold_);
        if (ImGui::Button(u8"Сохранить##TabSave", ImVec2(saveW, 34.0f)) || enterPressed) {
            commitAndClose();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void MusicPlayerUI::RenderCustomTagsModal() {
    constexpr const char* kModalId = "CustomTagsModal";
    if (openCustomTagsModalRequested_) {
        openCustomTagsModalRequested_ = false;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags modalFlags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kModalId, &open, modalFlags)) {
        const ImVec2 winPos = ImGui::GetWindowPos();
        const float winW = ImGui::GetWindowWidth();
        const float innerW = winW - 44.0f;

        ImGui::PushFont(fontSubHeader_ ? fontSubHeader_ : fontBold_);
        ImGui::TextColored(ColTextPrimary, u8"Добавить свои теги");
        ImGui::PopFont();
        const float afterTitleY = ImGui::GetCursorPosY();

        ImGui::SetCursorScreenPos(ImVec2(winPos.x + winW - 38.0f, winPos.y + 14.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        if (ImGui::Button("##CloseCustomTagsModal", ImVec2(24.0f, 24.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        DrawIconClose(ImGui::GetWindowDrawList(),
            ImVec2(winPos.x + winW - 26.0f, winPos.y + 26.0f), 4.5f, ToCol32(ColTextSecond));
        ImGui::PopStyleColor(2);

        ImGui::SetCursorPosY(std::max(afterTitleY, 44.0f));

        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextSecond, u8"Трек: %s", customTagsModalTrackTitle_.c_str());
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        ImGui::TextColored(ColTextMuted, u8"Введите ключевые слова или теги через пробел/запятую (хранятся локально в library.json):");
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        if (focusCustomTagsInput_) {
            ImGui::SetKeyboardFocusHere();
            focusCustomTagsInput_ = false;
        }

        ImGui::PushStyleColor(ImGuiCol_FrameBg, ColComboBg);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
        ImGui::SetNextItemWidth(innerW);
        const bool enterPressed = ImGui::InputTextWithHint(
            "##CustomTagsInput",
            u8"Например: боссфайт, ночь, драйв, саундтрек",
            &customTagsModalBuffer_,
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        ImGui::Dummy(ImVec2(0.0f, 14.0f));

        auto saveTagsAndClose = [&]() {
            const std::string trimmed = TextUtil::Trim(customTagsModalBuffer_);
            if (!customTagsModalTrackPath_.empty()) {
                library_.SetTrackCustomTags(customTagsModalTrackPath_, trimmed);
                auto it = pathToIndex_.find(customTagsModalTrackPath_);
                if (it != pathToIndex_.end() && it->second < allTracks_.size()) {
                    allTracks_[it->second].customTags = trimmed;
                    allTracks_[it->second].customTagsLower = TextUtil::ToLowerUtf8(trimmed);
                }
                RebuildFilteredTracks();
            }
            ImGui::CloseCurrentPopup();
        };

        const float btnGap = 10.0f;
        const float saveW = 114.0f;
        const float cancelW = 94.0f;
        ImGui::SetCursorPosX(std::max(22.0f, winW - 22.0f - saveW - cancelW - btnGap));

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, ColSkipOffTxt);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена##CTagCancel", ImVec2(cancelW, 34.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);

        ImGui::SameLine(0.0f, btnGap);

        ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontBold_);
        if (ImGui::Button(u8"Сохранить##CTagSave", ImVec2(saveW, 34.0f)) || enterPressed) {
            saveTagsAndClose();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void MusicPlayerUI::RenderClearPlaylistConfirmModal() {
    constexpr const char* kModalId = "ClearPlaylistConfirmModal";
    if (openClearPlaylistModalRequested_) {
        openClearPlaylistModalRequested_ = false;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(390.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags modalFlags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kModalId, &open, modalFlags)) {
        const float winW = ImGui::GetWindowWidth();
        const float innerW = winW - 44.0f;

        ImGui::PushFont(fontSubHeader_ ? fontSubHeader_ : fontBold_);
        ImGui::TextColored(ColTextPrimary, u8"Очистить плейлист?");
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        ImGui::PushFont(fontBody_);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW);
        ImGui::TextColored(ColTextSecond, u8"Все треки будут удалены из списка.");
        ImGui::PopTextWrapPos();
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 18.0f));

        const float btnGap = 10.0f;
        const float clearW = 114.0f;
        const float cancelW = 104.0f;
        ImGui::SetCursorPosX(std::max(22.0f, winW - 22.0f - clearW - cancelW - btnGap));

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, ColSkipOffTxt);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена##ClearPlCancel", ImVec2(cancelW, 34.0f)) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);

        ImGui::SameLine(0.0f, btnGap);

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOnHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontBold_);
        if (ImGui::Button(u8"Очистить##ClearPlConfirm", ImVec2(clearW, 34.0f))) {
            queueItems_.clear();
            selectedQueueIndices_.clear();
            queueSelectionAnchor_ = -1;
            if (playSource_ == PlaySource::Queue) {
                currentQueueIndex_ = -1;
                playSource_ = PlaySource::MainList;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void MusicPlayerUI::RenderListenLaterConfirmModal() {
    constexpr const char* kModalId = "ListenLaterConfirmModal";
    if (openListenLaterConfirmRequested_) {
        openListenLaterConfirmRequested_ = false;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags modalFlags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kModalId, &open, modalFlags)) {
        const float winW = ImGui::GetWindowWidth();
        const float innerW = winW - 44.0f;

        ImGui::PushFont(fontSubHeader_ ? fontSubHeader_ : fontBold_);
        ImGui::TextColored(ColTextPrimary,
            listenLaterConfirmAction_ == ListenLaterConfirmAction::ClearAll
                ? u8"Очистить «Слушать позже»?"
                : u8"Подтверждение удаления");
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        std::string prompt;
        if (listenLaterConfirmAction_ == ListenLaterConfirmAction::ClearAll) {
            prompt = u8"Очистить весь список „Слушать позже“?";
        } else {
            prompt = std::string(u8"Вы действительно хотите удалить «") +
                     listenLaterConfirmTitle_ +
                     u8"» из «Слушать позже»?";
        }

        ImGui::PushFont(fontBody_);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW);
        ImGui::TextColored(ColTextSecond, "%s", prompt.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 18.0f));

        const float btnGap = 10.0f;
        const float delW = 114.0f;
        const float cancelW = 104.0f;
        ImGui::SetCursorPosX(std::max(22.0f, winW - 22.0f - delW - cancelW - btnGap));

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, ColSkipOffTxt);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена##LLConfirmCancel", ImVec2(cancelW, 34.0f)) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            listenLaterConfirmAction_ = ListenLaterConfirmAction::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);

        ImGui::SameLine(0.0f, btnGap);

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOnHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontBold_);
        if (ImGui::Button(u8"Удалить##LLConfirmDelete", ImVec2(delW, 34.0f))) {
            switch (listenLaterConfirmAction_) {
            case ListenLaterConfirmAction::RemoveTrack:
                if (!listenLaterConfirmTrackPath_.empty()) {
                    library_.RemoveTrackFromListenLater(listenLaterConfirmTrackPath_);
                }
                break;
            case ListenLaterConfirmAction::RemoveAlbum:
                if (!listenLaterConfirmAlbumTitleLower_.empty()) {
                    library_.RemoveAlbumFromListenLater(listenLaterConfirmAlbumTitleLower_, listenLaterConfirmAlbumArtistLower_);
                }
                break;
            case ListenLaterConfirmAction::ClearAll:
                library_.ClearListenLater();
                break;
            case ListenLaterConfirmAction::None:
                break;
            }
            listenLaterConfirmAction_ = ListenLaterConfirmAction::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void MusicPlayerUI::RenderDeleteQueueSelectedConfirmModal() {
    constexpr const char* kModalId = "DeleteQueueSelectedConfirmModal";
    if (openDeleteQueueSelectedModalRequested_) {
        openDeleteQueueSelectedModalRequested_ = false;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(390.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags modalFlags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kModalId, &open, modalFlags)) {
        const float winW = ImGui::GetWindowWidth();
        const float innerW = winW - 44.0f;

        ImGui::PushFont(fontSubHeader_ ? fontSubHeader_ : fontBold_);
        ImGui::TextColored(ColTextPrimary, u8"Удаление из плейлиста");
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        std::string msg = u8"Вы действительно хотите удалить?";
        if (selectedQueueIndices_.size() > 1) {
            msg = std::string(u8"Вы действительно хотите удалить (") +
                  std::to_string(selectedQueueIndices_.size()) +
                  u8" треков)?";
        }

        ImGui::PushFont(fontBody_);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW);
        ImGui::TextColored(ColTextSecond, "%s", msg.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 18.0f));

        const float btnGap = 10.0f;
        const float delW = 114.0f;
        const float cancelW = 104.0f;
        ImGui::SetCursorPosX(std::max(22.0f, winW - 22.0f - delW - cancelW - btnGap));

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, ColSkipOffTxt);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена##DelQSelCancel", ImVec2(cancelW, 34.0f)) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);

        ImGui::SameLine(0.0f, btnGap);

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOnHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontBold_);
        if (ImGui::Button(u8"Удалить##DelQSelConfirm", ImVec2(delW, 34.0f))) {
            DeleteSelectedQueueItems();
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void MusicPlayerUI::RenderDeleteFileConfirmModal() {
    if (openDeleteFileModalRequested_) {
        openDeleteFileModalRequested_ = false;
        ImGui::OpenPopup("DeleteFileConfirmModal");
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float winW = 460.0f;
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(winW, 0.0f), ImGuiCond_Appearing);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 20.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    if (ImGui::BeginPopupModal("DeleteFileConfirmModal", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize)) {
        const float innerW = winW - 44.0f;
        ImGui::PushFont(fontHeader_);
        ImGui::TextColored(ColTextPrimary, deleteFileModalIsAlbum_
            ? u8"Вы действительно хотите удалить файлы альбома?"
            : u8"Вы действительно хотите удалить файл?");
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        ImGui::PushFont(fontBold_);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW);
        ImGui::TextColored(ColTextPrimary, "%s", deleteFileModalTitle_.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        ImGui::PushFont(fontBody_);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerW);
        if (deleteFileModalIsAlbum_) {
            ImGui::TextColored(ColTextSecond,
                appSettings_.enableTrashTab
                    ? u8"Все треки альбома (%zu) будут перемещены в Корзину Windows и удалены из всех разделов плеера."
                    : u8"Все треки альбома (%zu) будут удалены с диска и из всех разделов плеера.",
                deleteFileModalPaths_.size());
        } else {
            ImGui::TextColored(ColTextSecond, "%s",
                appSettings_.enableTrashTab
                    ? u8"Файл будет перемещён в Корзину Windows и удалён из всех разделов плеера."
                    : u8"Файл будет удалён с диска без возможности восстановления и убран из всех разделов плеера.");
        }
        ImGui::PopTextWrapPos();
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 18.0f));
        const float btnGap = 10.0f;
        const float delW = 118.0f;
        const float cancelW = 104.0f;
        ImGui::SetCursorPosX(std::max(22.0f, winW - 22.0f - delW - cancelW - btnGap));

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOffBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOffHov);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleColor(ImGuiCol_Text, ColSkipOffTxt);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена##DelFileCancel", ImVec2(cancelW, 34.0f)) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            deleteFileModalPaths_.clear();
            deleteFileModalTitle_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);

        ImGui::SameLine(0.0f, btnGap);

        ImGui::PushStyleColor(ImGuiCol_Button, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColSkipOnHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColSkipOnBg);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontBold_);
        if (ImGui::Button(u8"Удалить##DelFileConfirm", ImVec2(delW, 34.0f))) {
            const std::vector<std::string> doomed = deleteFileModalPaths_;
            const std::string curNorm = currentPlayingPath_.empty()
                ? std::string()
                : TextUtil::NormalizePathForCompare(currentPlayingPath_);
            for (const auto& p : doomed) {
                if (!curNorm.empty() && TextUtil::NormalizePathForCompare(p) == curNorm) {
                    audio_.FadeOutAndReleaseFileLock(p);
                }
                DeleteAudioFileFromDisk(p, appSettings_.enableTrashTab);
            }
            if (deleteFileModalIsAlbum_) {
                library_.RemoveAlbum(deleteFileModalArtistLower_, deleteFileModalAlbumLower_);
            } else if (!doomed.empty()) {
                library_.RemoveTrack(doomed.front());
            }
            PruneRemovedPaths(doomed);
            SyncLibraryIfNeeded();
            RebuildFilteredTracks(true);
            statsPage_.MarkDirty();
            deleteFileModalPaths_.clear();
            deleteFileModalTitle_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void MusicPlayerUI::SaveCurrentListeningProgress(bool forceSave, double overridePosSec, double overrideDurSec) {
    if (currentPlayingPath_.empty()) return;
    const double dur = (overrideDurSec >= 0.0) ? overrideDurSec : audio_.GetTotalSeconds();
    const double pos = (overridePosSec >= 0.0) ? overridePosSec : audio_.GetCurrentSeconds();
    if (dur <= 1.0) return;
    if (pos >= dur * 0.96 || (dur - pos) <= 2.5) {
        library_.MarkListeningTrackCompleted(currentPlayingPath_);
        const std::string doneNorm = TextUtil::NormalizePathForCompare(currentPlayingPath_);
        listeningProgress_.erase(std::remove_if(listeningProgress_.begin(), listeningProgress_.end(),
            [&](const ListeningProgressItem& lp) {
                return TextUtil::NormalizePathForCompare(lp.filePath) == doneNorm;
            }), listeningProgress_.end());
        clCacheDirtyListenLater_ = true;
        clCacheDirtyDisco_ = true;
        return;
    }
    if (pos < 2.0) return;

    ListeningProgressItem item;
    item.filePath = currentPlayingPath_;
    if (const TrackItem* tr = FindTrackByPath(currentPlayingPath_)) {
        item.title = tr->title;
        item.artist = tr->artist;
        item.album = tr->album;
        item.coverPath = tr->coverPath;
    } else if (hasFallbackCurrentTrack_) {
        item.title = fallbackCurrentTrack_.title;
        item.artist = fallbackCurrentTrack_.artist;
        item.album = fallbackCurrentTrack_.album;
        item.coverPath = fallbackCurrentTrack_.coverPath;
    } else {
        item.title = TextUtil::WideToUtf8(std::filesystem::path(TextUtil::Utf8ToWide(currentPlayingPath_)).stem().wstring());
    }
    item.positionSeconds = pos;
    item.durationSeconds = dur;
    item.completed = false;
    item.lastUpdated = NowUnixSeconds();
    library_.UpdateListeningProgress(item, forceSave);
}

void MusicPlayerUI::ResumeListeningProgressItem(const ListeningProgressItem& item) {
    if (item.filePath.empty()) return;
    const std::string targetNorm = TextUtil::NormalizePathForCompare(item.filePath);
    size_t resolvedIdx = static_cast<size_t>(-1);
    auto it = pathToIndex_.find(item.filePath);
    if (it != pathToIndex_.end() && it->second < allTracks_.size() &&
        TextUtil::NormalizePathForCompare(allTracks_[it->second].filePath) == targetNorm) {
        resolvedIdx = it->second;
    } else {
        for (size_t i = 0; i < allTracks_.size(); ++i) {
            if (TextUtil::NormalizePathForCompare(allTracks_[i].filePath) == targetNorm) {
                resolvedIdx = i;
                break;
            }
        }
    }

    if (resolvedIdx < allTracks_.size()) {
        std::vector<size_t> ctx;
        const std::string albLower = allTracks_[resolvedIdx].albumLower;
        const std::string artLower = allTracks_[resolvedIdx].artistLower;
        if (!albLower.empty()) {
            for (size_t i = 0; i < allTracks_.size(); ++i) {
                if (allTracks_[i].albumLower == albLower && allTracks_[i].artistLower == artLower) {
                    ctx.push_back(i);
                }
            }
        }
        if (ctx.empty()) ctx.push_back(resolvedIdx);
        PlayTrackByIndex(resolvedIdx, &ctx);
    } else {
        playbackContextPaths_ = { item.filePath };
        StartPlaybackFile(item.filePath, PlaySource::MainList, -1);
    }

    const double dur = (item.durationSeconds > 0.0) ? item.durationSeconds : audio_.GetTotalSeconds();
    const double targetPos = (dur > 2.0) ? std::clamp(item.positionSeconds, 0.0, dur - 1.5) : item.positionSeconds;
    if (targetPos > 0.5 && audio_.HasActiveSound()) {
        audio_.SeekSeconds(targetPos);
    }
}

void MusicPlayerUI::RebuildCurrentlyListeningCache(bool forDiscography) {
    auto& outCards = forDiscography ? clCardsDisco_ : clCardsListenLater_;
    auto& stableOrder = forDiscography ? clOrderDisco_ : clOrderListenLater_;
    outCards.clear();

    if (listeningProgress_.empty() || !appSettings_.showCurrentlyListening) {
        stableOrder.clear();
        return;
    }

    const int mode = std::clamp(appSettings_.currentlyListeningMode, 0, 2);

    std::unordered_set<std::string> validTrackNorms;
    validTrackNorms.reserve(allTracks_.size() * 2 + 1);
    for (const auto& t : allTracks_) {
        validTrackNorms.insert(TextUtil::NormalizePathForCompare(t.filePath));
    }

    // Collect unfinished tracks (filtered strictly to existing tracks & Discography when requested)
    std::vector<const ListeningProgressItem*> unfinished;
    unfinished.reserve(listeningProgress_.size());
    for (const auto& lp : listeningProgress_) {
        if (lp.completed || lp.durationSeconds <= 1.0 || lp.positionSeconds < 2.0) continue;
        if (lp.positionSeconds >= lp.durationSeconds * 0.96 || (lp.durationSeconds - lp.positionSeconds) <= 2.5) continue;
        if (validTrackNorms.count(TextUtil::NormalizePathForCompare(lp.filePath)) == 0) continue;
        if (forDiscography) {
            const std::string artLow = TextUtil::ToLowerUtf8(lp.artist);
            const std::string albLow = TextUtil::ToLowerUtf8(lp.album);
            if (!discographyPage_.ContainsTrackOrAlbum(lp.filePath, artLow, albLow)) continue;
        }
        unfinished.push_back(&lp);
    }
    if (unfinished.empty()) {
        stableOrder.clear();
        return;
    }

    std::sort(unfinished.begin(), unfinished.end(), [](const ListeningProgressItem* a, const ListeningProgressItem* b) {
        return a->lastUpdated > b->lastUpdated;
    });

    std::vector<CurrentlyListeningCard> fresh;
    if (mode == 0 || mode == 2) {
        std::unordered_map<std::string, size_t> albumIdxMap;
        std::unordered_map<std::string, int> albumTotalTracks;
        std::unordered_map<std::string, int> albumDoneTracks;
        std::unordered_map<std::string, double> albumCurFrac;
        std::unordered_set<std::string> consumedPaths;

        for (const auto& t : allTracks_) {
            if (!t.albumLower.empty()) {
                albumTotalTracks[t.artistLower + "\n" + t.albumLower] += 1;
            }
        }
        for (const auto& lp : listeningProgress_) {
            if (lp.album.empty()) continue;
            const std::string key = TextUtil::ToLowerUtf8(lp.artist) + "\n" + TextUtil::ToLowerUtf8(lp.album);
            if (lp.completed) {
                albumDoneTracks[key] += 1;
            } else if (lp.durationSeconds > 1.0) {
                albumCurFrac[key] += std::clamp(lp.positionSeconds / lp.durationSeconds, 0.0, 1.0);
            }
        }

        for (const auto* lp : unfinished) {
            if (lp->album.empty()) continue;
            const std::string key = TextUtil::ToLowerUtf8(lp->artist) + "\n" + TextUtil::ToLowerUtf8(lp->album);
            const int totalInLib = albumTotalTracks[key];
            if (mode == 2 && totalInLib < 2) continue;
            auto it = albumIdxMap.find(key);
            if (it == albumIdxMap.end()) {
                CurrentlyListeningCard dc;
                dc.key = "A:" + key;
                dc.isAlbum = true;
                dc.title = lp->album;
                dc.subtitle = lp->artist;
                dc.coverPath = lp->coverPath;
                dc.lastUpdated = lp->lastUpdated;
                dc.resumeTarget = *lp;
                const int denom = std::max(1, totalInLib);
                const double done = static_cast<double>(albumDoneTracks[key]) + albumCurFrac[key];
                dc.progress = static_cast<float>(std::clamp(done / static_cast<double>(denom), 0.0, 1.0));
                if (dc.progress >= 0.99f) continue;
                albumIdxMap[key] = fresh.size();
                fresh.push_back(std::move(dc));
            }
            consumedPaths.insert(lp->filePath);
        }

        if (mode == 2) {
            for (const auto* lp : unfinished) {
                if (consumedPaths.count(lp->filePath) > 0) continue;
                CurrentlyListeningCard dc;
                dc.key = "T:" + TextUtil::NormalizePathForCompare(lp->filePath);
                dc.isAlbum = false;
                dc.title = lp->title;
                dc.subtitle = lp->artist;
                dc.coverPath = lp->coverPath;
                dc.lastUpdated = lp->lastUpdated;
                dc.progress = static_cast<float>(std::clamp(lp->positionSeconds / lp->durationSeconds, 0.0, 1.0));
                dc.resumeTarget = *lp;
                fresh.push_back(std::move(dc));
            }
        }
    } else {
        for (const auto* lp : unfinished) {
            CurrentlyListeningCard dc;
            dc.key = "T:" + TextUtil::NormalizePathForCompare(lp->filePath);
            dc.isAlbum = false;
            dc.title = lp->title;
            dc.subtitle = lp->artist;
            dc.coverPath = lp->coverPath;
            dc.lastUpdated = lp->lastUpdated;
            dc.progress = static_cast<float>(std::clamp(lp->positionSeconds / lp->durationSeconds, 0.0, 1.0));
            dc.resumeTarget = *lp;
            fresh.push_back(std::move(dc));
        }
    }

    if (fresh.empty()) {
        stableOrder.clear();
        return;
    }

    // Keep card positions stable so clicking a card never makes items jump around under the cursor.
    std::unordered_map<std::string, size_t> freshByKey;
    freshByKey.reserve(fresh.size());
    for (size_t i = 0; i < fresh.size(); ++i) {
        freshByKey.emplace(fresh[i].key, i);
    }

    std::vector<std::string> nextOrder;
    nextOrder.reserve(fresh.size());
    std::unordered_set<std::string> placed;
    placed.reserve(fresh.size());

    // First keep previously displayed cards in their exact existing order
    for (const auto& existingKey : stableOrder) {
        if (freshByKey.count(existingKey) > 0 && placed.insert(existingKey).second) {
            nextOrder.push_back(existingKey);
        }
    }
    // Append any newly added cards sorted by recency
    std::vector<size_t> newIndices;
    for (size_t i = 0; i < fresh.size(); ++i) {
        if (placed.count(fresh[i].key) == 0) {
            newIndices.push_back(i);
        }
    }
    std::sort(newIndices.begin(), newIndices.end(), [&](size_t a, size_t b) {
        return fresh[a].lastUpdated > fresh[b].lastUpdated;
    });
    for (size_t ni : newIndices) {
        nextOrder.push_back(fresh[ni].key);
    }

    outCards.reserve(nextOrder.size());
    for (const auto& k : nextOrder) {
        auto fit = freshByKey.find(k);
        if (fit != freshByKey.end()) {
            outCards.push_back(std::move(fresh[fit->second]));
        }
    }
    stableOrder = std::move(nextOrder);
}

float MusicPlayerUI::RenderCurrentlyListeningSection(float padX, float availW, float startY, bool filterToDiscography) {
    if (listeningProgress_.empty() || !appSettings_.showCurrentlyListening) return 0.0f;

    const int mode = std::clamp(appSettings_.currentlyListeningMode, 0, 2);
    if (mode != clLastMode_) {
        clLastMode_ = mode;
        clCacheDirtyListenLater_ = true;
        clCacheDirtyDisco_ = true;
    }
    if (filterToDiscography) {
        const uint64_t discoSig = discographyPage_.GetSignature();
        if (discoSig != clLastDiscoSig_) {
            clLastDiscoSig_ = discoSig;
            clCacheDirtyDisco_ = true;
        }
        if (clCacheDirtyDisco_) {
            RebuildCurrentlyListeningCache(true);
            clCacheDirtyDisco_ = false;
        }
    } else {
        if (clCacheDirtyListenLater_) {
            RebuildCurrentlyListeningCache(false);
            clCacheDirtyListenLater_ = false;
        }
    }

    const auto& cards = filterToDiscography ? clCardsDisco_ : clCardsListenLater_;
    if (cards.empty()) return 0.0f;

    // Header row matching reference ("Сейчас слушаю" left, "Смотреть все >" right)
    const float headerH = 30.0f;
    ImGui::SetCursorPos(ImVec2(padX, startY));
    ImGui::PushFont(fontSubHeader_ ? fontSubHeader_ : fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Сейчас слушаю");
    ImGui::PopFont();

    const char* toggleTxt = currentlyListeningExpanded_ ? u8"Свернуть" : u8"Смотреть все >";
    const ImVec2 toggleSz = fontSmall_->CalcTextSizeA(13.5f, 180.0f, 0.0f, toggleTxt);
    ImGui::SetCursorPos(ImVec2(padX + availW - toggleSz.x - 16.0f, startY + 2.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.06f));
    ImGui::PushStyleColor(ImGuiCol_Text, ColTextSecond);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
    ImGui::PushFont(fontSmall_);
    if (ImGui::Button(toggleTxt, ImVec2(toggleSz.x + 16.0f, 24.0f))) {
        currentlyListeningExpanded_ = !currentlyListeningExpanded_;
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);

    constexpr float cardW = 148.0f;
    constexpr float cardH = 148.0f;
    constexpr float captionH = 38.0f;
    constexpr float slotH = cardH + captionH;
    constexpr float cardGap = 12.0f;
    const float cardsTopY = startY + headerH + 6.0f;
    float sectionBodyH = slotH + 14.0f;

    auto drawCard = [&](size_t idx, const CurrentlyListeningCard& dc, ImDrawList* cdl, ImVec2 pos) {
        ImGui::PushID(static_cast<int>((filterToDiscography ? 75000 : 70000) + idx));
        const ImVec2 pMax(pos.x + cardW, pos.y + cardH);
        ImGui::SetCursorScreenPos(pos);
        const bool clicked = ImGui::InvisibleButton("##CurrListenCard", ImVec2(cardW, slotH));
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const std::string tip = dc.title + u8"\n" + dc.subtitle + u8"\nПродолжить с " +
                TextUtil::FormatDuration(dc.resumeTarget.positionSeconds) + u8" / " +
                TextUtil::FormatDuration(dc.resumeTarget.durationSeconds);
            ImGui::SetTooltip("%s", tip.c_str());
        }

        // Pure Aspect-Fill rounded cover (NO dark scrim, NO overlaid text — captions live cleanly below card)
        ImGui::SetCursorScreenPos(pos);
        ID3D11ShaderResourceView* srv = textures_.GetOrRequest(dc.coverPath, dc.resumeTarget.filePath);
        if (srv) {
            ImVec2 uv0(0.0f, 0.0f);
            ImVec2 uv1(1.0f, 1.0f);
            ComputeTextureAspectFillUv(srv, cardW, cardH, uv0, uv1);
            if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
                cdl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
                cdl->AddImageRounded(SrvToImTex(srv), pos, pMax, uv0, uv1, IM_COL32_WHITE, 10.0f);
                cdl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
            } else {
                cdl->AddImageRounded(SrvToImTex(srv), pos, pMax, uv0, uv1, IM_COL32_WHITE, 10.0f);
            }
        } else {
            cdl->AddRectFilled(pos, pMax, IM_COL32(28, 38, 54, 255), 10.0f);
            DrawIconNote(cdl, ImVec2(pos.x + cardW * 0.5f, pos.y + cardH * 0.48f), 26.0f, IM_COL32(120, 138, 164, 150));
        }

        // Thin progress bar along the bottom edge of the cover
        const float barX0 = pos.x + 8.0f;
        const float barX1 = pMax.x - 8.0f;
        const float barY0 = pMax.y - 9.0f;
        const float barY1 = pMax.y - 5.0f;
        cdl->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX1, barY1), IM_COL32(0, 0, 0, 130), 2.0f);
        const float fillW = std::max(4.0f, (barX1 - barX0) * std::clamp(dc.progress, 0.0f, 1.0f));
        cdl->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX0 + fillW, barY1), ToCol32(ColAccentHover), 2.0f);

        // Crisp subtle rounded border (brighter accent on hover)
        cdl->AddRect(pos, pMax, ToCol32(hov ? ColAccentHover : ImVec4(1, 1, 1, 0.14f)), 10.0f, 0, hov ? 1.8f : 1.2f);

        // Clean 2-line caption BELOW cover (bold title + muted artist)
        const float capX = pos.x + 2.0f;
        const float capW = cardW - 4.0f;
        DrawTruncatedTextAt(cdl, fontBold_, 12.5f, ImVec2(capX, pMax.y + 6.0f), capW,
            ToCol32(hov ? ColAccentHover : ColTextPrimary), dc.title.c_str());
        DrawTruncatedTextAt(cdl, fontSmall_, 11.5f, ImVec2(capX, pMax.y + 22.0f), capW,
            ToCol32(ColTextSecond), dc.subtitle.c_str());

        if (clicked) {
            ResumeListeningProgressItem(dc.resumeTarget);
        }
        ImGui::PopID();
    };

    if (!currentlyListeningExpanded_) {
        ImGui::SetCursorPos(ImVec2(padX, cardsTopY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("##CurrListenRowScroll", ImVec2(availW, slotH + 14.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PopStyleColor();
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        const ImVec2 base = ImGui::GetCursorScreenPos();
        for (size_t i = 0; i < cards.size(); ++i) {
            drawCard(i, cards[i], rdl, ImVec2(base.x + static_cast<float>(i) * (cardW + cardGap), base.y));
        }
        ImGui::SetCursorPos(ImVec2(static_cast<float>(cards.size()) * (cardW + cardGap), 0.0f));
        ImGui::Dummy(ImVec2(1.0f, slotH));
        ImGui::EndChild();
    } else {
        const int cols = std::max(1, static_cast<int>((availW + cardGap) / (cardW + cardGap)));
        const int rows = static_cast<int>((cards.size() + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
        sectionBodyH = static_cast<float>(rows) * (slotH + cardGap) + 4.0f;
        ImGui::SetCursorPos(ImVec2(padX, cardsTopY));
        ImDrawList* gdl = ImGui::GetWindowDrawList();
        const ImVec2 base = ImGui::GetCursorScreenPos();
        for (size_t i = 0; i < cards.size(); ++i) {
            const int r = static_cast<int>(i) / cols;
            const int c = static_cast<int>(i) % cols;
            drawCard(i, cards[i], gdl, ImVec2(base.x + static_cast<float>(c) * (cardW + cardGap), base.y + static_cast<float>(r) * (slotH + cardGap)));
        }
    }

    return headerH + 6.0f + sectionBodyH + 18.0f;
}

void MusicPlayerUI::PruneRemovedPaths(const std::vector<std::string>& removedPaths) {
    if (removedPaths.empty()) return;
    std::unordered_set<std::string> doomedNorm;
    doomedNorm.reserve(removedPaths.size() * 2);
    for (const auto& p : removedPaths) {
        if (!p.empty()) {
            doomedNorm.insert(TextUtil::NormalizePathForCompare(p));
        }
    }
    if (doomedNorm.empty()) return;

    // 1. Remove from active queue
    queueItems_.erase(
        std::remove_if(queueItems_.begin(), queueItems_.end(), [&](const QueueItem& q) {
            return doomedNorm.count(TextUtil::NormalizePathForCompare(q.filePath)) > 0;
        }),
        queueItems_.end());
    if (currentQueueIndex_ >= static_cast<int>(queueItems_.size())) {
        currentQueueIndex_ = queueItems_.empty() ? -1 : static_cast<int>(queueItems_.size()) - 1;
    }

    // 2. Remove from playback context list
    playbackContextPaths_.erase(
        std::remove_if(playbackContextPaths_.begin(), playbackContextPaths_.end(), [&](const std::string& p) {
            return doomedNorm.count(TextUtil::NormalizePathForCompare(p)) > 0;
        }),
        playbackContextPaths_.end());

    // 3. Remove from Listen Later cached track list & Currently Listening progress
    listenLaterTracks_.erase(
        std::remove_if(listenLaterTracks_.begin(), listenLaterTracks_.end(), [&](const std::string& p) {
            return doomedNorm.count(TextUtil::NormalizePathForCompare(p)) > 0;
        }),
        listenLaterTracks_.end());
    for (const auto& norm : doomedNorm) {
        listenLaterListenedTracks_.erase(norm);
    }
    listeningProgress_.erase(
        std::remove_if(listeningProgress_.begin(), listeningProgress_.end(), [&](const ListeningProgressItem& lp) {
            return doomedNorm.count(TextUtil::NormalizePathForCompare(lp.filePath)) > 0;
        }),
        listeningProgress_.end());
    clCardsListenLater_.erase(
        std::remove_if(clCardsListenLater_.begin(), clCardsListenLater_.end(), [&](const CurrentlyListeningCard& c) {
            return !c.isAlbum && doomedNorm.count(TextUtil::NormalizePathForCompare(c.resumeTarget.filePath)) > 0;
        }),
        clCardsListenLater_.end());
    clCardsDisco_.erase(
        std::remove_if(clCardsDisco_.begin(), clCardsDisco_.end(), [&](const CurrentlyListeningCard& c) {
            return !c.isAlbum && doomedNorm.count(TextUtil::NormalizePathForCompare(c.resumeTarget.filePath)) > 0;
        }),
        clCardsDisco_.end());

    // 4. Stop & clear currently playing track if deleted
    if (!currentPlayingPath_.empty() &&
        doomedNorm.count(TextUtil::NormalizePathForCompare(currentPlayingPath_)) > 0) {
        audio_.Stop();
        currentPlayingPath_.clear();
        currentQueueIndex_ = -1;
        hasFallbackCurrentTrack_ = false;
    }

    // 5. Force all tab/search caches dirty immediately in the very same frame
    tracksCacheKey_.clear();
    clCacheDirtyListenLater_ = true;
    clCacheDirtyDisco_ = true;
    selectedQueueIndices_.clear();
    queueSelectionAnchor_ = -1;
    trashCacheLibVer_ = 0;
}

void MusicPlayerUI::RenderTrashTab() {
    if (trashCacheLibVer_ != libraryVersion_) {
        library_.GetTrashSnapshot(trashCache_);
        trashCacheLibVer_ = libraryVersion_;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float padX = 24.0f;
    const float contentW = std::max(320.0f, availW - padX * 2.0f);

    ImGui::SetCursorPos(ImVec2(padX, 20.0f));
    ImGui::PushFont(fontHeader_);
    ImGui::TextColored(ColTextPrimary, u8"Корзина");
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(padX, 54.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::TextColored(ColTextMuted, u8"Элементов: %d  |  При восстановлении треки и альбомы возвращаются с сохранённой историей и оценками.",
        static_cast<int>(trashCache_.size()));
    ImGui::PopFont();

    if (!trashCache_.empty()) {
        ImGui::SetCursorPos(ImVec2(padX + contentW - 180.0f, 22.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.11f, 0.12f, 0.92f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.45f, 0.15f, 0.17f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.38f, 0.12f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.85f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontSmall_);
        if (ImGui::Button(u8"Очистить корзину##EmptyTrashBtn", ImVec2(180.0f, 34.0f))) {
            trashEmptyConfirmOpen_ = true;
            ImGui::OpenPopup("EmptyTrashConfirmModal");
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);
    }

    if (ImGui::BeginPopupModal("EmptyTrashConfirmModal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::PushFont(fontBold_);
        ImGui::TextColored(ColTextPrimary, u8"Очистить корзину?");
        ImGui::PopFont();
        ImGui::Spacing();
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextSecond, u8"Все элементы (%d) будут удалены из корзины навсегда.\nИстория прослушиваний и оценки в статистике сохранятся.",
            static_cast<int>(trashCache_.size()));
        ImGui::PopFont();
        ImGui::Spacing();
        ImGui::Spacing();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.18f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.24f, 0.26f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        if (ImGui::Button(u8"Удалить навсегда##ConfirmEmptyTrash", ImVec2(160.0f, 34.0f))) {
            library_.EmptyTrash();
            trashCacheLibVer_ = 0;
            tracksCacheKey_.clear();
            SyncLibraryIfNeeded();
            statsPage_.MarkDirty();
            trashEmptyConfirmOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        if (ImGui::Button(u8"Отмена##CancelEmptyTrash", ImVec2(100.0f, 34.0f))) {
            trashEmptyConfirmOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }

    ImGui::SetCursorPos(ImVec2(padX, 88.0f));
    if (trashCache_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
        ImGui::BeginChild("##TrashEmptyCard", ImVec2(contentW, 120.0f), ImGuiChildFlags_Border);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::SetCursorPos(ImVec2(24.0f, 44.0f));
        ImGui::PushFont(fontBody_);
        ImGui::TextColored(ColTextMuted, u8"Корзина пуста.");
        ImGui::PopFont();
        ImGui::EndChild();
        return;
    }

    const float listH = std::max(180.0f, ImGui::GetContentRegionAvail().y - 16.0f);
    ImGui::BeginChild("##TrashListScroll", ImVec2(contentW, listH), ImGuiChildFlags_None);

    int restoreIdx = -1;
    int deleteIdx = -1;

    for (size_t i = 0; i < trashCache_.size(); ++i) {
        const TrashItem& item = trashCache_[i];
        ImGui::PushID(static_cast<int>(i));

        const float cardH = 74.0f;
        const ImVec2 cMin = ImGui::GetCursorScreenPos();
        const ImVec2 cMax(cMin.x + contentW - 10.0f, cMin.y + cardH);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(cMin, cMax, ToCol32(ColBgCard), 8.0f);
        dl->AddRect(cMin, cMax, ToCol32(ColBorderSoft), 8.0f, 0, 1.0f);

        // Cover
        ImGui::SetCursorScreenPos(ImVec2(cMin.x + 10.0f, cMin.y + 9.0f));
        const std::string coverKey = !item.coverPath.empty() ? item.coverPath : (!item.subTracks.empty() ? item.subTracks.front().coverPath : std::string{});
        const std::string fallbackPath = !item.filePath.empty() ? item.filePath : (!item.subTracks.empty() ? item.subTracks.front().filePath : std::string{});
        RenderCoverBox(coverKey, 56.0f, 6.0f, "##TrashCover", fallbackPath);

        // Deleted date text
        std::string dateTxt = u8"Удалено";
        if (item.deletedAt > 0) {
            std::time_t tt = static_cast<std::time_t>(item.deletedAt);
            std::tm localTm{};
            localtime_s(&localTm, &tt);
            char buf[64];
            std::snprintf(buf, sizeof(buf), u8"Удалено: %02d.%02d.%04d %02d:%02d",
                localTm.tm_mday, localTm.tm_mon + 1, localTm.tm_year + 1900,
                localTm.tm_hour, localTm.tm_min);
            dateTxt = buf;
        }

        const float textX = cMin.x + 80.0f;
        const float rightBtnsW = 300.0f;
        const float textMaxW = std::max(100.0f, (cMax.x - rightBtnsW - 16.0f) - textX);
        const bool isAlb = (item.kind == "album");
        const std::string kindPrefix = isAlb ? u8"[Альбом] " : u8"";
        const std::string titleLine = kindPrefix + (item.title.empty() ? std::string(u8"Без названия") : item.title);
        std::string subLine = item.artist;
        if (isAlb && !item.subTracks.empty()) {
            subLine += u8"  -  " + TextUtil::FormatTrackCountRu(item.subTracks.size());
        } else if (!item.album.empty()) {
            subLine += u8"  -  " + item.album;
        }

        DrawTruncatedTextAt(dl, fontBold_, 14.5f, ImVec2(textX, cMin.y + 11.0f), textMaxW, ToCol32(ColTextPrimary), titleLine.c_str());
        DrawTruncatedTextAt(dl, fontSmall_, 12.5f, ImVec2(textX, cMin.y + 32.0f), textMaxW, ToCol32(ColTextSecond), subLine.c_str());
        DrawTruncatedTextAt(dl, fontSmall_, 11.5f, ImVec2(textX, cMin.y + 50.0f), textMaxW, ToCol32(ColTextMuted), dateTxt.c_str());

        // Action buttons: Восстановить | Удалить навсегда
        const float btnY = cMin.y + (cardH - 32.0f) * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(cMax.x - 286.0f, btnY));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fontSmall_);
        ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        if (ImGui::Button(u8"Восстановить##TrashRestore", ImVec2(126.0f, 32.0f))) {
            restoreIdx = static_cast<int>(i);
        }
        ImGui::PopStyleColor(3);

        ImGui::SameLine(0.0f, 8.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.28f, 0.11f, 0.12f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.42f, 0.16f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.85f, 1.0f));
        if (ImGui::Button(u8"Удалить навсегда##TrashPermDel", ImVec2(142.0f, 32.0f))) {
            deleteIdx = static_cast<int>(i);
        }
        ImGui::PopStyleColor(3);
        ImGui::PopFont();
        ImGui::PopStyleVar();

        ImGui::SetCursorScreenPos(ImVec2(cMin.x, cMax.y + 8.0f));
        ImGui::PopID();
    }

    if (restoreIdx >= 0) {
        library_.RestoreTrashItem(static_cast<size_t>(restoreIdx));
        trashCacheLibVer_ = 0;
        tracksCacheKey_.clear();
        SyncLibraryIfNeeded();
        statsPage_.MarkDirty();
    } else if (deleteIdx >= 0) {
        library_.DeleteTrashItemPermanently(static_cast<size_t>(deleteIdx));
        trashCacheLibVer_ = 0;
        tracksCacheKey_.clear();
        SyncLibraryIfNeeded();
        statsPage_.MarkDirty();
    }

    ImGui::EndChild();
}

