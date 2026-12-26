#include "UI.h"

#include "ArtistPhotoService.h"
#include "AudioEngine.h"
#include "Library.h"
#include "TextureCache.h"

#include <ShObjIdl.h>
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
#include <filesystem>
#include <unordered_set>

namespace {

// Modern Dopamine deep navy palette (#0D1218 / #141B24 / #1F2937 / #3B82F6)
constexpr ImVec4 ColBgMain      = ImVec4(0.051f, 0.071f, 0.094f, 1.00f); // #0D1218
constexpr ImVec4 ColBgPanel     = ImVec4(0.078f, 0.106f, 0.141f, 1.00f); // #141B24
constexpr ImVec4 ColBgCard      = ImVec4(0.078f, 0.106f, 0.141f, 1.00f); // #141B24
constexpr ImVec4 ColBgCardHover = ImVec4(0.118f, 0.157f, 0.208f, 1.00f); // #1E2835
constexpr ImVec4 ColBorder      = ImVec4(0.122f, 0.161f, 0.216f, 1.00f); // #1F2937
constexpr ImVec4 ColAccent      = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3B82F6
constexpr ImVec4 ColAccentHover = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60A5FA
constexpr ImVec4 ColAccentDim   = ImVec4(0.106f, 0.176f, 0.282f, 1.00f); // #1B2D48
constexpr ImVec4 ColTextPrimary = ImVec4(0.957f, 0.957f, 0.961f, 1.00f); // #F4F4F5
constexpr ImVec4 ColTextSecond  = ImVec4(0.557f, 0.608f, 0.682f, 1.00f); // #8E9BAE
constexpr ImVec4 ColTextMuted   = ImVec4(0.361f, 0.420f, 0.498f, 1.00f); // #5C6B7F
constexpr ImVec4 ColDanger      = ImVec4(0.937f, 0.325f, 0.314f, 1.00f); // #EF5350
constexpr ImVec4 ColSkipOffBg   = ImVec4(0.118f, 0.149f, 0.192f, 1.00f); // #1E2631
constexpr ImVec4 ColSkipOffHov  = ImVec4(0.165f, 0.208f, 0.267f, 1.00f); // #2A3544
constexpr ImVec4 ColSkipOffTxt  = ImVec4(0.710f, 0.749f, 0.808f, 1.00f); // #B5BFCE
constexpr ImVec4 ColSkipOnBg    = ImVec4(0.863f, 0.149f, 0.149f, 1.00f); // #DC2626
constexpr ImVec4 ColSkipOnHov   = ImVec4(0.937f, 0.267f, 0.267f, 1.00f); // #EF4444
constexpr ImVec4 ColBgBanner    = ImVec4(0.078f, 0.106f, 0.141f, 1.00f); // #141B24
constexpr ImVec4 ColBgMini      = ImVec4(0.075f, 0.102f, 0.133f, 1.00f); // #131A22
constexpr ImVec4 ColBorderSoft  = ImVec4(0.180f, 0.235f, 0.306f, 1.00f); // #2E3C4E

constexpr float kTopTier1Height = 42.0f;
constexpr float kTopTier2Height = 54.0f;
constexpr float kTopTier3Height = 44.0f;
constexpr float kBottomBarHeight = 82.0f;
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

constexpr ImVec4 ColComboBg = ImVec4(0.094f, 0.125f, 0.165f, 1.00f); // #18202A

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

void DrawIconMiniPlayer(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const ImVec2 a(center.x - r, center.y - r * 0.78f);
    const ImVec2 b(center.x + r, center.y + r * 0.78f);
    dl->AddRect(a, b, color, 2.0f, 0, 1.5f);
    dl->AddRectFilled(
        ImVec2(center.x + r * 0.05f, center.y + r * 0.02f),
        ImVec2(center.x + r * 0.72f, center.y + r * 0.52f),
        color, 1.0f);
}

void DrawIconExpand(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    const float d = r * 0.75f;
    // Diagonal shaft
    dl->AddLine(ImVec2(center.x - d, center.y + d), ImVec2(center.x + d, center.y - d), color, 1.55f);
    // Top-right head
    dl->AddLine(ImVec2(center.x + d, center.y - d), ImVec2(center.x + d * 0.25f, center.y - d), color, 1.55f);
    dl->AddLine(ImVec2(center.x + d, center.y - d), ImVec2(center.x + d, center.y - d * 0.25f), color, 1.55f);
    // Bottom-left head
    dl->AddLine(ImVec2(center.x - d, center.y + d), ImVec2(center.x - d * 0.25f, center.y + d), color, 1.55f);
    dl->AddLine(ImVec2(center.x - d, center.y + d), ImVec2(center.x - d, center.y + d * 0.25f), color, 1.55f);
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
    case SortMode::QualityDesc:        return u8"По качеству";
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
    case ActiveTab::AlbumDetail:  return u8"Альбомы";
    case ActiveTab::ArtistDetail: return u8"Исполнители";
    case ActiveTab::ListenLater:  return u8"Слушать позже";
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
    tagEditor_.Shutdown();
}

void MusicPlayerUI::SetWindowCallbacks(
    std::function<void(bool enableMini)> onToggleMiniMode,
    std::function<void()> onResetMiniSize,
    std::function<void()> onMinimizeWindow,
    std::function<void()> onCloseWindow) {
    onToggleMiniMode_ = std::move(onToggleMiniMode);
    onResetMiniSize_ = std::move(onResetMiniSize);
    onMinimizeWindow_ = std::move(onMinimizeWindow);
    onCloseWindow_ = std::move(onCloseWindow);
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

    // Include Cyrillic PLUS typographic punctuation (no ★ glyph in text — stars are vector-drawn via ImDrawList)
    static ImVector<ImWchar> glyphRanges;
    glyphRanges.clear();
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    builder.AddText(u8"•–—«»·…№„“”’‘×←→▶✓");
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
        fontSmall_ = io.Fonts->AddFontFromFileTTF(regularPath, 14.5f, &cfg, glyphRanges.Data);
        fontMiniSub_ = io.Fonts->AddFontFromFileTTF(regularPath, 16.5f, &cfg, glyphRanges.Data);
    } else if (hasBahn) {
        fontBody_ = io.Fonts->AddFontFromFileTTF(statPath, 17.5f, &cfg, glyphRanges.Data);
        fontSmall_ = io.Fonts->AddFontFromFileTTF(statPath, 14.5f, &cfg, glyphRanges.Data);
        fontMiniSub_ = io.Fonts->AddFontFromFileTTF(statPath, 16.5f, &cfg, glyphRanges.Data);
    }

    if (hasBold) {
        fontBold_ = io.Fonts->AddFontFromFileTTF(boldPath, 17.0f, &cfg, glyphRanges.Data);
        fontSubHeader_ = io.Fonts->AddFontFromFileTTF(boldPath, 20.0f, &cfg, glyphRanges.Data);
        fontMiniTitle_ = io.Fonts->AddFontFromFileTTF(boldPath, 20.0f, &cfg, glyphRanges.Data);
        fontHeader_ = io.Fonts->AddFontFromFileTTF(boldPath, 26.0f, &cfg, glyphRanges.Data);
        fontStat_ = io.Fonts->AddFontFromFileTTF(hasBahn ? statPath : boldPath, 28.0f, &cfg, glyphRanges.Data);
    } else if (hasRegular) {
        fontBold_ = fontBody_;
        fontSubHeader_ = io.Fonts->AddFontFromFileTTF(regularPath, 20.0f, &cfg, glyphRanges.Data);
        fontMiniTitle_ = io.Fonts->AddFontFromFileTTF(regularPath, 20.0f, &cfg, glyphRanges.Data);
        fontHeader_ = io.Fonts->AddFontFromFileTTF(regularPath, 26.0f, &cfg, glyphRanges.Data);
        fontStat_ = io.Fonts->AddFontFromFileTTF(hasBahn ? statPath : regularPath, 28.0f, &cfg, glyphRanges.Data);
    } else if (hasBahn) {
        fontBold_ = fontBody_;
        fontSubHeader_ = io.Fonts->AddFontFromFileTTF(statPath, 20.0f, &cfg, glyphRanges.Data);
        fontMiniTitle_ = io.Fonts->AddFontFromFileTTF(statPath, 20.0f, &cfg, glyphRanges.Data);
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
    if (!fontMiniTitle_) fontMiniTitle_ = fontSubHeader_;
    if (!fontMiniSub_) fontMiniSub_ = fontBody_;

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
    c[ImGuiCol_PopupBg] = ImVec4(0.094f, 0.125f, 0.165f, 0.99f);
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
    c[ImGuiCol_TableBorderLight] = ImVec4(0.153f, 0.196f, 0.251f, 0.45f);
    c[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.015f);
    c[ImGuiCol_DragDropTarget] = ImVec4(0.231f, 0.510f, 0.965f, 0.55f); // #3B82F6 subtle blue highlight
}

void MusicPlayerUI::SyncLibraryIfNeeded() {
    const uint64_t ver = library_.GetVersion();
    if (ver == libraryVersion_) return;
    libraryVersion_ = ver;

    library_.GetTracksSnapshot(allTracks_);
    library_.GetTabsSnapshot(tabs_);
    library_.GetListenLaterSnapshot(listenLaterTracks_, listenLaterAlbums_);
    allAlbums_ = Library::BuildAlbums(allTracks_);
    allArtists_ = Library::BuildArtists(allTracks_);
    RebuildLookupMap();
    RebuildFilteredTracks();
    if (artistPage_.IsOpen()) {
        artistPage_.Open(artistPage_.GetArtistName(), allTracks_);
    }
}

void MusicPlayerUI::RebuildLookupMap() {
    pathToIndex_.clear();
    pathToIndex_.reserve(allTracks_.size());
    for (size_t i = 0; i < allTracks_.size(); ++i) {
        pathToIndex_[allTracks_[i].filePath] = i;
    }
}

void MusicPlayerUI::RebuildFilteredTracks() {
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
        case SortMode::QualityDesc: {
            const int qa = TextUtil::ComputeQualityScore(a.qualityText);
            const int qb = TextUtil::ComputeQualityScore(b.qualityText);
            if (qa != qb) return qa > qb;
            return a.titleLower < b.titleLower;
        }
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
    activeTab_ = ActiveTab::ArtistDetail;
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
    if (backStack_.empty()) {
        return u8"← Назад к трекам";
    }
    const NavEntry& prev = backStack_.back();
    switch (prev.tab) {
    case ActiveTab::Albums:
        return u8"← Назад к альбомам";
    case ActiveTab::Tracks:
        return u8"← Назад к трекам";
    case ActiveTab::Discography:
        return u8"← Назад к дискографиям";
    case ActiveTab::Artists:
        return u8"← Назад к исполнителям";
    case ActiveTab::ArtistDetail:
        return u8"← Назад к исполнителю";
    case ActiveTab::Stats:
        return u8"← Назад к статистике";
    case ActiveTab::ListenLater:
        return u8"← Назад к „Слушать позже“";
    case ActiveTab::CustomTab:
        for (const auto& t : tabs_) {
            if (t.id == prev.customTabId && !t.title.empty()) {
                return std::string(u8"← Назад: ") + t.title;
            }
        }
        return u8"← Назад к разделу";
    default:
        return u8"← Назад к трекам";
    }
}

bool MusicPlayerUI::StartPlaybackFile(const std::string& filePath, PlaySource source, int queueIdx) {
    if (filePath.empty()) return false;

    // Record the previous track if it reached >= 30s (or >= 50% of duration) before switching
    if (!currentTrackPlayRecorded_ && !currentPlayingPath_.empty()) {
        if (const TrackItem* prevTr = FindTrackByPath(currentPlayingPath_)) {
            const double dur = prevTr->durationSeconds;
            const bool qualifies = (currentTrackPlayAccumSec_ >= 30.0) ||
                                   (dur > 4.0 && currentTrackPlayAccumSec_ >= dur * 0.5);
            if (qualifies) {
                currentTrackPlayRecorded_ = true;
                library_.RecordListenEvent(*prevTr, NowUnixSeconds(), currentTrackPlayAccumSec_);
            }
        }
    }

    if (!audio_.PlayFile(filePath)) return false;

    currentPlayingPath_ = filePath;
    playSource_ = source;
    currentQueueIndex_ = (source == PlaySource::Queue) ? queueIdx : -1;
    isSeeking_ = false;
    currentTrackPlayAccumSec_ = 0.0;
    currentTrackPlayRecorded_ = false;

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
    // Playing inside Queue advances strictly through queueItems_ without affecting MainList repeat counters.
    if (playSource_ == PlaySource::Queue && !queueItems_.empty()) {
        int nextIdx = currentQueueIndex_ + 1;
        while (nextIdx >= 0 && static_cast<size_t>(nextIdx) < queueItems_.size()) {
            const std::string path = queueItems_[static_cast<size_t>(nextIdx)].filePath;
            if (!IsTrackSkipped(path)) {
                PlayQueueItem(nextIdx);
                return;
            }
            ++nextIdx;
        }
        // Queue finished — reset queue cursor cleanly
        currentQueueIndex_ = -1;
        playSource_ = PlaySource::MainList;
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
    // Record completed listen event with real listened seconds when >= 30s or >= 50% of duration
    if (!currentTrackPlayRecorded_ && !currentPlayingPath_.empty()) {
        if (const TrackItem* tr = FindTrackByPath(currentPlayingPath_)) {
            const double dur = tr->durationSeconds;
            const bool qualifies = (currentTrackPlayAccumSec_ >= 30.0) ||
                                   (dur > 4.0 && currentTrackPlayAccumSec_ >= dur * 0.5) ||
                                   (dur > 0.0 && dur <= 30.0);
            if (qualifies) {
                currentTrackPlayRecorded_ = true;
                const double realSec = (currentTrackPlayAccumSec_ > 0.0) ? currentTrackPlayAccumSec_ : dur;
                library_.RecordListenEvent(*tr, NowUnixSeconds(), realSec);
            }
        }
    }
    currentTrackPlayAccumSec_ = 0.0;
    currentTrackPlayRecorded_ = false;

    // STRICTLY INDEPENDENT REPEAT COUNTERS:
    // Queue playback uses ONLY QueueItem::remainingRepeats and NEVER touches main-bar repeatOffActive_/repeatRemaining_.
    if (playSource_ == PlaySource::Queue &&
        currentQueueIndex_ >= 0 &&
        static_cast<size_t>(currentQueueIndex_) < queueItems_.size()) {
        auto& qItem = queueItems_[static_cast<size_t>(currentQueueIndex_)];
        if (qItem.remainingRepeats > 1) {
            --qItem.remainingRepeats;
            isSeeking_ = false;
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
        if (!audio_.RestartCurrent()) {
            audio_.PlayFile(currentPlayingPath_);
        }
        return;
    }
    PlayNext();
}

void MusicPlayerUI::EnqueueTrack(const std::string& filePath) {
    if (filePath.empty()) return;
    // Deduplicate: dropping the same track again increments its repeat counter instead of duplicating rows.
    for (auto& item : queueItems_) {
        if (item.filePath == filePath) {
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

void MusicPlayerUI::EnqueueArtist(const std::string& artistLower) {
    for (const auto& t : allTracks_) {
        if (t.artistLower == artistLower) {
            EnqueueTrack(t.filePath);
        }
    }
}

void MusicPlayerUI::EnterMiniMode() {
    if (isMiniMode_) return;
    isMiniMode_ = true;
    miniShowQueue_ = false;
    if (onToggleMiniMode_) onToggleMiniMode_(true);
}

void MusicPlayerUI::HandleDroppedPaths(const std::vector<std::wstring>& pathsWide, POINT clientPt) {
    if (pathsWide.empty()) return;
    const std::vector<std::string> imported = library_.AddPathsImmediate(pathsWide);
    if (imported.empty()) return;

    SyncLibraryIfNeeded();

    const bool droppedOnQueue =
        !isMiniMode_ && showQueue_ && (PtInRect(&queuePanelClientRect_, clientPt) != FALSE);

    if (droppedOnQueue) {
        for (const auto& p : imported) {
            EnqueueTrack(p);
        }
    } else {
        playbackContextPaths_ = imported;
        StartPlaybackFile(imported.front(), PlaySource::MainList, -1);
    }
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
        if (allTracks_[i].artistLower == artistLower) {
            idxs.push_back(i);
        }
    }
    if (!idxs.empty()) {
        PlayTrackByIndex(idxs.front(), &idxs);
    }
}

std::string MusicPlayerUI::PickFolderDialog() {
    std::string chosen;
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
                    chosen = TextUtil::WideToUtf8(path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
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
    SyncLibraryIfNeeded();

    ImGuiIO& io = ImGui::GetIO();
    // Keyboard shortcuts
    if (!io.WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            audio_.TogglePlayPause();
        }
        // Enter toggles right queue/playlist sidebar visibility
        if (!isMiniMode_ && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
            showQueue_ = !showQueue_;
        }
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        focusSearchRequested_ = true;
    }

    // Accumulate real active playback seconds (never inflated by seeking or paused state)
    if (!currentPlayingPath_.empty() && audio_.IsPlaying() && !isSeeking_) {
        currentTrackPlayAccumSec_ += static_cast<double>(std::clamp(io.DeltaTime, 0.0f, 0.25f));
    }

    constexpr ImGuiWindowFlags rootFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;

    // Strictly isolate mini-player rendering so zero main-window pixels can ever bleed through
    if (isMiniMode_) {
        queuePanelClientRect_ = { 0, 0, 0, 0 };
        const float miniW = std::max(1.0f, std::ceil(io.DisplaySize.x));
        const float miniH = std::max(1.0f, std::ceil(io.DisplaySize.y));
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(miniW, miniH), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ColBgMini);
        ImGui::Begin("##MiniPlayerWindow", nullptr, rootFlags);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(4);

        RenderMiniPlayer(miniW, miniH);
        RenderRepeatCountModal();
        RenderRatingPopup();

        ImGui::End();
        return;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(std::floor(vp->Pos.x), std::floor(vp->Pos.y)));
    ImGui::SetNextWindowSize(ImVec2(std::floor(vp->Size.x), std::floor(vp->Size.y)));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##MusicPlayerRoot", nullptr, rootFlags);
    ImGui::PopStyleVar(2);

    const float totalW = std::floor(vp->Size.x);
    const float totalH = std::floor(vp->Size.y);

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

    if (bodyOffsetY > 0.0f) {
        ImGui::SetCursorPos(ImVec2(0.0f, bodyOffsetY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
        ImGui::BeginChild("##MainAreaContent", ImVec2(contentW, std::max(60.0f, middleH - bodyOffsetY)),
            ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
    }

    switch (activeTab_) {
    case ActiveTab::Tracks:       RenderTracksTab(); break;
    case ActiveTab::Discography:  RenderDiscographyTab(); break;
    case ActiveTab::Artists:      RenderArtistsTab(); break;
    case ActiveTab::Albums:       RenderAlbumsTab(); break;
    case ActiveTab::Stats:        RenderStatsTab(); break;
    case ActiveTab::ListenLater:  RenderListenLaterTab(); break;
    case ActiveTab::Settings:     RenderSettingsTab(); break;
    case ActiveTab::CustomTab:    RenderCustomTab(); break;
    case ActiveTab::AlbumDetail:  RenderAlbumDetailTab(); break;
    case ActiveTab::ArtistDetail: RenderArtistDetailTab(); break;
    }

    if (bodyOffsetY > 0.0f) {
        ImGui::EndChild();
    }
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
        discographyPage_.IsModalOpen() ||
        openRepeatModalRequested_ ||
        openTabModalRequested_ ||
        openCustomTagsModalRequested_ ||
        openClearPlaylistModalRequested_ ||
        openListenLaterConfirmRequested_;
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
    RenderListenLaterConfirmModal();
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

    // Right side: scan status + "+ Папка"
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
        const bool selected =
            (tab.kind == "tracks" && (activeTab_ == ActiveTab::Tracks || activeTab_ == ActiveTab::Artists || activeTab_ == ActiveTab::Albums || activeTab_ == ActiveTab::AlbumDetail || activeTab_ == ActiveTab::ArtistDetail)) ||
            (tab.kind == "discography" && activeTab_ == ActiveTab::Discography) ||
            (tab.kind == "stats" && activeTab_ == ActiveTab::Stats) ||
            (tab.kind == "listen_later" && activeTab_ == ActiveTab::ListenLater) ||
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
        if (ImGui::Button(tab.title.c_str(), ImVec2(btnW, kTopTier1Height - 2.0f))) {
            backStack_.clear();
            if (tab.kind == "tracks") {
                activeTab_ = ActiveTab::Tracks;
            } else if (tab.kind == "discography") {
                activeTab_ = ActiveTab::Discography;
            } else if (tab.kind == "stats") {
                activeTab_ = ActiveTab::Stats;
            } else if (tab.kind == "listen_later") {
                activeTab_ = ActiveTab::ListenLater;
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
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("TOP_TAB_IDX")) {
                moveSrcIdx = *static_cast<const int*>(p->Data);
                moveDstIdx = i;
            } else if (tab.kind == "custom") {
                if (const ImGuiPayload* pt = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
                    library_.AddTrackToCustomTab(tab.id, static_cast<const char*>(pt->Data));
                } else if (const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("ALBUM_KEY")) {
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
            } else if (tab.kind == "listen_later") {
                if (const ImGuiPayload* pt = ImGui::AcceptDragDropPayload("TRACK_PATH")) {
                    library_.AddTrackToListenLater(static_cast<const char*>(pt->Data));
                } else if (const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("ALBUM_KEY")) {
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

    const float sortComboW = 200.0f;
    const float scaleGroupW = 236.0f;
    const float rightEdge = width - 14.0f;
    const float sortX = rightEdge - sortComboW;
    const float minLeftSpace = 14.0f + countW + 156.0f;

    if (width >= 760.0f && sortX - scaleGroupW - 76.0f > minLeftSpace) {
        ImGui::SetCursorPos(ImVec2(sortX - scaleGroupW - 74.0f, 12.0f));
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextMuted, u8"Масштаб:");
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(sortX - scaleGroupW - 10.0f, 6.0f));
        auto drawScaleBtn = [&](const char* label, RowScale s, float w) {
            const bool active = (rowScale_ == s);
            ImGui::PushStyleColor(ImGuiCol_Button, active ? ColAccent : ColComboBg);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ColAccentHover : ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(1, 1, 1, 1) : ColTextSecond);
            ImGui::PushFont(fontSmall_);
            if (ImGui::Button(label, ImVec2(w, 28.0f))) {
                rowScale_ = s;
            }
            ImGui::PopFont();
            ImGui::PopStyleColor(3);
        };
        drawScaleBtn(u8"Маленький", RowScale::Small, 82.0f);
        ImGui::SameLine(0.0f, 4.0f);
        drawScaleBtn(u8"Средний", RowScale::Medium, 74.0f);
        ImGui::SameLine(0.0f, 4.0f);
        drawScaleBtn(u8"Большой", RowScale::Large, 72.0f);
    }

    ImGui::SetCursorPos(ImVec2(sortX, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ColComboBg);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColComboBg);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 5.0f));
    const bool viewingAlbums = (activeTab_ == ActiveTab::Albums) ||
        (activeTab_ == ActiveTab::CustomTab && customTabViewMode_ == CustomTabViewMode::Albums);
    const SortMode displayedSortMode = (viewingAlbums && sortMode_ == SortMode::QualityDesc)
        ? SortMode::TitleAsc
        : sortMode_;

    ImGui::SetNextItemWidth(sortComboW);
    ImGui::PushFont(fontSmall_);
    if (ImGui::BeginCombo("##SortCombo", SortModeLabel(displayedSortMode))) {
        const SortMode modes[] = {
            SortMode::Custom,
            SortMode::TitleAsc,
            SortMode::ArtistAsc,
            SortMode::QualityDesc,
            SortMode::SizeDesc,
            SortMode::RecentlyAddedDesc,
            SortMode::RecentlyPlayedDesc
        };
        for (SortMode m : modes) {
            if (viewingAlbums && m == SortMode::QualityDesc) continue;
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
        const char* msg = library_.IsScanning()
            ? u8"Идёт сканирование выбранной папки..."
            : u8"Библиотека пуста. Нажмите «+ Папка» вверху справа или перетащите аудиофайлы.";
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
    // Unified row scale ladder (42px / 54px / 68px) with crisp 400px covers in Tracks & custom folder tabs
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

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(indices.size()), rowH);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const size_t trackIdx = indices[static_cast<size_t>(row)];
            const TrackItem& track = allTracks_[trackIdx];
            const bool isCurrent = (!currentPlayingPath_.empty() && track.filePath == currentPlayingPath_);

            ImGui::TableNextRow(ImGuiTableRowFlags_None, rowH);
            if (isCurrent) {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ToCol32(ColAccentDim));
            }

            ImGui::PushID(static_cast<int>(trackIdx));

            ImGui::TableSetColumnIndex(0);
            const ImVec2 cellStart = ImGui::GetCursorScreenPos();
            const float cellW = ImGui::GetContentRegionAvail().x;

            bool openContext = false;
            ImGui::Selectable("##RowSel", isCurrent,
                ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                ImVec2(0.0f, rowH - 2.0f));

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

            const float coverY = std::floor(cellStart.y + (rowH - coverSz) * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(std::floor(cellStart.x + 4.0f), coverY));
            RenderCoverBox(track.coverPath, coverSz, 5.0f, "##cov", track.filePath);

            const float textX = std::floor(cellStart.x + coverSz + 14.0f);
            const float textY = std::floor(cellStart.y + (rowH - ImGui::GetFontSize()) * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(textX, textY));
            DrawTruncatedText(track.title.c_str(), cellW - coverSz - 20.0f,
                ToCol32(isCurrent ? ColAccentHover : (track.isSkipped ? ColTextMuted : ColTextPrimary)), fontBody_, 16.5f);

            int col = 1;
            const float colTextOffsetY = (rowH - ImGui::GetFontSize()) * 0.5f;

            if (showArtist) {
                ImGui::TableSetColumnIndex(col++);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float cellMaxW = std::max(24.0f, ImGui::GetContentRegionAvail().x - 6.0f);
                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + colTextOffsetY));
                DrawTruncatedText(track.artist.c_str(), cellMaxW, ToCol32(ColTextSecond), fontBody_, 15.5f);
            }

            if (showAlbum) {
                ImGui::TableSetColumnIndex(col++);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + colTextOffsetY));
                DrawTruncatedText(track.album.c_str(), ImGui::GetContentRegionAvail().x - 6.0f, ToCol32(ColTextSecond), fontBody_, 15.5f);
            }

            ImGui::TableSetColumnIndex(col++);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + colTextOffsetY));
                ImGui::PushFont(fontSmall_);
                ImGui::TextColored(ColTextSecond, "%s", track.qualityText.c_str());
                ImGui::PopFont();
            }

            ImGui::TableSetColumnIndex(col++);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + colTextOffsetY));
                ImGui::PushFont(fontSmall_);
                ImGui::TextColored(ColTextSecond, "%s", track.sizeText.c_str());
                ImGui::PopFont();
            }

            ImGui::TableSetColumnIndex(col++);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + colTextOffsetY));
                ImGui::PushFont(fontSmall_);
                ImGui::TextColored(ColTextSecond, "%s", track.durationText.c_str());
                ImGui::PopFont();
            }

            if (openContext) {
                ImGui::OpenPopup("TrackContextMenu");
            }
            RenderTrackContextMenu(track, indices, trackIdx);

            ImGui::PopID();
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
        if (ImGui::MenuItem(u8"Перейти на страницу исполнителя")) {
            NavigateToArtist(track.artist);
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
        if (ImGui::MenuItem(u8"Удалить из списка")) {
            const std::string doomed = track.filePath;
            queueItems_.erase(
                std::remove_if(queueItems_.begin(), queueItems_.end(), [&](const QueueItem& q) {
                    return q.filePath == doomed;
                }),
                queueItems_.end());
            library_.RemoveTrack(doomed);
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
                ImGui::InvisibleButton("##AlbumCard", ImVec2(actualCardW, cardH));
                const bool hovered = ImGui::IsItemHovered();
                const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);

                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    AlbumDragPayload payload{};
                    std::snprintf(payload.titleLower, sizeof(payload.titleLower), "%s", album.titleLower.c_str());
                    std::snprintf(payload.artistLower, sizeof(payload.artistLower), "%s", album.artistLower.c_str());
                    ImGui::SetDragDropPayload("ALBUM_KEY", &payload, sizeof(payload));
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
                    ImGui::EndPopup();
                }

                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(cardMin, cardMax, ToCol32(hovered ? ColBgCardHover : ColBgCard), 10.0f);
                dl->AddRect(cardMin, cardMax, ToCol32(hovered ? ColAccent : ColBorder), 10.0f, 0, hovered ? 1.5f : 1.0f);

                std::string sampleAudioPath;
                for (const auto& tr : allTracks_) {
                    if (tr.albumLower == album.titleLower && tr.artistLower == album.artistLower && !tr.filePath.empty()) {
                        sampleAudioPath = tr.filePath;
                        break;
                    }
                }
                ImGui::SetCursorScreenPos(ImVec2(std::floor(cardMin.x + 8.0f), std::floor(cardMin.y + 8.0f)));
                RenderCoverBox(album.coverPath, coverSz, 8.0f, "##acov", sampleAudioPath);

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
                const std::string& resolvedPhoto = !onlinePhoto.empty() ? onlinePhoto : artist.coverPath;

                // Top square photo (edge-to-edge cover-fit crop, top corners rounded 10px)
                ImGui::SetCursorScreenPos(cardMin);
                RenderCoverBoxFit(resolvedPhoto, actualCardW, actualCardW, 10.0f, ImDrawFlags_RoundCornersTop);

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

    // Blurred album cover strictly inside ##AlbumDetailBanner
    if (!cover.empty()) {
        if (ID3D11ShaderResourceView* blurSrv = textures_.GetBlurredTexture(cover)) {
            const ImVec2 bMax(bPos.x + innerW, bPos.y + bannerH);
            const float boxAspect = innerW / bannerH;
            ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
            if (boxAspect > 1.0f) {
                const float padV = (1.0f - (1.0f / boxAspect)) * 0.5f;
                uv0.y = padV;
                uv1.y = 1.0f - padV;
            } else {
                const float padU = (1.0f - boxAspect) * 0.5f;
                uv0.x = padU;
                uv1.x = 1.0f - padU;
            }
            if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
                bdl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
                bdl->AddImageRounded(SrvToImTex(blurSrv), bPos, bMax, uv0, uv1, IM_COL32_WHITE, 12.0f);
                bdl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
            } else {
                bdl->AddImageRounded(SrvToImTex(blurSrv), bPos, bMax, uv0, uv1, IM_COL32_WHITE, 12.0f);
            }
            bdl->AddRectFilled(bPos, bMax, IM_COL32(13, 18, 24, 175), 12.0f);
        }
    }

    std::string detailSampleAudioPath;
    if (!detailTrackIndices_.empty() && detailTrackIndices_.front() < allTracks_.size()) {
        detailSampleAudioPath = allTracks_[detailTrackIndices_.front()].filePath;
    }
    const float coverSz = 156.0f;
    const ImVec2 covPos(bPos.x + 20.0f, bPos.y + 20.0f);
    // Soft drop shadow behind 156x156 album cover
    bdl->AddRectFilled(ImVec2(covPos.x + 2.0f, covPos.y + 6.0f), ImVec2(covPos.x + coverSz + 2.0f, covPos.y + coverSz + 6.0f), IM_COL32(0, 0, 0, 110), 10.0f);
    ImGui::SetCursorPos(ImVec2(20.0f, 20.0f));
    RenderCoverBox(cover, coverSz, 10.0f, "##DetailAlbumCover", detailSampleAudioPath);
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

    // Modern 1:1 action buttons (screenshot 2): Play Album | Listen Later toggle | Rate Album ★
    const bool isInListenLater = std::any_of(listenLaterAlbums_.begin(), listenLaterAlbums_.end(),
        [&](const SavedAlbumRef& r) {
            return r.titleLower == activeAlbumTitleLower_ && r.artistLower == activeAlbumArtistLower_;
        });
    const int albumRating = library_.GetAlbumRating(activeAlbumArtistLower_, activeAlbumTitleLower_);

    // 1. Blue "▶ Слушать альбом"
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

    // 2. Toggle "В «Слушать позже»" / "✓ Убрать из «Слушать позже»"
    const char* llLabel = isInListenLater ? u8"✓ Убрать из «Слушать позже»" : u8"В «Слушать позже»";
    ImGui::PushFont(fontSmall_);
    const float llBtnW = ImGui::CalcTextSize(llLabel).x + 26.0f;
    ImGui::PopFont();
    ImGui::SetCursorPos(ImVec2(btnX, 126.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, isInListenLater ? ImVec4(0.086f, 0.220f, 0.145f, 1.0f) : ColSkipOffBg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, isInListenLater ? ImVec4(0.118f, 0.290f, 0.188f, 1.0f) : ColSkipOffHov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, isInListenLater ? ImVec4(0.133f, 0.773f, 0.369f, 0.65f) : ColBorderSoft);
    ImGui::PushStyleColor(ImGuiCol_Text, isInListenLater ? ImVec4(0.525f, 0.937f, 0.675f, 1.0f) : ColTextPrimary);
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
    btnX += llBtnW + 10.0f;

    // 3. "Оценить альбом" / "Оценка: 9" with crisp vector star (no ★ glyph in text)
    char rateLabel[64];
    if (albumRating > 0) {
        std::snprintf(rateLabel, sizeof(rateLabel), u8"     Оценка: %d", albumRating);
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
        const bool isPlaying = (!currentPlayingPath_.empty() && tr.filePath == currentPlayingPath_);
        const bool isRemembered = (row == rememberedIdx);

        ImGui::PushID(static_cast<int>(trackIdx));
        const ImVec2 rMin = ImGui::GetCursorScreenPos();
        const float rW = std::max(160.0f, ImGui::GetContentRegionAvail().x - 4.0f);
        const float rH = 40.0f;

        // Strictly aligned right columns: [Rating star: 48px] -> [Duration: 56px] -> [Skip button: 46px]
        const float starW = 48.0f;
        const float starH = 24.0f;
        const float durW = 56.0f;
        const float skipW = 46.0f;
        const float skipH = 24.0f;
        const float skipX = rMin.x + rW - skipW - 10.0f;
        const float skipY = rMin.y + (rH - skipH) * 0.5f;
        const float durRightX = skipX - 12.0f;
        const float starX = durRightX - durW - starW;
        const float starY = rMin.y + (rH - starH) * 0.5f;

        const float playHitW = std::max(80.0f, starX - rMin.x - 10.0f);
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
        activeTab_ = ActiveTab::Tracks;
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
        [this](const std::string& filePath, bool openPopup) {
            auto it = pathToIndex_.find(filePath);
            if (it == pathToIndex_.end() || it->second >= allTracks_.size()) return;
            if (openPopup) {
                ImGui::OpenPopup("TrackContextMenu");
            }
            const std::vector<size_t> singleCtx = { it->second };
            RenderTrackContextMenu(allTracks_[it->second], singleCtx, it->second);
        });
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
        StartPlaybackFile(filePath, PlaySource::MainList, -1);
    };
    cb.onEnqueueTrack = [this](const std::string& filePath) {
        EnqueueTrack(filePath);
    };
    cb.onOpenRating = [this](const std::string& filePath) {
        OpenRatingPopup(filePath);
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

    // Header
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
    ImGui::TextColored(ColTextMuted, "%s", qMeta.c_str());
    ImGui::PopFont();

    const float listTop = 62.0f;
    const float footerH = 54.0f;
    const float boxH = std::max(80.0f, height - listTop - footerH);

    ImGui::SetCursorPos(ImVec2(10.0f, listTop));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##QueueDropZone", ImVec2(width - 20.0f, boxH), ImGuiChildFlags_Border);
    ImGui::PopStyleColor();

    int removeIdx = -1;
    int playIdx = -1;
    int moveSrcIdx = -1;
    int moveDstIdx = -1;
    bool moveAfter = false;

    if (queueItems_.empty()) {
        const char* emptyLabel = u8"Плейлист пуст";
        const ImVec2 esz = fontSmall_->CalcTextSizeA(14.0f, 240.0f, 0.0f, emptyLabel);
        const ImVec2 qwp = ImGui::GetWindowPos();
        const float boxW = width - 20.0f;
        ImGui::GetWindowDrawList()->AddText(
            fontSmall_, 14.0f,
            ImVec2(std::floor(qwp.x + (boxW - esz.x) * 0.5f), std::floor(qwp.y + (boxH - esz.y) * 0.5f)),
            ToCol32(ColTextMuted), emptyLabel);
    } else {
        for (int i = 0; i < static_cast<int>(queueItems_.size()); ++i) {
            auto& qItem = queueItems_[static_cast<size_t>(i)];
            const TrackItem* tr = FindTrackByPath(qItem.filePath);
            if (!tr) continue;

            const bool isActiveQ = (playSource_ == PlaySource::Queue && currentQueueIndex_ == i);

            ImGui::PushID(i);
            const ImVec2 rowStart = ImGui::GetCursorScreenPos();
            const float rowW = std::max(120.0f, ImGui::GetContentRegionAvail().x);
            const float rowH = 50.0f;

            ImGui::SetNextItemAllowOverlap();
            ImGui::Selectable("##QRow", isActiveQ,
                ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                ImVec2(rowW, rowH - 2.0f));
            const ImVec2 rMin = ImGui::GetItemRectMin();
            const ImVec2 rMax = ImGui::GetItemRectMax();

            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                playIdx = i;
            }

            // Drag to reorder inside queue (no preview tooltip)
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                ImGui::SetDragDropPayload("QUEUE_ROW_IDX", &i, sizeof(int));
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                const bool after = (ImGui::GetIO().MousePos.y > (rMin.y + rMax.y) * 0.5f);
                if (const ImGuiPayload* pq = ImGui::AcceptDragDropPayload("QUEUE_ROW_IDX")) {
                    moveSrcIdx = *static_cast<const int*>(pq->Data);
                    moveDstIdx = i;
                    moveAfter = after;
                }
                ImGui::EndDragDropTarget();
            }

            if (isActiveQ) {
                ImGui::GetWindowDrawList()->AddRect(rMin, rMax, ToCol32(ColAccent), 6.0f, 0, 1.0f);
            }

            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 6.0f, rowStart.y + 7.0f));
            RenderCoverBox(tr->coverPath, 34.0f, 5.0f, "##qcov");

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
                qItem.repeatCount = std::min(999, qItem.repeatCount + 1);
                qItem.remainingRepeats = std::min(999, qItem.remainingRepeats + 1);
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
        } else if (const ImGuiPayload* p2 = ImGui::AcceptDragDropPayload("ALBUM_KEY")) {
            const auto* ap = static_cast<const AlbumDragPayload*>(p2->Data);
            EnqueueAlbum(ap->titleLower, ap->artistLower);
        } else if (const ImGuiPayload* p3 = ImGui::AcceptDragDropPayload("ARTIST_KEY")) {
            const auto* ar = static_cast<const ArtistDragPayload*>(p3->Data);
            EnqueueArtist(ar->artistLower);
        }
        ImGui::EndDragDropTarget();
    }

    if (playIdx >= 0 && static_cast<size_t>(playIdx) < queueItems_.size()) {
        PlayQueueItem(playIdx);
    }

    if (moveSrcIdx >= 0 && moveDstIdx >= 0 && moveSrcIdx != moveDstIdx &&
        static_cast<size_t>(moveSrcIdx) < queueItems_.size() &&
        static_cast<size_t>(moveDstIdx) < queueItems_.size()) {
        QueueItem moved = queueItems_[static_cast<size_t>(moveSrcIdx)];
        std::string curQueuePath = (playSource_ == PlaySource::Queue && currentQueueIndex_ >= 0 &&
            static_cast<size_t>(currentQueueIndex_) < queueItems_.size())
            ? queueItems_[static_cast<size_t>(currentQueueIndex_)].filePath
            : std::string{};

        queueItems_.erase(queueItems_.begin() + moveSrcIdx);
        int insertPos = moveDstIdx;
        if (moveSrcIdx < moveDstIdx) --insertPos;
        if (moveAfter) ++insertPos;
        insertPos = std::clamp(insertPos, 0, static_cast<int>(queueItems_.size()));
        queueItems_.insert(queueItems_.begin() + insertPos, std::move(moved));

        if (!curQueuePath.empty()) {
            for (int k = 0; k < static_cast<int>(queueItems_.size()); ++k) {
                if (queueItems_[static_cast<size_t>(k)].filePath == curQueuePath) {
                    currentQueueIndex_ = k;
                    break;
                }
            }
        }
    }

    if (removeIdx >= 0 && static_cast<size_t>(removeIdx) < queueItems_.size()) {
        queueItems_.erase(queueItems_.begin() + removeIdx);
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

    const TrackItem* current = FindTrackByPath(currentPlayingPath_);
    const float sideW = std::clamp(width * 0.25f, 180.0f, 300.0f);

    // LEFT: Cover + Title + Artist
    ImGui::SetCursorPos(ImVec2(14.0f, (height - 54.0f) * 0.5f));
    RenderCoverBox(current ? current->coverPath : std::string{}, 54.0f, 6.0f, "##NowCov", current ? current->filePath : std::string{});

    const float infoX = 78.0f;
    const float infoMaxW = sideW - infoX - 8.0f;
    if (current) {
        const float linkW = std::max(40.0f, infoMaxW);
        ImGui::SetCursorPos(ImVec2(infoX, 20.0f));
        const ImVec2 tPos = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##NowTitleBtn", ImVec2(linkW, 20.0f))) {
            NavigateToAlbum(current->album, current->artist);
        }
        const bool tHover = ImGui::IsItemHovered();
        ImGui::SetCursorScreenPos(tPos);
        DrawTruncatedText(current->title.c_str(), linkW,
            ToCol32(tHover ? ColAccentHover : ColTextPrimary), fontBold_, 15.0f);

        ImGui::SetCursorPos(ImVec2(infoX, 42.0f));
        const ImVec2 aPos = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##NowArtistBtn", ImVec2(linkW, 18.0f))) {
            NavigateToArtist(current->artist);
        }
        const bool aHover = ImGui::IsItemHovered();
        ImGui::SetCursorScreenPos(aPos);
        DrawTruncatedText(current->artist.c_str(), linkW,
            ToCol32(aHover ? ColTextPrimary : ColTextSecond), fontSmall_, 13.5f);
    } else {
        ImGui::SetCursorPos(ImVec2(infoX, 30.0f));
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextMuted, u8"Ничего не играет");
        ImGui::PopFont();
    }

    // CENTER: STRICTLY MIRROR-SYMMETRIC TRANSPORT
    // Left:  [Repeat-Off] [Repeat-Count] [Prev]
    // Center: [Play / Pause]
    // Right: [Next] [Order / Shuffle] [Rating Star]
    // All 6 side buttons share identical hitbox (38x32) and spacing (8px; 12px from Play/Pause).
    const float centerW = std::max(300.0f, width - sideW * 2.0f);
    const float centerMidX = width * 0.5f;
    const bool playing = audio_.IsPlaying();
    const float rowCY = 28.0f;
    const ImVec4 subtleHover(1.0f, 1.0f, 1.0f, 0.07f);
    const ImVec4 subtleActive(1.0f, 1.0f, 1.0f, 0.11f);

    constexpr float kPlaySize = 40.0f;
    constexpr float kPlayHalf = kPlaySize * 0.5f;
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

    // L1. Repeat-Off
    {
        const bool offActive = repeatOffActive_ || (repeatRemaining_ <= 0);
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
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        const ImU32 iconCol = ToCol32(offActive ? ColAccentHover : (hov ? ColTextPrimary : ColTextSecond));
        DrawIconRepeat(dl, ImVec2(wp.x + leftSlot1X + kBtnW * 0.5f, wp.y + rowCY), 7.2f, iconCol, true);
    }

    // L2. Repeat-Count (MainList only — never overwritten by queue)
    {
        const bool countActive = (!repeatOffActive_ && repeatRemaining_ > 0);
        ImGui::SetCursorPos(ImVec2(leftSlot2X, rowCY - kBtnH * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, subtleHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, subtleActive);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        if (ImGui::Button("##RepeatCountBtn", ImVec2(kBtnW, kBtnH))) {
            repeatOffActive_ = false;
            repeatRemaining_ = std::min(999, repeatRemaining_ + 1);
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            repeatEditValue_ = repeatRemaining_;
            openRepeatModalRequested_ = true;
            focusRepeatInput_ = true;
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        const ImU32 iconCol = ToCol32(countActive ? ColAccentHover : (hov ? ColTextPrimary : ColTextSecond));
        DrawIconRepeat(dl, ImVec2(wp.x + leftSlot2X + 12.0f, wp.y + rowCY), 6.2f, iconCol, false);

        char cntBuf[16];
        std::snprintf(cntBuf, sizeof(cntBuf), "%d", repeatRemaining_);
        const ImVec2 cntSz = fontSmall_->CalcTextSizeA(12.0f, 30.0f, 0.0f, cntBuf);
        dl->AddText(fontSmall_, 12.0f,
            ImVec2(wp.x + leftSlot2X + 22.0f + (14.0f - cntSz.x) * 0.5f, wp.y + rowCY - cntSz.y * 0.5f),
            ToCol32(countActive ? ColAccentHover : (hov ? ColTextPrimary : ColTextSecond)), cntBuf);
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
        if (!audio_.HasActiveSound() && !filteredTrackIndices_.empty()) {
            PlayTrackByIndex(filteredTrackIndices_.front(), &filteredTrackIndices_);
        } else {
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

    // R3. Track Rating Star (moved symmetrically to the right side)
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

    // SYMMETRIC SEEK BAR WITH EQUAL FIXED TIME SLOTS
    const double totalSec = audio_.GetTotalSeconds();
    const double curSec = audio_.GetCurrentSeconds();
    float sliderVal = isSeeking_ ? seekPreviewSec_ : static_cast<float>(curSec);
    const float maxSec = static_cast<float>(std::max(1.0, totalSec));

    constexpr float kTimeSlotW = 54.0f;
    constexpr float kTimeGap = 10.0f;
    const float sliderW = std::clamp(centerW - (kTimeSlotW + kTimeGap) * 2.0f, 120.0f, 520.0f);
    const float sliderX = centerMidX - sliderW * 0.5f;

    const std::string curLabel = TextUtil::FormatDuration(isSeeking_ ? static_cast<double>(seekPreviewSec_) : curSec);
    const std::string totLabel = TextUtil::FormatDuration(totalSec);

    const ImVec2 curSz = fontSmall_->CalcTextSizeA(12.5f, kTimeSlotW, 0.0f, curLabel.c_str());
    const float leftTimeX = wp.x + sliderX - kTimeGap - curSz.x;
    dl->AddText(fontSmall_, 12.5f, ImVec2(leftTimeX, wp.y + 56.5f), ToCol32(ColTextSecond), curLabel.c_str());

    ImGui::SetCursorPos(ImVec2(sliderX, 53.0f));
    CustomSlider("##SeekSlider", &sliderVal, 0.0f, maxSec, sliderW, 4.0f, 6.0f);
    if (ImGui::IsItemActive()) {
        isSeeking_ = true;
        seekPreviewSec_ = sliderVal;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemDeactivated() && isSeeking_)) {
        if (audio_.HasActiveSound()) {
            audio_.SeekSeconds(static_cast<double>(sliderVal));
        }
        isSeeking_ = false;
    }

    const float rightTimeX = wp.x + sliderX + sliderW + kTimeGap;
    dl->AddText(fontSmall_, 12.5f, ImVec2(rightTimeX, wp.y + 56.5f), ToCol32(ColTextSecond), totLabel.c_str());

    // RIGHT: Mute + Volume slider (mini-player opens via titlebar minimize button)
    const float volSliderW = 104.0f;
    const float volX = width - volSliderW - 16.0f;

    ImGui::SetCursorPos(ImVec2(volX - 32.0f, 27.0f));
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
    }
    DrawIconSpeaker(dl, ImVec2(wp.x + volX - 18.0f, wp.y + 41.0f), 9.0f, ToCol32(muted_ ? ColDanger : ColTextPrimary), muted_ || volume_ <= 0.001f);
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(volX, 31.0f));
    if (CustomSlider("##VolSlider", &volume_, 0.0f, 1.0f, volSliderW, 3.5f, 5.5f)) {
        muted_ = (volume_ <= 0.001f);
        if (!muted_) lastNonZeroVolume_ = volume_;
        audio_.SetVolume(volume_);
    }

    ImGui::EndChild();
}

void MusicPlayerUI::RenderMiniPlayer(float width, float height) {
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    width = std::max(1.0f, std::ceil(disp.x > 0.0f ? disp.x : width));
    height = std::max(1.0f, std::ceil(disp.y > 0.0f ? disp.y : height));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMini);
    ImGui::BeginChild("##MiniPlayerRoot", ImVec2(width, height), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp(0.0f, 0.0f);
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.05f);
    const TrackItem* current = FindTrackByPath(currentPlayingPath_);
    const std::string coverPath = current ? current->coverPath : std::string{};
    const std::string audioPath = current ? current->filePath : std::string{};

    // 100% full-bleed blurred cover background from (0,0) to DisplaySize (zero black gaps on resize)
    ID3D11ShaderResourceView* blurSrv = coverPath.empty() ? nullptr : textures_.GetBlurredTexture(coverPath);
    if (blurSrv && width > 1.0f && height > 1.0f) {
        const float boxAspect = width / height;
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        if (boxAspect > 1.0f) {
            const float padV = (1.0f - (1.0f / boxAspect)) * 0.5f;
            uv0.y = padV;
            uv1.y = 1.0f - padV;
        } else {
            const float padU = (1.0f - boxAspect) * 0.5f;
            uv0.x = padU;
            uv1.x = 1.0f - padU;
        }
        if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
            dl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
            dl->AddImage(SrvToImTex(blurSrv), wp, ImVec2(wp.x + width, wp.y + height), uv0, uv1, IM_COL32_WHITE);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImage(SrvToImTex(blurSrv), wp, ImVec2(wp.x + width, wp.y + height), uv0, uv1, IM_COL32_WHITE);
        }
        dl->AddRectFilled(wp, ImVec2(wp.x + width, wp.y + height), IM_COL32(10, 14, 20, 128));
    } else {
        dl->AddRectFilled(wp, ImVec2(wp.x + width, wp.y + height), IM_COL32(19, 26, 34, 255));
    }
    // Subtle dark scrim at the bottom so title, slider, and controls stay crisp
    dl->AddRectFilledMultiColor(
        ImVec2(wp.x, wp.y + std::max(0.0f, height - 155.0f)),
        ImVec2(wp.x + width, wp.y + height),
        IM_COL32(10, 14, 20, 0), IM_COL32(10, 14, 20, 0),
        IM_COL32(10, 14, 20, 185), IM_COL32(10, 14, 20, 185));

    const float ctrlCY = height - 29.0f;
    const float seekY = height - 70.0f;
    const float infoTopY = height - 126.0f;

    bool coverDragClicked = false;
    bool coverDoubleClicked = false;

    // Centered proportional HD square cover (no squashing, no stripes, CornerRadius = 10)
    const float pad = 16.0f;
    const float topSafeY = 44.0f;
    const float maxCoverW = std::max(72.0f, width - pad * 2.0f);
    const float maxCoverH = std::max(72.0f, infoTopY - topSafeY - 12.0f);
    const float coverSz = std::floor(std::min(maxCoverW, maxCoverH));
    const float coverX = std::floor((width - coverSz) * 0.5f);
    const float coverY = std::floor(topSafeY + (maxCoverH - coverSz) * 0.5f);
    const ImVec2 cMin(wp.x + coverX, wp.y + coverY);
    const ImVec2 cMax(cMin.x + coverSz, cMin.y + coverSz);

    ID3D11ShaderResourceView* origSrv = audioPath.empty() ? nullptr : textures_.GetOriginalCoverTexture(audioPath);
    if (!origSrv && !coverPath.empty()) {
        origSrv = textures_.GetOrRequest(coverPath, audioPath);
    }

    if (!miniShowQueue_) {
        if (origSrv) {
            // Soft shadow under floating square cover
            dl->AddRectFilled(ImVec2(cMin.x, cMin.y + 6.0f), ImVec2(cMax.x, cMax.y + 6.0f), IM_COL32(0, 0, 0, 95), 10.0f);
            if (ID3D11SamplerState* linearSamp = textures_.GetLinearSampler()) {
                dl->AddCallback(UiApplyLinearSamplerCallback, linearSamp);
                dl->AddImageRounded(SrvToImTex(origSrv), cMin, cMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10.0f);
                dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
            } else {
                dl->AddImageRounded(SrvToImTex(origSrv), cMin, cMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10.0f);
            }
        } else {
            dl->AddRectFilled(cMin, cMax, IM_COL32(25, 34, 45, 210), 10.0f);
            DrawIconNote(dl, ImVec2((cMin.x + cMax.x) * 0.5f, (cMin.y + cMax.y) * 0.5f), coverSz * 0.34f, ToCol32(ColTextMuted));
        }

        // Double-click LMB resets mini-player to 340 x 460 px; single-click drags window
        ImGui::SetCursorPos(ImVec2(coverX, coverY));
        ImGui::InvisibleButton("##MiniCoverReset", ImVec2(coverSz, coverSz));
        if (ImGui::IsItemHovered()) {
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                coverDoubleClicked = true;
            } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                coverDragClicked = true;
            }
        }
    } else {
        // Playlist overlay matching reference video: dark translucent rounded card over cover region
        const float overlayWidth = std::min(width - 24.0f, 340.0f);
        const float overlayX = std::floor((width - overlayWidth) * 0.5f);
        const float overlayTop = topSafeY;
        const float overlayBottom = std::max(overlayTop + 90.0f, infoTopY - 10.0f);
        const float hdrH = 40.0f;

        dl->AddRectFilled(
            ImVec2(wp.x + overlayX, wp.y + overlayTop),
            ImVec2(wp.x + overlayX + overlayWidth, wp.y + overlayBottom),
            IM_COL32(14, 19, 27, 234),
            10.0f);

        ImGui::SetCursorPos(ImVec2(overlayX + 14.0f, overlayTop + 10.0f));
        ImGui::PushFont(fontSubHeader_ ? fontSubHeader_ : fontBold_);
        ImGui::TextColored(ImVec4(0.957f, 0.965f, 0.980f, 1.0f), u8"Плейлист");
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(overlayX + overlayWidth - 34.0f, overlayTop + 7.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.14f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 13.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        if (ImGui::Button("##MiniQueueCloseBtn", ImVec2(26.0f, 26.0f))) {
            miniShowQueue_ = false;
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        DrawIconClose(dl, ImVec2(wp.x + overlayX + overlayWidth - 21.0f, wp.y + overlayTop + 20.0f), 4.5f, IM_COL32(232, 238, 246, 255));

        dl->AddLine(
            ImVec2(wp.x + overlayX + 12.0f, wp.y + overlayTop + hdrH),
            ImVec2(wp.x + overlayX + overlayWidth - 12.0f, wp.y + overlayTop + hdrH),
            IM_COL32(255, 255, 255, 28), 1.0f);

        const float listTop = overlayTop + hdrH + 4.0f;
        const float listH = std::max(40.0f, overlayBottom - listTop - 6.0f);
        ImGui::SetCursorPos(ImVec2(overlayX + 6.0f, listTop));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("##MiniQueueList", ImVec2(std::max(100.0f, overlayWidth - 12.0f), listH), ImGuiChildFlags_None);
        ImGui::PopStyleColor();

        int rmIdx = -1;
        int plIdx = -1;
        if (queueItems_.empty()) {
            ImGui::PushFont(fontSmall_);
            const char* emptyTxt = u8"Плейлист пуст";
            const ImVec2 esz = fontSmall_->CalcTextSizeA(14.0f, 240.0f, 0.0f, emptyTxt);
            ImGui::SetCursorPos(ImVec2(std::max(12.0f, (overlayWidth - 12.0f - esz.x) * 0.5f), std::max(16.0f, listH * 0.40f)));
            ImGui::TextColored(ImVec4(0.80f, 0.85f, 0.92f, 0.88f), "%s", emptyTxt);
            ImGui::PopFont();
        } else {
            for (int i = 0; i < static_cast<int>(queueItems_.size()); ++i) {
                auto& q = queueItems_[static_cast<size_t>(i)];
                const TrackItem* tr = FindTrackByPath(q.filePath);
                if (!tr) continue;
                const bool activeQ = (playSource_ == PlaySource::Queue && currentQueueIndex_ == i);

                ImGui::PushID(5000 + i);
                const ImVec2 rs = ImGui::GetCursorScreenPos();
                const float rw = std::max(100.0f, ImGui::GetContentRegionAvail().x);
                ImGui::SetNextItemAllowOverlap();
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.231f, 0.510f, 0.965f, 0.28f));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.10f));
                ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.231f, 0.510f, 0.965f, 0.36f));
                const bool rowClicked = ImGui::Selectable("##MQRow", activeQ,
                    ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                    ImVec2(rw, 42.0f));
                const bool rowDouble = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                ImGui::PopStyleColor(3);

                ImGui::SetCursorScreenPos(ImVec2(rs.x + 6.0f, rs.y + 6.0f));
                RenderCoverBox(tr->coverPath, 30.0f, 5.0f, "##mqc", tr->filePath);

                const float rightReserved = 96.0f;
                ImGui::SetCursorScreenPos(ImVec2(rs.x + 42.0f, rs.y + 5.0f));
                DrawTruncatedText(tr->title.c_str(), std::max(40.0f, rw - 42.0f - rightReserved),
                    activeQ ? IM_COL32(125, 185, 255, 255) : IM_COL32(246, 248, 252, 255), fontBold_, 13.5f);
                ImGui::SetCursorScreenPos(ImVec2(rs.x + 42.0f, rs.y + 23.0f));
                DrawTruncatedText(tr->artist.c_str(), std::max(40.0f, rw - 42.0f - rightReserved),
                    IM_COL32(178, 192, 209, 232), fontSmall_, 11.8f);

                const ImVec2 durSz = fontSmall_->CalcTextSizeA(11.5f, 64.0f, 0.0f, tr->durationText.c_str());
                ImGui::GetWindowDrawList()->AddText(fontSmall_, 11.5f,
                    ImVec2(rs.x + rw - 48.0f - durSz.x, rs.y + 14.0f),
                    activeQ ? IM_COL32(147, 197, 253, 255) : IM_COL32(182, 196, 214, 225),
                    tr->durationText.c_str());

                bool actionBtnClicked = false;
                ImGui::SetCursorScreenPos(ImVec2(rs.x + rw - 42.0f, rs.y + 11.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.20f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.97f, 1.0f, 1.0f));
                if (ImGui::Button("+##mqp", ImVec2(18.0f, 20.0f))) {
                    q.repeatCount = std::min(999, q.repeatCount + 1);
                    q.remainingRepeats = std::min(999, q.remainingRepeats + 1);
                    actionBtnClicked = true;
                }
                if (ImGui::IsItemHovered() && q.repeatCount > 1) {
                    ImGui::SetTooltip(u8"Повторов: ×%d", q.repeatCount);
                }
                ImGui::SetCursorScreenPos(ImVec2(rs.x + rw - 21.0f, rs.y + 11.0f));
                if (ImGui::Button(u8"×##mqrm", ImVec2(18.0f, 20.0f))) {
                    rmIdx = i;
                    actionBtnClicked = true;
                }
                ImGui::PopStyleColor(3);
                ImGui::PopStyleVar(2);

                if ((rowClicked || rowDouble) && !actionBtnClicked) {
                    plIdx = i;
                }

                ImGui::SetCursorScreenPos(ImVec2(rs.x, rs.y + 44.0f));
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

        if (plIdx >= 0) PlayQueueItem(plIdx);
        if (rmIdx >= 0 && static_cast<size_t>(rmIdx) < queueItems_.size()) {
            queueItems_.erase(queueItems_.begin() + rmIdx);
            if (playSource_ == PlaySource::Queue) {
                if (currentQueueIndex_ == rmIdx) {
                    currentQueueIndex_ = -1;
                    playSource_ = PlaySource::MainList;
                } else if (currentQueueIndex_ > rmIdx) {
                    --currentQueueIndex_;
                }
            }
        }
    }

    // Centered bold white track title + muted "Исполнитель — Альбом" below cover
    const std::string tStr = current ? current->title : std::string(u8"Ничего не играет");
    const std::string sStr = current ? (current->artist + u8" — " + current->album) : std::string();
    const float textMaxW = std::max(100.0f, width - 28.0f);

    ImFont* titleFont = fontMiniTitle_ ? fontMiniTitle_ : fontBold_;
    ImFont* subFont = fontMiniSub_ ? fontMiniSub_ : fontBody_;

    const ImVec2 tSz = titleFont->CalcTextSizeA(19.0f, 2000.0f, 0.0f, tStr.c_str());
    const float tX = wp.x + (width - std::min(tSz.x, textMaxW)) * 0.5f;
    const ImVec4 tClip(wp.x + 14.0f, wp.y + infoTopY, wp.x + width - 14.0f, wp.y + infoTopY + 26.0f);
    dl->AddText(titleFont, 19.0f, ImVec2(tX, wp.y + infoTopY + 1.0f), ToCol32(ColTextPrimary), tStr.c_str(), nullptr, 0.0f, &tClip);

    if (!sStr.empty()) {
        const ImVec2 sSz = subFont->CalcTextSizeA(15.0f, 2000.0f, 0.0f, sStr.c_str());
        const float sX = wp.x + (width - std::min(sSz.x, textMaxW)) * 0.5f;
        const ImVec4 sClip(wp.x + 14.0f, wp.y + infoTopY + 24.0f, wp.x + width - 14.0f, wp.y + infoTopY + 50.0f);
        dl->AddText(subFont, 15.0f, ImVec2(sX, wp.y + infoTopY + 26.0f), ToCol32(ImVec4(0.62f, 0.68f, 0.76f, 0.92f)), sStr.c_str(), nullptr, 0.0f, &sClip);
    }

    // Thin progress slider with current time left and total time right
    const double totalSec = audio_.GetTotalSeconds();
    const double curSec = audio_.GetCurrentSeconds();
    float sliderVal = isSeeking_ ? seekPreviewSec_ : static_cast<float>(curSec);
    const float maxSec = static_cast<float>(std::max(1.0, totalSec));
    const std::string curLabel = TextUtil::FormatDuration(isSeeking_ ? static_cast<double>(seekPreviewSec_) : curSec);
    const std::string totLabel = TextUtil::FormatDuration(totalSec);

    const float sideTimeW = 40.0f;
    const float seekX = 12.0f + sideTimeW;
    const float seekW = std::max(60.0f, width - 24.0f - sideTimeW * 2.0f);

    const ImVec2 clSz = fontSmall_->CalcTextSizeA(11.5f, sideTimeW, 0.0f, curLabel.c_str());
    dl->AddText(fontSmall_, 11.5f, ImVec2(wp.x + seekX - 6.0f - clSz.x, wp.y + seekY + 5.0f), ToCol32(ColTextSecond), curLabel.c_str());
    dl->AddText(fontSmall_, 11.5f, ImVec2(wp.x + seekX + seekW + 6.0f, wp.y + seekY + 5.0f), ToCol32(ColTextSecond), totLabel.c_str());

    ImGui::SetCursorPos(ImVec2(seekX, seekY));
    CustomSlider("##MiniSeekSlider", &sliderVal, 0.0f, maxSec, seekW, 3.0f, 5.0f);
    if (ImGui::IsItemActive()) {
        isSeeking_ = true;
        seekPreviewSec_ = sliderVal;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemDeactivated() && isSeeking_)) {
        if (audio_.HasActiveSound()) {
            audio_.SeekSeconds(static_cast<double>(sliderVal));
        }
        isSeeking_ = false;
    }

    // Bottom row: [Vol] ... [RepOff] [RepCnt] [Prev] [Play/Pause] [Next] [Shuffle/Order] ... [Playlist] [Expand]
    const float midX = width * 0.5f;
    const bool playing = audio_.IsPlaying();

    auto miniIconBtn = [&](const char* id, float x, float y, float w, float h, bool activeTint, bool& outHovered) -> bool {
        ImGui::SetCursorPos(ImVec2(x, y));
        const ImGuiID animId = ImGui::GetID(id);
        float& ha = hoverAnim_[animId];
        const ImVec4 bg = activeTint
            ? ImVec4(ColAccent.x, ColAccent.y, ColAccent.z, 0.24f + 0.10f * ha)
            : ImVec4(1.0f, 1.0f, 1.0f, 0.10f * ha);
        ImGui::PushStyleColor(ImGuiCol_Button, bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, activeTint ? ImVec4(ColAccent.x, ColAccent.y, ColAccent.z, 0.34f) : ImVec4(1.0f, 1.0f, 1.0f, 0.12f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.18f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        const bool clicked = ImGui::Button(id, ImVec2(w, h));
        outHovered = ImGui::IsItemHovered();
        ha = ImLerp(ha, outHovered ? 1.0f : 0.0f, std::clamp(dt * 15.0f, 0.0f, 1.0f));
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
        return clicked;
    };

    // Far left: Volume icon — opens popup slider 0% — 100%
    bool volIconHovered = false;
    const float volBtnX = 10.0f;
    const float volBtnW = 28.0f;
    const float btnH = 28.0f;
    if (miniIconBtn("##MiniVolBtn", volBtnX, ctrlCY - btnH * 0.5f, volBtnW, btnH, miniVolPopupOpen_, volIconHovered)) {
        miniVolPopupOpen_ = !miniVolPopupOpen_;
    }
    if (volIconHovered) {
        miniVolPopupOpen_ = true;
        miniVolPopupHoverGrace_ = 0.35f;
    }
    DrawIconSpeaker(dl, ImVec2(wp.x + volBtnX + volBtnW * 0.5f, wp.y + ctrlCY), 7.4f,
        ToCol32((muted_ || volume_ <= 0.001f) ? ColDanger : (volIconHovered || miniVolPopupOpen_ ? ColTextPrimary : ColTextSecond)),
        muted_ || volume_ <= 0.001f);

    // Centered symmetrical transport cluster
    constexpr float kMiniBtnW = 26.0f;
    constexpr float kMiniGap = 3.0f;
    constexpr float kPlayR = 16.5f;
    const float prevX    = midX - kPlayR - 8.0f - kMiniBtnW;
    const float repCntX  = prevX - kMiniGap - kMiniBtnW;
    const float repOffX  = repCntX - kMiniGap - kMiniBtnW;
    const float nextX    = midX + kPlayR + 8.0f;
    const float shuffleX = nextX + kMiniBtnW + kMiniGap;

    // Repeat-Off
    {
        bool hov = false;
        const bool offActive = repeatOffActive_ || (repeatRemaining_ <= 0);
        if (miniIconBtn("##MiniRepOffBtn", repOffX, ctrlCY - btnH * 0.5f, kMiniBtnW, btnH, false, hov)) {
            repeatOffActive_ = true;
            repeatRemaining_ = 0;
        }
        DrawIconRepeat(dl, ImVec2(wp.x + repOffX + kMiniBtnW * 0.5f, wp.y + ctrlCY), 6.0f,
            ToCol32(offActive ? ColAccentHover : (hov ? ColTextPrimary : ColTextSecond)), true);
    }

    // Repeat-Count
    {
        bool hov = false;
        const bool cntActive = (!repeatOffActive_ && repeatRemaining_ > 0);
        if (miniIconBtn("##MiniRepCntBtn", repCntX, ctrlCY - btnH * 0.5f, kMiniBtnW, btnH, false, hov)) {
            repeatOffActive_ = false;
            repeatRemaining_ = std::min(999, repeatRemaining_ + 1);
        }
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            repeatEditValue_ = repeatRemaining_;
            openRepeatModalRequested_ = true;
            focusRepeatInput_ = true;
        }
        DrawIconRepeat(dl, ImVec2(wp.x + repCntX + 9.5f, wp.y + ctrlCY), 5.4f,
            ToCol32(cntActive ? ColAccentHover : (hov ? ColTextPrimary : ColTextSecond)), false);
        if (repeatRemaining_ > 0) {
            char cBuf[8];
            std::snprintf(cBuf, sizeof(cBuf), "%d", repeatRemaining_);
            dl->AddText(fontSmall_, 10.5f, ImVec2(wp.x + repCntX + 16.5f, wp.y + ctrlCY - 6.0f),
                ToCol32(cntActive ? ColAccentHover : ColTextSecond), cBuf);
        }
    }

    // Prev
    {
        bool hov = false;
        if (miniIconBtn("##MiniPrevBtn", prevX, ctrlCY - btnH * 0.5f, kMiniBtnW, btnH, false, hov)) {
            PlayPrev();
        }
        DrawIconPrev(dl, ImVec2(wp.x + prevX + kMiniBtnW * 0.5f, wp.y + ctrlCY), 6.4f,
            ToCol32(hov ? ColAccentHover : ColTextPrimary));
    }

    // Big white Play / Pause circle
    {
        ImGui::SetCursorPos(ImVec2(midX - kPlayR - 1.0f, ctrlCY - kPlayR - 1.0f));
        const ImGuiID ppAnimId = ImGui::GetID("##MiniPlayPauseBtn");
        float& ppAnim = hoverAnim_[ppAnimId];
        if (ImGui::InvisibleButton("##MiniPlayPauseBtn", ImVec2((kPlayR + 1.0f) * 2.0f, (kPlayR + 1.0f) * 2.0f))) {
            if (!audio_.HasActiveSound() && !filteredTrackIndices_.empty()) {
                PlayTrackByIndex(filteredTrackIndices_.front(), &filteredTrackIndices_);
            } else {
                audio_.TogglePlayPause();
            }
        }
        ppAnim = ImLerp(ppAnim, ImGui::IsItemHovered() ? 1.0f : 0.0f, std::clamp(dt * 15.0f, 0.0f, 1.0f));
        const ImVec2 ppC(wp.x + midX, wp.y + ctrlCY);
        const ImVec4 ppCol(
            ImLerp(ColTextPrimary.x, ColAccentHover.x, ppAnim),
            ImLerp(ColTextPrimary.y, ColAccentHover.y, ppAnim),
            ImLerp(ColTextPrimary.z, ColAccentHover.z, ppAnim),
            1.0f);
        dl->AddCircleFilled(ppC, kPlayR - 0.5f + ppAnim * 1.1f, ToCol32(ppCol), 32);
        if (playing) DrawIconPause(dl, ppC, 6.8f, ToCol32(ColBgMain));
        else         DrawIconPlay(dl, ImVec2(ppC.x + 1.1f, ppC.y), 6.8f, ToCol32(ColBgMain));
    }

    // Next
    {
        bool hov = false;
        if (miniIconBtn("##MiniNextBtn", nextX, ctrlCY - btnH * 0.5f, kMiniBtnW, btnH, false, hov)) {
            PlayNext();
        }
        DrawIconNext(dl, ImVec2(wp.x + nextX + kMiniBtnW * 0.5f, wp.y + ctrlCY), 6.4f,
            ToCol32(hov ? ColAccentHover : ColTextPrimary));
    }

    // Shuffle / Sequential (no blue background fill — icon accent only)
    {
        bool hov = false;
        if (miniIconBtn("##MiniShuffleBtn", shuffleX, ctrlCY - btnH * 0.5f, kMiniBtnW, btnH, false, hov)) {
            shuffleEnabled_ = !shuffleEnabled_;
        }
        const ImVec2 ic(wp.x + shuffleX + kMiniBtnW * 0.5f, wp.y + ctrlCY);
        if (shuffleEnabled_) DrawIconShuffle(dl, ic, 6.2f, ToCol32(ColAccentHover));
        else                 DrawIconArrowDown(dl, ic, 6.0f, ToCol32(hov ? ColTextPrimary : ColTextSecond));
    }

    // Top-right corner: round translucent buttons [Playlist] [Expand] [Close]
    {
        const float rBtnSz = 26.0f;
        const float rGap = 6.0f;
        const float topY = 10.0f;
        const float closeX = width - 10.0f - rBtnSz;
        const float expandX = closeX - rGap - rBtnSz;
        const float plX = expandX - rGap - rBtnSz;

        auto topCircleBtn = [&](const char* id, float x, bool active, bool dangerHov) -> bool {
            ImGui::SetCursorPos(ImVec2(x, topY));
            ImGui::PushStyleColor(ImGuiCol_Button,
                active ? ImVec4(ColAccent.x, ColAccent.y, ColAccent.z, 0.72f) : ImVec4(0.05f, 0.07f, 0.11f, 0.56f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                dangerHov ? ImVec4(0.86f, 0.15f, 0.15f, 0.88f) : ImVec4(0.14f, 0.19f, 0.27f, 0.82f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.20f, 0.26f, 0.36f, 0.90f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, rBtnSz * 0.5f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
            const bool clicked = ImGui::Button(id, ImVec2(rBtnSz, rBtnSz));
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(3);
            return clicked;
        };

        if (topCircleBtn("##MiniTopQueueBtn", plX, miniShowQueue_, false)) {
            miniShowQueue_ = !miniShowQueue_;
        }
        DrawIconQueue(dl, ImVec2(wp.x + plX + rBtnSz * 0.5f, wp.y + topY + rBtnSz * 0.5f), 5.6f, IM_COL32(238, 242, 248, 255));

        if (topCircleBtn("##MiniTopExpandBtn", expandX, false, false)) {
            isMiniMode_ = false;
            miniShowQueue_ = false;
            miniVolPopupOpen_ = false;
            if (onToggleMiniMode_) onToggleMiniMode_(false);
        }
        DrawIconExpand(dl, ImVec2(wp.x + expandX + rBtnSz * 0.5f, wp.y + topY + rBtnSz * 0.5f), 5.2f, IM_COL32(238, 242, 248, 255));

        if (topCircleBtn("##MiniTopCloseBtn", closeX, false, true)) {
            if (onCloseWindow_) onCloseWindow_();
        }
        DrawIconClose(dl, ImVec2(wp.x + closeX + rBtnSz * 0.5f, wp.y + topY + rBtnSz * 0.5f), 4.4f, IM_COL32(238, 242, 248, 255));
    }

    // Popup volume slider 0% — 100%
    bool insideVolPopup = false;
    if (miniVolPopupOpen_) {
        const float popW = 166.0f;
        const float popH = 38.0f;
        const float popX = std::clamp(wp.x + 10.0f, wp.x + 6.0f, wp.x + width - popW - 6.0f);
        const float popY = wp.y + ctrlCY - 14.0f - popH - 6.0f;
        const ImVec2 mp = ImGui::GetIO().MousePos;
        insideVolPopup = (mp.x >= popX - 6.0f && mp.x <= popX + popW + 6.0f && mp.y >= popY - 6.0f && mp.y <= popY + popH + 36.0f);

        ImGui::SetNextWindowPos(ImVec2(popX, popY), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(popW, popH), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.075f, 0.102f, 0.133f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.14f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
        const ImGuiWindowFlags popFlags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##MiniVolPopupWindow", nullptr, popFlags)) {
            if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
                insideVolPopup = true;
            }
            const float pctW = 38.0f;
            const float slW = popW - 20.0f - pctW - 6.0f;
            ImGui::SetCursorPos(ImVec2(10.0f, 9.0f));
            if (CustomSlider("##MiniVolPopupSlider", &volume_, 0.0f, 1.0f, slW, 4.0f, 6.0f)) {
                muted_ = (volume_ <= 0.001f);
                if (!muted_) lastNonZeroVolume_ = volume_;
                audio_.SetVolume(volume_);
            }
            if (ImGui::IsItemActive()) {
                insideVolPopup = true;
                miniVolPopupHoverGrace_ = 0.35f;
            }
            char pctBuf[16];
            std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::round(volume_ * 100.0f)));
            ImGui::SetCursorPos(ImVec2(10.0f + slW + 8.0f, 11.0f));
            ImGui::PushFont(fontSmall_);
            ImGui::TextColored(ColTextPrimary, "%s", pctBuf);
            ImGui::PopFont();
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        if (volIconHovered || insideVolPopup) {
            miniVolPopupHoverGrace_ = 0.35f;
        } else {
            miniVolPopupHoverGrace_ -= dt;
            if (miniVolPopupHoverGrace_ <= 0.0f) {
                miniVolPopupOpen_ = false;
            }
        }
    }

    // Handle cover double-click reset (340 x 460 px) and drag-to-move over cover or safe background
    if (coverDoubleClicked && !miniVolPopupOpen_) {
        if (onResetMiniSize_) onResetMiniSize_();
    } else if (coverDragClicked && hwnd_ && !miniVolPopupOpen_) {
        ReleaseCapture();
        SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    } else {
        const ImVec2 mp = ImGui::GetIO().MousePos;
        const float safeBgBottom = miniShowQueue_ ? 48.0f : seekY - 4.0f;
        const bool inSafeBg = (mp.x >= wp.x && mp.x <= wp.x + width && mp.y >= wp.y && mp.y < wp.y + safeBgBottom);
        const bool noItemBusy = !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && !insideVolPopup;
        if (inSafeBg && noItemBusy && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hwnd_) {
            ReleaseCapture();
            SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
    }

    ImGui::EndChild();
}

void MusicPlayerUI::RenderRepeatCountModal() {
    constexpr const char* kModalId = "RepeatCountModal";
    if (openRepeatModalRequested_) {
        openRepeatModalRequested_ = false;
        ImGui::OpenPopup(kModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleColor(ImGuiCol_TitleBg, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ColBgPanel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 16.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags modalFlags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kModalId, &open, modalFlags)) {
        const ImVec2 winPos = ImGui::GetWindowPos();
        const float winW = ImGui::GetWindowWidth();

        ImGui::PushFont(fontBold_);
        ImGui::TextColored(ColTextPrimary, u8"Количество повторов");
        ImGui::PopFont();
        const float afterTitleY = ImGui::GetCursorPosY();

        // Top-right close X button
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + winW - 38.0f, winPos.y + 12.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        if (ImGui::Button("##CloseRepeatModal", ImVec2(24.0f, 24.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        DrawIconClose(ImGui::GetWindowDrawList(),
            ImVec2(winPos.x + winW - 26.0f, winPos.y + 24.0f), 4.5f, ToCol32(ColTextSecond));
        ImGui::PopStyleColor(2);

        ImGui::SetCursorPosY(std::max(afterTitleY, 40.0f));

        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        ImGui::PushFont(fontSmall_);
        ImGui::TextColored(ColTextSecond, u8"Введите число повторов (0 — без повтора)");
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        if (focusRepeatInput_) {
            ImGui::SetKeyboardFocusHere();
            focusRepeatInput_ = false;
        }

        ImGui::PushStyleColor(ImGuiCol_FrameBg, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 8.0f));
        ImGui::SetNextItemWidth(-1.0f);
        const bool enterPressed = ImGui::InputInt(
            "##RepeatCountInput", &repeatEditValue_, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue);
        if (repeatEditValue_ < 0) repeatEditValue_ = 0;
        if (repeatEditValue_ > 999) repeatEditValue_ = 999;
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        auto applyAndClose = [&]() {
            repeatRemaining_ = std::clamp(repeatEditValue_, 0, 999);
            repeatOffActive_ = (repeatRemaining_ == 0);
            ImGui::CloseCurrentPopup();
        };

        const float btnGap = 8.0f;
        const float saveW = 112.0f;
        const float cancelW = 92.0f;
        const float rightStart = winW - 20.0f - saveW - cancelW - btnGap;
        ImGui::SetCursorPosX(std::max(20.0f, rightStart));

        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена", ImVec2(cancelW, 32.0f))) {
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
        if (ImGui::Button(u8"Сохранить", ImVec2(saveW, 32.0f)) || enterPressed) {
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
    std::vector<std::string> tabPlayAllPaths;
    tabTrackIndices.reserve(listenLaterTracks_.size());
    for (const auto& p : listenLaterTracks_) {
        auto it = pathToIndex_.find(p);
        if (it != pathToIndex_.end()) {
            tabTrackIndices.push_back(it->second);
            tabPlayAllPaths.push_back(p);
        }
    }
    for (const auto& ref : listenLaterAlbums_) {
        for (size_t i = 0; i < allTracks_.size(); ++i) {
            if (allTracks_[i].albumLower == ref.titleLower && allTracks_[i].artistLower == ref.artistLower) {
                if (std::find(tabPlayAllPaths.begin(), tabPlayAllPaths.end(), allTracks_[i].filePath) == tabPlayAllPaths.end()) {
                    tabPlayAllPaths.push_back(allTracks_[i].filePath);
                }
            }
        }
    }

    const float clearW = 104.0f;
    const float playAllW = 132.0f;
    const float btnY = 18.0f;
    const float rightX = availW - padX;

    ImGui::SetCursorPos(ImVec2(std::max(padX + 220.0f, rightX - clearW), btnY));
    ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::Button(u8"Очистить##LLClear", ImVec2(clearW, 32.0f))) {
        if (!listenLaterAlbums_.empty() || !listenLaterTracks_.empty()) {
            listenLaterConfirmAction_ = ListenLaterConfirmAction::ClearAll;
            listenLaterConfirmTitle_.clear();
            listenLaterConfirmTrackPath_.clear();
            listenLaterConfirmAlbumTitleLower_.clear();
            listenLaterConfirmAlbumArtistLower_.clear();
            openListenLaterConfirmRequested_ = true;
        }
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);

    ImGui::SetCursorPos(ImVec2(std::max(padX + 80.0f, rightX - clearW - 10.0f - playAllW), btnY));
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushFont(fontBold_);
    if (ImGui::Button(u8"Слушать всё##LLPlayAll", ImVec2(playAllW, 32.0f)) && !tabPlayAllPaths.empty()) {
        playbackContextPaths_ = tabPlayAllPaths;
        StartPlaybackFile(tabPlayAllPaths.front(), PlaySource::MainList, -1);
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(padX, 74.0f));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(wp.x + padX, wp.y + 72.0f), ImVec2(wp.x + availW - padX, wp.y + 72.0f), ToCol32(ColBorder), 1.0f);

    if (listenLaterAlbums_.empty() && tabTrackIndices.empty()) {
        ImGui::SetCursorPos(ImVec2(padX, 112.0f));
        ImGui::PushFont(fontBody_);
        ImGui::TextColored(ColTextMuted,
            u8"Список «Слушать позже» пока пуст.\n\nНажмите ПКМ по любому треку или альбому и выберите «Добавить в „Слушать позже“»\nили перетащите трек/альбом прямо на вкладку «СЛУШАТЬ ПОЗЖЕ».");
        ImGui::PopFont();
        ImGui::EndChild();
        return;
    }

    float curY = 88.0f;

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

            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                AlbumDragPayload payload{};
                std::snprintf(payload.titleLower, sizeof(payload.titleLower), "%s", ref.titleLower.c_str());
                std::snprintf(payload.artistLower, sizeof(payload.artistLower), "%s", ref.artistLower.c_str());
                ImGui::SetDragDropPayload("ALBUM_KEY", &payload, sizeof(payload));
                ImGui::EndDragDropSource();
            }

            dl->AddRectFilled(cardMin, cardMax, ToCol32(hov ? ColBgCardHover : ColBgCard), 10.0f);
            dl->AddRect(cardMin, cardMax, ToCol32(hov ? ColAccent : ColBorder), 10.0f, 0, hov ? 1.4f : 1.0f);

            ImGui::SetCursorPos(ImVec2(cx + 8.0f, cy + 8.0f));
            RenderCoverBox(found ? found->coverPath : std::string{}, cardW - 16.0f, 8.0f, "##llacov");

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
            const bool isPlaying = (tr.filePath == currentPlayingPath_);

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
            RenderCoverBox(tr.coverPath, 38.0f, 6.0f, "##lltc", tr.filePath);

            const float textAvail = std::max(80.0f, rowW - 220.0f);
            ImGui::SetCursorScreenPos(ImVec2(rMin.x + 56.0f, rMin.y + 8.0f));
            DrawTruncatedText(tr.title.c_str(), textAvail, ToCol32(isPlaying ? ColAccentHover : ColTextPrimary), fontBold_, 14.5f);
            ImGui::SetCursorScreenPos(ImVec2(rMin.x + 56.0f, rMin.y + 27.0f));
            const std::string sub = tr.artist + u8" — " + tr.album;
            DrawTruncatedText(sub.c_str(), textAvail, ToCol32(ColTextSecond), fontSmall_, 12.5f);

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
        } else if (const ImGuiPayload* pa = ImGui::AcceptDragDropPayload("ALBUM_KEY")) {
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
    }
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(18.0f, 92.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    if (ImGui::Button(u8"+ Сканировать папку с музыкой", ImVec2(236.0f, 32.0f))) {
        const std::string picked = PickFolderDialog();
        if (!picked.empty()) library_.StartScanFolder(picked);
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SameLine(0.0f, 12.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ColBgPanel);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::Button(u8"Обновить кэш обложек (400px)", ImVec2(236.0f, 32.0f))) {
        textures_.Clear();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    ImGui::EndChild();

    ImGui::SetCursorPos(ImVec2(padX, 212.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##SettingsCardMini", ImVec2(cardW, 106.0f), ImGuiChildFlags_Border);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(18.0f, 16.0f));
    ImGui::PushFont(fontBold_);
    ImGui::TextColored(ColTextPrimary, u8"Мини-плеер");
    ImGui::PopFont();
    ImGui::SetCursorPos(ImVec2(18.0f, 44.0f));
    ImGui::PushFont(fontSmall_);
    ImGui::TextColored(ColTextSecond, u8"• Перетаскивайте окно за обложку или размытый фон (кнопки и слайдер независимы).");
    ImGui::SetCursorPos(ImVec2(18.0f, 66.0f));
    ImGui::TextColored(ColTextSecond, u8"• Двойной клик по квадратной обложке сбрасывает размер к 340 × 460 px.");
    ImGui::PopFont();
    ImGui::EndChild();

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
                const std::string picked = PickFolderDialog();
                if (!picked.empty()) {
                    tabModalFolderBuffer_ = picked;
                    if (TextUtil::Trim(tabModalBuffer_).empty()) {
                        tabModalBuffer_ = TextUtil::GetFolderBaseName(picked);
                    }
                }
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
                    library_.StartScanFolder(folderTrimmed);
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
                    library_.StartScanFolder(folderTrimmed);
                }
                activeTab_ = ActiveTab::CustomTab;
                activeCustomTabId_ = nt.id;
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
