#include "StatsPage.h"

#include "ArtistPhotoService.h"
#include "Library.h"
#include "TextureCache.h"
#include "AchievementIcons.h"

#include <d3d11.h>
#include <commdlg.h>

#include <imgui.h>
#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace {

constexpr ImVec4 ColBgMain      = ImVec4(0.059f, 0.090f, 0.141f, 1.00f); // #0F1724
constexpr ImVec4 ColBgCard      = ImVec4(0.102f, 0.153f, 0.231f, 1.00f); // #1A273B
constexpr ImVec4 ColBgCardHover = ImVec4(0.137f, 0.204f, 0.302f, 1.00f); // #23344D
constexpr ImVec4 ColBgInner     = ImVec4(0.086f, 0.129f, 0.200f, 1.00f); // #162133
constexpr ImVec4 ColBorder      = ImVec4(0.141f, 0.204f, 0.294f, 1.00f); // #24344B
constexpr ImVec4 ColBorderSoft  = ImVec4(0.188f, 0.271f, 0.384f, 1.00f); // #304562
constexpr ImVec4 ColAccent      = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3B82F6
constexpr ImVec4 ColAccentHover = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60A5FA
constexpr ImVec4 ColTextPrimary = ImVec4(0.957f, 0.965f, 0.976f, 1.00f); // #F4F6F9
constexpr ImVec4 ColTextSecond  = ImVec4(0.580f, 0.651f, 0.745f, 1.00f); // #94A6BE
constexpr ImVec4 ColTextMuted   = ImVec4(0.392f, 0.471f, 0.573f, 1.00f); // #647892
constexpr ImVec4 ColGreen       = ImVec4(0.133f, 0.773f, 0.369f, 1.00f); // #22C55E
constexpr ImVec4 ColAmber       = ImVec4(0.918f, 0.702f, 0.031f, 1.00f); // #EAB308 yellow
constexpr ImVec4 ColRed         = ImVec4(0.937f, 0.267f, 0.267f, 1.00f); // #EF4444

inline ImU32 U32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImTextureID ToImTex(ID3D11ShaderResourceView* srv) {
    return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(srv));
}

void StatsApplyLinearSampler(const ImDrawList*, const ImDrawCmd* cmd) {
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

void DrawMiniNote(ImDrawList* dl, ImVec2 c, float sz, ImU32 col) {
    const float r = sz * 0.14f;
    const float dx = sz * 0.18f;
    const float topY = c.y - sz * 0.24f;
    const float botY = c.y + sz * 0.18f;
    dl->AddCircleFilled(ImVec2(c.x - dx, botY), r, col, 12);
    dl->AddCircleFilled(ImVec2(c.x + dx, botY - sz * 0.05f), r, col, 12);
    dl->AddLine(ImVec2(c.x - dx + r * 0.8f, botY), ImVec2(c.x - dx + r * 0.8f, topY + sz * 0.05f), col, 1.6f);
    dl->AddLine(ImVec2(c.x + dx + r * 0.8f, botY - sz * 0.05f), ImVec2(c.x + dx + r * 0.8f, topY), col, 1.6f);
    dl->AddQuadFilled(
        ImVec2(c.x - dx + r * 0.7f, topY + sz * 0.04f),
        ImVec2(c.x + dx + r * 0.9f, topY - sz * 0.01f),
        ImVec2(c.x + dx + r * 0.9f, topY + sz * 0.09f),
        ImVec2(c.x - dx + r * 0.7f, topY + sz * 0.14f),
        col);
}

void DrawCoverRounded(TextureCache& textures, ImDrawList* dl, const std::string& path, ImVec2 pMin, ImVec2 pMax, float rounding, const std::string& fallbackAudioPath = {}, float alpha = 1.0f) {
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    if (a <= 0.01f) return;
    const uint32_t au = static_cast<uint32_t>(std::round(a * 255.0f));
    const ImU32 tint = IM_COL32(255, 255, 255, au);
    ID3D11ShaderResourceView* srv = textures.GetOrRequest(path, fallbackAudioPath);
    if (srv) {
        if (ID3D11SamplerState* samp = textures.GetLinearSampler()) {
            dl->AddCallback(StatsApplyLinearSampler, samp);
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, ImVec2(0, 0), ImVec2(1, 1), tint, rounding);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, ImVec2(0, 0), ImVec2(1, 1), tint, rounding);
        }
    } else {
        dl->AddRectFilled(pMin, pMax, IM_COL32(22, 30, 42, au), rounding);
        const ImVec2 center((pMin.x + pMax.x) * 0.5f, (pMin.y + pMax.y) * 0.5f);
        const float sz = std::min(pMax.x - pMin.x, pMax.y - pMin.y) * 0.5f;
        dl->AddCircle(center, sz * 0.48f, IM_COL32(60, 74, 92, au), 24, 1.4f);
        DrawMiniNote(dl, center, sz * 0.68f, IM_COL32(84, 100, 122, au));
    }
}

void DrawStarFilled(ImDrawList* dl, ImVec2 center, float outerR, ImU32 color) {
    constexpr int kPts = 10;
    ImVec2 pts[kPts];
    const float innerR = outerR * 0.45f;
    constexpr float kPi = 3.14159265358979f;
    for (int i = 0; i < kPts; ++i) {
        const float a = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.0f);
        const float r = (i % 2 == 0) ? outerR : innerR;
        pts[i] = ImVec2(center.x + std::cos(a) * r, center.y + std::sin(a) * r);
    }
    for (int i = 0; i < kPts; ++i) {
        dl->AddTriangleFilled(center, pts[i], pts[(i + 1) % kPts], color);
    }
}

ImVec4 RatingColor(int r) {
    if (r >= 8) return ColGreen;
    if (r >= 5) return ColAmber;
    return ColRed;
}

void DrawRatingBadge(ImDrawList* dl, ImFont* font, float fontSize, ImVec2 rightTop, int rating) {
    if (rating <= 0) return;
    char numBuf[8];
    std::snprintf(numBuf, sizeof(numBuf), "%d", rating);
    const ImVec2 numSz = font->CalcTextSizeA(fontSize, 100.0f, 0.0f, numBuf);
    const float badgeW = std::max(44.0f, 24.0f + numSz.x);
    const float badgeH = 22.0f;
    const ImVec2 bMin(rightTop.x - badgeW, rightTop.y);
    const ImVec2 bMax(rightTop.x, rightTop.y + badgeH);
    const ImVec4 base = RatingColor(rating);
    const ImU32 fill = ImGui::ColorConvertFloat4ToU32(ImVec4(base.x * 0.24f, base.y * 0.24f, base.z * 0.24f, 0.92f));
    const ImU32 brd = ImGui::ColorConvertFloat4ToU32(ImVec4(base.x, base.y, base.z, 0.55f));
    const ImU32 fg = U32(base);
    dl->AddRectFilled(bMin, bMax, fill, 5.0f);
    dl->AddRect(bMin, bMax, brd, 5.0f, 0, 1.0f);
    DrawStarFilled(dl, ImVec2(bMin.x + 12.0f, bMin.y + badgeH * 0.5f), 5.0f, fg);
    dl->AddText(font, fontSize, ImVec2(bMin.x + 21.0f, bMin.y + (badgeH - numSz.y) * 0.5f - 0.5f), fg, numBuf);
}

void AddClippedText(ImDrawList* dl, ImFont* font, float sz, ImVec2 pos, float maxW, ImU32 col, const char* text) {
    if (!text || maxW <= 2.0f) return;
    const ImVec4 clip(pos.x, pos.y - 1.0f, pos.x + maxW, pos.y + sz + 5.0f);
    dl->AddText(font, sz, pos, col, text, nullptr, 0.0f, &clip);
}

std::string FormatMinutesCompactRu(double seconds) {
    const long long totalMins = static_cast<long long>(std::llround(std::max(0.0, seconds) / 60.0));
    if (totalMins >= 60) {
        return std::to_string(totalMins / 60) + u8" ч " + std::to_string(totalMins % 60) + u8" мин";
    }
    return std::to_string(totalMins) + u8" мин";
}

std::string FormatHoursMinsZeroPad(double seconds) {
    const long long totalMins = static_cast<long long>(std::llround(std::max(0.0, seconds) / 60.0));
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%lld\xD1\x87 %02lld\xD0\xBC", totalMins / 60, totalMins % 60);
    return buf;
}

std::string FormatPlaysRu(int count) {
    const int mod100 = count % 100;
    const int mod10 = count % 10;
    if (mod100 >= 11 && mod100 <= 14) return std::to_string(count) + u8" прослушиваний";
    if (mod10 == 1) return std::to_string(count) + u8" прослушивание";
    if (mod10 >= 2 && mod10 <= 4) return std::to_string(count) + u8" прослушивания";
    return std::to_string(count) + u8" прослушиваний";
}

std::string FormatAlbumsStatRu(size_t count) {
    return TextUtil::FormatAlbumCountRu(count);
}

std::string MakeDateKey(const std::tm& tmv) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
    return buf;
}

std::string MakeDisplayDateRu(const std::tm& tmv) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d.%02d.%04d", tmv.tm_mday, tmv.tm_mon + 1, tmv.tm_year + 1900);
    return buf;
}

std::tm ToLocalTm(int64_t unixSec) {
    std::time_t tt = static_cast<std::time_t>(unixSec);
    std::tm out{};
    localtime_s(&out, &tt);
    return out;
}

std::string FormatChangedTimestampRu(int64_t unixSec) {
    const std::tm tmv = ToLocalTm(unixSec);
    char buf[64];
    std::snprintf(buf, sizeof(buf),
        u8"Изменено: %02d.%02d.%04d в %02d:%02d",
        tmv.tm_mday, tmv.tm_mon + 1, tmv.tm_year + 1900, tmv.tm_hour, tmv.tm_min);
    return buf;
}

float CalcPillButtonWidth(ImFont* font, const char* label, float padX) {
    const char* hashPos = std::strstr(label, "##");
    const char* end = hashPos ? hashPos : (label + std::strlen(label));
    ImGui::PushFont(font);
    const float w = ImGui::CalcTextSize(label, end).x + padX * 2.0f;
    ImGui::PopFont();
    return w;
}

int64_t DayIndexFromTm(const std::tm& tmv) {
    std::tm copy = tmv;
    copy.tm_hour = 12;
    copy.tm_min = 0;
    copy.tm_sec = 0;
    const std::time_t tt = std::mktime(&copy);
    return static_cast<int64_t>(tt) / 86400;
}

bool RenderSegmentedPillButton(
    const char* label,
    bool active,
    ImFont* font,
    float height = 28.0f,
    float padX = 12.0f) {
    ImGui::PushFont(font);
    const char* hashPos = std::strstr(label, "##");
    const char* end = hashPos ? hashPos : (label + std::strlen(label));
    const float w = ImGui::CalcTextSize(label, end).x + padX * 2.0f;
    ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4(0.114f, 0.173f, 0.259f, 1.0f) : ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(0.145f, 0.220f, 0.325f, 1.0f) : ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_Border, active ? ColAccent : ColBorder);
    ImGui::PushStyleColor(ImGuiCol_Text, active ? ColTextPrimary : ColTextSecond);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    const bool clicked = ImGui::Button(label, ImVec2(w, height));
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    ImGui::PopFont();
    return clicked;
}

const std::array<ImU32, 8> kGenrePalette = {
    IM_COL32(59, 130, 246, 255),  // #3B82F6 blue
    IM_COL32(34, 197, 94, 255),   // #22C55E green
    IM_COL32(168, 85, 247, 255),  // #A855F7 purple
    IM_COL32(245, 158, 11, 255),  // #F59E0B amber
    IM_COL32(236, 72, 153, 255),  // #EC4899 pink
    IM_COL32(20, 184, 166, 255),  // #14B8A6 teal
    IM_COL32(239, 68, 68, 255),   // #EF4444 red
    IM_COL32(148, 163, 184, 255)  // #94A3B8 slate
};

const char* ChartPeriodLabel(StatsPage::ChartPeriod p) {
    switch (p) {
    case StatsPage::ChartPeriod::Last7Days:   return u8"За 7 дней";
    case StatsPage::ChartPeriod::Last30Days:  return u8"За 30 дней";
    case StatsPage::ChartPeriod::Last90Days:  return u8"За 90 дней";
    case StatsPage::ChartPeriod::Last180Days: return u8"За 180 дней";
    case StatsPage::ChartPeriod::Last365Days: return u8"За 365 дней";
    case StatsPage::ChartPeriod::AllTime:     return u8"За всё время";
    }
    return u8"За всё время";
}

int64_t ChartPeriodCutoffSec(StatsPage::ChartPeriod p, int64_t nowSec) {
    switch (p) {
    case StatsPage::ChartPeriod::Last7Days:   return nowSec - 7LL * 86400LL;
    case StatsPage::ChartPeriod::Last30Days:  return nowSec - 30LL * 86400LL;
    case StatsPage::ChartPeriod::Last90Days:  return nowSec - 90LL * 86400LL;
    case StatsPage::ChartPeriod::Last180Days: return nowSec - 180LL * 86400LL;
    case StatsPage::ChartPeriod::Last365Days: return nowSec - 365LL * 86400LL;
    case StatsPage::ChartPeriod::AllTime:     return 0;
    }
    return 0;
}

void DrawVectorTrophy(ImDrawList* dl, ImVec2 center, float size, ImU32 goldCol, float alpha = 1.0f) {
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    if (a <= 0.01f) return;
    auto mulA = [&](ImU32 c) -> ImU32 {
        const uint32_t oldA = (c >> IM_COL32_A_SHIFT) & 0xFFu;
        const uint32_t newA = static_cast<uint32_t>(std::clamp(static_cast<float>(oldA) * a, 0.0f, 255.0f));
        return (c & ~(0xFFu << IM_COL32_A_SHIFT)) | (newA << IM_COL32_A_SHIFT);
    };
    const ImU32 col = mulA(goldCol);
    const ImU32 hi = mulA(IM_COL32(254, 243, 199, 255));
    const ImU32 dark = mulA(IM_COL32(180, 130, 18, 255));
    const float s = size * 0.5f;
    const float stroke = std::max(1.8f, s * 0.13f);

    // Subtle soft glow behind minimalist cup
    dl->AddCircleFilled(ImVec2(center.x, center.y - s * 0.24f), s * 0.92f, mulA(IM_COL32(250, 204, 21, 28)), 24);

    // Minimalist rounded handles (open outer arcs)
    dl->PathClear();
    dl->PathArcTo(ImVec2(center.x - s * 0.50f, center.y - s * 0.34f), s * 0.30f, 1.57f, 4.71f, 14);
    dl->PathStroke(col, ImDrawFlags_None, stroke);
    dl->PathClear();
    dl->PathArcTo(ImVec2(center.x + s * 0.50f, center.y - s * 0.34f), s * 0.30f, -1.57f, 1.57f, 14);
    dl->PathStroke(col, ImDrawFlags_None, stroke);

    // Sleek chalice bowl
    const ImVec2 cupPts[8] = {
        ImVec2(center.x - s * 0.54f, center.y - s * 0.72f),
        ImVec2(center.x + s * 0.54f, center.y - s * 0.72f),
        ImVec2(center.x + s * 0.46f, center.y - s * 0.08f),
        ImVec2(center.x + s * 0.26f, center.y + s * 0.20f),
        ImVec2(center.x + s * 0.11f, center.y + s * 0.28f),
        ImVec2(center.x - s * 0.11f, center.y + s * 0.28f),
        ImVec2(center.x - s * 0.26f, center.y + s * 0.20f),
        ImVec2(center.x - s * 0.46f, center.y - s * 0.08f)
    };
    dl->AddConvexPolyFilled(cupPts, 8, col);
    dl->AddPolyline(cupPts, 8, hi, ImDrawFlags_Closed, std::max(1.0f, s * 0.06f));

    // Top rim highlight
    dl->AddRectFilled(
        ImVec2(center.x - s * 0.58f, center.y - s * 0.77f),
        ImVec2(center.x + s * 0.58f, center.y - s * 0.65f), hi, s * 0.06f);

    // Slender stem
    dl->AddRectFilled(
        ImVec2(center.x - s * 0.09f, center.y + s * 0.26f),
        ImVec2(center.x + s * 0.09f, center.y + s * 0.62f), dark, 1.0f);

    // Tiered minimalist base
    dl->AddRectFilled(
        ImVec2(center.x - s * 0.28f, center.y + s * 0.58f),
        ImVec2(center.x + s * 0.28f, center.y + s * 0.69f), col, 2.0f);
    dl->AddRectFilled(
        ImVec2(center.x - s * 0.44f, center.y + s * 0.69f),
        ImVec2(center.x + s * 0.44f, center.y + s * 0.85f), dark, 3.0f);
}

struct ExportRowItem {
    std::string title;
    std::string subtitle;
    std::string coverPath;
    int playCount = 0;
    double score = 0.0;
    bool isDecimalScore = false;
};

struct YearReviewExportData {
    int year = 0;
    long long totalMinutes = 0;
    std::string clockStr;
    int totalPlays = 0;
    int uniqueTracks = 0;
    int uniqueArtists = 0;
    int uniqueAlbums = 0;
    int longestStreak = 0;
    double overallRating = 0.0;
    double trackRatingAvg = 0.0;
    double albumRatingAvg = 0.0;
    int ratedCount = 0;
    std::vector<ExportRowItem> topArtists;
    std::vector<ExportRowItem> topAlbums;
    std::vector<ExportRowItem> topTracks;
    std::vector<ExportRowItem> topRatedTracks;
    bool includePodium = false;
    bool hasChampion = false;
    YearBattleChampion champion;
};

struct StbiFileWriteCtx {
    FILE* f = nullptr;
};

void StbiWriteToFileCallback(void* context, void* data, int size) {
    auto* ctx = static_cast<StbiFileWriteCtx*>(context);
    if (ctx && ctx->f && data && size > 0) {
        std::fwrite(data, 1, static_cast<size_t>(size), ctx->f);
    }
}

void GdiFillRoundRect(HDC hdc, int x, int y, int w, int h, int r, COLORREF fill, COLORREF border, bool drawBorder = true) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = drawBorder ? CreatePen(PS_SOLID, 1, border) : static_cast<HPEN>(GetStockObject(NULL_PEN));
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, x, y, x + w, y + h, r * 2, r * 2);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    if (drawBorder) DeleteObject(pen);
}

void GdiDrawTextW(HDC hdc, HFONT font, const std::wstring& txt, RECT rc, COLORREF col, UINT fmt) {
    HGDIOBJ oldFont = SelectObject(hdc, font);
    SetTextColor(hdc, col);
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, txt.c_str(), -1, &rc, fmt | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

void GdiDrawCover(HDC hdc, const std::string& path, int x, int y, int sz, int r) {
    if (path.empty()) {
        GdiFillRoundRect(hdc, x, y, sz, sz, r, RGB(28, 34, 46), RGB(52, 62, 78));
        return;
    }
    const std::wstring wpath = TextUtil::Utf8ToWide(path);
    FILE* f = _wfopen(wpath.c_str(), L"rb");
    if (!f) {
        GdiFillRoundRect(hdc, x, y, sz, sz, r, RGB(28, 34, 46), RGB(52, 62, 78));
        return;
    }
    std::fseek(f, 0, SEEK_END);
    const long fsize = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (fsize <= 0 || fsize > 16 * 1024 * 1024) {
        std::fclose(f);
        GdiFillRoundRect(hdc, x, y, sz, sz, r, RGB(28, 34, 46), RGB(52, 62, 78));
        return;
    }
    std::vector<unsigned char> raw(static_cast<size_t>(fsize));
    const size_t nread = std::fread(raw.data(), 1, raw.size(), f);
    std::fclose(f);
    int iw = 0, ih = 0, comp = 0;
    unsigned char* px = stbi_load_from_memory(raw.data(), static_cast<int>(nread), &iw, &ih, &comp, 4);
    if (!px || iw <= 0 || ih <= 0) {
        if (px) stbi_image_free(px);
        GdiFillRoundRect(hdc, x, y, sz, sz, r, RGB(28, 34, 46), RGB(52, 62, 78));
        return;
    }
    // Convert RGBA -> BGRA for GDI top-down DIB
    const size_t totalPx = static_cast<size_t>(iw) * static_cast<size_t>(ih);
    std::vector<unsigned char> bgra(totalPx * 4);
    for (size_t i = 0; i < totalPx; ++i) {
        bgra[i * 4 + 0] = px[i * 4 + 2];
        bgra[i * 4 + 1] = px[i * 4 + 1];
        bgra[i * 4 + 2] = px[i * 4 + 0];
        bgra[i * 4 + 3] = 255;
    }
    stbi_image_free(px);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = iw;
    bmi.bmiHeader.biHeight = -ih;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HRGN rgn = CreateRoundRectRgn(x, y, x + sz + 1, y + sz + 1, r * 2, r * 2);
    SelectClipRgn(hdc, rgn);
    SetStretchBltMode(hdc, HALFTONE);
    StretchDIBits(hdc, x, y, sz, sz, 0, 0, iw, ih, bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    SelectClipRgn(hdc, nullptr);
    DeleteObject(rgn);
}

void GdiDrawTrophy(HDC hdc, int cx, int cy, int size, COLORREF gold, COLORREF darkGold) {
    const int s = size / 2;
    HPEN hPen = CreatePen(PS_SOLID, std::max(2, size / 14), gold);
    HBRUSH nullBr = static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
    HGDIOBJ oldPen = SelectObject(hdc, hPen);
    HGDIOBJ oldBr = SelectObject(hdc, nullBr);
    Ellipse(hdc, cx - s, cy - s * 3 / 5, cx - s * 2 / 5, cy + s / 5);
    Ellipse(hdc, cx + s * 2 / 5, cy - s * 3 / 5, cx + s, cy + s / 5);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBr);
    DeleteObject(hPen);

    POINT cup[6] = {
        { cx - s * 3 / 5, cy - s * 4 / 5 },
        { cx + s * 3 / 5, cy - s * 4 / 5 },
        { cx + s / 2,     cy - s / 10 },
        { cx + s / 5,     cy + s * 3 / 10 },
        { cx - s / 5,     cy + s * 3 / 10 },
        { cx - s / 2,     cy - s / 10 }
    };
    HBRUSH gBr = CreateSolidBrush(gold);
    HPEN gPen = CreatePen(PS_SOLID, 1, gold);
    SelectObject(hdc, gBr);
    SelectObject(hdc, gPen);
    Polygon(hdc, cup, 6);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(gBr);
    DeleteObject(gPen);

    GdiFillRoundRect(hdc, cx - s / 8, cy + s * 3 / 10, s / 4, s * 3 / 10, 1, darkGold, darkGold, false);
    GdiFillRoundRect(hdc, cx - s / 2, cy + s * 3 / 5, s, s / 4, 2, darkGold, darkGold, false);
}

bool SaveYearReviewSummaryPng(const std::wstring& savePath, const YearReviewExportData& data, std::string& outError) {
    const int W = 1200;
    const bool drawPodium = (data.includePodium && data.hasChampion && !data.champion.title.empty());
    const int H = drawPodium ? 1720 : 1280;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = W;
    bmi.bmiHeader.biHeight = -H; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        outError = u8"Не удалось создать буфер изображения.";
        return false;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    auto makeFont = [](int px, int weight) -> HFONT {
        return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    };
    HFONT fBig = makeFont(54, FW_BOLD);
    HFONT fH1 = makeFont(28, FW_BOLD);
    HFONT fH2 = makeFont(20, FW_BOLD);
    HFONT fBody = makeFont(15, FW_SEMIBOLD);
    HFONT fSmall = makeFont(13, FW_NORMAL);
    HFONT fCaps = makeFont(11, FW_BOLD);

    // Full background
    RECT fullRc{ 0, 0, W, H };
    HBRUSH bgBr = CreateSolidBrush(RGB(12, 16, 24));
    FillRect(memDc, &fullRc, bgBr);
    DeleteObject(bgBr);

    const int pad = 44;
    const int cw = W - pad * 2;
    int y = 40;

    // Hero card
    const int heroH = 228;
    GdiFillRoundRect(memDc, pad, y, cw, heroH, 18, RGB(68, 80, 108), RGB(114, 130, 166));
    GdiDrawTextW(memDc, fCaps, L"ИТОГИ МУЗЫКАЛЬНОГО ГОДА  |  MUSICPLAYER", { pad + 32, y + 24, pad + cw - 32, y + 48 }, RGB(214, 224, 244), DT_LEFT | DT_SINGLELINE);
    GdiDrawTextW(memDc, fBig, TextUtil::Utf8ToWide(std::to_string(data.totalMinutes) + u8" мин"), { pad + 32, y + 54, pad + 640, y + 124 }, RGB(255, 255, 255), DT_LEFT | DT_SINGLELINE);
    GdiDrawTextW(memDc, fH1, TextUtil::Utf8ToWide(std::to_string(data.year) + u8" год"), { pad + cw - 240, y + 24, pad + cw - 32, y + 66 }, RGB(250, 204, 21), DT_RIGHT | DT_SINGLELINE);
    GdiDrawTextW(memDc, fH2, TextUtil::Utf8ToWide(data.clockStr), { pad + cw - 360, y + 80, pad + cw - 32, y + 112 }, RGB(230, 236, 248), DT_RIGHT | DT_SINGLELINE);

    HPEN divPen = CreatePen(PS_SOLID, 1, RGB(120, 136, 170));
    HGDIOBJ oldP = SelectObject(memDc, divPen);
    MoveToEx(memDc, pad + 32, y + 144, nullptr);
    LineTo(memDc, pad + cw - 32, y + 144);
    SelectObject(memDc, oldP);
    DeleteObject(divPen);

    const int mCols = 5;
    const int mW = (cw - 64) / mCols;
    const std::pair<std::wstring, std::wstring> metrics[5] = {
        { std::to_wstring(data.totalPlays), L"ПРОСЛУШИВАНИЙ" },
        { std::to_wstring(data.uniqueTracks), L"УНИК. ТРЕКОВ" },
        { std::to_wstring(data.uniqueArtists), L"ИСПОЛНИТЕЛЕЙ" },
        { std::to_wstring(data.uniqueAlbums), L"АЛЬБОМОВ" },
        { std::to_wstring(data.longestStreak) + L" дн.", L"СЕРИЯ ПОДРЯД" }
    };
    for (int i = 0; i < 5; ++i) {
        const int mx = pad + 32 + i * mW;
        GdiDrawTextW(memDc, fH1, metrics[i].first, { mx, y + 156, mx + mW - 8, y + 188 }, RGB(255, 255, 255), DT_LEFT | DT_SINGLELINE);
        GdiDrawTextW(memDc, fCaps, metrics[i].second, { mx, y + 192, mx + mW - 8, y + 212 }, RGB(214, 224, 244), DT_LEFT | DT_SINGLELINE);
    }
    y += heroH + 24;

    // 2x2 grid: Top Artists | Top Albums | Top Tracks | Top Rated Tracks
    const int colGap = 20;
    const int boxW = (cw - colGap) / 2;
    const int boxH = 382;
    auto drawTopBox = [&](int bx, int by, const wchar_t* heading, const std::vector<ExportRowItem>& items, bool showScore) {
        GdiFillRoundRect(memDc, bx, by, boxW, boxH, 16, RGB(21, 24, 30), RGB(44, 50, 64));
        GdiDrawTextW(memDc, fH2, heading, { bx + 22, by + 18, bx + boxW - 22, by + 48 }, RGB(246, 248, 252), DT_LEFT | DT_SINGLELINE);
        const size_t cnt = std::min<size_t>(5, items.size());
        if (cnt == 0) {
            GdiDrawTextW(memDc, fSmall, L"Недостаточно данных за выбранный год.", { bx + 22, by + 76, bx + boxW - 22, by + 104 }, RGB(142, 152, 170), DT_LEFT | DT_SINGLELINE);
            return;
        }
        int ry = by + 58;
        for (size_t i = 0; i < cnt; ++i) {
            const auto& it = items[i];
            GdiFillRoundRect(memDc, bx + 18, ry, boxW - 36, 56, 10, RGB(28, 32, 40), RGB(42, 48, 60));
            const COLORREF rkCol = (i == 0) ? RGB(250, 204, 21) : (i == 1 ? RGB(226, 232, 240) : (i == 2 ? RGB(217, 130, 56) : RGB(118, 129, 148)));
            GdiDrawTextW(memDc, fH2, std::to_wstring(i + 1), { bx + 24, ry + 15, bx + 52, ry + 42 }, rkCol, DT_CENTER | DT_SINGLELINE);
            GdiDrawCover(memDc, it.coverPath, bx + 56, ry + 8, 40, 6);

            const int badgeW = showScore ? 54 : 58;
            const int txR = bx + boxW - 32 - badgeW - 8;
            GdiDrawTextW(memDc, fBody, TextUtil::Utf8ToWide(it.title), { bx + 106, ry + 9, txR, ry + 30 }, RGB(246, 248, 252), DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            GdiDrawTextW(memDc, fSmall, TextUtil::Utf8ToWide(it.subtitle), { bx + 106, ry + 31, txR, ry + 49 }, RGB(142, 152, 170), DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

            if (showScore) {
                const COLORREF scBg = (it.score >= 8.0) ? RGB(34, 197, 94) : (it.score >= 5.0 ? RGB(234, 179, 8) : RGB(239, 68, 68));
                const COLORREF scFg = (it.score >= 5.0 && it.score < 8.0) ? RGB(18, 20, 24) : RGB(255, 255, 255);
                GdiFillRoundRect(memDc, bx + boxW - 32 - badgeW, ry + 15, badgeW, 26, 7, scBg, scBg, false);
                wchar_t sBuf[24];
                if (it.isDecimalScore) swprintf(sBuf, 24, L"%.1f", it.score);
                else swprintf(sBuf, 24, L"%.0f/10", it.score);
                GdiDrawTextW(memDc, fSmall, sBuf, { bx + boxW - 32 - badgeW, ry + 19, bx + boxW - 32, ry + 40 }, scFg, DT_CENTER | DT_SINGLELINE);
            } else {
                GdiDrawTextW(memDc, fBody, std::to_wstring(it.playCount), { bx + boxW - 32 - badgeW, ry + 17, bx + boxW - 32, ry + 38 }, RGB(198, 208, 224), DT_RIGHT | DT_SINGLELINE);
            }
            ry += 62;
        }
    };

    drawTopBox(pad, y, L"Топ-5 исполнителей", data.topArtists, false);
    drawTopBox(pad + boxW + colGap, y, L"Топ-5 альбомов", data.topAlbums, false);
    y += boxH + 20;
    drawTopBox(pad, y, L"Топ-5 треков", data.topTracks, false);
    drawTopBox(pad + boxW + colGap, y, L"Лучшие треки по оценке", data.topRatedTracks, true);
    y += boxH + 20;

    // Rating summary bar
    const int ratH = 122;
    GdiFillRoundRect(memDc, pad, y, cw, ratH, 16, RGB(21, 24, 30), RGB(44, 50, 64));
    GdiDrawTextW(memDc, fH2, L"Средний балл оценок за год", { pad + 26, y + 18, pad + cw - 26, y + 46 }, RGB(246, 248, 252), DT_LEFT | DT_SINGLELINE);
    const COLORREF ovCol = (data.ratedCount == 0) ? RGB(118, 129, 148)
        : (data.overallRating >= 8.0 ? RGB(34, 197, 94) : (data.overallRating >= 5.0 ? RGB(234, 179, 8) : RGB(239, 68, 68)));
    wchar_t ovBuf[32];
    if (data.ratedCount > 0) swprintf(ovBuf, 32, L"%.1f / 10", data.overallRating);
    else wcscpy(ovBuf, L"-");
    GdiDrawTextW(memDc, fBig, ovBuf, { pad + 26, y + 48, pad + 340, y + 108 }, ovCol, DT_LEFT | DT_SINGLELINE);

    wchar_t detBuf[192];
    swprintf(detBuf, 192, L"Треки: %.1f / 10    |    Альбомы: %.1f / 10    |    Всего оценено: %d",
        data.trackRatingAvg, data.albumRatingAvg, data.ratedCount);
    GdiDrawTextW(memDc, fBody, detBuf, { pad + 340, y + 66, pad + cw - 26, y + 96 }, RGB(198, 208, 224), DT_RIGHT | DT_SINGLELINE);
    y += ratH + 22;

    // Optional Winners Podium (3rd left, 1st center tallest with trophy, 2nd right)
    if (drawPodium) {
        const int podH = 422;
        GdiFillRoundRect(memDc, pad, y, cw, podH, 16, RGB(21, 24, 30), RGB(250, 204, 21));
        const std::wstring podTitle = L"Пьедестал «Битвы года " + std::to_wstring(data.year) + L"»  |  Сетка " + std::to_wstring(data.champion.bracketSize);
        GdiDrawTextW(memDc, fH2, podTitle, { pad + 26, y + 18, pad + cw - 26, y + 48 }, RGB(250, 204, 21), DT_CENTER | DT_SINGLELINE);

        const int pedBaseY = y + podH - 28;
        const int colW = 290;
        const int cxCenter = pad + cw / 2;
        const int xPos[3] = { cxCenter - colW / 2 - colW - 34, cxCenter - colW / 2, cxCenter + colW / 2 + 34 };
        const int pedH[3] = { 62, 108, 82 };
        const COLORREF accent[3] = { RGB(217, 130, 56), RGB(250, 204, 21), RGB(203, 213, 225) };
        const wchar_t* placeNum[3] = { L"3", L"1", L"2" };
        const std::string titles[3] = { data.champion.thirdTitle, data.champion.title, data.champion.secondTitle };
        const std::string artists[3] = { data.champion.thirdArtist, data.champion.artist, data.champion.secondArtist };
        const std::string covers[3] = { data.champion.thirdCoverPath, data.champion.coverPath, data.champion.secondCoverPath };

        for (int i = 0; i < 3; ++i) {
            const int px = xPos[i];
            const int py = pedBaseY - pedH[i];
            if (i == 1) {
                GdiDrawTrophy(memDc, px + colW / 2, py - 196, 44, RGB(250, 204, 21), RGB(194, 142, 14));
            }
            const bool hasSlot = !titles[i].empty();
            GdiFillRoundRect(memDc, px, py, colW, pedH[i], 10, RGB(30, 36, 48), accent[i]);
            GdiDrawTextW(memDc, fBig, placeNum[i], { px, py + (pedH[i] - 54) / 2, px + colW, py + pedH[i] }, accent[i], DT_CENTER | DT_SINGLELINE);

            const int covSz = (i == 1) ? 104 : 84;
            const int covY = py - covSz - 62;
            GdiDrawCover(memDc, covers[i], px + (colW - covSz) / 2, covY, covSz, 10);
            if (hasSlot) {
                GdiDrawTextW(memDc, fBody, TextUtil::Utf8ToWide(titles[i]), { px + 8, covY + covSz + 8, px + colW - 8, covY + covSz + 30 }, RGB(246, 248, 252), DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                GdiDrawTextW(memDc, fSmall, TextUtil::Utf8ToWide(artists[i]), { px + 8, covY + covSz + 30, px + colW - 8, covY + covSz + 50 }, RGB(142, 152, 170), DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            } else {
                GdiDrawTextW(memDc, fSmall, L"—", { px + 8, covY + covSz + 18, px + colW - 8, covY + covSz + 40 }, RGB(118, 129, 148), DT_CENTER | DT_SINGLELINE);
            }
        }
    }

    // Convert BGRA -> RGBA and write PNG via _wfopen
    std::vector<unsigned char> rgba(static_cast<size_t>(W) * static_cast<size_t>(H) * 4);
    const unsigned char* src = static_cast<const unsigned char*>(bits);
    const size_t totalPx = static_cast<size_t>(W) * static_cast<size_t>(H);
    for (size_t i = 0; i < totalPx; ++i) {
        rgba[i * 4 + 0] = src[i * 4 + 2];
        rgba[i * 4 + 1] = src[i * 4 + 1];
        rgba[i * 4 + 2] = src[i * 4 + 0];
        rgba[i * 4 + 3] = 255;
    }

    DeleteObject(fBig); DeleteObject(fH1); DeleteObject(fH2);
    DeleteObject(fBody); DeleteObject(fSmall); DeleteObject(fCaps);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);

    FILE* outF = _wfopen(savePath.c_str(), L"wb");
    if (!outF) {
        outError = u8"Не удалось открыть файл для записи.";
        return false;
    }
    StbiFileWriteCtx ctx{ outF };
    const int ok = stbi_write_png_to_func(StbiWriteToFileCallback, &ctx, W, H, 4, rgba.data(), W * 4);
    std::fclose(outF);
    if (!ok) {
        outError = u8"Ошибка кодирования PNG.";
        return false;
    }
    return true;
}

const char* MonthShortRu(int tmMon) {
    static const char* kMonths[12] = {
        u8"янв.", u8"фев.", u8"мар.", u8"апр.", u8"мая", u8"июн.",
        u8"июл.", u8"авг.", u8"сен.", u8"окт.", u8"ноя.", u8"дек."
    };
    if (tmMon < 0 || tmMon > 11) return "";
    return kMonths[tmMon];
}

void DrawChevronDown(ImDrawList* dl, ImVec2 center, float size, ImU32 col) {
    dl->AddLine(ImVec2(center.x - size, center.y - size * 0.45f), ImVec2(center.x, center.y + size * 0.45f), col, 1.5f);
    dl->AddLine(ImVec2(center.x, center.y + size * 0.45f), ImVec2(center.x + size, center.y - size * 0.45f), col, 1.5f);
}

void DrawChevronRight(ImDrawList* dl, ImVec2 center, float size, ImU32 col) {
    dl->AddLine(ImVec2(center.x - size * 0.45f, center.y - size), ImVec2(center.x + size * 0.45f, center.y), col, 1.5f);
    dl->AddLine(ImVec2(center.x + size * 0.45f, center.y), ImVec2(center.x - size * 0.45f, center.y + size), col, 1.5f);
}

void DrawDotsVertical(ImDrawList* dl, ImVec2 center, ImU32 col) {
    dl->AddCircleFilled(ImVec2(center.x, center.y - 5.0f), 1.6f, col, 8);
    dl->AddCircleFilled(ImVec2(center.x, center.y),        1.6f, col, 8);
    dl->AddCircleFilled(ImVec2(center.x, center.y + 5.0f), 1.6f, col, 8);
}

void DrawBackArrowLeft(ImDrawList* dl, ImVec2 center, float size, ImU32 col) {
    dl->AddLine(ImVec2(center.x + size, center.y), ImVec2(center.x - size, center.y), col, 1.7f);
    dl->AddLine(ImVec2(center.x - size, center.y), ImVec2(center.x - size * 0.15f, center.y - size * 0.72f), col, 1.7f);
    dl->AddLine(ImVec2(center.x - size, center.y), ImVec2(center.x - size * 0.15f, center.y + size * 0.72f), col, 1.7f);
}

float CalcLastFmPeriodComboWidth(StatsPage::ChartPeriod period, ImFont* font) {
    const char* curText = ChartPeriodLabel(period);
    const ImVec2 txtSz = font->CalcTextSizeA(13.0f, 180.0f, 0.0f, curText);
    return txtSz.x + 30.0f;
}

float RenderLastFmPeriodCombo(
    const char* btnId,
    const char* popupId,
    StatsPage::ChartPeriod& period,
    ImFont* font,
    float rightEdgeX,
    float posY) {
    static const StatsPage::ChartPeriod kAllPeriods[6] = {
        StatsPage::ChartPeriod::Last7Days,
        StatsPage::ChartPeriod::Last30Days,
        StatsPage::ChartPeriod::Last90Days,
        StatsPage::ChartPeriod::Last180Days,
        StatsPage::ChartPeriod::Last365Days,
        StatsPage::ChartPeriod::AllTime
    };

    const char* curText = ChartPeriodLabel(period);
    const ImVec2 txtSz = font->CalcTextSizeA(13.0f, 180.0f, 0.0f, curText);
    const float btnW = txtSz.x + 30.0f;
    const float btnH = 26.0f;

    ImGui::SetCursorPos(ImVec2(rightEdgeX - btnW, posY));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.07f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.12f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    const ImVec2 pMin = ImGui::GetCursorScreenPos();
    if (ImGui::Button(btnId, ImVec2(btnW, btnH))) {
        ImGui::OpenPopup(popupId);
    }
    const bool hov = ImGui::IsItemHovered();
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 fg = U32(hov ? ColTextPrimary : ColTextSecond);
    dl->AddText(font, 13.0f, ImVec2(pMin.x + 6.0f, pMin.y + (btnH - txtSz.y) * 0.5f - 0.5f), fg, curText);
    DrawChevronDown(dl, ImVec2(pMin.x + btnW - 11.0f, pMin.y + btnH * 0.5f), 4.0f, fg);

    ImGui::SetNextWindowPos(ImVec2(pMin.x + btnW - 156.0f, pMin.y + btnH + 4.0f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(156.0f, 0.0f), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.067f, 0.090f, 0.122f, 0.99f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.180f, 0.235f, 0.306f, 0.90f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 7.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    if (ImGui::BeginPopup(popupId)) {
        ImGui::PushFont(font);
        for (int i = 0; i < 6; ++i) {
            const bool selected = (period == kAllPeriods[i]);
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(1.0f, 1.0f, 1.0f, 0.12f));
            ImGui::PushStyleColor(ImGuiCol_Text,
                selected ? ImVec4(0.937f, 0.376f, 0.267f, 1.0f) : ColTextPrimary);
            if (ImGui::Selectable(ChartPeriodLabel(kAllPeriods[i]), selected, 0, ImVec2(148.0f, 28.0f))) {
                period = kAllPeriods[i];
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopStyleColor(4);
            if (i < 5) {
                ImDrawList* pdl = ImGui::GetWindowDrawList();
                const ImVec2 lp = ImGui::GetCursorScreenPos();
                pdl->AddLine(ImVec2(lp.x + 8.0f, lp.y), ImVec2(lp.x + 140.0f, lp.y), IM_COL32(255, 255, 255, 16), 1.0f);
            }
        }
        ImGui::PopFont();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
    return btnW;
}

void ComputeAspectFillUv(ID3D11ShaderResourceView* srv, float boxW, float boxH, ImVec2& outUv0, ImVec2& outUv1) {
    outUv0 = ImVec2(0.0f, 0.0f);
    outUv1 = ImVec2(1.0f, 1.0f);
    if (!srv || boxW <= 1.0f || boxH <= 1.0f) return;

    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    if (!res) return;

    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
        D3D11_TEXTURE2D_DESC desc{};
        tex->GetDesc(&desc);
        tex->Release();
        if (desc.Width > 0 && desc.Height > 0) {
            const float imgAspect = static_cast<float>(desc.Width) / static_cast<float>(desc.Height);
            const float boxAspect = boxW / boxH;
            if (imgAspect > boxAspect) {
                const float cropW = boxAspect / imgAspect;
                outUv0.x = (1.0f - cropW) * 0.5f;
                outUv1.x = 1.0f - outUv0.x;
            } else if (boxAspect > imgAspect) {
                const float cropH = imgAspect / boxAspect;
                outUv0.y = (1.0f - cropH) * 0.5f;
                outUv1.y = 1.0f - outUv0.y;
            }
        }
    }
    res->Release();
}

void DrawCoverSquareTile(
    TextureCache& textures,
    ImDrawList* dl,
    const std::string& imgPath,
    ImVec2 pMin,
    ImVec2 pMax,
    float rounding,
    const std::string& fallbackAudioPath,
    const char* fallbackInitials,
    ImFont* font) {
    ID3D11ShaderResourceView* srv = imgPath.empty() ? nullptr : textures.GetOrRequest(imgPath, fallbackAudioPath);
    if (srv) {
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        ComputeAspectFillUv(srv, pMax.x - pMin.x, pMax.y - pMin.y, uv0, uv1);
        if (ID3D11SamplerState* samp = textures.GetLinearSampler()) {
            dl->AddCallback(StatsApplyLinearSampler, samp);
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, uv0, uv1, IM_COL32_WHITE, rounding);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, uv0, uv1, IM_COL32_WHITE, rounding);
        }
    } else {
        dl->AddRectFilled(pMin, pMax, IM_COL32(24, 32, 44, 255), rounding);
        const ImVec2 center((pMin.x + pMax.x) * 0.5f, (pMin.y + pMax.y) * 0.5f - 10.0f);
        if (fallbackInitials && fallbackInitials[0] != '\0' && font) {
            const float fsz = std::clamp((pMax.x - pMin.x) * 0.22f, 20.0f, 42.0f);
            const ImVec2 isz = font->CalcTextSizeA(fsz, 120.0f, 0.0f, fallbackInitials);
            dl->AddText(font, fsz, ImVec2(center.x - isz.x * 0.5f, center.y - isz.y * 0.5f), IM_COL32(84, 102, 128, 220), fallbackInitials);
        } else {
            const float sz = std::min(pMax.x - pMin.x, pMax.y - pMin.y) * 0.44f;
            DrawMiniNote(dl, center, sz, IM_COL32(84, 100, 122, 220));
        }
    }
}

std::string MakeInitials(const std::string& name) {
    if (name.empty()) return "?";
    // Return first UTF-8 character uppercased safely if ASCII
    const unsigned char c0 = static_cast<unsigned char>(name[0]);
    if (c0 < 0x80) {
        char out[2] = { static_cast<char>(c0 >= 'a' && c0 <= 'z' ? c0 - 32 : c0), '\0' };
        return out;
    }
    size_t len = 1;
    if ((c0 & 0xE0) == 0xC0) len = 2;
    else if ((c0 & 0xF0) == 0xE0) len = 3;
    else if ((c0 & 0xF8) == 0xF0) len = 4;
    if (len > name.size()) len = name.size();
    return name.substr(0, len);
}


bool IsUnknownArtistName(const std::string& artist) {
    if (artist.empty()) return true;
    const std::string low = TextUtil::ToLowerUtf8(artist);
    if (low == "unknown" || low == "unknown artist" || low == "<unknown>" || low == "various" || low == "n/a") {
        return true;
    }
    if (artist == u8"Неизвестный исполнитель" || artist == u8"неизвестный исполнитель" || artist == u8"Неизвестный") {
        return true;
    }
    return false;
}

std::string CleanTrackTitleForDisplay(const std::string& title, const std::string& filePath) {
    std::string cleaned = TextUtil::CleanDisplayTitleFromFilename(title);
    if (cleaned.empty() && !filePath.empty()) {
        std::string fn = filePath;
        const size_t slash = fn.find_last_of("\\/");
        if (slash != std::string::npos) fn = fn.substr(slash + 1);
        const size_t dot = fn.find_last_of('.');
        if (dot != std::string::npos) fn = fn.substr(0, dot);
        cleaned = TextUtil::CleanDisplayTitleFromFilename(fn);
    }
    if (cleaned.empty()) cleaned = u8"Без названия";
    return cleaned;
}

std::string FormatDaysHoursMinsClock(double totalSec) {
    const int64_t secs = std::max<int64_t>(0, static_cast<int64_t>(totalSec));
    const int64_t days = secs / 86400;
    const int64_t hours = (secs % 86400) / 3600;
    const int64_t mins = (secs % 3600) / 60;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02lld : %02lld : %02lld",
        static_cast<long long>(days),
        static_cast<long long>(hours),
        static_cast<long long>(mins));
    return buf;
}

std::string FormatUnlockDateShort(int64_t unixSec) {
    if (unixSec <= 0) return u8"Не открыто";
    const std::tm tmv = ToLocalTm(unixSec);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%02d.%02d.%04d", tmv.tm_mday, tmv.tm_mon + 1, tmv.tm_year + 1900);
    return buf;
}

bool ContainsAnySubstrCI(const std::string& text, std::initializer_list<const char*> needles) {
    if (text.empty()) return false;
    const std::string low = TextUtil::ToLowerUtf8(text);
    for (const char* n : needles) {
        if (low.find(n) != std::string::npos) return true;
        if (text.find(n) != std::string::npos) return true;
    }
    return false;
}

bool IsCollabTrack(const std::string& artist, const std::string& title) {
    if (ContainsAnySubstrCI(artist, { "feat.", "feat ", "ft.", "ft ", " & ", " x ", ", " })) return true;
    if (ContainsAnySubstrCI(title, { "feat.", "feat ", "ft.", "(feat", "[feat", "(ft" })) return true;
    return false;
}

bool IsLiveTrack(const std::string& title, const std::string& album) {
    return ContainsAnySubstrCI(title, { "live", "concert", "unplugged", u8"концерт", u8"Концерт", u8"лайв", u8"Лайв" }) ||
           ContainsAnySubstrCI(album, { "live", "concert", "unplugged", u8"концерт", u8"Концерт", u8"лайв", u8"Лайв" });
}

bool IsClassicalGenre(const std::string& genre) {
    return ContainsAnySubstrCI(genre, { "classic", "classical", "symphon", "orchestr", "opera", "baroque", u8"классик", u8"Классик" });
}

bool IsSoundtrackMeta(const std::string& genre, bool isSoundtrackFlag) {
    if (isSoundtrackFlag) return true;
    return ContainsAnySubstrCI(genre, { "soundtrack", "ost", "score", "film", "movie", "game", u8"саундтрек", u8"Саундтрек" });
}

std::string FormatNumberSpaced(size_t v) {
    std::string s = std::to_string(v);
    std::string out;
    int cnt = 0;
    for (int i = static_cast<int>(s.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && cnt % 3 == 0) out.push_back(' ');
        out.push_back(s[static_cast<size_t>(i)]);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

} // namespace

static void DrawAchievementVectorIcon(ImDrawList* dl, ImVec2 c, float r, int seriesNumber, ImU32 col) {
    switch (seriesNumber) {
    case 2: case 3: case 4: case 5: case 6: case 7: {
        // Minimalist vinyl record for decade series
        dl->AddCircle(c, r * 0.92f, col, 24, 1.5f);
        dl->AddCircle(c, r * 0.56f, col, 20, 1.0f);
        dl->AddCircleFilled(c, r * 0.20f, col, 12);
        break;
    }
    case 8: {
        // Pulse waveform for modern music
        dl->AddLine(ImVec2(c.x - r * 0.85f, c.y + r * 0.1f), ImVec2(c.x - r * 0.4f, c.y + r * 0.1f), col, 1.6f);
        dl->AddLine(ImVec2(c.x - r * 0.4f, c.y + r * 0.1f), ImVec2(c.x - r * 0.15f, c.y - r * 0.7f), col, 1.6f);
        dl->AddLine(ImVec2(c.x - r * 0.15f, c.y - r * 0.7f), ImVec2(c.x + r * 0.15f, c.y + r * 0.7f), col, 1.6f);
        dl->AddLine(ImVec2(c.x + r * 0.15f, c.y + r * 0.7f), ImVec2(c.x + r * 0.4f, c.y - r * 0.25f), col, 1.6f);
        dl->AddLine(ImVec2(c.x + r * 0.4f, c.y - r * 0.25f), ImVec2(c.x + r * 0.85f, c.y - r * 0.25f), col, 1.6f);
        break;
    }
    case 9: {
        // 4-point diamond compass for gourmet / genres
        dl->AddQuad(ImVec2(c.x, c.y - r * 0.9f), ImVec2(c.x + r * 0.72f, c.y),
                    ImVec2(c.x, c.y + r * 0.9f), ImVec2(c.x - r * 0.72f, c.y), col, 1.5f);
        dl->AddCircleFilled(c, r * 0.20f, col, 12);
        break;
    }
    case 10: {
        // Film clapper / frame for OST
        dl->AddRect(ImVec2(c.x - r * 0.85f, c.y - r * 0.62f), ImVec2(c.x + r * 0.85f, c.y + r * 0.62f), col, 2.0f, 0, 1.5f);
        dl->AddLine(ImVec2(c.x - r * 0.48f, c.y - r * 0.62f), ImVec2(c.x - r * 0.48f, c.y + r * 0.62f), col, 1.2f);
        dl->AddLine(ImVec2(c.x + r * 0.48f, c.y - r * 0.62f), ImVec2(c.x + r * 0.48f, c.y + r * 0.62f), col, 1.2f);
        dl->AddLine(ImVec2(c.x - r * 0.85f, c.y), ImVec2(c.x - r * 0.48f, c.y), col, 1.2f);
        dl->AddLine(ImVec2(c.x + r * 0.48f, c.y), ImVec2(c.x + r * 0.85f, c.y), col, 1.2f);
        break;
    }
    case 11: {
        // Musical bars / note for classical
        dl->AddLine(ImVec2(c.x - r * 0.3f, c.y + r * 0.55f), ImVec2(c.x - r * 0.3f, c.y - r * 0.7f), col, 1.6f);
        dl->AddLine(ImVec2(c.x + r * 0.45f, c.y + r * 0.4f), ImVec2(c.x + r * 0.45f, c.y - r * 0.8f), col, 1.6f);
        dl->AddLine(ImVec2(c.x - r * 0.3f, c.y - r * 0.7f), ImVec2(c.x + r * 0.45f, c.y - r * 0.8f), col, 2.0f);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.52f, c.y + r * 0.58f), r * 0.26f, col, 12);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.23f, c.y + r * 0.43f), r * 0.26f, col, 12);
        break;
    }
    case 12: {
        // Hourglass for marathon / long tracks
        dl->AddLine(ImVec2(c.x - r * 0.6f, c.y - r * 0.8f), ImVec2(c.x + r * 0.6f, c.y - r * 0.8f), col, 1.7f);
        dl->AddLine(ImVec2(c.x - r * 0.6f, c.y + r * 0.8f), ImVec2(c.x + r * 0.6f, c.y + r * 0.8f), col, 1.7f);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y - r * 0.8f), ImVec2(c.x + r * 0.55f, c.y + r * 0.8f), col, 1.4f);
        dl->AddLine(ImVec2(c.x + r * 0.55f, c.y - r * 0.8f), ImVec2(c.x - r * 0.55f, c.y + r * 0.8f), col, 1.4f);
        break;
    }
    case 13: {
        // Lightning bolt for sprinter / short tracks
        ImVec2 pts[6] = {
            ImVec2(c.x + r * 0.15f, c.y - r * 0.9f),
            ImVec2(c.x - r * 0.55f, c.y + r * 0.05f),
            ImVec2(c.x + r * 0.02f, c.y + r * 0.05f),
            ImVec2(c.x - r * 0.15f, c.y + r * 0.9f),
            ImVec2(c.x + r * 0.55f, c.y - r * 0.05f),
            ImVec2(c.x - r * 0.02f, c.y - r * 0.05f)
        };
        dl->AddPolyline(pts, 6, col, ImDrawFlags_Closed, 1.5f);
        break;
    }
    case 14: {
        // Sun rays for day lover
        dl->AddCircle(c, r * 0.44f, col, 18, 1.5f);
        for (int a = 0; a < 8; ++a) {
            const float ang = a * 0.78539816f;
            dl->AddLine(
                ImVec2(c.x + std::cos(ang) * r * 0.65f, c.y + std::sin(ang) * r * 0.65f),
                ImVec2(c.x + std::cos(ang) * r * 0.92f, c.y + std::sin(ang) * r * 0.92f), col, 1.4f);
        }
        break;
    }
    case 15: case 27: {
        // Crescent moon for night owl & night marathon
        dl->PathClear();
        dl->PathArcTo(c, r * 0.8f, 0.55f, 5.1f, 20);
        dl->PathArcTo(ImVec2(c.x + r * 0.34f, c.y - r * 0.18f), r * 0.62f, 4.75f, 0.95f, 16);
        dl->PathStroke(col, ImDrawFlags_Closed, 1.5f);
        break;
    }
    case 16: {
        // Repeat loop arrows
        dl->AddRect(ImVec2(c.x - r * 0.78f, c.y - r * 0.48f), ImVec2(c.x + r * 0.78f, c.y + r * 0.48f), col, 5.0f, 0, 1.5f);
        dl->AddLine(ImVec2(c.x + r * 0.42f, c.y - r * 0.75f), ImVec2(c.x + r * 0.72f, c.y - r * 0.48f), col, 1.5f);
        dl->AddLine(ImVec2(c.x - r * 0.42f, c.y + r * 0.75f), ImVec2(c.x - r * 0.72f, c.y + r * 0.48f), col, 1.5f);
        break;
    }
    case 17: {
        // Compass needle for explorer
        dl->AddCircle(c, r * 0.85f, col, 24, 1.4f);
        dl->AddTriangleFilled(
            ImVec2(c.x + r * 0.45f, c.y - r * 0.45f),
            ImVec2(c.x - r * 0.15f, c.y - r * 0.15f),
            ImVec2(c.x + r * 0.15f, c.y + r * 0.15f), col);
        dl->AddTriangle(
            ImVec2(c.x - r * 0.45f, c.y + r * 0.45f),
            ImVec2(c.x - r * 0.15f, c.y - r * 0.15f),
            ImVec2(c.x + r * 0.15f, c.y + r * 0.15f), col, 1.2f);
        break;
    }
    case 18: {
        // Clean crown for perfectionist (10/10)
        ImVec2 pts[5] = {
            ImVec2(c.x - r * 0.82f, c.y + r * 0.52f),
            ImVec2(c.x - r * 0.65f, c.y - r * 0.45f),
            ImVec2(c.x, c.y + r * 0.02f),
            ImVec2(c.x + r * 0.65f, c.y - r * 0.45f),
            ImVec2(c.x + r * 0.82f, c.y + r * 0.52f)
        };
        dl->AddPolyline(pts, 5, col, ImDrawFlags_Closed, 1.6f);
        break;
    }
    case 19: case 28: {
        // Stacked album sleeves
        dl->AddRect(ImVec2(c.x - r * 0.62f, c.y - r * 0.42f), ImVec2(c.x + r * 0.58f, c.y + r * 0.78f), col, 2.0f, 0, 1.5f);
        dl->AddLine(ImVec2(c.x - r * 0.35f, c.y - r * 0.74f), ImVec2(c.x + r * 0.82f, c.y - r * 0.74f), col, 1.4f);
        dl->AddLine(ImVec2(c.x + r * 0.82f, c.y - r * 0.74f), ImVec2(c.x + r * 0.82f, c.y + r * 0.46f), col, 1.4f);
        break;
    }
    case 20: {
        // Library shelves / bars
        dl->AddRect(ImVec2(c.x - r * 0.78f, c.y - r * 0.72f), ImVec2(c.x - r * 0.36f, c.y + r * 0.72f), col, 1.5f, 0, 1.4f);
        dl->AddRect(ImVec2(c.x - r * 0.18f, c.y - r * 0.42f), ImVec2(c.x + r * 0.24f, c.y + r * 0.72f), col, 1.5f, 0, 1.4f);
        dl->AddRect(ImVec2(c.x + r * 0.42f, c.y - r * 0.62f), ImVec2(c.x + r * 0.82f, c.y + r * 0.72f), col, 1.5f, 0, 1.4f);
        break;
    }
    case 21: {
        // Balance scales for strict judge
        dl->AddLine(ImVec2(c.x - r * 0.75f, c.y + r * 0.72f), ImVec2(c.x + r * 0.75f, c.y + r * 0.72f), col, 1.6f);
        dl->AddLine(ImVec2(c.x, c.y - r * 0.78f), ImVec2(c.x, c.y + r * 0.72f), col, 1.5f);
        dl->AddLine(ImVec2(c.x - r * 0.7f, c.y - r * 0.38f), ImVec2(c.x + r * 0.7f, c.y - r * 0.38f), col, 1.5f);
        dl->AddCircle(ImVec2(c.x - r * 0.6f, c.y + r * 0.08f), r * 0.26f, col, 12, 1.3f);
        dl->AddCircle(ImVec2(c.x + r * 0.6f, c.y + r * 0.08f), r * 0.26f, col, 12, 1.3f);
        break;
    }
    case 22: {
        // Playlist lines
        for (int row = -1; row <= 1; ++row) {
            const float y = c.y + row * r * 0.48f;
            dl->AddCircleFilled(ImVec2(c.x - r * 0.68f, y), r * 0.14f, col, 10);
            dl->AddLine(ImVec2(c.x - r * 0.34f, y), ImVec2(c.x + r * 0.78f, y), col, 1.7f);
        }
        break;
    }
    case 23: {
        // Bookmark ribbon for Listen Later
        ImVec2 pts[5] = {
            ImVec2(c.x - r * 0.56f, c.y - r * 0.82f),
            ImVec2(c.x + r * 0.56f, c.y - r * 0.82f),
            ImVec2(c.x + r * 0.56f, c.y + r * 0.82f),
            ImVec2(c.x, c.y + r * 0.34f),
            ImVec2(c.x - r * 0.56f, c.y + r * 0.82f)
        };
        dl->AddPolyline(pts, 5, col, ImDrawFlags_Closed, 1.5f);
        break;
    }
    case 24: {
        // Overlapping circles for collabs
        dl->AddCircle(ImVec2(c.x - r * 0.32f, c.y), r * 0.56f, col, 20, 1.5f);
        dl->AddCircle(ImVec2(c.x + r * 0.32f, c.y), r * 0.56f, col, 20, 1.5f);
        break;
    }
    case 25: {
        // Circular arrow arc for second life
        dl->PathClear();
        dl->PathArcTo(c, r * 0.74f, 0.35f, 5.45f, 22);
        dl->PathStroke(col, false, 1.6f);
        dl->AddLine(ImVec2(c.x + r * 0.32f, c.y - r * 0.92f), ImVec2(c.x + r * 0.58f, c.y - r * 0.44f), col, 1.6f);
        dl->AddLine(ImVec2(c.x + r * 0.06f, c.y - r * 0.52f), ImVec2(c.x + r * 0.58f, c.y - r * 0.44f), col, 1.6f);
        break;
    }
    case 26: {
        // Faceted gem for hidden gem
        ImVec2 pts[5] = {
            ImVec2(c.x - r * 0.5f, c.y - r * 0.65f),
            ImVec2(c.x + r * 0.5f, c.y - r * 0.65f),
            ImVec2(c.x + r * 0.86f, c.y - r * 0.12f),
            ImVec2(c.x, c.y + r * 0.82f),
            ImVec2(c.x - r * 0.86f, c.y - r * 0.12f)
        };
        dl->AddPolyline(pts, 5, col, ImDrawFlags_Closed, 1.5f);
        dl->AddLine(ImVec2(c.x - r * 0.86f, c.y - r * 0.12f), ImVec2(c.x + r * 0.86f, c.y - r * 0.12f), col, 1.2f);
        break;
    }
    case 29: {
        // Live microphone icon
        dl->AddRect(ImVec2(c.x - r * 0.32f, c.y - r * 0.82f), ImVec2(c.x + r * 0.32f, c.y + r * 0.16f), col, r * 0.32f, 0, 1.5f);
        dl->PathClear();
        dl->PathArcTo(ImVec2(c.x, c.y + r * 0.04f), r * 0.58f, 0.15f, 2.99f, 16);
        dl->PathStroke(col, false, 1.4f);
        dl->AddLine(ImVec2(c.x, c.y + r * 0.62f), ImVec2(c.x, c.y + r * 0.88f), col, 1.5f);
        dl->AddLine(ImVec2(c.x - r * 0.36f, c.y + r * 0.88f), ImVec2(c.x + r * 0.36f, c.y + r * 0.88f), col, 1.5f);
        break;
    }
    case 30:
    default: {
        // Minimalist trophy cup for discography master
        ImVec2 cup[4] = {
            ImVec2(c.x - r * 0.62f, c.y - r * 0.72f),
            ImVec2(c.x + r * 0.62f, c.y - r * 0.72f),
            ImVec2(c.x + r * 0.36f, c.y + r * 0.12f),
            ImVec2(c.x - r * 0.36f, c.y + r * 0.12f)
        };
        dl->AddPolyline(cup, 4, col, ImDrawFlags_Closed, 1.5f);
        dl->AddLine(ImVec2(c.x, c.y + r * 0.12f), ImVec2(c.x, c.y + r * 0.72f), col, 1.5f);
        dl->AddLine(ImVec2(c.x - r * 0.42f, c.y + r * 0.72f), ImVec2(c.x + r * 0.42f, c.y + r * 0.72f), col, 1.6f);
        break;
    }
    }
}

static std::string BuildAchievementConditionText(int seriesNumber, size_t target) {
    const std::string n = FormatNumberSpaced(target);
    switch (seriesNumber) {
    case 1:  return u8"Послушать " + n + u8" треков за всё время";
    case 2:  return u8"Послушать " + n + u8" треков 50-х годов";
    case 3:  return u8"Послушать " + n + u8" треков 60-х годов";
    case 4:  return u8"Послушать " + n + u8" треков 70-х годов";
    case 5:  return u8"Послушать " + n + u8" треков 80-х годов";
    case 6:  return u8"Послушать " + n + u8" треков 90-х годов";
    case 7:  return u8"Послушать " + n + u8" треков 2000-х годов";
    case 8:  return u8"Послушать " + n + u8" треков новее 2015 года";
    case 9:  return u8"Послушать " + n + u8" уникальных жанров";
    case 10: return u8"Послушать " + n + u8" саундтреков (OST)";
    case 11: return u8"Послушать " + n + u8" классических треков";
    case 12: return u8"Послушать " + n + u8" треков длиннее 10 мин";
    case 13: return u8"Послушать " + n + u8" треков короче 90 сек";
    case 14: return u8"Послушать " + n + u8" треков за один день";
    case 15: return u8"Послушать " + n + u8" треков ночью (00-05)";
    case 16: return u8"Повторить один трек " + n + u8" раз";
    case 17: return u8"Открыть " + n + u8" уникальных исполнителей";
    case 18: return u8"Поставить 10/10 " + n + u8" трекам/альбомам";
    case 19: return u8"Полностью послушать " + n + u8" альбомов";
    case 20: return u8"Собрать " + n + u8" треков в библиотеке";
    case 21: return u8"Поставить оценку 1-3 " + n + u8" релизам";
    case 22: return u8"Создать " + n + u8" пользовательских вкладок";
    case 23: return u8"Послушать " + n + u8" из «Слушать позже»";
    case 24: return u8"Послушать " + n + u8" совместных треков";
    case 25: return u8"Дослушать " + n + u8" ранее пропущенных треков";
    case 26: return u8"Включить " + n + u8" треков спустя >30 дней";
    case 27: return u8"Провести " + n + u8" ночей с музыкой (>=2 ч)";
    case 28: return u8"За " + n + u8" дн. послушать 3+ альбома за день";
    case 29: return u8"Послушать " + n + u8" уникальных лайвов";
    case 30: return u8"Завершить " + n + u8" дискографий и OST";
    default: return u8"Цель: " + n;
    }
}

static ImU32 LerpColorU32(ImU32 a, ImU32 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const int ar = (a >> IM_COL32_R_SHIFT) & 0xFF;
    const int ag = (a >> IM_COL32_G_SHIFT) & 0xFF;
    const int ab = (a >> IM_COL32_B_SHIFT) & 0xFF;
    const int aa = (a >> IM_COL32_A_SHIFT) & 0xFF;
    const int br = (b >> IM_COL32_R_SHIFT) & 0xFF;
    const int bg = (b >> IM_COL32_G_SHIFT) & 0xFF;
    const int bb = (b >> IM_COL32_B_SHIFT) & 0xFF;
    const int ba = (b >> IM_COL32_A_SHIFT) & 0xFF;
    return IM_COL32(
        static_cast<int>(ar + (br - ar) * t),
        static_cast<int>(ag + (bg - ag) * t),
        static_cast<int>(ab + (bb - ab) * t),
        static_cast<int>(aa + (ba - aa) * t));
}

void StatsPage::Shutdown() {
    if (achTexSyringePurple_) {
        achTexSyringePurple_->Release();
        achTexSyringePurple_ = nullptr;
    }
    if (achTexSyringeBlue_) {
        achTexSyringeBlue_->Release();
        achTexSyringeBlue_ = nullptr;
    }
    if (achTexEnlightenedEye_) {
        achTexEnlightenedEye_->Release();
        achTexEnlightenedEye_ = nullptr;
    }
    achTexturesAttempted_ = false;
}

void StatsPage::EnsureAchievementTextures(ID3D11Device* device) {
    if (achTexturesAttempted_ || !device) return;
    achTexturesAttempted_ = true;

    auto uploadMemTex = [&](const unsigned char* bytes, size_t len, ID3D11ShaderResourceView*& target) {
        if (target) {
            target->Release();
            target = nullptr;
        }
        int w = 0, h = 0, comp = 0;
        unsigned char* rgba = stbi_load_from_memory(bytes, static_cast<int>(len), &w, &h, &comp, 4);
        if (!rgba || w <= 0 || h <= 0) {
            if (rgba) stbi_image_free(rgba);
            return;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(w);
        desc.Height = static_cast<UINT>(h);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = rgba;
        init.SysMemPitch = static_cast<UINT>(w * 4);

        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(device->CreateTexture2D(&desc, &init, &tex)) && tex) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = desc.Format;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(tex, &srvDesc, &target);
            tex->Release();
        }
        stbi_image_free(rgba);
    };

    uploadMemTex(kAchIconSyringePurple, kAchIconSyringePurpleSize, achTexSyringePurple_);
    uploadMemTex(kAchIconSyringeBlue, kAchIconSyringeBlueSize, achTexSyringeBlue_);
    uploadMemTex(kAchIconEnlightenedEye, kAchIconEnlightenedEyeSize, achTexEnlightenedEye_);
}

void StatsPage::Render(
    HWND hwnd,
    Library& library,
    TextureCache& textures,
    ArtistPhotoService& artistPhotos,
    const std::vector<TrackItem>& allTracks,
    const std::vector<AlbumItem>& allAlbums,
    const std::unordered_map<std::string, size_t>& pathToIndex,
    const StatsPageFonts& fonts,
    const std::function<void(const std::string& filePath)>& onPlayTrack,
    const std::function<void(const std::string& albumTitle, const std::string& artistName)>& onOpenAlbum,
    const std::function<void(const std::string& artistName)>& onOpenArtist,
    const std::function<void(const std::string& filePath, bool openPopup)>& onTrackContextMenu,
    size_t completedDiscographiesCount,
    const std::function<void(std::vector<CompletedDiscographyInfo>&)>& getCompletedDiscographies,
    const std::function<void()>& onPauseAudio,
    const std::function<void(double seconds)>& onSeekAudio,
    const std::function<void(std::string& outPath, bool& outPlaying, double& outPosSec, double& outDurSec)>& getPlaybackState) {
    EnsureAchievementTextures(textures.GetDevice());
    std::vector<CompletedDiscographyInfo> completedDiscographiesList;
    if (getCompletedDiscographies) {
        getCompletedDiscographies(completedDiscographiesList);
    }
    ImFont* fBody = fonts.body ? fonts.body : ImGui::GetFont();
    ImFont* fBold = fonts.bold ? fonts.bold : fBody;
    ImFont* fHeader = fonts.header ? fonts.header : fBold;
    ImFont* fStat = fonts.stat ? fonts.stat : fHeader;
    ImFont* fSmall = fonts.caption ? fonts.caption : fBody;

    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    const float hoverSpeed = std::min(1.0f, dt * 16.0f);
    if (statusBannerTimer_ > 0.0f) {
        statusBannerTimer_ = std::max(0.0f, statusBannerTimer_ - dt);
        if (statusBannerTimer_ == 0.0f) statusBannerText_.clear();
    }

    // Track stats version / dirty flag so every new scrobble refreshes all charts & counters instantly
    const uint64_t curStatsVersion = library.GetStatsVersion();
    if (curStatsVersion != lastStatsVersion_) {
        lastStatsVersion_ = curStatsVersion;
        dirty_ = true;
    }
    dirty_ = false;

    // Fetch fresh listening events, rating history & album ratings
    std::vector<ListenEvent> allEvents;
    library.GetListenEventsSnapshot(allEvents);
    std::vector<RatingChangeEntry> ratingHistoryAll;
    library.GetRatingHistorySnapshot(ratingHistoryAll);
    std::unordered_map<std::string, std::vector<RatingChangeEntry>> ratingHistoryByPath;
    for (const auto& rh : ratingHistoryAll) {
        const std::string normP = TextUtil::NormalizePathForCompare(rh.trackPath);
        ratingHistoryByPath[normP].push_back(rh);
    }
    for (auto& kv : ratingHistoryByPath) {
        std::stable_sort(kv.second.begin(), kv.second.end(), [](const RatingChangeEntry& a, const RatingChangeEntry& b) {
            return a.timestamp < b.timestamp;
        });
    }
    std::unordered_map<std::string, int> albumRatings;
    library.GetAlbumRatingsSnapshot(albumRatings);
    auto computeRatingSummary = [&](int filterYear) -> RatingSummary {
        RatingSummary rs;
        double trackSum = 0.0;
        double albumSum = 0.0;

        std::unordered_map<std::string, int> trackRatedYear;
        if (filterYear > 0) {
            for (const auto& rc : ratingHistoryAll) {
                if (rc.newRating > 0) {
                    const std::tm tmR = ToLocalTm(rc.timestamp);
                    if (tmR.tm_year + 1900 == filterYear) {
                        trackRatedYear[rc.trackPath] = rc.newRating;
                    }
                }
            }
        }

        for (const auto& t : allTracks) {
            int r = t.rating;
            if (filterYear > 0) {
                auto it = trackRatedYear.find(t.filePath);
                if (it == trackRatedYear.end()) continue;
                r = it->second;
            }
            if (r >= 1 && r <= 10) {
                trackSum += static_cast<double>(r);
                rs.trackCount += 1;
                const int bin = r - 1;
                rs.hist[bin] += 1;
                rs.trackHist[bin] += 1;
                if (rs.histSamples[bin].size() < 5) {
                    const std::string tTitle = CleanTrackTitleForDisplay(t.title, t.filePath);
                    rs.histSamples[bin].push_back(t.artist.empty() ? tTitle : (t.artist + " - " + tTitle));
                }
            }
        }

        // Album ratings: manual override wins; otherwise exact arithmetic average if all tracks rated
        if (filterYear == 0) {
            for (const auto& alb : allAlbums) {
                const std::string key = alb.artistLower + "\n" + alb.titleLower;
                double albScore = 0.0;
                auto itM = albumRatings.find(key);
                if (itM != albumRatings.end() && itM->second >= 1 && itM->second <= 10) {
                    albScore = static_cast<double>(itM->second);
                } else {
                    albScore = library.ComputeAlbumAutoRating(alb.artistLower, alb.titleLower);
                }
                if (albScore >= 1.0 && albScore <= 10.0) {
                    albumSum += albScore;
                    rs.albumCount += 1;
                    const int bin = std::clamp(static_cast<int>(std::round(albScore)), 1, 10) - 1;
                    rs.hist[bin] += 1;
                    rs.albumHist[bin] += 1;
                    if (rs.histSamples[bin].size() < 5) {
                        const std::string aLabel = alb.artist.empty()
                            ? (std::string(u8"[Альбом] ") + alb.title)
                            : (std::string(u8"[Альбом] ") + alb.artist + " - " + alb.title);
                        rs.histSamples[bin].push_back(aLabel);
                    }
                }
            }
        }

        if (rs.trackCount > 0) rs.trackAvg = trackSum / static_cast<double>(rs.trackCount);
        if (rs.albumCount > 0) rs.albumAvg = albumSum / static_cast<double>(rs.albumCount);
        const int totalCnt = rs.trackCount + rs.albumCount;
        if (totalCnt > 0) {
            rs.overallAvg = (trackSum + albumSum) / static_cast<double>(totalCnt);
        }
        return rs;
    };

    auto drawRatingSummaryCard = [&](ImDrawList* targetDl, const ImVec2& p0, float cardW, const char* titleTxt, const RatingSummary& rs, int histIdBase, float alpha = 1.0f) -> float {
        const float cardH = 148.0f;
        const float a = std::clamp(alpha, 0.0f, 1.0f);
        if (a <= 0.01f) return cardH;
        auto mulA = [&](ImU32 col) -> ImU32 {
            const uint32_t oldA = (col >> IM_COL32_A_SHIFT) & 0xFFu;
            const uint32_t newA = static_cast<uint32_t>(std::clamp(static_cast<float>(oldA) * a, 0.0f, 255.0f));
            return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (newA << IM_COL32_A_SHIFT);
        };
        const ImVec2 p1(p0.x + cardW, p0.y + cardH);
        targetDl->AddRectFilled(p0, p1, mulA(U32(ColBgCard)), 12.0f);
        targetDl->AddRect(p0, p1, mulA(U32(ColBorder)), 12.0f, 0, 1.0f);

        AddClippedText(targetDl, fBold, 14.5f, ImVec2(p0.x + 18.0f, p0.y + 14.0f), cardW - 36.0f, mulA(U32(ColTextPrimary)), titleTxt);

        const ImU32 scoreCol = (rs.overallAvg >= 8.0)
            ? IM_COL32(34, 197, 94, 255)
            : (rs.overallAvg >= 5.0 ? IM_COL32(234, 179, 8, 255) : IM_COL32(239, 68, 68, 255));

        char bigBuf[32];
        const int totalRatedAll = rs.trackCount + rs.albumCount;
        if (totalRatedAll > 0) {
            std::snprintf(bigBuf, sizeof(bigBuf), "%.1f", rs.overallAvg);
        } else {
            std::snprintf(bigBuf, sizeof(bigBuf), "-");
        }
        targetDl->AddText(fStat, 40.0f, ImVec2(p0.x + 20.0f, p0.y + 44.0f),
            mulA((totalRatedAll > 0) ? scoreCol : U32(ColTextMuted)), bigBuf);
        targetDl->AddText(fSmall, 13.0f, ImVec2(p0.x + 22.0f, p0.y + 92.0f), mulA(U32(ColTextMuted)), u8"из 10.0  (общий балл)");

        const float statColX = p0.x + std::max(185.0f, cardW * 0.24f);
        char trBuf[48], alBuf[48], cntBuf[64];
        std::snprintf(trBuf, sizeof(trBuf), u8"Треки: %.1f / 10 (%d)", rs.trackAvg, rs.trackCount);
        std::snprintf(alBuf, sizeof(alBuf), u8"Альбомы: %.1f / 10 (%d)", rs.albumAvg, rs.albumCount);
        std::snprintf(cntBuf, sizeof(cntBuf), u8"Всего оценено: %d", totalRatedAll);
        targetDl->AddText(fBold, 13.5f, ImVec2(statColX, p0.y + 48.0f), mulA(U32(ColTextPrimary)), rs.trackCount > 0 ? trBuf : u8"Треки: нет оценок");
        targetDl->AddText(fBold, 13.5f, ImVec2(statColX, p0.y + 72.0f), mulA(U32(ColTextSecond)), rs.albumCount > 0 ? alBuf : u8"Альбомы: нет оценок");
        targetDl->AddText(fSmall, 12.0f, ImVec2(statColX, p0.y + 98.0f), mulA(U32(ColTextMuted)), cntBuf);

        const float histX = p0.x + std::max(380.0f, cardW * 0.54f);
        const float histW = std::max(120.0f, p1.x - 20.0f - histX);
        const float histTop = p0.y + 40.0f;
        const float histH = 74.0f;
        int maxH = 1;
        for (int i = 0; i < 10; ++i) maxH = std::max(maxH, rs.hist[i]);
        const float slot = histW / 10.0f;
        const float bw = std::max(6.0f, slot - 6.0f);

        const ImVec2 savedCur = ImGui::GetCursorScreenPos();
        for (int i = 0; i < 10; ++i) {
            const float slotX = histX + slot * static_cast<float>(i);
            const float bx = slotX + (slot - bw) * 0.5f;
            const float frac = static_cast<float>(rs.hist[i]) / static_cast<float>(maxH);
            const float bh = (rs.hist[i] > 0) ? std::max(4.0f, frac * histH) : 2.0f;

            ImGui::SetCursorScreenPos(ImVec2(slotX, histTop));
            ImGui::PushID(histIdBase + i);
            ImGui::InvisibleButton("##RatHistBar", ImVec2(slot, histH + 20.0f));
            const bool barHov = ImGui::IsItemHovered();
            ImGui::PopID();

            if (barHov) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                targetDl->AddRectFilled(
                    ImVec2(slotX + 1.0f, histTop - 4.0f),
                    ImVec2(slotX + slot - 1.0f, histTop + histH + 18.0f),
                    IM_COL32(255, 255, 255, 16), 5.0f);
            }

            ImU32 bCol = mulA((rs.hist[i] == 0)
                ? IM_COL32(48, 66, 92, barHov ? 185 : 130)
                : (i >= 7 ? IM_COL32(34, 197, 94, barHov ? 255 : 235)
                : (i >= 4 ? IM_COL32(234, 179, 8, barHov ? 255 : 235)
                : IM_COL32(239, 68, 68, barHov ? 255 : 235))));
            targetDl->AddRectFilled(ImVec2(bx, histTop + histH - bh), ImVec2(bx + bw, histTop + histH), bCol, 3.0f, ImDrawFlags_RoundCornersTop);
            char lbl[8];
            std::snprintf(lbl, sizeof(lbl), "%d", i + 1);
            const ImVec2 lsz = fSmall->CalcTextSizeA(10.5f, 24.0f, 0.0f, lbl);
            targetDl->AddText(fSmall, 10.5f, ImVec2(bx + (bw - lsz.x) * 0.5f, histTop + histH + 4.0f),
                mulA(barHov ? U32(ColTextPrimary) : U32(ColTextMuted)), lbl);

            if (barHov) {
                ImGui::BeginTooltip();
                ImGui::PushFont(fBold);
                const ImVec4 tipScoreCol = (i + 1 >= 8)
                    ? ImVec4(0.133f, 0.773f, 0.369f, 1.0f)
                    : ((i + 1 >= 5) ? ImVec4(0.918f, 0.702f, 0.031f, 1.0f) : ImVec4(0.937f, 0.267f, 0.267f, 1.0f));
                ImGui::TextColored(tipScoreCol, u8"Оценка: %d / 10", i + 1);
                ImGui::PopFont();
                ImGui::PushFont(fSmall);
                const double pct = (totalRatedAll > 0)
                    ? (100.0 * static_cast<double>(rs.hist[i]) / static_cast<double>(totalRatedAll))
                    : 0.0;
                ImGui::Text(u8"Всего: %d  (%.1f%%)", rs.hist[i], pct);
                ImGui::TextColored(ColTextSecond, u8"Треков: %d  |  Альбомов: %d", rs.trackHist[i], rs.albumHist[i]);
                if (!rs.histSamples[i].empty()) {
                    ImGui::Separator();
                    for (const auto& s : rs.histSamples[i]) {
                        ImGui::TextColored(ColTextPrimary, "%s", s.c_str());
                    }
                    if (rs.hist[i] > static_cast<int>(rs.histSamples[i].size())) {
                        ImGui::TextColored(ColTextMuted, u8"... и ещё %d", rs.hist[i] - static_cast<int>(rs.histSamples[i].size()));
                    }
                }
                ImGui::PopFont();
                ImGui::EndTooltip();
            }
        }
        ImGui::SetCursorScreenPos(savedCur);
        return cardH;
    };


    const int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const std::tm nowTm = ToLocalTm(nowSec);
    const int64_t todayDayIdx = DayIndexFromTm(nowTm);

    int64_t cutoffSec = 0;
    if (period_ == Period::Week) {
        cutoffSec = nowSec - 7LL * 86400LL;
    } else if (period_ == Period::Month) {
        cutoffSec = nowSec - 30LL * 86400LL;
    } else if (period_ == Period::Year) {
        cutoffSec = nowSec - 365LL * 86400LL;
    }

    auto isSoundtrackGenre = [](const std::string& g) {
        if (g.empty()) return false;
        const std::string low = TextUtil::ToLowerUtf8(g);
        return low.find("soundtrack") != std::string::npos;
    };

    auto eventListenedSec = [](const ListenEvent& ev) {
        if (ev.actualListenedSeconds > 0.0) return ev.actualListenedSeconds;
        return std::max(0.0, ev.durationSeconds);
    };

    struct DecadeTrackStat {
        std::string title;
        std::string artist;
        std::string coverPath;
        std::string trackPath;
        int year = 0;
        int playCount = 0;
    };

    struct HourTrackStat {
        std::string title;
        std::string artist;
        std::string coverPath;
        std::string trackPath;
        int playCount = 0;
    };

    constexpr size_t kDecadeCount = 9; // До 1950, 1950s..2010s, 2020е
    auto yearToDecadeIdx = [](int year) -> int {
        if (year <= 0) return -1;
        if (year < 1950) return 0;
        if (year < 1960) return 1;
        if (year < 1970) return 2;
        if (year < 1980) return 3;
        if (year < 1990) return 4;
        if (year < 2000) return 5;
        if (year < 2010) return 6;
        if (year < 2020) return 7;
        return 8;
    };

    // Filter events by active period
    std::vector<ListenEvent> events;
    events.reserve(allEvents.size());
    double totalSeconds = 0.0;
    std::unordered_set<std::string> uniqueAlbums;
    std::set<int64_t> activeDayIndices;
    std::vector<int64_t> sortedTimestamps;
    std::array<int, 24> hourCounts{};
    std::array<double, 24> hourSeconds{};
    std::array<std::unordered_map<std::string, HourTrackStat>, 24> hourTrackMaps;
    std::unordered_map<std::string, int> genreCounts;
    std::unordered_map<std::string, std::unordered_map<std::string, HourTrackStat>> genreTrackMaps;
    std::array<int, kDecadeCount> decadeCounts{};
    std::array<std::unordered_map<std::string, DecadeTrackStat>, kDecadeCount> decadeTrackMaps;

    for (const auto& ev : allEvents) {
        if (cutoffSec > 0 && ev.timestamp < cutoffSec) continue;
        events.push_back(ev);
        const double realSec = eventListenedSec(ev);
        totalSeconds += realSec;
        uniqueAlbums.insert(TextUtil::ToLowerUtf8(TextUtil::Trim(ev.artist)) + "\n" + TextUtil::ToLowerUtf8(TextUtil::Trim(ev.album)));
        const std::tm tmEv = ToLocalTm(ev.timestamp);
        activeDayIndices.insert(DayIndexFromTm(tmEv));
        sortedTimestamps.push_back(ev.timestamp);
        if (tmEv.tm_hour >= 0 && tmEv.tm_hour < 24) {
            const size_t hIdx = static_cast<size_t>(tmEv.tm_hour);
            hourCounts[hIdx]++;
            hourSeconds[hIdx] += realSec;
            const std::string htk = ev.trackPath.empty()
                ? (TextUtil::ToLowerUtf8(ev.artist) + "\n" + TextUtil::ToLowerUtf8(ev.title))
                : ev.trackPath;
            auto& hEntry = hourTrackMaps[hIdx][htk];
            if (hEntry.title.empty()) {
                hEntry.title = ev.title;
                hEntry.artist = ev.artist;
                hEntry.trackPath = ev.trackPath;
                auto pit = pathToIndex.find(ev.trackPath);
                if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                    hEntry.coverPath = allTracks[pit->second].coverPath;
                }
            }
            hEntry.playCount++;
        }

        // Genres (split on ; or ,) + per-genre track breakdown for hover tooltips
        std::string gSrc = ev.genre;
        if (gSrc.empty()) {
            auto pitG = pathToIndex.find(ev.trackPath);
            if (pitG != pathToIndex.end() && pitG->second < allTracks.size()) {
                gSrc = allTracks[pitG->second].genre;
            }
        }
        if (!gSrc.empty()) {
            const std::string gTrim = TextUtil::Trim(gSrc);
            if (!gTrim.empty()) {
                genreCounts[gTrim]++;
                const std::string gtk = ev.trackPath.empty()
                    ? (TextUtil::ToLowerUtf8(ev.artist) + "\n" + TextUtil::ToLowerUtf8(ev.title))
                    : ev.trackPath;
                auto& gEntry = genreTrackMaps[gTrim][gtk];
                if (gEntry.title.empty()) {
                    gEntry.title = ev.title;
                    gEntry.artist = ev.artist;
                    gEntry.trackPath = ev.trackPath;
                    auto pit = pathToIndex.find(ev.trackPath);
                    if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                        gEntry.coverPath = allTracks[pit->second].coverPath;
                    }
                }
                gEntry.playCount++;
            }
        }

        // Decades & per-decade track breakdown for hover tooltip
        const int decIdx = yearToDecadeIdx(ev.year);
        if (decIdx >= 0 && decIdx < static_cast<int>(kDecadeCount)) {
            decadeCounts[static_cast<size_t>(decIdx)]++;
            const std::string tk = ev.trackPath.empty()
                ? (TextUtil::ToLowerUtf8(ev.artist) + "\n" + TextUtil::ToLowerUtf8(ev.title))
                : ev.trackPath;
            auto& entry = decadeTrackMaps[static_cast<size_t>(decIdx)][tk];
            if (entry.title.empty()) {
                entry.title = ev.title;
                entry.artist = ev.artist;
                entry.trackPath = ev.trackPath;
                entry.year = ev.year;
                auto pit = pathToIndex.find(ev.trackPath);
                if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                    entry.coverPath = allTracks[pit->second].coverPath;
                }
            }
            entry.playCount++;
        }
    }

    // Longest streak (days)
    int longestStreak = 0;
    {
        int cur = 0;
        int64_t prev = -1;
        for (int64_t d : activeDayIndices) {
            if (prev >= 0 && d == prev + 1) {
                ++cur;
            } else {
                cur = 1;
            }
            if (cur > longestStreak) longestStreak = cur;
            prev = d;
        }
    }

    // Listening sessions (> 30 min gap splits session)
    int sessionCount = 0;
    double avgSessionSec = 0.0;
    double maxSessionSec = 0.0;
    if (!sortedTimestamps.empty()) {
        std::sort(sortedTimestamps.begin(), sortedTimestamps.end());
        int64_t sessionStart = sortedTimestamps.front();
        int64_t sessionLast = sortedTimestamps.front();
        double sumSessionSec = 0.0;

        auto finishSession = [&](int64_t sStart, int64_t sEnd) {
            const double len = std::max(180.0, static_cast<double>(sEnd - sStart) + 180.0);
            sumSessionSec += len;
            if (len > maxSessionSec) maxSessionSec = len;
            ++sessionCount;
        };

        for (size_t i = 1; i < sortedTimestamps.size(); ++i) {
            if (sortedTimestamps[i] - sessionLast > 1800) {
                finishSession(sessionStart, sessionLast);
                sessionStart = sortedTimestamps[i];
            }
            sessionLast = sortedTimestamps[i];
        }
        finishSession(sessionStart, sessionLast);
        avgSessionSec = (sessionCount > 0) ? (sumSessionSec / static_cast<double>(sessionCount)) : 0.0;
    }

    // 4 weeks x 7 days matrix (rows: H-4..H-1, cols: ПН..ВС)
    const int todayDowMon0 = (nowTm.tm_wday + 6) % 7; // Mon=0 .. Sun=6
    const int64_t startOfGridDayIdx = todayDayIdx - todayDowMon0 - 21; // 4 weeks ending current week
    std::array<DayBucket, 28> gridDays{};
    std::unordered_map<std::string, size_t> dateKeyToGrid;
    for (int i = 0; i < 28; ++i) {
        const std::time_t tt = static_cast<std::time_t>((startOfGridDayIdx + i) * 86400LL + 43200LL);
        std::tm tmv{};
        localtime_s(&tmv, &tt);
        gridDays[static_cast<size_t>(i)].year = tmv.tm_year + 1900;
        gridDays[static_cast<size_t>(i)].month = tmv.tm_mon + 1;
        gridDays[static_cast<size_t>(i)].day = tmv.tm_mday;
        gridDays[static_cast<size_t>(i)].dateKey = MakeDateKey(tmv);
        gridDays[static_cast<size_t>(i)].displayRu = MakeDisplayDateRu(tmv);
        dateKeyToGrid[gridDays[static_cast<size_t>(i)].dateKey] = static_cast<size_t>(i);
    }
    double maxDaySeconds = 60.0;
    for (const auto& ev : allEvents) {
        const std::tm tmEv = ToLocalTm(ev.timestamp);
        const std::string key = MakeDateKey(tmEv);
        auto it = dateKeyToGrid.find(key);
        if (it != dateKeyToGrid.end()) {
            gridDays[it->second].playCount += 1;
            gridDays[it->second].totalSeconds += eventListenedSec(ev);
            if (gridDays[it->second].totalSeconds > maxDaySeconds) {
                maxDaySeconds = gridDays[it->second].totalSeconds;
            }
        }
    }

    // Build top tracks & top albums
    std::unordered_map<std::string, RankedEntry> trackAgg;
    std::unordered_map<std::string, RankedEntry> albumAgg;
    for (const auto& ev : events) {
        const std::string tKey = ev.trackPath.empty()
            ? (TextUtil::ToLowerUtf8(ev.artist) + "\n" + TextUtil::ToLowerUtf8(ev.title))
            : ev.trackPath;
        auto& te = trackAgg[tKey];
        if (te.key.empty()) {
            te.key = tKey;
            te.title = ev.title;
            te.subtitle = ev.artist;
            te.artist = ev.artist;
            te.album = ev.album;
            te.trackPath = ev.trackPath;
            auto pit = pathToIndex.find(ev.trackPath);
            if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                te.coverPath = allTracks[pit->second].coverPath;
                te.rating = allTracks[pit->second].rating;
            }
        }
        te.playCount += 1;

        const std::string aLower = TextUtil::ToLowerUtf8(ev.artist);
        const std::string albLower = TextUtil::ToLowerUtf8(ev.album);
        const std::string albKey = aLower + "\n" + albLower;
        auto& ae = albumAgg[albKey];
        if (ae.key.empty()) {
            ae.key = albKey;
            ae.title = ev.album.empty() ? u8"Неизвестный альбом" : ev.album;
            ae.subtitle = ev.artist;
            ae.artist = ev.artist;
            ae.album = ev.album;
            auto rit = albumRatings.find(albKey);
            if (rit != albumRatings.end()) ae.rating = rit->second;
            for (const auto& al : allAlbums) {
                if (al.artistLower == aLower && al.titleLower == albLower) {
                    ae.coverPath = al.coverPath;
                    break;
                }
            }
            if (ae.coverPath.empty() && !te.coverPath.empty()) ae.coverPath = te.coverPath;
        }
        ae.playCount += 1;
    }

    std::vector<RankedEntry> topTracks;
    topTracks.reserve(trackAgg.size());
    for (auto& kv : trackAgg) topTracks.push_back(std::move(kv.second));
    std::sort(topTracks.begin(), topTracks.end(), [](const RankedEntry& a, const RankedEntry& b) {
        if (a.playCount != b.playCount) return a.playCount > b.playCount;
        return a.title < b.title;
    });

    std::vector<RankedEntry> topAlbums;
    topAlbums.reserve(albumAgg.size());
    for (auto& kv : albumAgg) topAlbums.push_back(std::move(kv.second));
    std::sort(topAlbums.begin(), topAlbums.end(), [](const RankedEntry& a, const RankedEntry& b) {
        if (a.playCount != b.playCount) return a.playCount > b.playCount;
        return a.title < b.title;
    });

    // Build Activity Feed rows (played events + rated tracks)
    std::vector<ActivityRow> activityRows;
    int playedCountInFeed = 0;
    int ratedCountTotal = 0;

    for (auto it = events.rbegin(); it != events.rend(); ++it) {
        const auto& ev = *it;
        if (!selectedDayKey_.empty()) {
            const std::tm tmEv = ToLocalTm(ev.timestamp);
            if (MakeDateKey(tmEv) != selectedDayKey_) continue;
        }
        ++playedCountInFeed;
        if (activityFilter_ == ActivityFilter::Rated) continue;
        if (activityFilter_ == ActivityFilter::Albums) continue;
        if (activityFilter_ == ActivityFilter::Soundtracks) {
            std::string libGenre;
            auto pitG = pathToIndex.find(ev.trackPath);
            if (pitG != pathToIndex.end() && pitG->second < allTracks.size()) {
                libGenre = allTracks[pitG->second].genre;
            }
            if (!(ev.isSoundtrack || isSoundtrackGenre(ev.genre) || isSoundtrackGenre(libGenre))) continue;
        }

        ActivityRow row;
        row.title = ev.title + u8" — " + ev.artist;
        row.subtitle = ev.album.empty() ? ev.artist : ev.album;
        row.trackPath = ev.trackPath;
        row.albumTitle = ev.album;
        row.albumArtist = ev.artist;
        row.durationText = TextUtil::FormatDuration(eventListenedSec(ev));
        row.timestamp = ev.timestamp;
        auto pit = pathToIndex.find(ev.trackPath);
        if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
            row.coverPath = allTracks[pit->second].coverPath;
            row.rating = allTracks[pit->second].rating;
        }
        activityRows.push_back(std::move(row));
    }

    // Include soundtrack library tracks when "Саундтреки" filter is active
    if (activityFilter_ == ActivityFilter::Soundtracks) {
        std::unordered_set<std::string> alreadyShown;
        for (const auto& r : activityRows) alreadyShown.insert(r.trackPath);
        for (const auto& tr : allTracks) {
            if (!isSoundtrackGenre(tr.genre)) continue;
            if (alreadyShown.count(tr.filePath) != 0) continue;
            if (activityRows.size() > 120) break;
            ActivityRow row;
            row.title = tr.title;
            row.subtitle = tr.artist + (tr.album.empty() ? std::string{} : (u8" • " + tr.album));
            row.coverPath = tr.coverPath;
            row.trackPath = tr.filePath;
            row.albumTitle = tr.album;
            row.albumArtist = tr.artist;
            row.durationText = tr.durationText;
            row.rating = tr.rating;
            row.isRatedOnly = true;
            activityRows.push_back(std::move(row));
        }
    }

    // Include rated tracks & rated albums in Activity Feed (deduplicated unique counter)
    std::unordered_set<std::string> uniqueRatedTracks;
    std::unordered_set<std::string> uniqueRatedAlbums;
    for (const auto& tr : allTracks) {
        if (tr.rating <= 0) continue;
        const std::string normP = TextUtil::NormalizePathForCompare(tr.filePath);
        if (!uniqueRatedTracks.insert(normP).second) continue;
        if (activityFilter_ == ActivityFilter::Albums || activityFilter_ == ActivityFilter::Soundtracks) continue;
        if (activityRows.size() > 80) continue;
        ActivityRow row;
        row.title = tr.title;
        row.subtitle = tr.artist;
        row.coverPath = tr.coverPath;
        row.trackPath = tr.filePath;
        row.albumTitle = tr.album;
        row.albumArtist = tr.artist;
        row.durationText = tr.durationText;
        row.rating = tr.rating;
        row.isRatedOnly = true;
        activityRows.push_back(std::move(row));
    }
    for (const auto& al : allAlbums) {
        const std::string k = al.artistLower + "\n" + al.titleLower;
        auto rit = albumRatings.find(k);
        if (rit == albumRatings.end() || rit->second <= 0) continue;
        if (!uniqueRatedAlbums.insert(k).second) continue;
        if (activityFilter_ == ActivityFilter::Albums || activityFilter_ == ActivityFilter::Rated || activityFilter_ == ActivityFilter::All) {
            if (activityRows.size() > 120) continue;
            ActivityRow row;
            row.title = al.title;
            row.subtitle = al.artist + u8" • " + u8"Альбом";
            row.coverPath = al.coverPath;
            row.albumTitle = al.title;
            row.albumArtist = al.artist;
            row.durationText = TextUtil::FormatTrackCountRu(static_cast<size_t>(al.trackCount));
            row.rating = rit->second;
            row.isAlbum = true;
            row.isRatedOnly = true;
            activityRows.push_back(std::move(row));
        }
    }
    ratedCountTotal = static_cast<int>(uniqueRatedTracks.size() + uniqueRatedAlbums.size());

    // Begin full-page vertical scroll container
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 16.0f));
    ImGui::BeginChild("##StatsScrollPage", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (scrollResetPending_) {
        ImGui::SetScrollY(0.0f);
        scrollResetPending_ = false;
    }

    const float padX = 20.0f;
    const float pageW = std::max(460.0f, ImGui::GetContentRegionAvail().x - padX * 2.0f);
    ImGui::SetCursorPos(ImVec2(padX, 16.0f));

    float curY = 16.0f;

    // =========================================================================
    // LAST.FM TOP CHARTS BUILDERS (shared by Overview and full SubViews)
    // =========================================================================
    auto buildTopArtists = [&](ChartPeriod p) {
        const int64_t cut = ChartPeriodCutoffSec(p, nowSec);
        std::unordered_map<std::string, RankedEntry> map;
        for (const auto& ev : allEvents) {
            if (cut > 0 && ev.timestamp < cut) continue;
            const std::vector<std::string> parts = TextUtil::SplitArtists(ev.artist);
            for (const auto& rawPart : parts) {
                const std::string artistTrim = TextUtil::Trim(rawPart);
                if (artistTrim.empty()) continue;
                const std::string aLower = TextUtil::ToLowerUtf8(artistTrim);
                auto& entry = map[aLower];
                if (entry.key.empty()) {
                    entry.key = aLower;
                    entry.title = artistTrim;
                    entry.artist = artistTrim;
                    // Strictly no album cover fallback for artist photos.
                    entry.coverPath.clear();
                    entry.trackPath.clear();
                }
                entry.playCount += 1;
            }
        }
        std::vector<RankedEntry> out;
        out.reserve(map.size());
        for (auto& kv : map) out.push_back(std::move(kv.second));
        std::sort(out.begin(), out.end(), [](const RankedEntry& a, const RankedEntry& b) {
            if (a.playCount != b.playCount) return a.playCount > b.playCount;
            return a.title < b.title;
        });
        return out;
    };

    auto buildTopAlbumsChart = [&](ChartPeriod p) {
        const int64_t cut = ChartPeriodCutoffSec(p, nowSec);
        std::unordered_map<std::string, RankedEntry> map;
        for (const auto& ev : allEvents) {
            if (cut > 0 && ev.timestamp < cut) continue;
            const std::string artistTrim = TextUtil::Trim(ev.artist);
            const std::string albumTrim = TextUtil::Trim(ev.album);
            const std::string aLower = TextUtil::ToLowerUtf8(artistTrim);
            const std::string albLower = TextUtil::ToLowerUtf8(albumTrim);
            const std::string key = aLower + "\n" + albLower;
            auto& entry = map[key];
            if (entry.key.empty()) {
                entry.key = key;
                entry.title = albumTrim.empty() ? u8"Неизвестный альбом" : albumTrim;
                entry.artist = artistTrim;
                entry.album = albumTrim;
                entry.trackPath = ev.trackPath;
                for (const auto& al : allAlbums) {
                    if (al.artistLower == aLower && al.titleLower == albLower) {
                        entry.coverPath = al.coverPath;
                        break;
                    }
                }
                if (entry.coverPath.empty()) {
                    auto pit = pathToIndex.find(ev.trackPath);
                    if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                        entry.coverPath = allTracks[pit->second].coverPath;
                    }
                }
            }
            entry.playCount += 1;
        }
        std::vector<RankedEntry> out;
        out.reserve(map.size());
        for (auto& kv : map) out.push_back(std::move(kv.second));
        std::sort(out.begin(), out.end(), [](const RankedEntry& a, const RankedEntry& b) {
            if (a.playCount != b.playCount) return a.playCount > b.playCount;
            return a.title < b.title;
        });
        return out;
    };

    auto buildTopTracksChart = [&](ChartPeriod p) {
        const int64_t cut = ChartPeriodCutoffSec(p, nowSec);
        std::unordered_map<std::string, RankedEntry> map;
        for (const auto& ev : allEvents) {
            if (cut > 0 && ev.timestamp < cut) continue;
            const std::string tKey = ev.trackPath.empty()
                ? (TextUtil::ToLowerUtf8(ev.artist) + "\n" + TextUtil::ToLowerUtf8(ev.title))
                : ev.trackPath;
            auto& entry = map[tKey];
            if (entry.key.empty()) {
                entry.key = tKey;
                entry.title = ev.title;
                entry.artist = ev.artist;
                entry.album = ev.album;
                entry.trackPath = ev.trackPath;
                auto pit = pathToIndex.find(ev.trackPath);
                if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                    entry.coverPath = allTracks[pit->second].coverPath;
                    entry.rating = allTracks[pit->second].rating;
                }
            }
            entry.playCount += 1;
        }
        std::vector<RankedEntry> out;
        out.reserve(map.size());
        for (auto& kv : map) out.push_back(std::move(kv.second));
        std::sort(out.begin(), out.end(), [](const RankedEntry& a, const RankedEntry& b) {
            if (a.playCount != b.playCount) return a.playCount > b.playCount;
            return a.title < b.title;
        });
        return out;
    };

    // Compact tile sizing for Overview (2 columns, each 4x2) and SubViews (compact multi-column grid)
    const float overviewColGap = 24.0f;
    const float overviewColW = std::max(260.0f, std::floor((pageW - overviewColGap) * 0.5f));
    const float overviewTileGap = 8.0f;
    constexpr int kOverviewCols = 4;
    const float overviewTileSz = std::max(64.0f, std::floor((overviewColW - overviewTileGap * static_cast<float>(kOverviewCols - 1)) / static_cast<float>(kOverviewCols)));

    // Unified 3-step global scale (0=Small, 1=Medium, 2=Large) synced across the whole app
    AppSettings appSettings = library.GetSettings();
    const int unifiedScale = std::clamp(appSettings.uiScale, 0, 2);
    const float subTileGap = (unifiedScale == 0) ? 10.0f : ((unifiedScale == 1) ? 12.0f : 16.0f);
    int subTileCols = 5;
    if (unifiedScale == 0) {
        subTileCols = std::clamp(static_cast<int>(std::ceil((pageW + subTileGap) / 132.0f)), 5, 12);
    } else if (unifiedScale == 1) {
        subTileCols = std::clamp(static_cast<int>(std::ceil((pageW + subTileGap) / 172.0f)), 4, 9);
    } else {
        subTileCols = std::clamp(static_cast<int>(std::ceil((pageW + subTileGap) / 236.0f)), 3, 6);
    }
    const float subTileSz = std::max(80.0f, std::floor((pageW - subTileGap * static_cast<float>(subTileCols - 1)) / static_cast<float>(subTileCols)));

    const float trackRowBaseH = (unifiedScale == 0) ? 62.0f : ((unifiedScale == 1) ? 68.0f : 78.0f);
    const float trackCoverSz = (unifiedScale == 0) ? 40.0f : ((unifiedScale == 1) ? 44.0f : 54.0f);

    auto renderTopTracksRows = [&](const std::vector<RankedEntry>& chartTracks, size_t startOffset, size_t maxShow, float& ioY) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (startOffset >= chartTracks.size()) return;
        const size_t endIdx = std::min(chartTracks.size(), startOffset + maxShow);
        const int maxPlays = chartTracks.empty() ? 1 : std::max(1, chartTracks.front().playCount);
        const float rowH = trackRowBaseH;
        for (size_t i = startOffset; i < endIdx; ++i) {
            const auto& item = chartTracks[i];
            ImGui::SetCursorPos(ImVec2(padX, ioY));
            ImGui::PushID(static_cast<int>(22000 + i));
            const ImVec2 rMin = ImGui::GetCursorScreenPos();
            const ImVec2 rMax(rMin.x + pageW, rMin.y + rowH);

            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));
            ImGui::SetNextItemAllowOverlap();
            ImGui::Selectable("##LfmTrkRow", false,
                ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                ImVec2(std::max(100.0f, pageW - 36.0f), rowH));
            ImGui::PopStyleColor(3);

            const bool hov = ImGui::IsItemHovered();
            const bool dbl = hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            bool rightClk = hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            if (dbl && onPlayTrack && !item.trackPath.empty()) {
                onPlayTrack(item.trackPath);
            }
            if (!item.trackPath.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                ImGui::SetDragDropPayload("TRACK_PATH", item.trackPath.c_str(), item.trackPath.size() + 1);
                ImGui::EndDragDropSource();
            }

            // 3-dot context menu button on far right
            ImGui::SetCursorPos(ImVec2(padX + pageW - 32.0f, ioY + (rowH - 28.0f) * 0.5f));
            if (ImGui::InvisibleButton("##LfmTrkDots", ImVec2(28.0f, 28.0f))) {
                rightClk = true;
            }
            const bool dotsHov = ImGui::IsItemHovered();
            if (dotsHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            if (!item.trackPath.empty() && onTrackContextMenu) {
                onTrackContextMenu(item.trackPath, rightClk);
            }

            if (hov || dotsHov) {
                dl->AddRectFilled(rMin, rMax, IM_COL32(255, 255, 255, 12), 6.0f);
            }

            // Rank number
            char rankBuf[16];
            std::snprintf(rankBuf, sizeof(rankBuf), "%zu", i + 1);
            dl->AddText(fSmall, 13.5f, ImVec2(rMin.x + 10.0f, rMin.y + (rowH - 14.0f) * 0.5f), U32(ColTextSecond), rankBuf);

            // Scaled square cover
            const float covY = rMin.y + (rowH - trackCoverSz) * 0.5f;
            DrawCoverRounded(textures, dl, item.coverPath,
                ImVec2(rMin.x + 40.0f, covY),
                ImVec2(rMin.x + 40.0f + trackCoverSz, covY + trackCoverSz), 4.0f, item.trackPath);

            // Title & Artist
            const float textLeft = rMin.x + 40.0f + trackCoverSz + 14.0f;
            const float availTextW = std::max(120.0f, pageW - (40.0f + trackCoverSz + 52.0f));
            AddClippedText(dl, fBold, 14.5f, ImVec2(textLeft, rMin.y + 5.0f), availTextW, U32(ColTextPrimary), item.title.c_str());
            AddClippedText(dl, fSmall, 12.5f, ImVec2(textLeft, rMin.y + 22.0f), availTextW, U32(ColTextSecond), item.artist.c_str());

            // Proportional horizontal play-count bar (N >)
            char cntBuf[32];
            std::snprintf(cntBuf, sizeof(cntBuf), "%d", item.playCount);
            const ImVec2 cSz = fSmall->CalcTextSizeA(12.0f, 80.0f, 0.0f, cntBuf);
            const float minBarW = std::max(58.0f, cSz.x + 28.0f);
            const float maxBarW = std::max(minBarW, availTextW - 12.0f);
            const float barRatio = static_cast<float>(item.playCount) / static_cast<float>(maxPlays);
            const float barW = std::clamp(minBarW + (maxBarW - minBarW) * barRatio, minBarW, maxBarW);
            const ImVec2 bMin(textLeft, rMax.y - 22.0f);
            const ImVec2 bMax(textLeft + barW, rMax.y - 5.0f);
            const ImU32 gradL = hov ? IM_COL32(46, 114, 248, 238) : IM_COL32(37, 99, 235, 210);
            const ImU32 gradR = hov ? IM_COL32(78, 206, 255, 245) : IM_COL32(56, 189, 248, 220);
            dl->AddRectFilledMultiColor(bMin, bMax, gradL, gradR, gradR, gradL);
            dl->AddRect(bMin, bMax, hov ? IM_COL32(125, 211, 252, 110) : IM_COL32(56, 189, 248, 60), 2.0f, 0, 1.0f);
            dl->AddText(fSmall, 12.0f, ImVec2(bMin.x + 8.0f, bMin.y + 2.0f), IM_COL32(255, 255, 255, 255), cntBuf);
            DrawChevronRight(dl, ImVec2(bMin.x + 16.0f + cSz.x, bMin.y + 8.5f), 3.2f, IM_COL32(255, 255, 255, 235));

            // Right 3-dot affordance
            DrawDotsVertical(dl, ImVec2(rMax.x - 18.0f, rMin.y + rowH * 0.5f), U32(dotsHov ? ColTextPrimary : ColTextSecond));

            // Hairline divider
            dl->AddLine(ImVec2(rMin.x + 8.0f, rMax.y - 1.0f), ImVec2(rMax.x - 8.0f, rMax.y - 1.0f), IM_COL32(255, 255, 255, 14), 1.0f);

            ImGui::PopID();
            ioY += rowH;
        }
    };

    auto renderArtistTilesGrid = [&](const std::vector<RankedEntry>& chartArtists, size_t startOffset, size_t maxShow, float startX, int cols, float tileSz, float gap, float& ioY) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (startOffset >= chartArtists.size()) return;
        const int effCols = std::max(1, cols);
        const size_t showCount = std::min(chartArtists.size() - startOffset, maxShow);
        const int rows = static_cast<int>((showCount + static_cast<size_t>(effCols) - 1) / static_cast<size_t>(effCols));
        const float rounding = (tileSz < 130.0f) ? 6.0f : 8.0f;
        const float textPadX = (tileSz < 130.0f) ? 7.0f : ((tileSz < 165.0f) ? 9.0f : 11.0f);
        const float textMaxW = std::max(30.0f, tileSz - textPadX * 2.0f);
        const float titleFontSz = (tileSz < 125.0f) ? 12.0f : ((tileSz < 160.0f) ? 12.8f : 13.5f);
        const float subFontSz = (tileSz < 125.0f) ? 11.2f : ((tileSz < 160.0f) ? 11.8f : 12.2f);
        const float botPad = (tileSz < 130.0f) ? 6.0f : 8.0f;

        for (size_t k = 0; k < showCount; ++k) {
            const size_t i = startOffset + k;
            const auto& item = chartArtists[i];
            const int r = static_cast<int>(k) / effCols;
            const int c = static_cast<int>(k) % effCols;
            const float tx = startX + static_cast<float>(c) * (tileSz + gap);
            const float ty = ioY + static_cast<float>(r) * (tileSz + gap);

            ImGui::SetCursorPos(ImVec2(tx, ty));
            ImGui::PushID(static_cast<int>(20000 + i));
            const ImVec2 pMin = ImGui::GetCursorScreenPos();
            const ImVec2 pMax(pMin.x + tileSz, pMin.y + tileSz);
            if (ImGui::InvisibleButton("##LfmArtistTile", ImVec2(tileSz, tileSz)) && onOpenArtist) {
                onOpenArtist(item.artist);
            }
            const bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            const std::string onlinePhoto = artistPhotos.GetOrRequestPhotoPath(item.artist);
            ID3D11ShaderResourceView* artistTex = !onlinePhoto.empty() ? textures.GetOrRequest(onlinePhoto) : nullptr;
            if (artistTex) {
                dl->AddImageRounded(reinterpret_cast<ImTextureID>(artistTex), pMin, pMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rounding);
            } else {
                dl->AddRectFilled(pMin, pMax, IM_COL32(28, 38, 54, 255), rounding);
                const float cx = (pMin.x + pMax.x) * 0.5f;
                const float cy = (pMin.y + pMax.y) * 0.44f;
                const float headR = std::max(10.0f, tileSz * 0.145f);
                dl->AddCircleFilled(ImVec2(cx, cy - headR * 0.35f), headR, IM_COL32(84, 102, 128, 220), 28);
                dl->PushClipRect(pMin, pMax, true);
                dl->AddCircleFilled(ImVec2(cx, cy + headR * 2.55f), headR * 1.95f, IM_COL32(84, 102, 128, 220), 32);
                dl->PopClipRect();
            }

            const float gradH = std::min(tileSz * 0.58f, 76.0f);
            dl->AddRectFilledMultiColor(
                ImVec2(pMin.x, pMax.y - gradH), pMax,
                IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                IM_COL32(0, 0, 0, 228), IM_COL32(0, 0, 0, 228));
            if (hov) {
                dl->AddRect(pMin, pMax, U32(ColAccentHover), rounding, 0, 2.0f);
            }

            const std::string playsTxt = FormatPlaysRu(item.playCount);
            const float playsY = pMax.y - botPad - subFontSz;
            const float titleY = playsY - titleFontSz - 2.5f;
            AddClippedText(dl, fBold, titleFontSz, ImVec2(pMin.x + textPadX, titleY), textMaxW, IM_COL32(255, 255, 255, 255), item.title.c_str());
            AddClippedText(dl, fSmall, subFontSz, ImVec2(pMin.x + textPadX, playsY), textMaxW, IM_COL32(218, 226, 238, 240), playsTxt.c_str());
            ImGui::PopID();
        }
        ioY += static_cast<float>(rows) * tileSz + static_cast<float>(std::max(0, rows - 1)) * gap + 8.0f;
    };

    auto renderAlbumTilesGrid = [&](const std::vector<RankedEntry>& chartAlbums, size_t startOffset, size_t maxShow, float startX, int cols, float tileSz, float gap, float& ioY) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (startOffset >= chartAlbums.size()) return;
        const int effCols = std::max(1, cols);
        const size_t showCount = std::min(chartAlbums.size() - startOffset, maxShow);
        const int rows = static_cast<int>((showCount + static_cast<size_t>(effCols) - 1) / static_cast<size_t>(effCols));
        const float rounding = (tileSz < 130.0f) ? 6.0f : 8.0f;
        const float textPadX = (tileSz < 130.0f) ? 7.0f : ((tileSz < 165.0f) ? 9.0f : 11.0f);
        const float textMaxW = std::max(30.0f, tileSz - textPadX * 2.0f);
        const float titleFontSz = (tileSz < 125.0f) ? 12.0f : ((tileSz < 160.0f) ? 12.6f : 13.4f);
        const float artistFontSz = (tileSz < 125.0f) ? 11.0f : ((tileSz < 160.0f) ? 11.5f : 12.0f);
        const float playsFontSz = (tileSz < 125.0f) ? 10.6f : ((tileSz < 160.0f) ? 11.2f : 11.8f);
        const float botPad = (tileSz < 130.0f) ? 5.5f : 7.5f;
        const bool showArtistLine = (tileSz >= 112.0f);

        for (size_t k = 0; k < showCount; ++k) {
            const size_t i = startOffset + k;
            const auto& item = chartAlbums[i];
            const int r = static_cast<int>(k) / effCols;
            const int c = static_cast<int>(k) % effCols;
            const float tx = startX + static_cast<float>(c) * (tileSz + gap);
            const float ty = ioY + static_cast<float>(r) * (tileSz + gap);

            ImGui::SetCursorPos(ImVec2(tx, ty));
            ImGui::PushID(static_cast<int>(21000 + i));
            const ImVec2 pMin = ImGui::GetCursorScreenPos();
            const ImVec2 pMax(pMin.x + tileSz, pMin.y + tileSz);
            if (ImGui::InvisibleButton("##LfmAlbumTile", ImVec2(tileSz, tileSz)) && onOpenAlbum) {
                onOpenAlbum(item.album, item.artist);
            }
            const bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            DrawCoverSquareTile(textures, dl, item.coverPath, pMin, pMax, rounding, item.trackPath, nullptr, fHeader);

            const float gradH = std::min(tileSz * 0.66f, 92.0f);
            dl->AddRectFilledMultiColor(
                ImVec2(pMin.x, pMax.y - gradH), pMax,
                IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                IM_COL32(0, 0, 0, 236), IM_COL32(0, 0, 0, 236));
            if (hov) {
                dl->AddRect(pMin, pMax, U32(ColAccentHover), rounding, 0, 2.0f);
            }

            const std::string playsTxt = FormatPlaysRu(item.playCount);
            const float playsY = pMax.y - botPad - playsFontSz;
            if (showArtistLine) {
                const float artistY = playsY - artistFontSz - 2.0f;
                const float titleY = artistY - titleFontSz - 2.5f;
                AddClippedText(dl, fBold, titleFontSz, ImVec2(pMin.x + textPadX, titleY), textMaxW, IM_COL32(255, 255, 255, 255), item.title.c_str());
                AddClippedText(dl, fSmall, artistFontSz, ImVec2(pMin.x + textPadX, artistY), textMaxW, IM_COL32(226, 232, 240, 242), item.artist.c_str());
            } else {
                const float titleY = playsY - titleFontSz - 2.5f;
                AddClippedText(dl, fBold, titleFontSz, ImVec2(pMin.x + textPadX, titleY), textMaxW, IM_COL32(255, 255, 255, 255), item.title.c_str());
            }
            AddClippedText(dl, fSmall, playsFontSz, ImVec2(pMin.x + textPadX, playsY), textMaxW, IM_COL32(180, 194, 214, 235), playsTxt.c_str());
            ImGui::PopID();
        }
        ioY += static_cast<float>(rows) * tileSz + static_cast<float>(std::max(0, rows - 1)) * gap + 8.0f;
    };

    // =========================================================================
    // FULL SUBVIEW PAGES: AllArtists / AllAlbums / AllTracks (Task 6)
    // =========================================================================
    if (subView_ != SubView::Overview) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float backW = 100.0f;
        ImGui::SetCursorPos(ImVec2(padX, curY));
        const ImVec2 backMin = ImGui::GetCursorScreenPos();
        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushFont(fSmall);
        if (ImGui::Button(u8"    Назад", ImVec2(backW, 30.0f))) {
            subView_ = SubView::Overview;
            scrollResetPending_ = true;
        }
        ImGui::PopFont();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        DrawBackArrowLeft(dl, ImVec2(backMin.x + 18.0f, backMin.y + 15.0f), 5.0f, U32(ColTextSecond));

        curY += 44.0f;

        if (subView_ == SubView::YearReview) {
            if (reviewYear_ <= 0) reviewYear_ = nowTm.tm_year + 1900;
            if (lastYearReviewYear_ != reviewYear_) {
                lastYearReviewYear_ = reviewYear_;
                yearReviewPresenting_ = !TextUtil::IsYearReviewCompleted(appSettings, reviewYear_);
                yearReviewRevealedBlocks_ = 1;
                yearReviewSlideAnim_ = 0.0f;
                yearReviewHeroAnim_ = 0.0f;
                yearReviewScrollFrames_ = 0;
                yearReviewWheelCooldown_ = 0.0f;
                for (float& a : yearReviewBlockAnim_) a = 0.0f;
                if (battleYear_ != reviewYear_) {
                    battleActive_ = false;
                    battleJustWon_ = false;
                    battleHistory_.clear();
                    battleRoundTracks_.clear();
                    battleNextRound_.clear();
                    battleSemifinalLosers_.clear();
                    battleHasRunnerUp_ = false;
                    battleHasThirdPlace_ = false;
                    battleThirdPlaceMatchActive_ = false;
                    battlePairIndex_ = 0;
                    battlePreviewPath_.clear();
                    battleHoveredPath_.clear();
                    battleHoverAutoStarted_ = false;
                }
            }
            if (yearReviewExportStatusTimer_ > 0.0f) {
                yearReviewExportStatusTimer_ = std::max(0.0f, yearReviewExportStatusTimer_ - dt);
                if (yearReviewExportStatusTimer_ <= 0.0f) yearReviewExportStatus_.clear();
            }
            yearReviewSlideAnim_ = std::min(1.0f, yearReviewSlideAnim_ + dt * 3.8f);
            yearReviewHeroAnim_ = std::min(1.0f, yearReviewHeroAnim_ + dt * 1.45f);
            battlePairAnim_ = std::min(1.0f, battlePairAnim_ + dt * 4.5f);
            for (int b = 0; b < 16; ++b) {
                if (!yearReviewPresenting_ || b < yearReviewRevealedBlocks_) {
                    yearReviewBlockAnim_[b] = std::min(12.0f, yearReviewBlockAnim_[b] + dt);
                }
            }
            if (yearReviewWheelCooldown_ > 0.0f) {
                yearReviewWheelCooldown_ = std::max(0.0f, yearReviewWheelCooldown_ - dt);
            }
            auto easeOutCubic = [](float t) {
                const float inv = 1.0f - std::clamp(t, 0.0f, 1.0f);
                return 1.0f - inv * inv * inv;
            };
            const float slideEase = easeOutCubic(yearReviewSlideAnim_);
            const float heroEase = easeOutCubic(yearReviewHeroAnim_);
            const float pairEase = easeOutCubic(battlePairAnim_);
            struct CardLandingAnim {
                float alpha = 1.0f;
                float offsetY = 0.0f;
                float scale = 1.0f;
            };
            auto calcCardAnim = [&](int blockIdx, int cardIdx) -> CardLandingAnim {
                if (!yearReviewPresenting_) {
                    return CardLandingAnim{ 1.0f, 0.0f, 1.0f };
                }
                const int bi = std::clamp(blockIdx, 0, 15);
                const float delay = static_cast<float>(cardIdx) * 0.30f;
                const float t = std::clamp((yearReviewBlockAnim_[bi] - delay) / 0.35f, 0.0f, 1.0f);
                const float e = easeOutCubic(t);
                CardLandingAnim ca;
                ca.alpha = e;
                ca.offsetY = (1.0f - e) * 18.0f;
                ca.scale = 0.96f + 0.04f * e;
                return ca;
            };
            auto applyAlphaCol = [](ImU32 col, float a) -> ImU32 {
                const uint32_t oldA = (col >> IM_COL32_A_SHIFT) & 0xFFu;
                const uint32_t newA = static_cast<uint32_t>(std::clamp(static_cast<float>(oldA) * std::clamp(a, 0.0f, 1.0f), 0.0f, 255.0f));
                return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (newA << IM_COL32_A_SHIFT);
            };
            auto applyScaleRect = [](const ImVec2& p0, const ImVec2& p1, float s, ImVec2& out0, ImVec2& out1) {
                const float cx = (p0.x + p1.x) * 0.5f;
                const float cy = (p0.y + p1.y) * 0.5f;
                const float hw = (p1.x - p0.x) * 0.5f * s;
                const float hh = (p1.y - p0.y) * 0.5f * s;
                out0 = ImVec2(cx - hw, cy - hh);
                out1 = ImVec2(cx + hw, cy + hh);
            };

            // Dark Bento graphite palette (matching reference design)
            const ImU32 kBentoBg       = IM_COL32(21, 24, 30, 255);    // #15181E
            const ImU32 kBentoInner    = IM_COL32(28, 32, 40, 255);    // #1C2028
            const ImU32 kBentoInnerHov = IM_COL32(36, 42, 53, 255);    // #242A35
            const ImU32 kBentoBorder   = IM_COL32(42, 48, 60, 255);    // #2A303C
            const ImU32 kBentoTextDim  = IM_COL32(142, 152, 170, 255); // #8E98AA
            const ImU32 kBentoLabel    = IM_COL32(118, 129, 148, 255); // #768194
            const ImU32 kBentoSlateTop = IM_COL32(85, 98, 128, 255);   // #556280
            const ImU32 kBentoSlateBot = IM_COL32(62, 74, 101, 255);   // #3E4A65
            const ImU32 kGold          = IM_COL32(250, 204, 21, 255);  // #FACC15

            std::set<int> availYears;
            availYears.insert(nowTm.tm_year + 1900);
            availYears.insert(reviewYear_);
            for (const auto& ev : allEvents) {
                const std::tm tmE = ToLocalTm(ev.timestamp);
                const int yr = tmE.tm_year + 1900;
                if (yr >= 2000 && yr <= 2100) availYears.insert(yr);
            }

            // Year selector segmented pills top-right (dark Bento graphite)
            {
                const float selBtnW = 64.0f;
                const float selGap = 6.0f;
                const float totalSelW = static_cast<float>(availYears.size()) * selBtnW + std::max(0, static_cast<int>(availYears.size()) - 1) * selGap;
                const float selAvailW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
                float sx = padX + selAvailW - totalSelW;
                if (sx < padX + 120.0f) sx = padX + 120.0f;
                // Battle of the Year optional checkbox placed cleanly left of year pills
                {
                    const char* cbLbl = u8"Включить «Битву года»##YrBatToggle";
                    const float cbW = 205.0f;
                    const float cbX = std::max(padX + 108.0f, padX + selAvailW - totalSelW - cbW - 16.0f);
                    if (cbX + cbW <= padX + selAvailW - totalSelW - 4.0f) {
                        ImGui::SetCursorPos(ImVec2(cbX, curY - 41.0f));
                        ImGui::PushFont(fSmall);
                        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.094f, 0.106f, 0.133f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.141f, 0.165f, 0.208f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_CheckMark, ImVec4(0.980f, 0.800f, 0.082f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.84f, 0.88f, 0.94f, 1.0f));
                        if (ImGui::Checkbox(cbLbl, &yearBattleEnabled_)) {
                            if (!yearBattleEnabled_) {
                                battleActive_ = false;
                                if (battleHoverAutoStarted_ && onPauseAudio) onPauseAudio();
                                battleHoveredPath_.clear();
                                battleHoverAutoStarted_ = false;
                                if (yearReviewRevealedBlocks_ > 10) yearReviewRevealedBlocks_ = 10;
                            }
                        }
                        ImGui::PopStyleColor(4);
                        ImGui::PopFont();
                    }
                }
                for (int yr : availYears) {
                    const bool active = (yr == reviewYear_);
                    ImGui::SetCursorPos(ImVec2(sx, curY - 44.0f));
                    ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4(0.333f, 0.384f, 0.502f, 1.0f) : ImVec4(0.094f, 0.106f, 0.133f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(0.392f, 0.451f, 0.584f, 1.0f) : ImVec4(0.141f, 0.165f, 0.208f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Border, active ? ImVec4(0.490f, 0.560f, 0.710f, 0.85f) : ImVec4(0.165f, 0.188f, 0.235f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(0.97f, 0.98f, 1.0f, 1.0f) : ImVec4(0.68f, 0.72f, 0.79f, 1.0f));
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 14.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
                    ImGui::PushFont(fSmall);
                    const std::string yLbl = std::to_string(yr) + "##YrSel";
                    if (ImGui::Button(yLbl.c_str(), ImVec2(selBtnW, 28.0f))) {
                        reviewYear_ = yr;
                        lastYearReviewYear_ = yr;
                        yearReviewPresenting_ = !TextUtil::IsYearReviewCompleted(appSettings, yr);
                        yearReviewRevealedBlocks_ = 1;
                        yearReviewSlideAnim_ = 0.0f;
                        yearReviewHeroAnim_ = 0.0f;
                        yearReviewScrollFrames_ = 0;
                        for (float& a : yearReviewBlockAnim_) a = 0.0f;
                        battleActive_ = false;
                        battleJustWon_ = false;
                        battleHistory_.clear();
                        battleSemifinalLosers_.clear();
                        battleHasRunnerUp_ = false;
                        battleHasThirdPlace_ = false;
                        battleThirdPlaceMatchActive_ = false;
                    }
                    ImGui::PopFont();
                    ImGui::PopStyleVar(2);
                    ImGui::PopStyleColor(4);
                    sx += selBtnW + selGap;
                }
            }

            // Aggregate real Year Review statistics
            std::vector<ListenEvent> yearEvents;
            std::unordered_set<std::string> prevArtists, prevTracks, prevAlbums;
            std::unordered_set<std::string> yrArtists, yrTracks, yrAlbums;
            std::unordered_map<std::string, int> artPlays, albPlays, trkPlays, genrePlays;
            std::unordered_map<std::string, std::string> artCover, albCover, albArtistMap, trkCover, trkArtistMap, trkTitleMap, trkAlbumMap;
            std::set<int> activeDaysOfYear;
            double yrTotalSec = 0.0;
            int yrOstPlays = 0;

            for (const auto& ev : allEvents) {
                const std::tm tmE = ToLocalTm(ev.timestamp);
                const int yr = tmE.tm_year + 1900;
                const std::string artClean = ev.artist;
                const bool knownArtist = !IsUnknownArtistName(artClean);
                const std::string artLow = TextUtil::ToLowerUtf8(artClean);
                const std::string albLow = TextUtil::ToLowerUtf8(ev.album);
                const std::string albKey = artLow + "\n" + albLow;
                if (yr < reviewYear_) {
                    if (knownArtist) prevArtists.insert(artLow);
                    if (!ev.trackPath.empty()) prevTracks.insert(ev.trackPath);
                    if (!albLow.empty()) prevAlbums.insert(albKey);
                    continue;
                }
                if (yr != reviewYear_) continue;
                yearEvents.push_back(ev);
                yrTotalSec += std::max(0.0, ev.actualListenedSeconds > 0.0 ? ev.actualListenedSeconds : ev.durationSeconds);
                if (IsSoundtrackMeta(ev.genre, ev.isSoundtrack)) ++yrOstPlays;
                activeDaysOfYear.insert(tmE.tm_yday);

                std::string gName = ev.genre;
                auto pit = pathToIndex.find(ev.trackPath);
                if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                    const TrackItem& tr = allTracks[pit->second];
                    if (gName.empty()) gName = tr.genre;
                    if (!tr.coverPath.empty()) {
                        if (knownArtist && artCover[artClean].empty()) artCover[artClean] = tr.coverPath;
                        if (!albLow.empty() && albCover[albKey].empty()) albCover[albKey] = tr.coverPath;
                        trkCover[ev.trackPath] = tr.coverPath;
                    }
                    if (trkTitleMap[ev.trackPath].empty() || trkTitleMap[ev.trackPath] == u8"Без названия") {
                        trkTitleMap[ev.trackPath] = CleanTrackTitleForDisplay(tr.title, tr.filePath);
                    }
                    if (trkArtistMap[ev.trackPath].empty() && !IsUnknownArtistName(tr.artist)) {
                        trkArtistMap[ev.trackPath] = tr.artist;
                    }
                    if (trkAlbumMap[ev.trackPath].empty() && !tr.album.empty()) {
                        trkAlbumMap[ev.trackPath] = tr.album;
                    }
                }
                if (gName.empty()) {
                    gName = IsSoundtrackMeta(ev.genre, ev.isSoundtrack) ? u8"Soundtrack" : u8"Без жанра";
                }
                genrePlays[gName] += 1;

                if (knownArtist) {
                    yrArtists.insert(artLow);
                    artPlays[artClean] += 1;
                }
                if (!albLow.empty() && knownArtist) {
                    yrAlbums.insert(albKey);
                    albPlays[albKey] += 1;
                    albArtistMap[albKey] = artClean;
                }
                if (!ev.trackPath.empty()) {
                    yrTracks.insert(ev.trackPath);
                    trkPlays[ev.trackPath] += 1;
                    if (trkTitleMap[ev.trackPath].empty()) trkTitleMap[ev.trackPath] = CleanTrackTitleForDisplay(ev.title, ev.trackPath);
                    if (trkArtistMap[ev.trackPath].empty() && knownArtist) trkArtistMap[ev.trackPath] = artClean;
                    if (trkAlbumMap[ev.trackPath].empty() && !ev.album.empty()) trkAlbumMap[ev.trackPath] = ev.album;
                }
            }

            // Compute longest daily listening streak within reviewYear_
            int longestStreak = 0;
            {
                int prevDay = -999;
                int run = 0;
                for (int yd : activeDaysOfYear) {
                    if (yd == prevDay + 1) ++run;
                    else run = 1;
                    prevDay = yd;
                    if (run > longestStreak) longestStreak = run;
                }
            }

            // Sort year events chronologically for "Начало и финал года" (4 cards)
            std::vector<ListenEvent> yearChron = yearEvents;
            std::sort(yearChron.begin(), yearChron.end(), [](const ListenEvent& a, const ListenEvent& b) {
                return a.timestamp < b.timestamp;
            });
            struct YearMilestone {
                bool valid = false;
                std::string label;
                std::string title;
                std::string artist;
                std::string albumTitle;
                std::string coverPath;
                std::string filePath;
                std::string dateRu;
                bool isAlbum = false;
            };
            auto formatEvDate = [](int64_t ts) -> std::string {
                if (ts <= 0) return std::string{};
                const std::tm t = ToLocalTm(ts);
                char buf[24];
                std::snprintf(buf, sizeof(buf), "%02d.%02d.%04d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
                return buf;
            };
            auto fillMilestoneFromEvent = [&](const ListenEvent& ev, const char* lbl, bool isAlb) -> YearMilestone {
                YearMilestone m;
                m.valid = true;
                m.label = lbl;
                m.isAlbum = isAlb;
                m.filePath = ev.trackPath;
                m.dateRu = formatEvDate(ev.timestamp);
                m.artist = IsUnknownArtistName(ev.artist) ? u8"Неизвестный исполнитель" : ev.artist;
                m.albumTitle = ev.album;
                m.title = isAlb ? ev.album : CleanTrackTitleForDisplay(ev.title, ev.trackPath);
                auto pit = pathToIndex.find(ev.trackPath);
                if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                    const TrackItem& tr = allTracks[pit->second];
                    m.coverPath = tr.coverPath;
                    if (m.albumTitle.empty()) m.albumTitle = tr.album;
                    if (isAlb && m.title.empty()) m.title = tr.album;
                    if (!isAlb && (m.title.empty() || m.title == u8"Без названия")) m.title = CleanTrackTitleForDisplay(tr.title, tr.filePath);
                    if (m.artist == u8"Неизвестный исполнитель" && !IsUnknownArtistName(tr.artist)) m.artist = tr.artist;
                }
                if (isAlb && m.coverPath.empty()) {
                    const std::string ak = TextUtil::ToLowerUtf8(m.artist) + "\n" + TextUtil::ToLowerUtf8(m.albumTitle);
                    auto ait = albCover.find(ak);
                    if (ait != albCover.end()) m.coverPath = ait->second;
                }
                return m;
            };
            YearMilestone firstTrackM, lastTrackM, firstAlbumM, lastAlbumM;
            if (!yearChron.empty()) {
                firstTrackM = fillMilestoneFromEvent(yearChron.front(), u8"ПЕРВЫЙ ТРЕК ГОДА", false);
                lastTrackM  = fillMilestoneFromEvent(yearChron.back(),  u8"ПОСЛЕДНИЙ ТРЕК ГОДА", false);
                for (const auto& ev : yearChron) {
                    if (!ev.album.empty()) { firstAlbumM = fillMilestoneFromEvent(ev, u8"ПЕРВЫЙ АЛЬБОМ ГОДА", true); break; }
                }
                for (auto it = yearChron.rbegin(); it != yearChron.rend(); ++it) {
                    if (!it->album.empty()) { lastAlbumM = fillMilestoneFromEvent(*it, u8"ПОСЛЕДНИЙ АЛЬБОМ ГОДА", true); break; }
                }
            }

            std::vector<RankedEntry> topArt, topAlb, topTrk;
            for (const auto& kv : artPlays) {
                if (IsUnknownArtistName(kv.first)) continue;
                RankedEntry e;
                e.title = kv.first;
                e.artist = kv.first;
                e.coverPath = artCover[kv.first];
                e.playCount = kv.second;
                topArt.push_back(std::move(e));
            }
            std::sort(topArt.begin(), topArt.end(), [](const auto& a, const auto& b) { return a.playCount > b.playCount; });

            for (const auto& kv : albPlays) {
                const size_t sep = kv.first.find('\n');
                const std::string albLow = (sep != std::string::npos) ? kv.first.substr(sep + 1) : kv.first;
                RankedEntry e;
                e.key = kv.first;
                e.title = albLow;
                e.artist = albArtistMap[kv.first];
                for (const auto& a : allAlbums) {
                    if (a.artistLower + "\n" + a.titleLower == kv.first) {
                        e.title = a.title;
                        e.artist = a.artist;
                        e.coverPath = a.coverPath;
                        break;
                    }
                }
                if (e.coverPath.empty()) e.coverPath = albCover[kv.first];
                e.playCount = kv.second;
                topAlb.push_back(std::move(e));
            }
            std::sort(topAlb.begin(), topAlb.end(), [](const auto& a, const auto& b) { return a.playCount > b.playCount; });

            for (const auto& kv : trkPlays) {
                RankedEntry e;
                e.trackPath = kv.first;
                e.title = trkTitleMap[kv.first];
                e.artist = trkArtistMap[kv.first];
                e.album = trkAlbumMap[kv.first];
                e.coverPath = trkCover[kv.first];
                e.playCount = kv.second;
                topTrk.push_back(std::move(e));
            }
            std::sort(topTrk.begin(), topTrk.end(), [](const auto& a, const auto& b) { return a.playCount > b.playCount; });

            // Top-rated tracks & albums of reviewYear_ (sorted 10 down)
            std::unordered_map<std::string, int> trackRatedInYear;
            for (const auto& rc : ratingHistoryAll) {
                if (rc.newRating >= 1 && rc.newRating <= 10) {
                    const std::tm tmR = ToLocalTm(rc.timestamp);
                    if (tmR.tm_year + 1900 == reviewYear_) {
                        trackRatedInYear[TextUtil::NormalizePathForCompare(rc.trackPath)] = rc.newRating;
                    }
                }
            }
            std::vector<RankedEntry> topRatedTracks;
            {
                const bool useYearFilter = !trackRatedInYear.empty();
                for (const auto& t : allTracks) {
                    int r = t.rating;
                    if (useYearFilter) {
                        auto rit = trackRatedInYear.find(TextUtil::NormalizePathForCompare(t.filePath));
                        if (rit == trackRatedInYear.end()) continue;
                        r = rit->second;
                    }
                    if (r < 1 || r > 10) continue;
                    RankedEntry e;
                    e.key = t.filePath;
                    e.trackPath = t.filePath;
                    e.title = CleanTrackTitleForDisplay(t.title, t.filePath);
                    e.artist = IsUnknownArtistName(t.artist) ? u8"Неизвестный исполнитель" : t.artist;
                    e.album = t.album;
                    e.coverPath = t.coverPath;
                    e.rating = r;
                    auto pitY = trkPlays.find(t.filePath);
                    e.playCount = (pitY != trkPlays.end()) ? pitY->second : 0;
                    topRatedTracks.push_back(std::move(e));
                }
                if (topRatedTracks.empty() && useYearFilter) {
                    for (const auto& t : allTracks) {
                        if (t.rating < 1 || t.rating > 10) continue;
                        RankedEntry e;
                        e.key = t.filePath;
                        e.trackPath = t.filePath;
                        e.title = CleanTrackTitleForDisplay(t.title, t.filePath);
                        e.artist = IsUnknownArtistName(t.artist) ? u8"Неизвестный исполнитель" : t.artist;
                        e.album = t.album;
                        e.coverPath = t.coverPath;
                        e.rating = t.rating;
                        auto pitY = trkPlays.find(t.filePath);
                        e.playCount = (pitY != trkPlays.end()) ? pitY->second : 0;
                        topRatedTracks.push_back(std::move(e));
                    }
                }
                std::sort(topRatedTracks.begin(), topRatedTracks.end(), [](const RankedEntry& a, const RankedEntry& b) {
                    if (a.rating != b.rating) return a.rating > b.rating;
                    if (a.playCount != b.playCount) return a.playCount > b.playCount;
                    return a.title < b.title;
                });
            }

            struct RatedAlbumRow {
                std::string albumKey;
                std::string title;
                std::string artist;
                std::string coverPath;
                double rating = 0.0;
                int playCount = 0;
                bool playedInYear = false;
            };
            std::vector<RatedAlbumRow> topRatedAlbumsAll;
            for (const auto& a : allAlbums) {
                const std::string key = a.artistLower + "\n" + a.titleLower;
                double score = 0.0;
                auto itM = albumRatings.find(key);
                if (itM != albumRatings.end() && itM->second >= 1 && itM->second <= 10) {
                    score = static_cast<double>(itM->second);
                } else {
                    score = library.ComputeAlbumAutoRating(a.artistLower, a.titleLower);
                }
                if (score < 1.0 || score > 10.0) continue;
                RatedAlbumRow r;
                r.albumKey = key;
                r.title = a.title;
                r.artist = IsUnknownArtistName(a.artist) ? u8"Неизвестный исполнитель" : a.artist;
                r.coverPath = a.coverPath;
                r.rating = score;
                auto apIt = albPlays.find(key);
                if (apIt != albPlays.end()) {
                    r.playCount = apIt->second;
                    r.playedInYear = true;
                }
                topRatedAlbumsAll.push_back(std::move(r));
            }
            std::sort(topRatedAlbumsAll.begin(), topRatedAlbumsAll.end(), [](const RatedAlbumRow& a, const RatedAlbumRow& b) {
                if (std::abs(a.rating - b.rating) > 0.01) return a.rating > b.rating;
                if (a.playedInYear != b.playedInYear) return a.playedInYear > b.playedInYear;
                if (a.playCount != b.playCount) return a.playCount > b.playCount;
                return a.title < b.title;
            });
            std::vector<RankedEntry> topRatedAlbums;
            topRatedAlbums.reserve(topRatedAlbumsAll.size());
            for (const auto& ra : topRatedAlbumsAll) {
                RankedEntry e;
                e.key = ra.albumKey;
                e.title = ra.title;
                e.artist = ra.artist;
                e.coverPath = ra.coverPath;
                e.playCount = ra.playCount;
                e.rating = static_cast<int>(std::round(ra.rating * 10.0)); // scaled x10 for decimal display
                topRatedAlbums.push_back(std::move(e));
            }

            // Top-5 Genres sorted descending
            std::vector<std::pair<std::string, int>> topGenres;
            topGenres.reserve(genrePlays.size());
            for (const auto& kv : genrePlays) topGenres.emplace_back(kv.first, kv.second);
            std::sort(topGenres.begin(), topGenres.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            const int totalGenrePlays = std::max(1, static_cast<int>(yearEvents.size()));

            int newArtists = 0, newTracks = 0, newAlbums = 0;
            for (const auto& a : yrArtists) if (!prevArtists.count(a)) ++newArtists;
            for (const auto& t : yrTracks) if (!prevTracks.count(t)) ++newTracks;
            for (const auto& al : yrAlbums) if (!prevAlbums.count(al)) ++newAlbums;
            const int discoveryArtPct = yrArtists.empty() ? 0 : static_cast<int>(std::round(100.0 * static_cast<double>(newArtists) / static_cast<double>(yrArtists.size())));
            const int discoveryTrkPct = yrTracks.empty() ? 0 : static_cast<int>(std::round(100.0 * static_cast<double>(newTracks) / static_cast<double>(yrTracks.size())));
            const int discoveryAlbPct = yrAlbums.empty() ? 0 : static_cast<int>(std::round(100.0 * static_cast<double>(newAlbums) / static_cast<double>(yrAlbums.size())));

            std::vector<CompletedDiscographyInfo> yrDiscos;
            std::vector<CompletedDiscographyInfo> yrOsts;
            for (const auto& d : completedDiscographiesList) {
                if (!d.completed) continue;
                if (d.isSoundtrack) yrOsts.push_back(d);
                else yrDiscos.push_back(d);
            }
            const int discoPct = completedDiscographiesList.empty()
                ? 0
                : static_cast<int>(std::round(100.0 * static_cast<double>(yrDiscos.size() + yrOsts.size()) / static_cast<double>(completedDiscographiesList.size())));

            const RatingSummary yrRatings = computeRatingSummary(reviewYear_);
            const std::string clockStr = FormatDaysHoursMinsClock(yrTotalSec);

            ImDrawList* ydl = ImGui::GetWindowDrawList();
            const float cw = std::max(380.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
            const ImVec2 winOrig = ImGui::GetWindowPos();
            auto winToScr = [&](float x, float y) { return ImVec2(winOrig.x + x, winOrig.y + y - ImGui::GetScrollY()); };

            // Helper: draw smooth circular ring progress indicator
            auto drawCircularRing = [&](ImVec2 center, float radius, float thickness, float pct01, ImU32 arcCol, const char* centerText, const char* subLabel, const char* extraLine, float alpha = 1.0f) {
                if (alpha <= 0.01f) return;
                constexpr float kPi = 3.14159265358979f;
                const float startA = -kPi * 0.5f;
                const float clamped = std::clamp(pct01 * std::clamp(alpha, 0.0f, 1.0f) * (yearReviewPresenting_ ? 1.0f : heroEase), 0.0f, 1.0f);
                ydl->AddCircle(center, radius, applyAlphaCol(IM_COL32(42, 48, 60, 220), alpha), 48, thickness);
                if (clamped > 0.005f) {
                    const float endA = startA + clamped * kPi * 2.0f;
                    const ImU32 ac = applyAlphaCol(arcCol, alpha);
                    ydl->PathClear();
                    ydl->PathArcTo(center, radius, startA, endA, 48);
                    ydl->PathStroke(ac, ImDrawFlags_None, thickness);
                    // Rounded end caps
                    const ImVec2 cap0(center.x + std::cos(startA) * radius, center.y + std::sin(startA) * radius);
                    const ImVec2 cap1(center.x + std::cos(endA) * radius, center.y + std::sin(endA) * radius);
                    ydl->AddCircleFilled(cap0, thickness * 0.5f, ac, 12);
                    ydl->AddCircleFilled(cap1, thickness * 0.5f, ac, 12);
                }
                const ImVec2 ctSz = fBold->CalcTextSizeA(17.0f, radius * 2.0f, 0.0f, centerText);
                ydl->AddText(fBold, 17.0f, ImVec2(center.x - ctSz.x * 0.5f, center.y - ctSz.y * 0.5f), applyAlphaCol(IM_COL32(246, 248, 252, 255), alpha), centerText);
                if (subLabel && subLabel[0]) {
                    const float maxLw = radius * 2.45f;
                    const ImVec2 slSz = fSmall->CalcTextSizeA(12.0f, maxLw, 0.0f, subLabel);
                    AddClippedText(ydl, fSmall, 12.0f, ImVec2(center.x - std::min(slSz.x, maxLw) * 0.5f, center.y + radius + 12.0f), maxLw, applyAlphaCol(IM_COL32(215, 222, 232, 255), alpha), subLabel);
                }
                if (extraLine && extraLine[0]) {
                    const float maxLw = radius * 2.6f;
                    const ImVec2 elSz = fSmall->CalcTextSizeA(10.5f, maxLw, 0.0f, extraLine);
                    AddClippedText(ydl, fSmall, 10.5f, ImVec2(center.x - std::min(elSz.x, maxLw) * 0.5f, center.y + radius + 30.0f), maxLw, applyAlphaCol(kBentoLabel, alpha), extraLine);
                }
            };

            // Helper: draw blurred full-bleed cover inside rounded clip rect (144 FPS async TextureCache)
            auto drawBlurredBackdrop = [&](const std::string& coverPath, ImVec2 p0, ImVec2 p1, ImU32 scrimCol, float rounding) {
                ydl->PushClipRect(p0, p1, true);
                ID3D11ShaderResourceView* blurSrv = coverPath.empty() ? nullptr : textures.GetBlurredTexture(coverPath);
                if (blurSrv) {
                    if (ID3D11SamplerState* samp = textures.GetLinearSampler()) {
                        ydl->AddCallback(StatsApplyLinearSampler, samp);
                        ydl->AddImageRounded(ToImTex(blurSrv), p0, p1, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 235), rounding);
                        ydl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
                    } else {
                        ydl->AddImageRounded(ToImTex(blurSrv), p0, p1, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 235), rounding);
                    }
                    ydl->AddRectFilled(p0, p1, scrimCol, rounding);
                } else {
                    ydl->AddRectFilledMultiColor(p0, p1,
                        IM_COL32(26, 31, 42, 255), IM_COL32(20, 24, 34, 255),
                        IM_COL32(14, 17, 24, 255), IM_COL32(18, 22, 30, 255));
                }
                ydl->PopClipRect();
            };

            // Helper: draw crisp vector flame icon for Streak card
            auto drawFlameIcon = [&](ImVec2 c, float r, ImU32 col) {
                ydl->AddCircleFilled(ImVec2(c.x, c.y + r * 0.22f), r * 0.56f, col, 20);
                ydl->AddTriangleFilled(ImVec2(c.x - r * 0.54f, c.y + r * 0.14f), ImVec2(c.x + r * 0.54f, c.y + r * 0.14f), ImVec2(c.x + r * 0.04f, c.y - r * 0.92f), col);
                ydl->AddTriangleFilled(ImVec2(c.x - r * 0.15f, c.y + r * 0.02f), ImVec2(c.x + r * 0.50f, c.y + r * 0.10f), ImVec2(c.x + r * 0.42f, c.y - r * 0.52f), col);
                ydl->AddCircleFilled(ImVec2(c.x, c.y + r * 0.30f), r * 0.24f, kBentoBg, 14);
            };

            // Helper: draw yellow lightning bolt for VS badge
            auto drawLightningBolt = [&](ImVec2 c, float h, ImU32 col) {
                const float w = h * 0.48f;
                ydl->AddTriangleFilled(
                    ImVec2(c.x + w * 0.12f, c.y - h * 0.50f),
                    ImVec2(c.x - w * 0.48f, c.y + h * 0.06f),
                    ImVec2(c.x + w * 0.10f, c.y + h * 0.06f), col);
                ydl->AddTriangleFilled(
                    ImVec2(c.x - w * 0.10f, c.y - h * 0.06f),
                    ImVec2(c.x + w * 0.48f, c.y - h * 0.06f),
                    ImVec2(c.x - w * 0.14f, c.y + h * 0.50f), col);
            };

            // Block 1: Dark Bento Hero Card (muted slate-blue #556280) + 3 Highlight Bento Cards
            auto drawHeroBlock = [&](bool /*showReplayBtn*/) {
                const CardLandingAnim heroA = calcCardAnim(0, 0);
                const float animOff = heroA.offsetY;
                const float heroH = 216.0f;
                const ImVec2 baseP0 = winToScr(padX, curY + animOff);
                const ImVec2 baseP1(baseP0.x + cw, baseP0.y + heroH);
                ImVec2 p0, p1;
                applyScaleRect(baseP0, baseP1, heroA.scale, p0, p1);

                if (heroA.alpha > 0.01f) {
                    ydl->AddRectFilledMultiColor(p0, p1,
                        applyAlphaCol(kBentoSlateTop, heroA.alpha), applyAlphaCol(IM_COL32(74, 86, 114, 255), heroA.alpha),
                        applyAlphaCol(kBentoSlateBot, heroA.alpha), applyAlphaCol(IM_COL32(55, 65, 90, 255), heroA.alpha));
                    ydl->AddRect(p0, p1, applyAlphaCol(IM_COL32(118, 134, 170, 95), heroA.alpha), 16.0f, 0, 1.0f);

                    const std::string overline = u8"ВСЕГО ПРОСЛУШАНО  |  ИТОГИ " + std::to_string(reviewYear_) + u8" ГОДА";
                    ydl->AddText(fSmall, 11.5f, ImVec2(p0.x + 28.0f, p0.y + 22.0f), applyAlphaCol(IM_COL32(218, 226, 244, 220), heroA.alpha), overline.c_str());

                    const double animMins = std::round((yrTotalSec / 60.0) * (yearReviewPresenting_ ? heroA.alpha : heroEase));
                    char minsBuf[48];
                    std::snprintf(minsBuf, sizeof(minsBuf), "%.0f", animMins);
                    ydl->AddText(fStat, 54.0f, ImVec2(p0.x + 28.0f, p0.y + 52.0f), applyAlphaCol(IM_COL32(255, 255, 255, 255), heroA.alpha), minsBuf);
                    const float mw = fStat->CalcTextSizeA(54.0f, 400.0f, 0.0f, minsBuf).x;
                    ydl->AddText(fBold, 16.0f, ImVec2(p0.x + 36.0f + mw, p0.y + 84.0f), applyAlphaCol(IM_COL32(226, 232, 245, 230), heroA.alpha), u8"МИН");

                    // Right side DD : HH : MM clock readout
                    const ImVec2 clkSz = fStat->CalcTextSizeA(32.0f, 340.0f, 0.0f, clockStr.c_str());
                    const float clkX = p1.x - 28.0f - clkSz.x;
                    if (clkX > p0.x + 260.0f) {
                        const char* clkLbl = u8"ДД : ЧЧ : ММ С МУЗЫКОЙ";
                        const ImVec2 clSz = fSmall->CalcTextSizeA(10.5f, 260.0f, 0.0f, clkLbl);
                        ydl->AddText(fSmall, 10.5f, ImVec2(p1.x - 28.0f - clSz.x, p0.y + 56.0f), applyAlphaCol(IM_COL32(218, 226, 244, 195), heroA.alpha), clkLbl);
                        ydl->AddText(fStat, 32.0f, ImVec2(clkX, p0.y + 76.0f), applyAlphaCol(IM_COL32(255, 255, 255, 245), heroA.alpha), clockStr.c_str());
                    }

                    // Bottom 3 crisp uppercase metric columns
                    const float divY = p1.y - 68.0f;
                    ydl->AddLine(ImVec2(p0.x + 28.0f, divY), ImVec2(p1.x - 28.0f, divY), applyAlphaCol(IM_COL32(255, 255, 255, 36), heroA.alpha), 1.0f);
                    const float mColW = (cw - 56.0f) / 3.0f;
                    const double metricFactor = yearReviewPresenting_ ? heroA.alpha : heroEase;
                    const struct { int val; const char* lbl; } kHeroStats[3] = {
                        { static_cast<int>(std::round(static_cast<double>(yearEvents.size()) * metricFactor)), u8"ПРОСЛУШИВАНИЙ" },
                        { static_cast<int>(std::round(static_cast<double>(yrArtists.size()) * metricFactor)),  u8"ИСПОЛНИТЕЛЕЙ" },
                        { static_cast<int>(std::round(static_cast<double>(yrAlbums.size()) * metricFactor)),   u8"АЛЬБОМОВ" }
                    };
                    for (int i = 0; i < 3; ++i) {
                        const float mx = p0.x + 28.0f + i * mColW;
                        const std::string vs = std::to_string(kHeroStats[i].val);
                        ydl->AddText(fBold, 22.0f, ImVec2(mx, divY + 12.0f), applyAlphaCol(IM_COL32(255, 255, 255, 255), heroA.alpha), vs.c_str());
                        ydl->AddText(fSmall, 10.0f, ImVec2(mx, divY + 38.0f), applyAlphaCol(IM_COL32(218, 226, 244, 210), heroA.alpha), kHeroStats[i].lbl);
                    }
                }
                curY += heroH + 14.0f;

                // Row 2: 3 Bento Highlight Cards (Streak | Top Artist | Top Track)
                const float g3 = 14.0f;
                const float w3 = (cw - g3 * 2.0f) / 3.0f;
                const float h3 = 142.0f;
                // Card 1: Streak
                {
                    const CardLandingAnim ca1 = calcCardAnim(0, 1);
                    if (ca1.alpha > 0.01f) {
                        const ImVec2 raw0 = winToScr(padX, curY + ca1.offsetY);
                        ImVec2 b0, b1;
                        applyScaleRect(raw0, ImVec2(raw0.x + w3, raw0.y + h3), ca1.scale, b0, b1);
                        ydl->AddRectFilled(b0, b1, applyAlphaCol(kBentoBg, ca1.alpha), 14.0f);
                        ydl->AddRect(b0, b1, applyAlphaCol(kBentoBorder, ca1.alpha), 14.0f, 0, 1.0f);
                        drawFlameIcon(ImVec2(b0.x + 30.0f, b0.y + 32.0f), 11.0f, applyAlphaCol(IM_COL32(244, 180, 212, 255), ca1.alpha));
                        char stBuf[24];
                        std::snprintf(stBuf, sizeof(stBuf), "%d", static_cast<int>(std::round(longestStreak * (yearReviewPresenting_ ? ca1.alpha : heroEase))));
                        ydl->AddText(fStat, 38.0f, ImVec2(b0.x + 22.0f, b0.y + 62.0f), applyAlphaCol(IM_COL32(255, 255, 255, 255), ca1.alpha), stBuf);
                        const float stW = fStat->CalcTextSizeA(38.0f, 160.0f, 0.0f, stBuf).x;
                        ydl->AddText(fSmall, 13.0f, ImVec2(b0.x + 28.0f + stW, b0.y + 82.0f), applyAlphaCol(kBentoTextDim, ca1.alpha), u8"дн.");
                        ydl->AddText(fSmall, 10.5f, ImVec2(b0.x + 22.0f, b0.y + 110.0f), applyAlphaCol(kBentoLabel, ca1.alpha), u8"ДНЕЙ ПОДРЯД");
                    }
                }

                // Card 2: Top Artist
                {
                    const CardLandingAnim ca2 = calcCardAnim(0, 2);
                    if (ca2.alpha > 0.01f) {
                        const ImVec2 rawA0 = winToScr(padX + w3 + g3, curY + ca2.offsetY);
                        ImVec2 a0, a1;
                        applyScaleRect(rawA0, ImVec2(rawA0.x + w3, rawA0.y + h3), ca2.scale, a0, a1);
                        ImGui::SetCursorPos(ImVec2(padX + w3 + g3, curY + ca2.offsetY));
                        const bool artClicked = ImGui::InvisibleButton("##YrBentoTopArt", ImVec2(w3, h3));
                        const bool artHov = ImGui::IsItemHovered() && !topArt.empty();
                        if (artHov && onOpenArtist) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        if (artClicked && !topArt.empty() && onOpenArtist) onOpenArtist(topArt.front().artist);
                        ydl->AddRectFilled(a0, a1, applyAlphaCol(artHov ? kBentoInner : kBentoBg, ca2.alpha), 14.0f);
                        ydl->AddRect(a0, a1, applyAlphaCol(artHov ? IM_COL32(85, 98, 128, 180) : kBentoBorder, ca2.alpha), 14.0f, 0, 1.0f);
                        if (!topArt.empty()) {
                            std::string op = artistPhotos.GetOrRequestPhotoPath(topArt.front().artist);
                            DrawCoverRounded(textures, ydl, op.empty() ? topArt.front().coverPath : op, ImVec2(a0.x + 20.0f, a0.y + 20.0f), ImVec2(a0.x + 68.0f, a0.y + 68.0f), 10.0f, {}, ca2.alpha);
                            ydl->AddText(fSmall, 10.0f, ImVec2(a0.x + 20.0f, a0.y + 80.0f), applyAlphaCol(kBentoLabel, ca2.alpha), u8"ТОП-ИСПОЛНИТЕЛЬ");
                            AddClippedText(ydl, fBold, 16.0f, ImVec2(a0.x + 20.0f, a0.y + 96.0f), w3 - 40.0f, applyAlphaCol(IM_COL32(255, 255, 255, 255), ca2.alpha), topArt.front().artist.c_str());
                            const std::string pc = std::to_string(topArt.front().playCount) + u8" просл.";
                            ydl->AddText(fSmall, 11.5f, ImVec2(a0.x + 20.0f, a0.y + 118.0f), applyAlphaCol(kBentoTextDim, ca2.alpha), pc.c_str());
                        } else {
                            ydl->AddText(fSmall, 10.0f, ImVec2(a0.x + 20.0f, a0.y + 60.0f), applyAlphaCol(kBentoLabel, ca2.alpha), u8"ТОП-ИСПОЛНИТЕЛЬ");
                            ydl->AddText(fBody, 13.0f, ImVec2(a0.x + 20.0f, a0.y + 80.0f), applyAlphaCol(kBentoTextDim, ca2.alpha), u8"Нет данных");
                        }
                    }
                }

                // Card 3: Top Track
                {
                    const CardLandingAnim ca3 = calcCardAnim(0, 3);
                    if (ca3.alpha > 0.01f) {
                        const ImVec2 rawT0 = winToScr(padX + (w3 + g3) * 2.0f, curY + ca3.offsetY);
                        ImVec2 t0, t1;
                        applyScaleRect(rawT0, ImVec2(rawT0.x + w3, rawT0.y + h3), ca3.scale, t0, t1);
                        ImGui::SetCursorPos(ImVec2(padX + (w3 + g3) * 2.0f, curY + ca3.offsetY));
                        const bool trkClicked = ImGui::InvisibleButton("##YrBentoTopTrk", ImVec2(w3, h3));
                        const bool trkHov = ImGui::IsItemHovered() && !topTrk.empty();
                        if (trkHov && onPlayTrack) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        if (trkClicked && !topTrk.empty() && onPlayTrack && !topTrk.front().trackPath.empty()) onPlayTrack(topTrk.front().trackPath);
                        ydl->AddRectFilled(t0, t1, applyAlphaCol(trkHov ? kBentoInner : kBentoBg, ca3.alpha), 14.0f);
                        ydl->AddRect(t0, t1, applyAlphaCol(trkHov ? IM_COL32(85, 98, 128, 180) : kBentoBorder, ca3.alpha), 14.0f, 0, 1.0f);
                        if (!topTrk.empty()) {
                            DrawCoverRounded(textures, ydl, topTrk.front().coverPath, ImVec2(t0.x + 20.0f, t0.y + 20.0f), ImVec2(t0.x + 68.0f, t0.y + 68.0f), 10.0f, topTrk.front().trackPath, ca3.alpha);
                            ydl->AddText(fSmall, 10.0f, ImVec2(t0.x + 20.0f, t0.y + 80.0f), applyAlphaCol(kBentoLabel, ca3.alpha), u8"ТОП-ТРЕК");
                            AddClippedText(ydl, fBold, 16.0f, ImVec2(t0.x + 20.0f, t0.y + 96.0f), w3 - 40.0f, applyAlphaCol(IM_COL32(255, 255, 255, 255), ca3.alpha), topTrk.front().title.c_str());
                            const std::string sub = topTrk.front().artist.empty()
                                ? (std::to_string(topTrk.front().playCount) + u8" просл.")
                                : (topTrk.front().artist + "  |  " + std::to_string(topTrk.front().playCount) + u8" просл.");
                            AddClippedText(ydl, fSmall, 11.5f, ImVec2(t0.x + 20.0f, t0.y + 118.0f), w3 - 40.0f, applyAlphaCol(kBentoTextDim, ca3.alpha), sub.c_str());
                        } else {
                            ydl->AddText(fSmall, 10.0f, ImVec2(t0.x + 20.0f, t0.y + 60.0f), applyAlphaCol(kBentoLabel, ca3.alpha), u8"ТОП-ТРЕК");
                            ydl->AddText(fBody, 13.0f, ImVec2(t0.x + 20.0f, t0.y + 80.0f), applyAlphaCol(kBentoTextDim, ca3.alpha), u8"Нет данных");
                        }
                    }
                }
                curY += h3 + 16.0f;
            };

            // Block 2: «Жанры и открытия» — Top-5 Genre Rings + 3 Discovery Rings (Bento ref #3)
            auto drawGenresAndDiscoveriesBlock = [&]() {
                const CardLandingAnim gCardA = calcCardAnim(2, 0);
                const float gCardH = 216.0f;
                const ImVec2 g0 = winToScr(padX, curY + gCardA.offsetY);
                const ImVec2 g1(g0.x + cw, g0.y + gCardH);
                if (gCardA.alpha > 0.01f) {
                    ydl->AddRectFilled(g0, g1, applyAlphaCol(kBentoBg, gCardA.alpha), 16.0f);
                    ydl->AddRect(g0, g1, applyAlphaCol(kBentoBorder, gCardA.alpha), 16.0f, 0, 1.0f);
                    ydl->AddText(fHeader, 19.0f, ImVec2(g0.x + 24.0f, g0.y + 18.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), gCardA.alpha), u8"Жанры");
                    ydl->AddText(fSmall, 10.5f, ImVec2(g0.x + 24.0f, g0.y + 44.0f), applyAlphaCol(kBentoLabel, gCardA.alpha), u8"ТОП-5 ПО ДОЛЕ ПРОСЛУШИВАНИЙ ЗА ГОД");
                }

                static const ImU32 kGenreCols[5] = {
                    IM_COL32(168, 192, 255, 255), // soft periwinkle
                    IM_COL32(244, 180, 212, 255), // soft rose
                    IM_COL32(203, 213, 225, 255), // cool silver
                    IM_COL32(125, 211, 252, 255), // sky
                    IM_COL32(134, 239, 172, 255)  // mint
                };
                const size_t gCnt = std::min<size_t>(5, topGenres.size());
                const float ringRadius = 38.0f;
                const float slotW = (cw - 48.0f) / 5.0f;
                if (gCnt == 0) {
                    if (gCardA.alpha > 0.01f) {
                        ydl->AddText(fBody, 13.5f, ImVec2(g0.x + 24.0f, g0.y + 112.0f), applyAlphaCol(kBentoTextDim, gCardA.alpha), u8"Недостаточно данных по жанрам за выбранный год.");
                    }
                } else {
                    for (size_t i = 0; i < 5; ++i) {
                        const CardLandingAnim ra = calcCardAnim(2, static_cast<int>(i + 1));
                        if (ra.alpha <= 0.01f) continue;
                        const ImVec2 cc(g0.x + 24.0f + slotW * (static_cast<float>(i) + 0.5f), g0.y + 116.0f + ra.offsetY * 0.6f);
                        if (i < gCnt) {
                            const int pct = static_cast<int>(std::round(100.0 * static_cast<double>(topGenres[i].second) / static_cast<double>(totalGenrePlays)));
                            char pctBuf[16];
                            std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::round(pct * (yearReviewPresenting_ ? ra.alpha : heroEase))));
                            char cntBuf[32];
                            std::snprintf(cntBuf, sizeof(cntBuf), u8"%d просл.", topGenres[i].second);
                            drawCircularRing(cc, ringRadius, 6.5f, static_cast<float>(pct) / 100.0f, kGenreCols[i], pctBuf, topGenres[i].first.c_str(), cntBuf, ra.alpha);
                        } else {
                            drawCircularRing(cc, ringRadius, 6.5f, 0.0f, kGenreCols[i], "0%", "-", "", ra.alpha);
                        }
                    }
                }
                curY += gCardH + 14.0f;

                // Discoveries Bento Card with 3 circular rings
                const CardLandingAnim dCardA = calcCardAnim(2, 6);
                const float dH = 204.0f;
                const ImVec2 d0 = winToScr(padX, curY + dCardA.offsetY);
                const ImVec2 d1(d0.x + cw, d0.y + dH);
                if (dCardA.alpha > 0.01f) {
                    ydl->AddRectFilled(d0, d1, applyAlphaCol(kBentoBg, dCardA.alpha), 16.0f);
                    ydl->AddRect(d0, d1, applyAlphaCol(kBentoBorder, dCardA.alpha), 16.0f, 0, 1.0f);
                    ydl->AddText(fHeader, 19.0f, ImVec2(d0.x + 24.0f, d0.y + 18.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), dCardA.alpha), u8"Новые открытия года");
                    ydl->AddText(fSmall, 10.5f, ImVec2(d0.x + 24.0f, d0.y + 44.0f), applyAlphaCol(kBentoLabel, dCardA.alpha), u8"ЧТО ВЫ УСЛЫШАЛИ ВПЕРВЫЕ В ЭТОМ ГОДУ");
                }

                const struct { int pct; int num; size_t total; const char* lbl; ImU32 col; } kDisc[3] = {
                    { discoveryArtPct, newArtists, yrArtists.size(), u8"Новых исполнителей", IM_COL32(74, 222, 128, 255) },
                    { discoveryTrkPct, newTracks,  yrTracks.size(),  u8"Новых треков",       IM_COL32(125, 211, 252, 255) },
                    { discoveryAlbPct, newAlbums,  yrAlbums.size(),  u8"Новых альбомов",     IM_COL32(244, 180, 212, 255) }
                };
                const float dSlot = (cw - 48.0f) / 3.0f;
                for (int i = 0; i < 3; ++i) {
                    const CardLandingAnim ra = calcCardAnim(2, 7 + i);
                    if (ra.alpha <= 0.01f) continue;
                    const ImVec2 cc(d0.x + 24.0f + dSlot * (static_cast<float>(i) + 0.5f), d0.y + 112.0f + ra.offsetY * 0.6f);
                    char pb[16], ex[48];
                    std::snprintf(pb, sizeof(pb), "%d%%", static_cast<int>(std::round(kDisc[i].pct * (yearReviewPresenting_ ? ra.alpha : heroEase))));
                    std::snprintf(ex, sizeof(ex), u8"%d из %zu", kDisc[i].num, kDisc[i].total);
                    drawCircularRing(cc, 35.0f, 6.5f, static_cast<float>(kDisc[i].pct) / 100.0f, kDisc[i].col, pb, kDisc[i].lbl, ex, ra.alpha);
                }
                curY += dH + 16.0f;
            };

            // Block 3: «Начало и финал года» (4 Bento cards: first/last track & first/last album)
            auto drawStartEndOfYearBlock = [&]() {
                const float cardH = 264.0f;
                const CardLandingAnim seCardA = calcCardAnim(1, 0);
                const ImVec2 p0 = winToScr(padX, curY + seCardA.offsetY);
                const ImVec2 p1(p0.x + cw, p0.y + cardH);
                if (seCardA.alpha > 0.01f) {
                    ydl->AddRectFilled(p0, p1, applyAlphaCol(kBentoBg, seCardA.alpha), 16.0f);
                    ydl->AddRect(p0, p1, applyAlphaCol(kBentoBorder, seCardA.alpha), 16.0f, 0, 1.0f);
                    ydl->AddText(fHeader, 19.0f, ImVec2(p0.x + 24.0f, p0.y + 18.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), seCardA.alpha), u8"Начало и финал года");
                    ydl->AddText(fSmall, 10.5f, ImVec2(p0.x + 24.0f, p0.y + 44.0f), applyAlphaCol(kBentoLabel, seCardA.alpha), u8"С ЧЕГО НАЧАЛСЯ И ЧЕМ ЗАВЕРШИЛСЯ ВАШ МУЗЫКАЛЬНЫЙ ГОД");
                }

                const YearMilestone ms[4] = { firstTrackM, lastTrackM, firstAlbumM, lastAlbumM };
                const char* fallbackLbl[4] = { u8"ПЕРВЫЙ ТРЕК ГОДА", u8"ПОСЛЕДНИЙ ТРЕК ГОДА", u8"ПЕРВЫЙ АЛЬБОМ ГОДА", u8"ПОСЛЕДНИЙ АЛЬБОМ ГОДА" };
                const int cols = (cw >= 760.0f) ? 4 : 2;
                const float gap = 12.0f;
                const float innerW = cw - 48.0f;
                const float tileW = (innerW - gap * (cols - 1)) / static_cast<float>(cols);
                const float tileH = (cols == 4) ? 176.0f : 84.0f;

                for (int i = 0; i < 4; ++i) {
                    const int c = i % cols;
                    const int r = i / cols;
                    const CardLandingAnim ca = calcCardAnim(1, i + 1);
                    if (ca.alpha <= 0.01f) continue;
                    const float txRel = padX + 24.0f + c * (tileW + gap);
                    const float tyRel = curY + 68.0f + r * (tileH + gap) + ca.offsetY;
                    const ImVec2 baseT0 = winToScr(txRel, tyRel);
                    const ImVec2 baseT1(baseT0.x + tileW, baseT0.y + tileH);
                    ImVec2 t0, t1;
                    applyScaleRect(baseT0, baseT1, ca.scale, t0, t1);

                    ImGui::SetCursorPos(ImVec2(txRel, tyRel));
                    ImGui::PushID(96000 + i);
                    const bool clicked = ImGui::InvisibleButton("##YrStartEndCard", ImVec2(tileW, tileH));
                    const bool hov = ImGui::IsItemHovered() && ms[i].valid;
                    ImGui::PopID();
                    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (clicked && ms[i].valid) {
                        if (ms[i].isAlbum && onOpenAlbum && !ms[i].albumTitle.empty()) {
                            onOpenAlbum(ms[i].albumTitle, ms[i].artist);
                        } else if (!ms[i].isAlbum && onPlayTrack && !ms[i].filePath.empty()) {
                            onPlayTrack(ms[i].filePath);
                        }
                    }

                    ydl->AddRectFilled(t0, t1, applyAlphaCol(hov ? kBentoInnerHov : kBentoInner, ca.alpha), 12.0f);
                    ydl->AddRect(t0, t1, applyAlphaCol(hov ? IM_COL32(85, 98, 128, 180) : IM_COL32(46, 53, 66, 220), ca.alpha), 12.0f, 0, 1.0f);

                    const char* lbl = ms[i].valid ? ms[i].label.c_str() : fallbackLbl[i];
                    if (cols == 4) {
                        ydl->AddText(fSmall, 9.5f, ImVec2(t0.x + 12.0f, t0.y + 10.0f), applyAlphaCol(kBentoLabel, ca.alpha), lbl);
                        if (ms[i].valid) {
                            DrawCoverRounded(textures, ydl, ms[i].coverPath, ImVec2(t0.x + 12.0f, t0.y + 28.0f), ImVec2(t0.x + 86.0f, t0.y + 102.0f), 8.0f, ms[i].filePath, ca.alpha);
                            AddClippedText(ydl, fBold, 13.5f, ImVec2(t0.x + 12.0f, t0.y + 112.0f), tileW - 24.0f, applyAlphaCol(IM_COL32(246, 248, 252, 255), ca.alpha), ms[i].title.c_str());
                            AddClippedText(ydl, fSmall, 11.5f, ImVec2(t0.x + 12.0f, t0.y + 132.0f), tileW - 24.0f, applyAlphaCol(kBentoTextDim, ca.alpha), ms[i].artist.c_str());
                            if (!ms[i].dateRu.empty()) {
                                ydl->AddText(fSmall, 10.5f, ImVec2(t0.x + 12.0f, t0.y + 152.0f), applyAlphaCol(IM_COL32(168, 192, 255, 225), ca.alpha), ms[i].dateRu.c_str());
                            }
                        } else {
                            ydl->AddText(fBody, 12.5f, ImVec2(t0.x + 12.0f, t0.y + 76.0f), applyAlphaCol(kBentoTextDim, ca.alpha), u8"Нет данных");
                        }
                    } else {
                        if (ms[i].valid) {
                            DrawCoverRounded(textures, ydl, ms[i].coverPath, ImVec2(t0.x + 10.0f, t0.y + 12.0f), ImVec2(t0.x + 70.0f, t0.y + 72.0f), 8.0f, ms[i].filePath, ca.alpha);
                            ydl->AddText(fSmall, 9.5f, ImVec2(t0.x + 80.0f, t0.y + 12.0f), applyAlphaCol(kBentoLabel, ca.alpha), lbl);
                            AddClippedText(ydl, fBold, 13.5f, ImVec2(t0.x + 80.0f, t0.y + 28.0f), tileW - 92.0f, applyAlphaCol(IM_COL32(246, 248, 252, 255), ca.alpha), ms[i].title.c_str());
                            AddClippedText(ydl, fSmall, 11.0f, ImVec2(t0.x + 80.0f, t0.y + 48.0f), tileW - 92.0f, applyAlphaCol(kBentoTextDim, ca.alpha), (ms[i].artist + (ms[i].dateRu.empty() ? "" : ("  |  " + ms[i].dateRu))).c_str());
                        } else {
                            ydl->AddText(fSmall, 9.5f, ImVec2(t0.x + 14.0f, t0.y + 22.0f), applyAlphaCol(kBentoLabel, ca.alpha), lbl);
                            ydl->AddText(fBody, 12.5f, ImVec2(t0.x + 14.0f, t0.y + 44.0f), applyAlphaCol(kBentoTextDim, ca.alpha), u8"Нет данных");
                        }
                    }
                }
                curY += cardH + 16.0f;
            };

            // Clean Dark Bento 2-column Top-10 slide
            auto drawTopListSlide = [&](const char* heading, const std::vector<RankedEntry>& items, bool isArtist, bool isAlbum) {
                const size_t cnt = std::min<size_t>(10, items.size());
                const float colGap = 16.0f;
                const float innerPad = 24.0f;
                const float colW = std::max(160.0f, (cw - innerPad * 2.0f - colGap) * 0.5f);
                const float rowH = 60.0f;
                const float rowGap = 8.0f;
                const size_t leftCnt = std::min<size_t>(5, cnt);
                const size_t rightCnt = (cnt > 5) ? (cnt - 5) : 0;
                const size_t rowsShown = std::max(leftCnt, rightCnt);
                const float cardH = items.empty()
                    ? 152.0f
                    : (86.0f + static_cast<float>(rowsShown) * rowH + static_cast<float>(std::max<size_t>(0, rowsShown - 1)) * rowGap + 22.0f);

                const int topBlockIdx = isArtist ? 3 : (isAlbum ? 4 : 5);
                const CardLandingAnim cardA = calcCardAnim(topBlockIdx, 0);
                const ImVec2 p0 = winToScr(padX, curY + cardA.offsetY);
                const ImVec2 p1(p0.x + cw, p0.y + cardH);
                if (cardA.alpha > 0.01f) {
                    ydl->AddRectFilled(p0, p1, applyAlphaCol(kBentoBg, cardA.alpha), 16.0f);
                    ydl->AddRect(p0, p1, applyAlphaCol(kBentoBorder, cardA.alpha), 16.0f, 0, 1.0f);
                    ydl->AddText(fHeader, 20.0f, ImVec2(p0.x + innerPad, p0.y + 22.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), cardA.alpha), heading);
                }

                if (items.empty()) {
                    if (cardA.alpha > 0.01f) {
                        ydl->AddText(fBody, 13.5f, ImVec2(p0.x + innerPad, p0.y + 80.0f), applyAlphaCol(kBentoTextDim, cardA.alpha), u8"Недостаточно данных за выбранный год.");
                    }
                } else {
                    for (size_t i = 0; i < cnt; ++i) {
                        const auto& it = items[i];
                        const bool isRightCol = (i >= 5);
                        const size_t rowIdx = isRightCol ? (i - 5) : i;
                        const CardLandingAnim ra = calcCardAnim(topBlockIdx, static_cast<int>(i + 1));
                        if (ra.alpha <= 0.01f) continue;
                        const float rxRel = innerPad + (isRightCol ? (colW + colGap) : 0.0f);
                        const float ryRel = 74.0f + static_cast<float>(rowIdx) * (rowH + rowGap) + ra.offsetY;
                        const ImVec2 baseR0 = winToScr(padX + rxRel, curY + ryRel);
                        const ImVec2 baseR1(baseR0.x + colW, baseR0.y + rowH);
                        ImVec2 r0, r1;
                        applyScaleRect(baseR0, baseR1, ra.scale, r0, r1);

                        ImGui::SetCursorPos(ImVec2(padX + rxRel, curY + ryRel));
                        ImGui::PushID(static_cast<int>((isArtist ? 91000 : (isAlbum ? 92000 : 93000)) + i));
                        const bool clicked = ImGui::InvisibleButton("##YrTop2ColRow", ImVec2(colW, rowH));
                        const bool hov = ImGui::IsItemHovered();
                        ImGui::PopID();
                        if (hov && ((isAlbum && onOpenAlbum) || (isArtist && onOpenArtist) || (!isArtist && !isAlbum && onPlayTrack && !it.trackPath.empty()))) {
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        }
                        if (clicked) {
                            if (isAlbum && onOpenAlbum) onOpenAlbum(it.title, it.artist);
                            else if (isArtist && onOpenArtist) onOpenArtist(it.artist);
                            else if (!isArtist && !isAlbum && onPlayTrack && !it.trackPath.empty()) onPlayTrack(it.trackPath);
                        }

                        ydl->AddRectFilled(r0, r1, applyAlphaCol(hov ? kBentoInnerHov : kBentoInner, ra.alpha), 10.0f);
                        ydl->AddRect(r0, r1, applyAlphaCol((i == 0) ? IM_COL32(250, 204, 21, 130) : (hov ? IM_COL32(85, 98, 128, 175) : IM_COL32(42, 48, 60, 195)), ra.alpha), 10.0f, 0, 1.0f);

                        const ImU32 rankCol = (i == 0) ? kGold
                            : (i == 1 ? IM_COL32(226, 232, 240, 255)
                            : (i == 2 ? IM_COL32(217, 130, 56, 255) : kBentoLabel));
                        char rBuf[12];
                        std::snprintf(rBuf, sizeof(rBuf), "%d", static_cast<int>(i + 1));
                        const ImVec2 rnSz = fStat->CalcTextSizeA(22.0f, 44.0f, 0.0f, rBuf);
                        ydl->AddText(fStat, 22.0f, ImVec2(r0.x + 12.0f + (24.0f - rnSz.x) * 0.5f, r0.y + (rowH - rnSz.y) * 0.5f), applyAlphaCol(rankCol, ra.alpha), rBuf);

                        const ImVec2 img0(r0.x + 46.0f, r0.y + 8.0f);
                        const ImVec2 img1(img0.x + 44.0f, img0.y + 44.0f);
                        if (!isArtist) {
                            DrawCoverRounded(textures, ydl, it.coverPath, img0, img1, 7.0f, it.trackPath, ra.alpha);
                        } else {
                            std::string onlinePath = artistPhotos.GetOrRequestPhotoPath(it.artist);
                            DrawCoverRounded(textures, ydl, onlinePath.empty() ? it.coverPath : onlinePath, img0, img1, 7.0f, {}, ra.alpha);
                        }

                        const float textX = r0.x + 102.0f;
                        const std::string pTxt = std::to_string(it.playCount);
                        const ImVec2 pSz = fBold->CalcTextSizeA(14.0f, 70.0f, 0.0f, pTxt.c_str());
                        const float textMaxW = std::max(50.0f, (r1.x - 16.0f - pSz.x - 10.0f) - textX);
                        AddClippedText(ydl, fBold, 14.0f, ImVec2(textX, r0.y + 12.0f), textMaxW, applyAlphaCol(IM_COL32(246, 248, 252, 255), ra.alpha), it.title.c_str());
                        const std::string sub = isArtist ? u8"Исполнитель" : (it.artist.empty() ? std::string() : it.artist);
                        if (!sub.empty()) {
                            AddClippedText(ydl, fSmall, 11.5f, ImVec2(textX, r0.y + 33.0f), textMaxW, applyAlphaCol(kBentoTextDim, ra.alpha), sub.c_str());
                        }
                        ydl->AddText(fBold, 14.0f, ImVec2(r1.x - 16.0f - pSz.x, r0.y + (rowH - pSz.y) * 0.5f), applyAlphaCol(IM_COL32(198, 208, 224, 240), ra.alpha), pTxt.c_str());
                    }
                }
                curY += cardH + 16.0f;
            };

            auto drawDiscoAndOstCard = [&]() {
                const CardLandingAnim discoA = calcCardAnim(8, 0);
                const float dH = 186.0f;
                const ImVec2 baseP0 = winToScr(padX, curY + discoA.offsetY);
                const ImVec2 baseP1(baseP0.x + cw, baseP0.y + dH);
                ImVec2 p0, p1;
                applyScaleRect(baseP0, baseP1, discoA.scale, p0, p1);
                if (discoA.alpha > 0.01f) {
                    ydl->AddRectFilled(p0, p1, applyAlphaCol(kBentoBg, discoA.alpha), 16.0f);
                    ydl->AddRect(p0, p1, applyAlphaCol(kBentoBorder, discoA.alpha), 16.0f, 0, 1.0f);
                    ydl->AddText(fHeader, 19.0f, ImVec2(p0.x + 24.0f, p0.y + 18.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), discoA.alpha), u8"Дискографии и саундтреки (OST)");
                    char statBuf[160];
                    std::snprintf(statBuf, sizeof(statBuf), u8"ЗАВЕРШЕНО ДИСКОГРАФИЙ: %zu  |  OST: %zu  |  ПРОГРЕСС: %d%%  |  ПРОСЛУШИВАНИЙ OST: %d",
                        yrDiscos.size(), yrOsts.size(), discoPct, yrOstPlays);
                    ydl->AddText(fSmall, 10.5f, ImVec2(p0.x + 24.0f, p0.y + 46.0f), applyAlphaCol(kBentoLabel, discoA.alpha), statBuf);
                }

                float cx = p0.x + 24.0f;
                int shown = 0;
                for (const auto& d : completedDiscographiesList) {
                    if (!d.completed) continue;
                    if (cx + 184.0f > p1.x - 16.0f) break;
                    const CardLandingAnim da = calcCardAnim(8, 1 + shown);
                    if (da.alpha > 0.01f) {
                        const ImVec2 c0(cx, p0.y + 76.0f + da.offsetY * 0.6f);
                        const ImVec2 c1(cx + 174.0f, p0.y + 162.0f + da.offsetY * 0.6f);
                        ydl->AddRectFilled(c0, c1, applyAlphaCol(kBentoInner, da.alpha), 10.0f);
                        ydl->AddRect(c0, c1, applyAlphaCol(kBentoBorder, da.alpha), 10.0f, 0, 1.0f);
                        DrawCoverRounded(textures, ydl, d.coverPath, ImVec2(c0.x + 10.0f, c0.y + 14.0f), ImVec2(c0.x + 64.0f, c0.y + 68.0f), 7.0f, {}, da.alpha);
                        AddClippedText(ydl, fBold, 12.5f, ImVec2(c0.x + 72.0f, c0.y + 18.0f), 94.0f, applyAlphaCol(IM_COL32(246, 248, 252, 255), da.alpha), d.artist.c_str());
                        AddClippedText(ydl, fSmall, 10.5f, ImVec2(c0.x + 72.0f, c0.y + 39.0f), 94.0f, applyAlphaCol(d.isSoundtrack ? U32(ColAmber) : kBentoTextDim, da.alpha), d.isSoundtrack ? u8"OST / Саундтрек" : u8"Дискография");
                        AddClippedText(ydl, fSmall, 10.5f, ImVec2(c0.x + 72.0f, c0.y + 57.0f), 94.0f, applyAlphaCol(U32(ColGreen), da.alpha), u8"100% завершено");
                    }
                    cx += 184.0f;
                    ++shown;
                }
                if (shown == 0 && discoA.alpha > 0.01f) {
                    ydl->AddText(fBody, 13.5f, ImVec2(p0.x + 24.0f, p0.y + 108.0f), applyAlphaCol(kBentoTextDim, discoA.alpha), u8"Завершите первую дискографию или коллекцию саундтреков во вкладке «Дискографии».");
                }
                curY += dH + 16.0f;
            };

            auto drawYearAchievementsCard = [&]() {
                std::vector<AchievementRecord> achRecs;
                library.GetAchievementsSnapshot(achRecs);
                std::vector<AchievementRecord> yrAchs;
                for (const auto& ar : achRecs) {
                    const std::tm tmA = ToLocalTm(ar.unlockedAt);
                    if (tmA.tm_year + 1900 == reviewYear_) yrAchs.push_back(ar);
                }
                const int cols = (cw >= 860.0f) ? 3 : ((cw >= 560.0f) ? 2 : 1);
                const float tileGap = 12.0f;
                const float tileW = (cw - 48.0f - tileGap * (cols - 1)) / static_cast<float>(cols);
                const float tileH = 88.0f;
                const size_t showCnt = std::min<size_t>(12, yrAchs.size());
                const int rows = yrAchs.empty() ? 0 : static_cast<int>((showCnt + cols - 1) / cols);
                const float aH = yrAchs.empty() ? 128.0f : (76.0f + rows * tileH + std::max(0, rows - 1) * tileGap);
                const CardLandingAnim achA = calcCardAnim(9, 1);
                const ImVec2 baseP0 = winToScr(padX, curY + achA.offsetY);
                const ImVec2 baseP1(baseP0.x + cw, baseP0.y + aH);
                ImVec2 p0, p1;
                applyScaleRect(baseP0, baseP1, achA.scale, p0, p1);
                if (achA.alpha > 0.01f) {
                    ydl->AddRectFilled(p0, p1, applyAlphaCol(kBentoBg, achA.alpha), 16.0f);
                    ydl->AddRect(p0, p1, applyAlphaCol(kBentoBorder, achA.alpha), 16.0f, 0, 1.0f);
                    const std::string hdr = u8"Достижения " + std::to_string(reviewYear_) + u8" года: " + std::to_string(yrAchs.size());
                    ydl->AddText(fHeader, 19.0f, ImVec2(p0.x + 24.0f, p0.y + 18.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), achA.alpha), hdr.c_str());
                }
                if (yrAchs.empty()) {
                    if (achA.alpha > 0.01f) {
                        ydl->AddText(fBody, 13.5f, ImVec2(p0.x + 24.0f, p0.y + 62.0f), applyAlphaCol(kBentoTextDim, achA.alpha), u8"Слушайте альбомы, ставьте оценки и завершайте дискографии, чтобы открыть достижения.");
                    }
                } else {
                    for (size_t i = 0; i < showCnt; ++i) {
                        const CardLandingAnim ta = calcCardAnim(9, static_cast<int>(2 + i));
                        if (ta.alpha <= 0.01f) continue;
                        const int c = static_cast<int>(i % cols);
                        const int r = static_cast<int>(i / cols);
                        const ImVec2 b0(p0.x + 24.0f + c * (tileW + tileGap), p0.y + 54.0f + r * (tileH + tileGap) + ta.offsetY * 0.6f);
                        const ImVec2 b1(b0.x + tileW, b0.y + tileH);
                        ydl->AddRectFilled(b0, b1, applyAlphaCol(kBentoInner, ta.alpha), 10.0f);
                        ydl->AddRect(b0, b1, applyAlphaCol(kBentoBorder, ta.alpha), 10.0f, 0, 1.0f);

                        std::string title = yrAchs[i].id;
                        std::string condText;
                        int serNum = 30;
                        bool isSpecial = false;
                        size_t curCnt = 0;
                        for (const auto& s : achSeries_) {
                            if (yrAchs[i].id.rfind(s.id, 0) == 0) {
                                title = s.title;
                                serNum = s.seriesNumber;
                                isSpecial = s.isSpecialEnlightened;
                                curCnt = s.current;
                                size_t targetTier = s.tiers.empty() ? 0 : s.tiers.front();
                                const size_t us = yrAchs[i].id.rfind('_');
                                if (us != std::string::npos) {
                                    targetTier = static_cast<size_t>(std::strtoull(yrAchs[i].id.c_str() + us + 1, nullptr, 10));
                                }
                                condText = BuildAchievementConditionText(serNum, targetTier);
                                break;
                            }
                        }

                        const ImVec2 ic0(b0.x + 12.0f, b0.y + 17.0f);
                        const ImVec2 ic1(ic0.x + 54.0f, ic0.y + 54.0f);
                        if (isSpecial) {
                            ID3D11ShaderResourceView* tex = (curCnt >= 250 && achTexEnlightenedEye_)
                                ? achTexEnlightenedEye_
                                : achTexSyringePurple_;
                            if (tex) {
                                ydl->AddImageRounded(reinterpret_cast<ImTextureID>(tex), ic0, ic1, ImVec2(0, 0), ImVec2(1, 1), applyAlphaCol(IM_COL32_WHITE, ta.alpha), 8.0f);
                            } else {
                                ydl->AddRectFilled(ic0, ic1, applyAlphaCol(IM_COL32(34, 40, 52, 255), ta.alpha), 8.0f);
                            }
                        } else {
                            ydl->AddRectFilled(ic0, ic1, applyAlphaCol(IM_COL32(34, 40, 52, 255), ta.alpha), 10.0f);
                            DrawAchievementVectorIcon(ydl, ImVec2(ic0.x + 27.0f, ic0.y + 27.0f), 14.0f, serNum, applyAlphaCol(IM_COL32(168, 192, 255, 240), ta.alpha));
                        }

                        const float tx = b0.x + 78.0f;
                        const float tw = std::max(70.0f, tileW - 92.0f);
                        AddClippedText(ydl, fBold, 13.5f, ImVec2(tx, b0.y + 14.0f), tw, applyAlphaCol(IM_COL32(246, 248, 252, 255), ta.alpha), title.c_str());
                        if (!condText.empty()) {
                            AddClippedText(ydl, fSmall, 11.2f, ImVec2(tx, b0.y + 36.0f), tw, applyAlphaCol(kBentoTextDim, ta.alpha), condText.c_str());
                        }
                        AddClippedText(ydl, fSmall, 11.0f, ImVec2(tx, b0.y + 57.0f), tw, applyAlphaCol(IM_COL32(168, 192, 255, 225), ta.alpha), FormatUnlockDateShort(yrAchs[i].unlockedAt).c_str());
                    }
                }
                curY += aH + 16.0f;
            };

            // Helper: Dark Bento card for Top-Rated Tracks / Albums of Year (sorted 10 down)
            auto drawTopRatedBlock = [&](const char* heading, const char* subtitle, const std::vector<RankedEntry>& items, bool isAlbum, int idBase) {
                const size_t cnt = std::min<size_t>(10, items.size());
                const float innerPad = 24.0f;
                const float colGap = 16.0f;
                const float colW = (cw - innerPad * 2.0f - colGap) * 0.5f;
                const float rowH = 62.0f;
                const float rowGap = 10.0f;
                const size_t leftCnt = std::min<size_t>(5, cnt);
                const size_t rightCnt = (cnt > 5) ? (cnt - 5) : 0;
                const size_t rowsShown = std::max(leftCnt, rightCnt);
                const float cardH = items.empty()
                    ? 152.0f
                    : (96.0f + static_cast<float>(rowsShown) * rowH + static_cast<float>(std::max<size_t>(0, rowsShown - 1)) * rowGap + 22.0f);

                const int ratedBlockIdx = isAlbum ? 7 : 6;
                const CardLandingAnim ratedCardA = calcCardAnim(ratedBlockIdx, 0);
                const ImVec2 p0 = winToScr(padX, curY + ratedCardA.offsetY);
                const ImVec2 p1(p0.x + cw, p0.y + cardH);
                if (ratedCardA.alpha > 0.01f) {
                    ydl->AddRectFilled(p0, p1, applyAlphaCol(kBentoBg, ratedCardA.alpha), 16.0f);
                    ydl->AddRect(p0, p1, applyAlphaCol(kBentoBorder, ratedCardA.alpha), 16.0f, 0, 1.0f);
                    ydl->AddText(fHeader, 19.0f, ImVec2(p0.x + innerPad, p0.y + 20.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), ratedCardA.alpha), heading);
                    ydl->AddText(fSmall, 10.5f, ImVec2(p0.x + innerPad, p0.y + 46.0f), applyAlphaCol(kBentoLabel, ratedCardA.alpha), subtitle);
                }

                if (items.empty()) {
                    if (ratedCardA.alpha > 0.01f) {
                        ydl->AddText(fBody, 13.5f, ImVec2(p0.x + innerPad, p0.y + 88.0f), applyAlphaCol(kBentoTextDim, ratedCardA.alpha),
                            isAlbum ? u8"Оцените альбомы (или все треки в альбоме), чтобы увидеть рейтинг лучших альбомов." : u8"Поставьте оценки трекам (1-10), чтобы увидеть топ лучших треков.");
                    }
                } else {
                    for (size_t i = 0; i < cnt; ++i) {
                        const auto& it = items[i];
                        const bool isRightCol = (i >= 5);
                        const size_t rowIdx = isRightCol ? (i - 5) : i;
                        const CardLandingAnim ra = calcCardAnim(ratedBlockIdx, static_cast<int>(i + 1));
                        if (ra.alpha <= 0.01f) continue;
                        const float rxRel = innerPad + (isRightCol ? (colW + colGap) : 0.0f);
                        const float ryRel = 80.0f + static_cast<float>(rowIdx) * (rowH + rowGap) + ra.offsetY;
                        const ImVec2 baseR0 = winToScr(padX + rxRel, curY + ryRel);
                        const ImVec2 baseR1(baseR0.x + colW, baseR0.y + rowH);
                        ImVec2 r0, r1;
                        applyScaleRect(baseR0, baseR1, ra.scale, r0, r1);

                        ImGui::SetCursorPos(ImVec2(padX + rxRel, curY + ryRel));
                        ImGui::PushID(idBase + static_cast<int>(i));
                        const bool clicked = ImGui::InvisibleButton("##YrTopRatedRow", ImVec2(colW, rowH));
                        const bool hov = ImGui::IsItemHovered();
                        ImGui::PopID();
                        if (hov && ((isAlbum && onOpenAlbum) || (!isAlbum && onPlayTrack && !it.trackPath.empty()))) {
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        }
                        if (clicked) {
                            if (isAlbum && onOpenAlbum) onOpenAlbum(it.title, it.artist);
                            else if (!isAlbum && onPlayTrack && !it.trackPath.empty()) onPlayTrack(it.trackPath);
                        }

                        // Strict rating colors: 8.0-10.0 bright green, 5.0-7.9 yellow, 1.0-4.9 red
                        const double dispScore = isAlbum ? (static_cast<double>(it.rating) / 10.0) : static_cast<double>(it.rating);
                        const ImU32 badgeBg = applyAlphaCol(
                            (dispScore >= 8.0) ? IM_COL32(34, 197, 94, 235)
                            : (dispScore >= 5.0 ? IM_COL32(234, 179, 8, 235) : IM_COL32(239, 68, 68, 235)), ra.alpha);
                        const ImU32 badgeFg = applyAlphaCol(
                            (dispScore >= 5.0 && dispScore < 8.0) ? IM_COL32(18, 20, 24, 255) : IM_COL32(255, 255, 255, 255), ra.alpha);

                        ydl->AddRectFilled(r0, r1, applyAlphaCol(hov ? kBentoInnerHov : kBentoInner, ra.alpha), 10.0f);
                        ydl->AddRect(r0, r1, applyAlphaCol((i == 0) ? IM_COL32(250, 204, 21, 140) : (hov ? IM_COL32(85, 98, 128, 175) : IM_COL32(42, 48, 60, 195)), ra.alpha), 10.0f, 0, 1.0f);

                        const ImU32 rankCol = (i == 0) ? kGold
                            : (i == 1 ? IM_COL32(226, 232, 240, 255)
                            : (i == 2 ? IM_COL32(217, 130, 56, 255) : kBentoLabel));
                        char rBuf[12];
                        std::snprintf(rBuf, sizeof(rBuf), "%d", static_cast<int>(i + 1));
                        const ImVec2 rnSz = fStat->CalcTextSizeA(22.0f, 44.0f, 0.0f, rBuf);
                        ydl->AddText(fStat, 22.0f, ImVec2(r0.x + 10.0f + (24.0f - rnSz.x) * 0.5f, r0.y + (rowH - rnSz.y) * 0.5f), applyAlphaCol(rankCol, ra.alpha), rBuf);

                        const ImVec2 img0(r0.x + 44.0f, r0.y + 8.0f);
                        const ImVec2 img1(img0.x + 46.0f, img0.y + 46.0f);
                        DrawCoverRounded(textures, ydl, it.coverPath, img0, img1, 7.0f, isAlbum ? std::string() : it.trackPath, ra.alpha);

                        char scoreBuf[20];
                        if (isAlbum) std::snprintf(scoreBuf, sizeof(scoreBuf), "%.1f", dispScore);
                        else std::snprintf(scoreBuf, sizeof(scoreBuf), "%d/10", it.rating);
                        const ImVec2 scSz = fBold->CalcTextSizeA(13.0f, 70.0f, 0.0f, scoreBuf);
                        const float bW = std::max(46.0f, scSz.x + 18.0f);
                        const float bH = 26.0f;
                        const ImVec2 b0(r1.x - 14.0f - bW, r0.y + (rowH - bH) * 0.5f);
                        ydl->AddRectFilled(b0, ImVec2(b0.x + bW, b0.y + bH), badgeBg, 8.0f);
                        ydl->AddText(fBold, 13.0f, ImVec2(b0.x + (bW - scSz.x) * 0.5f, b0.y + (bH - scSz.y) * 0.5f), badgeFg, scoreBuf);

                        const float textX = r0.x + 102.0f;
                        const float textMaxW = std::max(50.0f, b0.x - 10.0f - textX);
                        AddClippedText(ydl, fBold, 14.0f, ImVec2(textX, r0.y + 12.0f), textMaxW, applyAlphaCol(IM_COL32(246, 248, 252, 255), ra.alpha), it.title.c_str());
                        std::string subLine = it.artist;
                        if (it.playCount > 0) subLine += "  |  " + std::to_string(it.playCount) + u8" просл.";
                        AddClippedText(ydl, fSmall, 11.5f, ImVec2(textX, r0.y + 34.0f), textMaxW, applyAlphaCol(kBentoTextDim, ra.alpha), subLine.c_str());
                    }
                }
                curY += cardH + 16.0f;
            };

            // Live playback snapshot for VS battle seek bars and hover auto-play
            std::string livePlayPath;
            bool liveIsPlaying = false;
            double livePosSec = 0.0;
            double liveDurSec = 0.0;
            if (getPlaybackState) {
                getPlaybackState(livePlayPath, liveIsPlaying, livePosSec, liveDurSec);
            }
            const std::string livePlayNorm = TextUtil::NormalizePathForCompare(livePlayPath);

            auto fmtBattleTime = [](double sec) -> std::string {
                if (sec < 0.0) sec = 0.0;
                const int s = static_cast<int>(sec);
                char buf[24];
                std::snprintf(buf, sizeof(buf), "%d:%02d", s / 60, s % 60);
                return buf;
            };

            // Track Battle helpers: STRICT filter — ONLY tracks from reviewYear_ rated >= 8
            auto collectEligibleBattleTracks = [&]() -> std::vector<YearBattleEntry> {
                std::vector<YearBattleEntry> eligible;
                std::unordered_set<std::string> used;
                auto belongsToReviewYear = [&](const TrackItem& t, const std::string& norm) -> bool {
                    if (trkPlays.find(t.filePath) != trkPlays.end()) return true;
                    if (trackRatedInYear.find(norm) != trackRatedInYear.end()) return true;
                    if (t.lastPlayedTimestamp > 0 && ToLocalTm(t.lastPlayedTimestamp).tm_year + 1900 == reviewYear_) return true;
                    if (t.addedTimestamp > 0 && ToLocalTm(t.addedTimestamp).tm_year + 1900 == reviewYear_) return true;
                    return false;
                };
                for (const auto& t : allTracks) {
                    if (t.filePath.empty()) continue;
                    const std::string norm = TextUtil::NormalizePathForCompare(t.filePath);
                    if (used.count(norm)) continue;
                    if (!belongsToReviewYear(t, norm)) continue;
                    int effRating = t.rating;
                    auto rit = trackRatedInYear.find(norm);
                    if (effRating <= 0 && rit != trackRatedInYear.end()) effRating = rit->second;
                    if (effRating < 8) continue; // Strictly >= 8 only!
                    used.insert(norm);
                    YearBattleEntry e;
                    e.filePath = t.filePath;
                    e.title = CleanTrackTitleForDisplay(t.title, t.filePath);
                    e.artist = IsUnknownArtistName(t.artist) ? u8"Неизвестный исполнитель" : t.artist;
                    e.album = t.album;
                    e.coverPath = t.coverPath;
                    auto pit = trkPlays.find(t.filePath);
                    e.playCount = (pit != trkPlays.end()) ? pit->second : 0;
                    e.rating = effRating;
                    eligible.push_back(std::move(e));
                }
                std::sort(eligible.begin(), eligible.end(), [](const YearBattleEntry& a, const YearBattleEntry& b) {
                    if (a.rating != b.rating) return a.rating > b.rating;
                    if (a.playCount != b.playCount) return a.playCount > b.playCount;
                    return a.title < b.title;
                });
                return eligible;
            };
            const std::vector<YearBattleEntry> eligibleBattlePool = collectEligibleBattleTracks();
            auto buildBattlePool = [&](int requestedSize) -> std::vector<YearBattleEntry> {
                std::vector<YearBattleEntry> pool = eligibleBattlePool;
                if (pool.size() < 2) return pool;
                const int cap = std::min(requestedSize, static_cast<int>(pool.size()));
                int target = 32;
                while (target > 2 && target > cap) target /= 2;
                if (static_cast<int>(pool.size()) > target) pool.resize(static_cast<size_t>(target));
                return pool;
            };
            auto shuffleSeedNext = [&]() -> uint64_t {
                uint64_t seed = battleRngSeed_ ^ static_cast<uint64_t>(nowSec) ^ (static_cast<uint64_t>(reviewYear_) * 2654435761ULL);
                if (seed == 0) seed = 0x9E3779B97F4A7C15ULL;
                seed ^= seed << 13;
                seed ^= seed >> 7;
                seed ^= seed << 17;
                battleRngSeed_ = seed;
                return seed;
            };
            auto shuffleBattleVec = [&](std::vector<YearBattleEntry>& vec) {
                if (vec.size() < 2) return;
                for (size_t i = vec.size() - 1; i > 0; --i) {
                    const size_t j = static_cast<size_t>(shuffleSeedNext() % (i + 1));
                    std::swap(vec[i], vec[j]);
                }
            };
            auto startBattle = [&](int reqSize) {
                std::vector<YearBattleEntry> pool = buildBattlePool(reqSize);
                if (pool.size() < 2) return;
                shuffleBattleVec(pool);
                battleActive_ = true;
                battleJustWon_ = false;
                battleYear_ = reviewYear_;
                battleBracketSize_ = static_cast<int>(pool.size());
                battleRoundTracks_ = std::move(pool);
                battleNextRound_.clear();
                battleSemifinalLosers_.clear();
                battleHasRunnerUp_ = false;
                battleHasThirdPlace_ = false;
                battleThirdPlaceMatchActive_ = false;
                battlePairIndex_ = 0;
                battleHistory_.clear();
                battlePairAnim_ = 0.0f;
                battlePreviewPath_.clear();
                battleHoveredPath_.clear();
                battleHoverAutoStarted_ = false;
            };

            auto stageLabelRu = [&](size_t roundCount) -> std::string {
                if (battleThirdPlaceMatchActive_) return u8"МАТЧ ЗА 3-Е МЕСТО";
                if (roundCount >= 32) return u8"1/16 ФИНАЛА";
                if (roundCount >= 16) return u8"1/8 ФИНАЛА";
                if (roundCount >= 8)  return u8"1/4 ФИНАЛА";
                if (roundCount >= 4)  return u8"ПОЛУФИНАЛ";
                return u8"ФИНАЛ";
            };

            // Helper: compact interactive seek bar rendered inside a VS card (never triggers card vote)
            auto drawCardSeekBar = [&](int idSeed, const std::string& trackPath, float sxRel, float syRel, float barW, ImVec2 s0, bool& outInteracted) -> bool {
                const std::string normP = TextUtil::NormalizePathForCompare(trackPath);
                const bool isLoaded = (!normP.empty() && normP == livePlayNorm && liveDurSec > 0.1);
                const double curSec = isLoaded ? std::clamp(livePosSec, 0.0, liveDurSec) : 0.0;
                const double durSec = isLoaded ? liveDurSec : 0.0;
                const float frac = (isLoaded && durSec > 0.0) ? static_cast<float>(curSec / durSec) : 0.0f;

                const float hitH = 18.0f;
                ImGui::SetCursorPos(ImVec2(sxRel, syRel));
                ImGui::PushID(idSeed);
                ImGui::InvisibleButton("##BatSeekBar", ImVec2(barW, hitH));
                const bool skHov = ImGui::IsItemHovered();
                const bool skActive = ImGui::IsItemActive();
                const bool skClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
                ImGui::PopID();
                if (skHov || skActive) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    outInteracted = true;
                }
                if ((skActive || skClicked) && !trackPath.empty()) {
                    const float mx = ImGui::GetIO().MousePos.x;
                    const float seekFrac = std::clamp((mx - s0.x) / std::max(1.0f, barW), 0.0f, 1.0f);
                    if (!isLoaded) {
                        if (onPlayTrack) {
                            battlePreviewPath_ = trackPath;
                            onPlayTrack(trackPath);
                        }
                    } else if (onSeekAudio) {
                        onSeekAudio(static_cast<double>(seekFrac) * durSec);
                    }
                    outInteracted = true;
                }

                const float trackY = s0.y + 8.0f;
                const float trackH = skHov || skActive ? 5.0f : 3.5f;
                ydl->AddRectFilled(ImVec2(s0.x, trackY - trackH * 0.5f), ImVec2(s0.x + barW, trackY + trackH * 0.5f), IM_COL32(255, 255, 255, 42), 3.0f);
                if (frac > 0.001f) {
                    ydl->AddRectFilled(ImVec2(s0.x, trackY - trackH * 0.5f), ImVec2(s0.x + barW * frac, trackY + trackH * 0.5f), kGold, 3.0f);
                }
                if (isLoaded && (skHov || skActive || liveIsPlaying)) {
                    ydl->AddCircleFilled(ImVec2(s0.x + barW * frac, trackY), skHov || skActive ? 5.5f : 4.0f, IM_COL32(255, 255, 255, 255), 14);
                }
                const std::string tLeft = isLoaded ? fmtBattleTime(curSec) : "0:00";
                const std::string tRight = isLoaded ? fmtBattleTime(durSec) : "--:--";
                const ImVec2 trSz = fSmall->CalcTextSizeA(9.5f, 60.0f, 0.0f, tRight.c_str());
                ydl->AddText(fSmall, 9.5f, ImVec2(s0.x, trackY + 5.0f), IM_COL32(203, 213, 225, 220), tLeft.c_str());
                ydl->AddText(fSmall, 9.5f, ImVec2(s0.x + barW - trSz.x, trackY + 5.0f), IM_COL32(160, 174, 192, 200), tRight.c_str());
                return skHov || skActive;
            };

            auto drawYearBattleBlock = [&]() {
                // ================= «Битва треков» =================
                YearBattleChampion savedChamp;
                const bool hasSavedChamp = library.GetYearBattleChampion(reviewYear_, savedChamp);

                if (battleActive_ && battleRoundTracks_.size() >= 2 && battlePairIndex_ * 2 + 1 < battleRoundTracks_.size()) {
                    const float cardH = 478.0f;
                    const ImVec2 p0 = winToScr(padX, curY);
                    const ImVec2 p1(p0.x + cw, p0.y + cardH);
                    ydl->AddRectFilled(p0, p1, IM_COL32(16, 18, 23, 255), 16.0f);
                    ydl->AddRect(p0, p1, IM_COL32(52, 58, 70, 255), 16.0f, 0, 1.1f);

                    ydl->AddText(fHeader, 19.0f, ImVec2(p0.x + 24.0f, p0.y + 18.0f), IM_COL32(246, 248, 252, 255), u8"Битва года");

                    const float btnY = curY + 14.0f;
                    const float bH = 30.0f;
                    float bx = padX + cw - 24.0f;
                    bx -= 92.0f;
                    ImGui::SetCursorPos(ImVec2(bx, btnY));
                    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(28, 32, 40, 255));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(62, 30, 34, 255));
                    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(56, 62, 74, 255));
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
                    ImGui::PushFont(fSmall);
                    if (ImGui::Button(u8"Сбросить##BatReset", ImVec2(92.0f, bH))) {
                        battleActive_ = false;
                        battleHistory_.clear();
                        battleRoundTracks_.clear();
                        battleNextRound_.clear();
                        battleSemifinalLosers_.clear();
                        battleHasRunnerUp_ = false;
                        battleHasThirdPlace_ = false;
                        battleThirdPlaceMatchActive_ = false;
                        battlePairIndex_ = 0;
                        if (battleHoverAutoStarted_ && onPauseAudio) onPauseAudio();
                        battleHoveredPath_.clear();
                        battleHoverAutoStarted_ = false;
                    }
                    bx -= 114.0f;
                    ImGui::SetCursorPos(ImVec2(bx, btnY));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(44, 52, 66, 255));
                    if (ImGui::Button(u8"Перемешать##BatShuf", ImVec2(106.0f, bH))) {
                        startBattle(battleBracketSize_);
                    }
                    bx -= 86.0f;
                    ImGui::SetCursorPos(ImVec2(bx, btnY));
                    ImGui::BeginDisabled(battleHistory_.empty());
                    if (ImGui::Button(u8"Назад##BatUndo", ImVec2(78.0f, bH))) {
                        YearBattleSnapshot snap = std::move(battleHistory_.back());
                        battleHistory_.pop_back();
                        battleRoundTracks_ = std::move(snap.roundTracks);
                        battleNextRound_ = std::move(snap.nextRound);
                        battleSemifinalLosers_ = std::move(snap.semifinalLosers);
                        battleRunnerUp_ = std::move(snap.runnerUp);
                        battleHasRunnerUp_ = snap.hasRunnerUp;
                        battleThirdPlace_ = std::move(snap.thirdPlace);
                        battleHasThirdPlace_ = snap.hasThirdPlace;
                        battleThirdPlaceMatchActive_ = snap.thirdPlaceMatchActive;
                        battlePairIndex_ = snap.pairIndex;
                        battlePairAnim_ = 0.0f;
                    }
                    ImGui::EndDisabled();
                    ImGui::PopStyleColor(4);
                    ImGui::PopFont();
                    ImGui::PopStyleVar(2);

                    const size_t totalPairs = battleRoundTracks_.size() / 2;
                    const size_t curPairNum = battlePairIndex_ + 1;
                    const std::string stLbl = stageLabelRu(battleRoundTracks_.size());
                    char pairBuf[64];
                    std::snprintf(pairBuf, sizeof(pairBuf), u8"пара %zu из %zu  |  сетка %d", curPairNum, totalPairs, battleBracketSize_);
                    const float progY = p0.y + 62.0f;
                    ydl->AddText(fBold, 12.0f, ImVec2(p0.x + 24.0f, progY - 5.0f), battleThirdPlaceMatchActive_ ? IM_COL32(217, 130, 56, 255) : kGold, stLbl.c_str());
                    const float stW = fBold->CalcTextSizeA(12.0f, 160.0f, 0.0f, stLbl.c_str()).x;
                    const ImVec2 prSz = fSmall->CalcTextSizeA(12.0f, 220.0f, 0.0f, pairBuf);
                    ydl->AddText(fSmall, 12.0f, ImVec2(p1.x - 24.0f - prSz.x, progY - 5.0f), IM_COL32(203, 213, 225, 240), pairBuf);
                    const float barX0 = p0.x + 24.0f + stW + 14.0f;
                    const float barX1 = p1.x - 24.0f - prSz.x - 14.0f;
                    if (barX1 > barX0 + 40.0f) {
                        ydl->AddRectFilled(ImVec2(barX0, progY), ImVec2(barX1, progY + 5.0f), IM_COL32(42, 48, 60, 255), 3.0f);
                        const float frac = static_cast<float>(curPairNum - 1) / std::max(1.0f, static_cast<float>(totalPairs));
                        const float fillW = std::max(10.0f, (barX1 - barX0) * frac);
                        ydl->AddRectFilled(ImVec2(barX0, progY), ImVec2(barX0 + fillW, progY + 5.0f), kGold, 3.0f);
                    }

                    const float pairGap = 24.0f;
                    const float vCardW = (cw - 48.0f - pairGap) * 0.5f;
                    const float vCardH = 370.0f;
                    const float vCardYRel = 88.0f + (1.0f - pairEase) * 8.0f;
                    const YearBattleEntry& leftE  = battleRoundTracks_[battlePairIndex_ * 2];
                    const YearBattleEntry& rightE = battleRoundTracks_[battlePairIndex_ * 2 + 1];

                    int pickedSide = -1;
                    std::string frameHoveredPath;
                    bool anyCardHovered = false;

                    auto drawVsCard = [&](int side, const YearBattleEntry& entry) {
                        const float xRel = padX + 24.0f + (side == 1 ? (vCardW + pairGap) : 0.0f);
                        const ImVec2 c0 = winToScr(xRel, curY + vCardYRel);
                        const ImVec2 c1(c0.x + vCardW, c0.y + vCardH);

                        bool seekInteracted = false;
                        const float seekPadX = 16.0f;
                        const float seekW = vCardW - seekPadX * 2.0f;
                        const float seekYRel = curY + vCardYRel + vCardH - 42.0f;
                        const ImVec2 seekS0 = winToScr(xRel + seekPadX, seekYRel);
                        const bool mouseOverSeek = ImGui::IsMouseHoveringRect(seekS0, ImVec2(seekS0.x + seekW, seekS0.y + 18.0f));

                        ImGui::SetCursorPos(ImVec2(xRel, curY + vCardYRel));
                        ImGui::PushID(98000 + side);
                        ImGui::SetNextItemAllowOverlap();
                        const bool cardClicked = ImGui::InvisibleButton("##BatPickCard", ImVec2(vCardW, vCardH));
                        const bool rawCardHov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
                        ImGui::PopID();

                        drawBlurredBackdrop(entry.coverPath, c0, c1,
                            rawCardHov ? IM_COL32(10, 12, 16, 125) : IM_COL32(10, 12, 16, 158), 14.0f);

                        const float covSz = std::min(196.0f, std::min(vCardW - 44.0f, vCardH - 144.0f));
                        const ImVec2 img0(c0.x + (vCardW - covSz) * 0.5f, c0.y + 38.0f + std::max(0.0f, (vCardH - 134.0f - covSz) * 0.5f));
                        const ImVec2 img1(img0.x + covSz, img0.y + covSz);
                        ydl->AddRectFilled(ImVec2(img0.x - 4.0f, img0.y - 4.0f), ImVec2(img1.x + 4.0f, img1.y + 4.0f), IM_COL32(0, 0, 0, 120), 12.0f);
                        DrawCoverRounded(textures, ydl, entry.coverPath, img0, img1, 10.0f, entry.filePath);

                        const ImVec2 f0(c0.x, c1.y - 92.0f);
                        ydl->AddRectFilled(f0, c1, IM_COL32(22, 26, 33, 242), 14.0f, ImDrawFlags_RoundCornersBottom);
                        AddClippedText(ydl, fBold, 15.5f, ImVec2(c0.x + 16.0f, f0.y + 10.0f), vCardW - 32.0f, IM_COL32(255, 255, 255, 255), entry.title.c_str());
                        std::string subLine = entry.artist;
                        if (entry.playCount > 0) subLine += "  |  " + std::to_string(entry.playCount) + u8" просл.";
                        if (entry.rating > 0) subLine += "  |  " + std::to_string(entry.rating) + "/10";
                        AddClippedText(ydl, fSmall, 11.5f, ImVec2(c0.x + 16.0f, f0.y + 32.0f), vCardW - 32.0f, IM_COL32(180, 189, 204, 240), subLine.c_str());

                        // Interactive seek bar inside VS card (independent from voting)
                        const bool skUsed = drawCardSeekBar(98600 + side, entry.filePath, xRel + seekPadX, seekYRel, seekW, seekS0, seekInteracted);

                        // Top-right status pill (hover auto-play indicator)
                        const bool isActivePlaying = (!entry.filePath.empty() && TextUtil::NormalizePathForCompare(entry.filePath) == livePlayNorm && liveIsPlaying);
                        const float pvW = 86.0f;
                        const float pvH = 26.0f;
                        const ImVec2 pB0(c1.x - pvW - 12.0f, c0.y + 12.0f);
                        const ImVec2 pB1(pB0.x + pvW, pB0.y + pvH);
                        ydl->AddRectFilled(pB0, pB1, isActivePlaying ? IM_COL32(250, 204, 21, 225) : IM_COL32(16, 18, 24, 205), 8.0f);
                        ydl->AddRect(pB0, pB1, IM_COL32(255, 255, 255, 42), 8.0f, 0, 1.0f);
                        const char* pvLbl = isActivePlaying ? u8"Играет" : u8"Наведите";
                        const ImVec2 pvSz = fSmall->CalcTextSizeA(11.0f, pvW, 0.0f, pvLbl);
                        ydl->AddText(fSmall, 11.0f, ImVec2(pB0.x + (pvW - pvSz.x) * 0.5f, pB0.y + (pvH - pvSz.y) * 0.5f),
                            isActivePlaying ? IM_COL32(16, 18, 22, 255) : IM_COL32(246, 248, 252, 255), pvLbl);

                        const bool cardVoteHov = rawCardHov && !skUsed && !seekInteracted && !mouseOverSeek;
                        if (cardVoteHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        if (cardClicked && !skUsed && !seekInteracted && !mouseOverSeek) pickedSide = side;
                        if (rawCardHov || mouseOverSeek) {
                            anyCardHovered = true;
                            frameHoveredPath = entry.filePath;
                        }
                        ydl->AddRect(c0, c1, cardVoteHov ? kGold : IM_COL32(62, 69, 82, 185), 14.0f, 0, cardVoteHov ? 2.2f : 1.0f);
                    };

                    drawVsCard(0, leftE);
                    drawVsCard(1, rightE);

                    // Hover auto-play / switch / pause-on-leave
                    if (anyCardHovered && !frameHoveredPath.empty()) {
                        if (frameHoveredPath != battleHoveredPath_) {
                            battleHoveredPath_ = frameHoveredPath;
                            battlePreviewPath_ = frameHoveredPath;
                            battleHoverAutoStarted_ = true;
                            if (onPlayTrack) onPlayTrack(frameHoveredPath);
                        }
                    } else if (!anyCardHovered && battleHoverAutoStarted_) {
                        battleHoveredPath_.clear();
                        battleHoverAutoStarted_ = false;
                        if (onPauseAudio) onPauseAudio();
                    }

                    const ImVec2 vsC = winToScr(padX + cw * 0.5f, curY + vCardYRel + vCardH * 0.5f - 8.0f);
                    ydl->AddCircleFilled(vsC, 30.0f, IM_COL32(16, 18, 23, 250), 32);
                    ydl->AddCircle(vsC, 30.0f, IM_COL32(72, 80, 96, 230), 32, 1.6f);
                    ydl->AddText(fStat, 18.0f, ImVec2(vsC.x - 21.0f, vsC.y - 11.0f), IM_COL32(246, 248, 252, 255), "V");
                    drawLightningBolt(ImVec2(vsC.x, vsC.y), 24.0f, kGold);
                    ydl->AddText(fStat, 18.0f, ImVec2(vsC.x + 8.0f, vsC.y - 11.0f), IM_COL32(246, 248, 252, 255), "S");

                    if (pickedSide == 0 || pickedSide == 1) {
                        YearBattleSnapshot snap;
                        snap.roundTracks = battleRoundTracks_;
                        snap.nextRound = battleNextRound_;
                        snap.semifinalLosers = battleSemifinalLosers_;
                        snap.runnerUp = battleRunnerUp_;
                        snap.hasRunnerUp = battleHasRunnerUp_;
                        snap.thirdPlace = battleThirdPlace_;
                        snap.hasThirdPlace = battleHasThirdPlace_;
                        snap.thirdPlaceMatchActive = battleThirdPlaceMatchActive_;
                        snap.pairIndex = battlePairIndex_;
                        snap.roundTitle = stLbl;
                        battleHistory_.push_back(std::move(snap));

                        const YearBattleEntry& winner = (pickedSide == 0) ? leftE : rightE;
                        const YearBattleEntry& loser  = (pickedSide == 0) ? rightE : leftE;
                        battlePairAnim_ = 0.0f;
                        battleHoveredPath_.clear();

                        if (battleThirdPlaceMatchActive_) {
                            // Bronze match completed -> proceed directly to Grand Final (saved in battleNextRound_)
                            battleThirdPlace_ = winner;
                            battleHasThirdPlace_ = true;
                            battleThirdPlaceMatchActive_ = false;
                            battleRoundTracks_ = std::move(battleNextRound_);
                            battleNextRound_.clear();
                            battlePairIndex_ = 0;
                        } else {
                            if (battleRoundTracks_.size() == 4) {
                                battleSemifinalLosers_.push_back(loser);
                            }
                            battleNextRound_.push_back(winner);
                            battlePairIndex_ += 1;

                            if (battlePairIndex_ * 2 >= battleRoundTracks_.size()) {
                                if (battleNextRound_.size() == 1) {
                                    // Grand Final completed!
                                    battleRunnerUp_ = loser;
                                    battleHasRunnerUp_ = true;
                                    YearBattleChampion champ;
                                    champ.year = reviewYear_;
                                    champ.title = battleNextRound_.front().title;
                                    champ.artist = battleNextRound_.front().artist;
                                    champ.album = battleNextRound_.front().album;
                                    champ.filePath = battleNextRound_.front().filePath;
                                    champ.coverPath = battleNextRound_.front().coverPath;
                                    if (battleHasRunnerUp_) {
                                        champ.secondTitle = battleRunnerUp_.title;
                                        champ.secondArtist = battleRunnerUp_.artist;
                                        champ.secondAlbum = battleRunnerUp_.album;
                                        champ.secondFilePath = battleRunnerUp_.filePath;
                                        champ.secondCoverPath = battleRunnerUp_.coverPath;
                                    }
                                    if (battleHasThirdPlace_) {
                                        champ.thirdTitle = battleThirdPlace_.title;
                                        champ.thirdArtist = battleThirdPlace_.artist;
                                        champ.thirdAlbum = battleThirdPlace_.album;
                                        champ.thirdFilePath = battleThirdPlace_.filePath;
                                        champ.thirdCoverPath = battleThirdPlace_.coverPath;
                                    }
                                    champ.bracketSize = battleBracketSize_;
                                    champ.wonAt = nowSec;
                                    library.SetYearBattleChampion(champ);
                                    battleLastChampion_ = champ;
                                    battleJustWon_ = true;
                                    battleActive_ = false;
                                    if (battleHoverAutoStarted_ && onPauseAudio) onPauseAudio();
                                    battleHoverAutoStarted_ = false;
                                } else if (battleNextRound_.size() == 2 && battleSemifinalLosers_.size() == 2) {
                                    // Queue Bronze (3rd place) match before Grand Final; finalists stay in battleNextRound_
                                    battleThirdPlaceMatchActive_ = true;
                                    battleRoundTracks_ = std::move(battleSemifinalLosers_);
                                    battleSemifinalLosers_.clear();
                                    battlePairIndex_ = 0;
                                } else {
                                    battleRoundTracks_ = std::move(battleNextRound_);
                                    battleNextRound_.clear();
                                    battlePairIndex_ = 0;
                                }
                            }
                        }
                    }

                    curY += cardH + 20.0f;
                    return;
                }

                // Track Battle Lobby / Winners Podium (1st, 2nd, 3rd place)
                const bool showChamp = hasSavedChamp || (battleJustWon_ && battleLastChampion_.year == reviewYear_);
                YearBattleChampion champToShow = hasSavedChamp ? savedChamp : battleLastChampion_;
                // Guarantee 2nd & 3rd podium slots are populated in both test and normal modes whenever tracks exist
                if (showChamp && (champToShow.secondTitle.empty() || champToShow.thirdTitle.empty())) {
                    auto isSamePodiumTrack = [](const std::string& pA, const std::string& tA,
                                                const std::string& pB, const std::string& tB) -> bool {
                        if (!pA.empty() && !pB.empty()) {
                            return TextUtil::NormalizePathForCompare(pA) == TextUtil::NormalizePathForCompare(pB);
                        }
                        return !tA.empty() && TextUtil::ToLowerUtf8(tA) == TextUtil::ToLowerUtf8(tB);
                    };
                    auto assignPodiumFallback = [&](const std::string& title, const std::string& artist,
                                                    const std::string& album, const std::string& filePath,
                                                    const std::string& coverPath) {
                        if (title.empty()) return;
                        if (isSamePodiumTrack(filePath, title, champToShow.filePath, champToShow.title)) return;
                        if (champToShow.secondTitle.empty()) {
                            champToShow.secondTitle = title;
                            champToShow.secondArtist = artist;
                            champToShow.secondAlbum = album;
                            champToShow.secondFilePath = filePath;
                            champToShow.secondCoverPath = coverPath;
                            return;
                        }
                        if (isSamePodiumTrack(filePath, title, champToShow.secondFilePath, champToShow.secondTitle)) return;
                        if (champToShow.thirdTitle.empty()) {
                            champToShow.thirdTitle = title;
                            champToShow.thirdArtist = artist;
                            champToShow.thirdAlbum = album;
                            champToShow.thirdFilePath = filePath;
                            champToShow.thirdCoverPath = coverPath;
                        }
                    };
                    if (battleHasRunnerUp_) {
                        assignPodiumFallback(battleRunnerUp_.title, battleRunnerUp_.artist,
                                             battleRunnerUp_.album, battleRunnerUp_.filePath, battleRunnerUp_.coverPath);
                    }
                    if (battleHasThirdPlace_) {
                        assignPodiumFallback(battleThirdPlace_.title, battleThirdPlace_.artist,
                                             battleThirdPlace_.album, battleThirdPlace_.filePath, battleThirdPlace_.coverPath);
                    }
                    for (const auto& ep : eligibleBattlePool) {
                        if (!champToShow.secondTitle.empty() && !champToShow.thirdTitle.empty()) break;
                        assignPodiumFallback(ep.title, ep.artist, ep.album, ep.filePath, ep.coverPath);
                    }
                    for (const auto& tr : topTrk) {
                        if (!champToShow.secondTitle.empty() && !champToShow.thirdTitle.empty()) break;
                        assignPodiumFallback(tr.title, tr.artist, tr.album, tr.trackPath, tr.coverPath);
                    }
                    for (const auto& t : allTracks) {
                        if (!champToShow.secondTitle.empty() && !champToShow.thirdTitle.empty()) break;
                        assignPodiumFallback(t.title, t.artist, t.album, t.filePath, t.coverPath);
                    }
                }
                const CardLandingAnim batCardA = calcCardAnim(10, 0);
                if (batCardA.alpha <= 0.01f) {
                    curY += (showChamp ? 430.0f : 204.0f) + 20.0f;
                    return;
                }
                const bool canStartBattle = (eligibleBattlePool.size() >= 2);
                const float lobH = showChamp ? 430.0f : 204.0f;
                const ImVec2 p0 = winToScr(padX, curY + batCardA.offsetY);
                const ImVec2 p1(p0.x + cw, p0.y + lobH);

                if (showChamp) {
                    drawBlurredBackdrop(champToShow.coverPath, p0, p1, IM_COL32(14, 16, 22, 195), 16.0f);
                    ydl->AddRect(p0, p1, applyAlphaCol(IM_COL32(250, 204, 21, 165), batCardA.alpha), 16.0f, 0, 1.3f);

                    const std::string hdrP = u8"ПЬЕДЕСТАЛ БИТВЫ " + std::to_string(reviewYear_) + u8" ГОДА  |  СЕТКА " + std::to_string(champToShow.bracketSize);
                    const ImVec2 hpSz = fBold->CalcTextSizeA(12.0f, cw - 48.0f, 0.0f, hdrP.c_str());
                    ydl->AddText(fBold, 12.0f, ImVec2(p0.x + (cw - hpSz.x) * 0.5f, p0.y + 18.0f), applyAlphaCol(kGold, batCardA.alpha), hdrP.c_str());

                    // Podium order: 3rd (left, bronze, shortest), 1st (center, gold, tallest + vector trophy), 2nd (right, silver, medium)
                    const float sidePad = 32.0f;
                    const float pGap = 20.0f;
                    const float colW = std::min(280.0f, (cw - sidePad * 2.0f - pGap * 2.0f) / 3.0f);
                    const float totalPodW = colW * 3.0f + pGap * 2.0f;
                    const float startX = p0.x + (cw - totalPodW) * 0.5f;
                    const float baseLineY = p0.y + lobH - 64.0f;

                    struct PodiumSlot {
                        int place;
                        float pedH;
                        float covSz;
                        ImU32 accent;
                        ImU32 pedBg;
                        const std::string* title;
                        const std::string* artist;
                        const std::string* filePath;
                        const std::string* coverPath;
                    };
                    const PodiumSlot slots[3] = {
                        { 3, 54.0f, 76.0f, IM_COL32(217, 130, 56, 255), IM_COL32(42, 30, 22, 235),
                          &champToShow.thirdTitle, &champToShow.thirdArtist, &champToShow.thirdFilePath, &champToShow.thirdCoverPath },
                        { 1, 98.0f, 96.0f, IM_COL32(250, 204, 21, 255), IM_COL32(48, 40, 20, 240),
                          &champToShow.title, &champToShow.artist, &champToShow.filePath, &champToShow.coverPath },
                        { 2, 74.0f, 82.0f, IM_COL32(203, 213, 225, 255), IM_COL32(34, 40, 52, 235),
                          &champToShow.secondTitle, &champToShow.secondArtist, &champToShow.secondFilePath, &champToShow.secondCoverPath }
                    };

                    for (int i = 0; i < 3; ++i) {
                        const PodiumSlot& sl = slots[i];
                        const bool hasTrack = !sl.title->empty();
                        const float sx = startX + static_cast<float>(i) * (colW + pGap);
                        const float pedTopY = baseLineY - sl.pedH;
                        const float cxCol = sx + colW * 0.5f;

                        // Vector trophy drawn strictly above 1st place (no emojis)
                        if (sl.place == 1) {
                            DrawVectorTrophy(ydl, ImVec2(cxCol, pedTopY - sl.covSz - 84.0f), 40.0f, sl.accent, batCardA.alpha);
                        }

                        const float covTopY = pedTopY - sl.covSz - 54.0f;
                        const ImVec2 hit0(sx + 6.0f, covTopY - 6.0f);
                        const ImVec2 hit1(sx + colW - 6.0f, baseLineY);
                        ImGui::SetCursorScreenPos(hit0);
                        ImGui::PushID(99500 + i);
                        const bool clicked = ImGui::InvisibleButton("##BatPodiumSlot", ImVec2(hit1.x - hit0.x, hit1.y - hit0.y));
                        const bool hov = ImGui::IsItemHovered() && hasTrack && !sl.filePath->empty();
                        ImGui::PopID();
                        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        if (clicked && hasTrack && onPlayTrack && !sl.filePath->empty()) onPlayTrack(*sl.filePath);

                        // Cover
                        const ImVec2 c0(cxCol - sl.covSz * 0.5f, covTopY);
                        const ImVec2 c1(c0.x + sl.covSz, c0.y + sl.covSz);
                        ydl->AddRectFilled(ImVec2(c0.x - 3.0f, c0.y - 3.0f), ImVec2(c1.x + 3.0f, c1.y + 3.0f),
                            applyAlphaCol(hov ? sl.accent : IM_COL32(0, 0, 0, 145), batCardA.alpha), 12.0f);
                        if (hasTrack) {
                            DrawCoverRounded(textures, ydl, *sl.coverPath, c0, c1, 10.0f, *sl.filePath, batCardA.alpha);
                        } else {
                            ydl->AddRectFilled(c0, c1, applyAlphaCol(IM_COL32(28, 32, 42, 220), batCardA.alpha), 10.0f);
                            ydl->AddText(fSmall, 11.0f, ImVec2(cxCol - 4.0f, covTopY + sl.covSz * 0.5f - 6.0f), applyAlphaCol(kBentoLabel, batCardA.alpha), "-");
                        }

                        // Track title & artist centered
                        if (hasTrack) {
                            const float tw = colW - 14.0f;
                            const ImVec2 tSz = fBold->CalcTextSizeA(sl.place == 1 ? 14.5f : 13.0f, tw, 0.0f, sl.title->c_str());
                            AddClippedText(ydl, fBold, sl.place == 1 ? 14.5f : 13.0f,
                                ImVec2(cxCol - std::min(tSz.x, tw) * 0.5f, covTopY + sl.covSz + 8.0f),
                                tw, applyAlphaCol(IM_COL32(255, 255, 255, 255), batCardA.alpha), sl.title->c_str());
                            const ImVec2 aSz = fSmall->CalcTextSizeA(11.0f, tw, 0.0f, sl.artist->c_str());
                            AddClippedText(ydl, fSmall, 11.0f,
                                ImVec2(cxCol - std::min(aSz.x, tw) * 0.5f, covTopY + sl.covSz + 29.0f),
                                tw, applyAlphaCol(kBentoTextDim, batCardA.alpha), sl.artist->c_str());
                        } else {
                            const char* emptyTxt = u8"Нет данных";
                            const ImVec2 eSz = fSmall->CalcTextSizeA(11.0f, colW - 12.0f, 0.0f, emptyTxt);
                            ydl->AddText(fSmall, 11.0f, ImVec2(cxCol - eSz.x * 0.5f, covTopY + sl.covSz + 18.0f), applyAlphaCol(kBentoLabel, batCardA.alpha), emptyTxt);
                        }

                        // Pedestal block
                        const ImVec2 ped0(sx, pedTopY);
                        const ImVec2 ped1(sx + colW, baseLineY);
                        ydl->AddRectFilled(ped0, ped1, applyAlphaCol(sl.pedBg, batCardA.alpha), 10.0f, ImDrawFlags_RoundCornersTop);
                        ydl->AddRect(ped0, ped1, applyAlphaCol(hov ? IM_COL32(255, 255, 255, 220) : sl.accent, batCardA.alpha), 10.0f, ImDrawFlags_RoundCornersTop, sl.place == 1 ? 1.8f : 1.2f);
                        char plBuf[12];
                        std::snprintf(plBuf, sizeof(plBuf), "%d", sl.place);
                        const float numSz = (sl.place == 1) ? 38.0f : 30.0f;
                        const ImVec2 nSz = fStat->CalcTextSizeA(numSz, colW, 0.0f, plBuf);
                        ydl->AddText(fStat, numSz, ImVec2(cxCol - nSz.x * 0.5f, pedTopY + (sl.pedH - nSz.y) * 0.5f - 2.0f), applyAlphaCol(sl.accent, batCardA.alpha), plBuf);
                    }

                    // Bottom centered action buttons
                    const float actsW = 178.0f + 10.0f + 104.0f + 8.0f + 104.0f;
                    ImGui::SetCursorPos(ImVec2(padX + (cw - actsW) * 0.5f, curY + lobH - 46.0f));
                    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(250, 204, 21, 255));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(253, 224, 71, 255));
                    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(18, 20, 24, 255));
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 9.0f);
                    ImGui::PushFont(fBold);
                    if (ImGui::Button(u8"Включить чемпиона##PlayChampBtn", ImVec2(178.0f, 32.0f))) {
                        if (onPlayTrack && !champToShow.filePath.empty()) onPlayTrack(champToShow.filePath);
                    }
                    ImGui::PopStyleColor(3);
                    ImGui::SameLine(0.0f, 10.0f);
                    ImGui::BeginDisabled(!canStartBattle);
                    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(28, 32, 40, 235));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(42, 48, 60, 255));
                    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(246, 248, 252, 255));
                    if (ImGui::Button(u8"Новая: 16##ChampR16", ImVec2(104.0f, 32.0f))) startBattle(16);
                    ImGui::SameLine(0.0f, 8.0f);
                    if (ImGui::Button(u8"Новая: 32##ChampR32", ImVec2(104.0f, 32.0f))) startBattle(32);
                    ImGui::PopStyleColor(3);
                    ImGui::EndDisabled();
                    ImGui::PopFont();
                    ImGui::PopStyleVar();
                } else {
                    ydl->AddRectFilled(p0, p1, applyAlphaCol(kBentoBg, batCardA.alpha), 16.0f);
                    ydl->AddRect(p0, p1, applyAlphaCol(IM_COL32(62, 69, 82, 255), batCardA.alpha), 16.0f, 0, 1.0f);
                    ydl->AddText(fHeader, 22.0f, ImVec2(p0.x + 26.0f, p0.y + 18.0f), applyAlphaCol(IM_COL32(246, 248, 252, 255), batCardA.alpha), u8"Битва года");
                    ydl->AddText(fSmall, 10.5f, ImVec2(p0.x + 26.0f, p0.y + 52.0f), applyAlphaCol(kGold, batCardA.alpha), u8"ТОЛЬКО ТРЕКИ ЗА ЭТОТ ГОД С ОЦЕНКОЙ 8-10  |  АВТО-ПРЕВЬЮ ПРИ НАВЕДЕНИИ");

                    char infoBuf[192];
                    if (canStartBattle) {
                        std::snprintf(infoBuf, sizeof(infoBuf), u8"Доступно треков за %d год с оценкой 8-10: %zu. Наводите на карточки для превью.", reviewYear_, eligibleBattlePool.size());
                    } else {
                        std::snprintf(infoBuf, sizeof(infoBuf), u8"Для «Битвы года» нужно минимум 2 трека за %d год с оценкой 8-10 (найдено: %zu).", reviewYear_, eligibleBattlePool.size());
                    }
                    ydl->AddText(fBody, 13.0f, ImVec2(p0.x + 26.0f, p0.y + 76.0f), applyAlphaCol(canStartBattle ? kBentoTextDim : U32(ColAmber), batCardA.alpha), infoBuf);

                    ImGui::SetCursorPos(ImVec2(padX + 26.0f, curY + 126.0f));
                    ImGui::BeginDisabled(!canStartBattle);
                    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(250, 204, 21, 255));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(253, 224, 71, 255));
                    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(18, 20, 24, 255));
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
                    ImGui::PushFont(fBold);
                    if (ImGui::Button(u8"Начать битву - 16 треков##StartBat16", ImVec2(226.0f, 38.0f))) startBattle(16);
                    ImGui::SameLine(0.0f, 12.0f);
                    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(34, 40, 52, 255));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(52, 60, 76, 255));
                    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(246, 248, 252, 255));
                    if (ImGui::Button(u8"Начать битву - 32 трека##StartBat32", ImVec2(226.0f, 38.0f))) startBattle(32);
                    ImGui::PopStyleColor(6);
                    ImGui::PopFont();
                    ImGui::PopStyleVar();
                    ImGui::EndDisabled();
                }
                curY += lobH + 20.0f;
            };

            auto drawSavePngButton = [&]() {
                const float btnW = 248.0f;
                const float btnH = 38.0f;
                ImGui::SetCursorPos(ImVec2(padX + (cw - btnW) * 0.5f, curY + 6.0f));
                ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(30, 64, 125, 240));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(43, 88, 168, 255));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(59, 130, 246, 255));
                ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(96, 165, 250, 140));
                ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(246, 248, 252, 255));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
                ImGui::PushFont(fBold);
                if (ImGui::Button(u8"Сохранить итоги в PNG##SaveYrPngBtn", ImVec2(btnW, btnH))) {
                    wchar_t fileBuf[MAX_PATH] = {};
                    swprintf(fileBuf, MAX_PATH, L"Itogi_%d.png", reviewYear_);
                    OPENFILENAMEW ofn{};
                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = hwnd;
                    ofn.lpstrFilter = L"PNG Image (*.png)\0*.png\0All Files (*.*)\0*.*\0";
                    ofn.lpstrFile = fileBuf;
                    ofn.nMaxFile = MAX_PATH;
                    ofn.lpstrDefExt = L"png";
                    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
                    if (GetSaveFileNameW(&ofn)) {
                        YearReviewExportData exp;
                        exp.year = reviewYear_;
                        exp.totalMinutes = static_cast<long long>(std::llround(yrTotalSec / 60.0));
                        exp.clockStr = clockStr;
                        exp.totalPlays = static_cast<int>(yearEvents.size());
                        exp.uniqueTracks = static_cast<int>(yrTracks.size());
                        exp.uniqueArtists = static_cast<int>(yrArtists.size());
                        exp.uniqueAlbums = static_cast<int>(yrAlbums.size());
                        exp.longestStreak = longestStreak;
                        exp.overallRating = yrRatings.overallAvg;
                        exp.trackRatingAvg = yrRatings.trackAvg;
                        exp.albumRatingAvg = yrRatings.albumAvg;
                        exp.ratedCount = yrRatings.trackCount + yrRatings.albumCount;
                        for (size_t i = 0; i < std::min<size_t>(5, topArt.size()); ++i) {
                            ExportRowItem r;
                            r.title = topArt[i].artist;
                            r.subtitle = u8"Исполнитель";
                            const std::string op = artistPhotos.GetOrRequestPhotoPath(topArt[i].artist);
                            r.coverPath = op.empty() ? topArt[i].coverPath : op;
                            r.playCount = topArt[i].playCount;
                            exp.topArtists.push_back(std::move(r));
                        }
                        for (size_t i = 0; i < std::min<size_t>(5, topAlb.size()); ++i) {
                            ExportRowItem r;
                            r.title = topAlb[i].title;
                            r.subtitle = topAlb[i].artist;
                            r.coverPath = topAlb[i].coverPath;
                            r.playCount = topAlb[i].playCount;
                            exp.topAlbums.push_back(std::move(r));
                        }
                        for (size_t i = 0; i < std::min<size_t>(5, topTrk.size()); ++i) {
                            ExportRowItem r;
                            r.title = topTrk[i].title;
                            r.subtitle = topTrk[i].artist;
                            r.coverPath = topTrk[i].coverPath;
                            r.playCount = topTrk[i].playCount;
                            exp.topTracks.push_back(std::move(r));
                        }
                        for (size_t i = 0; i < std::min<size_t>(5, topRatedTracks.size()); ++i) {
                            ExportRowItem r;
                            r.title = topRatedTracks[i].title;
                            r.subtitle = topRatedTracks[i].artist;
                            r.coverPath = topRatedTracks[i].coverPath;
                            r.score = static_cast<double>(topRatedTracks[i].rating);
                            r.isDecimalScore = false;
                            exp.topRatedTracks.push_back(std::move(r));
                        }
                        exp.includePodium = yearBattleEnabled_;
                        YearBattleChampion savedExpChamp;
                        if (yearBattleEnabled_ && library.GetYearBattleChampion(reviewYear_, savedExpChamp)) {
                            exp.hasChampion = true;
                            exp.champion = savedExpChamp;
                        } else if (yearBattleEnabled_ && battleJustWon_ && battleLastChampion_.year == reviewYear_) {
                            exp.hasChampion = true;
                            exp.champion = battleLastChampion_;
                        }
                        std::string errMsg;
                        if (SaveYearReviewSummaryPng(std::wstring(fileBuf), exp, errMsg)) {
                            yearReviewExportStatus_ = u8"Итоги сохранены в PNG";
                        } else {
                            yearReviewExportStatus_ = errMsg.empty() ? u8"Не удалось сохранить PNG" : errMsg;
                        }
                        yearReviewExportStatusTimer_ = 4.5f;
                    }
                }
                ImGui::PopFont();
                ImGui::PopStyleVar(2);
                ImGui::PopStyleColor(5);
                curY += btnH + 14.0f;
                if (!yearReviewExportStatus_.empty() && yearReviewExportStatusTimer_ > 0.0f) {
                    const ImVec2 stSz = fSmall->CalcTextSizeA(12.5f, cw, 0.0f, yearReviewExportStatus_.c_str());
                    const bool isOk = (yearReviewExportStatus_.find(u8"сохранены") != std::string::npos);
                    ydl->AddText(fSmall, 12.5f, winToScr(padX + (cw - stSz.x) * 0.5f, curY),
                        isOk ? U32(ColGreen) : U32(ColRed), yearReviewExportStatus_.c_str());
                    curY += 22.0f;
                }
            };

            const int kTotalBlocks = yearBattleEnabled_ ? 11 : 10;
            if (yearReviewPresenting_) {
                yearReviewRevealedBlocks_ = std::clamp(yearReviewRevealedBlocks_, 1, kTotalBlocks);

                const float segGap = 6.0f;
                const float segW = (cw - segGap * (kTotalBlocks - 1)) / static_cast<float>(kTotalBlocks);
                for (int s = 0; s < kTotalBlocks; ++s) {
                    const ImVec2 s0 = winToScr(padX + s * (segW + segGap), curY);
                    const ImVec2 s1(s0.x + segW, s0.y + 4.0f);
                    ydl->AddRectFilled(s0, s1, (s < yearReviewRevealedBlocks_) ? kBentoSlateTop : IM_COL32(34, 39, 49, 210), 2.0f);
                }
                curY += 14.0f;
                char stepTxt[128];
                std::snprintf(stepTxt, sizeof(stepTxt), u8"Блок %d из %d  |  Итоги %d года (крутите колесо вниз или нажмите «Далее»)",
                    yearReviewRevealedBlocks_, kTotalBlocks, reviewYear_);
                ydl->AddText(fSmall, 11.5f, winToScr(padX, curY), kBentoLabel, stepTxt);
                curY += 24.0f;

                if (yearReviewRevealedBlocks_ >= 1) drawHeroBlock(false);
                if (yearReviewRevealedBlocks_ >= 2) drawStartEndOfYearBlock();
                if (yearReviewRevealedBlocks_ >= 3) drawGenresAndDiscoveriesBlock();
                if (yearReviewRevealedBlocks_ >= 4) drawTopListSlide(u8"Топ-10 исполнителей", topArt, true, false);
                if (yearReviewRevealedBlocks_ >= 5) drawTopListSlide(u8"Топ-10 альбомов", topAlb, false, true);
                if (yearReviewRevealedBlocks_ >= 6) drawTopListSlide(u8"Топ-10 треков", topTrk, false, false);
                if (yearReviewRevealedBlocks_ >= 7) drawTopRatedBlock(u8"Самые высокооценённые треки года", u8"СОРТИРОВКА ОТ 10 К 1  |  НАЖМИТЕ, ЧТОБЫ ВКЛЮЧИТЬ", topRatedTracks, false, 94000);
                if (yearReviewRevealedBlocks_ >= 8) drawTopRatedBlock(u8"Самые высокооценённые альбомы года", u8"СОРТИРОВКА ОТ 10 К 1  |  РУЧНАЯ ИЛИ АВТООЦЕНКА ПО ТРЕКАМ", topRatedAlbums, true, 95000);
                if (yearReviewRevealedBlocks_ >= 9) drawDiscoAndOstCard();
                if (yearReviewRevealedBlocks_ >= 10) {
                    const CardLandingAnim ratCardA = calcCardAnim(9, 0);
                    const ImVec2 p0 = winToScr(padX, curY + ratCardA.offsetY);
                    curY += drawRatingSummaryCard(ydl, p0, cw, u8"Средний балл оценок за год (макс. 10)", yrRatings, 71000, ratCardA.alpha) + 16.0f;
                    drawYearAchievementsCard();
                }
                if (yearBattleEnabled_ && yearReviewRevealedBlocks_ >= 11) drawYearBattleBlock();

                const bool isAllShown = (yearReviewRevealedBlocks_ >= kTotalBlocks);
                const char* nextLbl = isAllShown ? u8"Открыть все итоги##YrFinish" : u8"Далее##YrNext";
                const float nextW = isAllShown ? 228.0f : 164.0f;
                ImGui::SetCursorPos(ImVec2(padX + (cw - nextW) * 0.5f, curY + 4.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
                ImGui::PushFont(fBold);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.333f, 0.384f, 0.502f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.400f, 0.459f, 0.596f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.97f, 0.98f, 1.0f, 1.0f));
                if (ImGui::Button(nextLbl, ImVec2(nextW, 40.0f))) {
                    if (isAllShown) {
                        library.MarkYearReviewCompleted(reviewYear_, true);
                        yearReviewPresenting_ = false;
                        yearReviewScrollFrames_ = 0;
                    } else {
                        const int nextBlock = std::min(kTotalBlocks, yearReviewRevealedBlocks_ + 1);
                        if (nextBlock > yearReviewRevealedBlocks_) {
                            yearReviewRevealedBlocks_ = nextBlock;
                            yearReviewBlockAnim_[std::clamp(nextBlock - 1, 0, 15)] = 0.0f;
                        }
                        yearReviewSlideAnim_ = 0.0f;
                        yearReviewScrollFrames_ = 4;
                        yearReviewWheelCooldown_ = 0.35f;
                    }
                }
                ImGui::PopStyleColor(3);
                ImGui::PopFont();
                ImGui::PopStyleVar();
                curY += 58.0f;
                if (isAllShown) {
                    const float retakeW = 248.0f;
                    const float retakeH = 38.0f;
                    ImGui::SetCursorPos(ImVec2(padX + (cw - retakeW) * 0.5f, curY + 4.0f));
                    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(28, 32, 42, 235));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(44, 52, 68, 255));
                    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(96, 165, 250, 120));
                    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(246, 248, 252, 255));
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
                    ImGui::PushFont(fBold);
                    if (ImGui::Button(u8"Пройти тест заново##YrRetakeAllBtn", ImVec2(retakeW, retakeH))) {
                        yearReviewPresenting_ = true;
                        yearReviewRevealedBlocks_ = 1;
                        yearReviewSlideAnim_ = 0.0f;
                        yearReviewHeroAnim_ = 0.0f;
                        yearReviewScrollFrames_ = 0;
                        for (float& a : yearReviewBlockAnim_) a = 0.0f;
                        battleActive_ = false;
                        battleJustWon_ = false;
                        battleHistory_.clear();
                        battleRoundTracks_.clear();
                        battleNextRound_.clear();
                        battleSemifinalLosers_.clear();
                        battleHasRunnerUp_ = false;
                        battleHasThirdPlace_ = false;
                        battleThirdPlaceMatchActive_ = false;
                        battlePairIndex_ = 0;
                        if (battleHoverAutoStarted_ && onPauseAudio) onPauseAudio();
                        battleHoveredPath_.clear();
                        battleHoverAutoStarted_ = false;
                        scrollResetPending_ = true;
                    }
                    ImGui::PopFont();
                    ImGui::PopStyleVar(2);
                    ImGui::PopStyleColor(4);
                    curY += retakeH + 14.0f;
                    drawSavePngButton();
                }

                const float wheel = ImGui::GetIO().MouseWheel;
                if (!isAllShown && wheel < -0.15f && yearReviewWheelCooldown_ <= 0.0f &&
                    ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 32.0f) {
                    const int nextBlock = std::min(kTotalBlocks, yearReviewRevealedBlocks_ + 1);
                    if (nextBlock > yearReviewRevealedBlocks_) {
                        yearReviewRevealedBlocks_ = nextBlock;
                        yearReviewBlockAnim_[std::clamp(nextBlock - 1, 0, 15)] = 0.0f;
                    }
                    yearReviewSlideAnim_ = 0.0f;
                    yearReviewScrollFrames_ = 4;
                    yearReviewWheelCooldown_ = 0.45f;
                }
            } else {
                drawHeroBlock(false);
                drawStartEndOfYearBlock();
                drawGenresAndDiscoveriesBlock();
                drawTopListSlide(u8"Топ-10 исполнителей", topArt, true, false);
                drawTopListSlide(u8"Топ-10 альбомов", topAlb, false, true);
                drawTopListSlide(u8"Топ-10 треков", topTrk, false, false);
                drawTopRatedBlock(u8"Самые высокооценённые треки года", u8"СОРТИРОВКА ОТ 10 К 1  |  НАЖМИТЕ, ЧТОБЫ ВКЛЮЧИТЬ", topRatedTracks, false, 94000);
                drawTopRatedBlock(u8"Самые высокооценённые альбомы года", u8"СОРТИРОВКА ОТ 10 К 1  |  РУЧНАЯ ИЛИ АВТООЦЕНКА ПО ТРЕКАМ", topRatedAlbums, true, 95000);
                drawDiscoAndOstCard();
                curY += drawRatingSummaryCard(ydl, winToScr(padX, curY), cw, u8"Средний балл оценок за год (макс. 10)", yrRatings, 72000) + 16.0f;
                drawYearAchievementsCard();
                if (yearBattleEnabled_) {
                    drawYearBattleBlock();
                }
                {
                    const float retakeW = 248.0f;
                    const float retakeH = 38.0f;
                    ImGui::SetCursorPos(ImVec2(padX + (cw - retakeW) * 0.5f, curY + 4.0f));
                    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(28, 32, 42, 235));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(44, 52, 68, 255));
                    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(96, 165, 250, 120));
                    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(246, 248, 252, 255));
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
                    ImGui::PushFont(fBold);
                    if (ImGui::Button(u8"Пройти тест заново##YrRetakeAllBtn", ImVec2(retakeW, retakeH))) {
                        yearReviewPresenting_ = true;
                        yearReviewRevealedBlocks_ = 1;
                        yearReviewSlideAnim_ = 0.0f;
                        yearReviewHeroAnim_ = 0.0f;
                        yearReviewScrollFrames_ = 0;
                        for (float& a : yearReviewBlockAnim_) a = 0.0f;
                        battleActive_ = false;
                        battleJustWon_ = false;
                        battleHistory_.clear();
                        battleRoundTracks_.clear();
                        battleNextRound_.clear();
                        battleSemifinalLosers_.clear();
                        battleHasRunnerUp_ = false;
                        battleHasThirdPlace_ = false;
                        battleThirdPlaceMatchActive_ = false;
                        battlePairIndex_ = 0;
                        if (battleHoverAutoStarted_ && onPauseAudio) onPauseAudio();
                        battleHoveredPath_.clear();
                        battleHoverAutoStarted_ = false;
                        scrollResetPending_ = true;
                    }
                    ImGui::PopFont();
                    ImGui::PopStyleVar(2);
                    ImGui::PopStyleColor(4);
                    curY += retakeH + 14.0f;
                }
                drawSavePngButton();
            }

            ImGui::SetCursorPosY(curY + 24.0f);
            ImGui::Dummy(ImVec2(1.0f, 1.0f));
            if (yearReviewScrollFrames_ > 0) {
                ImGui::SetScrollHereY(1.0f);
                ImGui::SetScrollY(ImGui::GetScrollMaxY());
                --yearReviewScrollFrames_;
            }
            ImGui::EndChild();
            return;
        }

        auto applyGlobalScale = [&](int newScale) {
            newScale = std::clamp(newScale, 0, 2);
            appSettings.uiScale = newScale;
            appSettings.tracksRowScale = newScale;
            appSettings.ratingsScale = newScale;
            appSettings.statsCardSize = newScale;
            library.SetSettings(appSettings, true);
        };

        auto renderCardSizeSwitcher = [&](float rightEdgeX, float posY) -> float {
            const float wSm = CalcPillButtonWidth(fSmall, u8"Маленький##CardSzSm", 9.0f);
            const float wMd = CalcPillButtonWidth(fSmall, u8"Средний##CardSzMd", 9.0f);
            const float wLg = CalcPillButtonWidth(fSmall, u8"Большой##CardSzLg", 9.0f);
            const float totalW = wSm + wMd + wLg + 8.0f;
            const float startX = rightEdgeX - totalW;

            ImGui::SetCursorPos(ImVec2(startX, posY));
            if (RenderSegmentedPillButton(u8"Маленький##CardSzSm", unifiedScale == 0, fSmall, 26.0f, 9.0f)) {
                applyGlobalScale(0);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (RenderSegmentedPillButton(u8"Средний##CardSzMd", unifiedScale == 1, fSmall, 26.0f, 9.0f)) {
                applyGlobalScale(1);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (RenderSegmentedPillButton(u8"Большой##CardSzLg", unifiedScale == 2, fSmall, 26.0f, 9.0f)) {
                applyGlobalScale(2);
            }
            return totalW;
        };

        auto renderItemsPerPageSelector = [&](float rightEdgeX, float posY, int& pageRef) -> float {
            const float w10 = CalcPillButtonWidth(fSmall, "10##PgCnt10", 8.0f);
            const float w15 = CalcPillButtonWidth(fSmall, "15##PgCnt15", 8.0f);
            const float w20 = CalcPillButtonWidth(fSmall, "20##PgCnt20", 8.0f);
            const float lblW = fSmall->CalcTextSizeA(12.5f, 160.0f, 0.0f, u8"На стр.:").x + 8.0f;
            const float totalW = lblW + w10 + w15 + w20 + 8.0f;
            const float startX = rightEdgeX - totalW;

            ImGui::SetCursorPos(ImVec2(startX, posY + 5.0f));
            dl->AddText(fSmall, 12.5f, ImGui::GetCursorScreenPos(), U32(ColTextMuted), u8"На стр.:");
            ImGui::SetCursorPos(ImVec2(startX + lblW, posY));
            if (RenderSegmentedPillButton("10##PgCnt10", itemsPerPage_ == 10, fSmall, 26.0f, 8.0f)) {
                itemsPerPage_ = 10;
                pageRef = 0;
                scrollResetPending_ = true;
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (RenderSegmentedPillButton("15##PgCnt15", itemsPerPage_ == 15, fSmall, 26.0f, 8.0f)) {
                itemsPerPage_ = 15;
                pageRef = 0;
                scrollResetPending_ = true;
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (RenderSegmentedPillButton("20##PgCnt20", itemsPerPage_ == 20, fSmall, 26.0f, 8.0f)) {
                itemsPerPage_ = 20;
                pageRef = 0;
                scrollResetPending_ = true;
            }
            return totalW;
        };

        auto renderPaginationBar = [&](int totalItems, int& pageRef, float& ioY) {
            if (totalItems <= 0) return;
            const int perPage = std::max(1, itemsPerPage_);
            const int totalPages = std::max(1, (totalItems + perPage - 1) / perPage);
            pageRef = std::clamp(pageRef, 0, totalPages - 1);
            const int firstShown = pageRef * perPage + 1;
            const int lastShown = std::min(totalItems, (pageRef + 1) * perPage);

            ioY += 12.0f;
            dl->AddLine(
                ImVec2(ImGui::GetWindowPos().x + padX, ImGui::GetWindowPos().y + ioY - ImGui::GetScrollY()),
                ImVec2(ImGui::GetWindowPos().x + padX + pageW, ImGui::GetWindowPos().y + ioY - ImGui::GetScrollY()),
                U32(ColBorder), 1.0f);
            ioY += 12.0f;

            char summaryBuf[96]{};
            std::snprintf(summaryBuf, sizeof(summaryBuf), u8"Показано %d-%d из %d", firstShown, lastShown, totalItems);
            ImGui::SetCursorPos(ImVec2(padX, ioY + 6.0f));
            dl->AddText(fSmall, 12.5f, ImGui::GetCursorScreenPos(), U32(ColTextSecond), summaryBuf);

            // Build visible page number sequence with ellipsis when totalPages > 7
            std::vector<int> tokens; // -1 represents "..."
            if (totalPages <= 7) {
                for (int p = 0; p < totalPages; ++p) tokens.push_back(p);
            } else {
                tokens.push_back(0);
                int winL = std::max(1, pageRef - 1);
                int winR = std::min(totalPages - 2, pageRef + 1);
                if (pageRef <= 2) { winL = 1; winR = 3; }
                if (pageRef >= totalPages - 3) { winL = totalPages - 4; winR = totalPages - 2; }
                if (winL > 1) tokens.push_back(-1);
                for (int p = winL; p <= winR; ++p) tokens.push_back(p);
                if (winR < totalPages - 2) tokens.push_back(-1);
                tokens.push_back(totalPages - 1);
            }

            const float wPrev = CalcPillButtonWidth(fSmall, u8"< Назад##PgPrev", 10.0f);
            const float wNext = CalcPillButtonWidth(fSmall, u8"Вперёд >##PgNext", 10.0f);
            float midW = 0.0f;
            for (int t : tokens) {
                if (t < 0) {
                    midW += 22.0f;
                } else {
                    char pBuf[24]{};
                    std::snprintf(pBuf, sizeof(pBuf), "%d##PgN%d", t + 1, t);
                    midW += std::max(30.0f, CalcPillButtonWidth(fSmall, pBuf, 8.0f)) + 4.0f;
                }
            }
            const float navTotalW = wPrev + 8.0f + midW + 4.0f + wNext;
            const float perPgW10 = CalcPillButtonWidth(fSmall, "10##PgCnt10", 8.0f);
            const float perPgW15 = CalcPillButtonWidth(fSmall, "15##PgCnt15", 8.0f);
            const float perPgW20 = CalcPillButtonWidth(fSmall, "20##PgCnt20", 8.0f);
            const float perPgLblW = fSmall->CalcTextSizeA(12.5f, 160.0f, 0.0f, u8"На стр.:").x + 8.0f;
            const float perPgTotalW = perPgLblW + perPgW10 + perPgW15 + perPgW20 + 8.0f;
            const float navX = std::max(padX + 180.0f, padX + pageW - navTotalW - 20.0f - perPgTotalW);

            ImGui::SetCursorPos(ImVec2(navX, ioY));
            ImGui::BeginDisabled(pageRef <= 0);
            if (RenderSegmentedPillButton(u8"< Назад##PgPrev", false, fSmall, 28.0f, 10.0f)) {
                pageRef = std::max(0, pageRef - 1);
                scrollResetPending_ = true;
            }
            ImGui::EndDisabled();

            float bx = navX + wPrev + 8.0f;
            for (size_t ti = 0; ti < tokens.size(); ++ti) {
                const int t = tokens[ti];
                if (t < 0) {
                    ImGui::SetCursorPos(ImVec2(bx + 4.0f, ioY + 6.0f));
                    dl->AddText(fSmall, 12.5f, ImGui::GetCursorScreenPos(), U32(ColTextMuted), "...");
                    bx += 22.0f;
                } else {
                    char pBuf[24]{};
                    std::snprintf(pBuf, sizeof(pBuf), "%d##PgN%d", t + 1, t);
                    const float bw = std::max(30.0f, CalcPillButtonWidth(fSmall, pBuf, 8.0f));
                    ImGui::SetCursorPos(ImVec2(bx, ioY));
                    if (RenderSegmentedPillButton(pBuf, pageRef == t, fSmall, 28.0f, 8.0f)) {
                        if (pageRef != t) {
                            pageRef = t;
                            scrollResetPending_ = true;
                        }
                    }
                    bx += bw + 4.0f;
                }
            }

            ImGui::SetCursorPos(ImVec2(bx + 4.0f, ioY));
            ImGui::BeginDisabled(pageRef >= totalPages - 1);
            if (RenderSegmentedPillButton(u8"Вперёд >##PgNext", false, fSmall, 28.0f, 10.0f)) {
                pageRef = std::min(totalPages - 1, pageRef + 1);
                scrollResetPending_ = true;
            }
            ImGui::EndDisabled();

            renderItemsPerPageSelector(padX + pageW, ioY + 1.0f, pageRef);
            ioY += 38.0f;
        };

        if (subView_ == SubView::AllArtists) {
            const ChartPeriod prevP = artistsPeriod_;
            const float comboW = RenderLastFmPeriodCombo("##SubArtistsPerBtn", "##SubArtistsPerPopup", artistsPeriod_, fSmall, padX + pageW, curY);
            if (artistsPeriod_ != prevP) { artistsPage_ = 0; scrollResetPending_ = true; }
            const float sizeW = renderCardSizeSwitcher(padX + pageW - comboW - 12.0f, curY);
            const auto allTopArtists = buildTopArtists(artistsPeriod_);
            const int totalPages = std::max(1, (static_cast<int>(allTopArtists.size()) + itemsPerPage_ - 1) / itemsPerPage_);
            artistsPage_ = std::clamp(artistsPage_, 0, totalPages - 1);

            ImGui::SetCursorPos(ImVec2(padX, curY + 2.0f));
            const ImVec2 hPos = ImGui::GetCursorScreenPos();
            AddClippedText(dl, fBold, 19.0f, hPos, std::max(100.0f, pageW - comboW - sizeW - 36.0f), U32(ColTextPrimary), u8"Все исполнители");
            curY += 38.0f;
            if (allTopArtists.empty()) {
                ImGui::SetCursorPos(ImVec2(padX, curY));
                ImGui::TextColored(ColTextMuted, u8"Нет прослушиваний за выбранный период.");
                curY += 36.0f;
            } else {
                const size_t startIdx = static_cast<size_t>(artistsPage_) * itemsPerPage_;
                const size_t endIdx = std::min(allTopArtists.size(), startIdx + static_cast<size_t>(itemsPerPage_) * 2);
                for (size_t pi = startIdx; pi < endIdx; ++pi) {
                    const auto& it = allTopArtists[pi];
                    const std::string ph = artistPhotos.GetOrRequestPhotoPath(it.artist);
                    if (!ph.empty()) {
                        textures.GetOrRequest(ph);
                    }
                }
                renderArtistTilesGrid(allTopArtists, startIdx, static_cast<size_t>(itemsPerPage_), padX, subTileCols, subTileSz, subTileGap, curY);
                renderPaginationBar(static_cast<int>(allTopArtists.size()), artistsPage_, curY);
            }
        } else if (subView_ == SubView::AllAlbums) {
            const ChartPeriod prevP = albumsPeriod_;
            const float comboW = RenderLastFmPeriodCombo("##SubAlbumsPerBtn", "##SubAlbumsPerPopup", albumsPeriod_, fSmall, padX + pageW, curY);
            if (albumsPeriod_ != prevP) { albumsPage_ = 0; scrollResetPending_ = true; }
            const float sizeW = renderCardSizeSwitcher(padX + pageW - comboW - 12.0f, curY);
            const auto allTopAlbums = buildTopAlbumsChart(albumsPeriod_);
            const int totalPages = std::max(1, (static_cast<int>(allTopAlbums.size()) + itemsPerPage_ - 1) / itemsPerPage_);
            albumsPage_ = std::clamp(albumsPage_, 0, totalPages - 1);

            ImGui::SetCursorPos(ImVec2(padX, curY + 2.0f));
            const ImVec2 hPos = ImGui::GetCursorScreenPos();
            AddClippedText(dl, fBold, 19.0f, hPos, std::max(100.0f, pageW - comboW - sizeW - 36.0f), U32(ColTextPrimary), u8"Все альбомы");
            curY += 38.0f;
            if (allTopAlbums.empty()) {
                ImGui::SetCursorPos(ImVec2(padX, curY));
                ImGui::TextColored(ColTextMuted, u8"Нет прослушиваний за выбранный период.");
                curY += 36.0f;
            } else {
                const size_t startIdx = static_cast<size_t>(albumsPage_) * itemsPerPage_;
                const size_t endIdx = std::min(allTopAlbums.size(), startIdx + static_cast<size_t>(itemsPerPage_) * 2);
                for (size_t pi = startIdx; pi < endIdx; ++pi) {
                    textures.GetOrRequest(allTopAlbums[pi].coverPath, allTopAlbums[pi].trackPath);
                }
                renderAlbumTilesGrid(allTopAlbums, startIdx, static_cast<size_t>(itemsPerPage_), padX, subTileCols, subTileSz, subTileGap, curY);
                renderPaginationBar(static_cast<int>(allTopAlbums.size()), albumsPage_, curY);
            }
        } else if (subView_ == SubView::AllTracks) {
            const ChartPeriod prevP = tracksPeriod_;
            const float comboW = RenderLastFmPeriodCombo("##SubTracksPerBtn", "##SubTracksPerPopup", tracksPeriod_, fSmall, padX + pageW, curY);
            if (tracksPeriod_ != prevP) { tracksPage_ = 0; scrollResetPending_ = true; }
            const float sizeW = renderCardSizeSwitcher(padX + pageW - comboW - 12.0f, curY);
            const auto allTopTracks = buildTopTracksChart(tracksPeriod_);
            const int totalPages = std::max(1, (static_cast<int>(allTopTracks.size()) + itemsPerPage_ - 1) / itemsPerPage_);
            tracksPage_ = std::clamp(tracksPage_, 0, totalPages - 1);

            ImGui::SetCursorPos(ImVec2(padX, curY + 2.0f));
            const ImVec2 hPos = ImGui::GetCursorScreenPos();
            AddClippedText(dl, fBold, 19.0f, hPos, std::max(100.0f, pageW - comboW - sizeW - 36.0f), U32(ColTextPrimary), u8"Все треки");
            curY += 38.0f;
            if (allTopTracks.empty()) {
                ImGui::SetCursorPos(ImVec2(padX, curY));
                ImGui::TextColored(ColTextMuted, u8"Нет прослушиваний за выбранный период.");
                curY += 36.0f;
            } else {
                const size_t startIdx = static_cast<size_t>(tracksPage_) * itemsPerPage_;
                const size_t endIdx = std::min(allTopTracks.size(), startIdx + static_cast<size_t>(itemsPerPage_) * 2);
                for (size_t pi = startIdx; pi < endIdx; ++pi) {
                    textures.GetOrRequest(allTopTracks[pi].coverPath, allTopTracks[pi].trackPath);
                }
                renderTopTracksRows(allTopTracks, startIdx, static_cast<size_t>(itemsPerPage_), curY);
                renderPaginationBar(static_cast<int>(allTopTracks.size()), tracksPage_, curY);
            }
        }

        ImGui::SetCursorPosY(curY + 24.0f);
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        ImGui::EndChild();
        return;
    }

    // =========================================================================
    // =========================================================================
    {
        const auto chartArtists = buildTopArtists(artistsPeriod_);
        const auto chartAlbums = buildTopAlbumsChart(albumsPeriod_);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        const float leftColX = padX;
        const float rightColX = padX + overviewColW + overviewColGap;
        float leftY = curY;
        float rightY = curY;

        // Column headers with guaranteed non-overlapping width for "Топ исполнителей" and "Топ альбомов"
        const float artistsComboW = CalcLastFmPeriodComboWidth(artistsPeriod_, fSmall);
        const float albumsComboW = CalcLastFmPeriodComboWidth(albumsPeriod_, fSmall);

        ImGui::SetCursorPos(ImVec2(leftColX, leftY));
        AddClippedText(dl, fBold, 17.5f, ImGui::GetCursorScreenPos(),
            std::max(100.0f, overviewColW - artistsComboW - 10.0f),
            U32(ColTextPrimary), u8"Топ исполнителей");
        RenderLastFmPeriodCombo("##StatsArtistsPerBtn", "##StatsArtistsPerPopup", artistsPeriod_, fSmall, leftColX + overviewColW, leftY - 2.0f);
        leftY += 36.0f;

        ImGui::SetCursorPos(ImVec2(rightColX, rightY));
        AddClippedText(dl, fBold, 17.5f, ImGui::GetCursorScreenPos(),
            std::max(100.0f, overviewColW - albumsComboW - 10.0f),
            U32(ColTextPrimary), u8"Топ альбомов");
        RenderLastFmPeriodCombo("##StatsAlbumsPerBtn", "##StatsAlbumsPerPopup", albumsPeriod_, fSmall, rightColX + overviewColW, rightY - 2.0f);
        rightY += 36.0f;

        const size_t kShowMax = 8; // 4x2 compact grid per column

        if (chartArtists.empty()) {
            ImGui::SetCursorPos(ImVec2(leftColX, leftY));
            ImGui::PushFont(fBody);
            ImGui::TextColored(ColTextMuted, u8"Нет прослушиваний за выбранный период.");
            ImGui::PopFont();
            leftY += 36.0f;
        } else {
            renderArtistTilesGrid(chartArtists, 0, kShowMax, leftColX, kOverviewCols, overviewTileSz, overviewTileGap, leftY);
            if (chartArtists.size() > kShowMax) {
                const char* moreLbl = u8"Ещё исполнители";
                const ImVec2 mSz = fSmall->CalcTextSizeA(12.5f, 200.0f, 0.0f, moreLbl);
                const float mbW = mSz.x + 22.0f;
                ImGui::SetCursorPos(ImVec2(leftColX + overviewColW - mbW, leftY));
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.06f));
                const ImVec2 bMin = ImGui::GetCursorScreenPos();
                if (ImGui::Button("##MoreArtistsBtn", ImVec2(mbW, 24.0f))) {
                    subView_ = SubView::AllArtists;
                    scrollResetPending_ = true;
                }
                const bool mHov = ImGui::IsItemHovered();
                if (mHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::PopStyleColor(2);
                const ImU32 linkCol = U32(mHov ? ColAccentHover : ColAccent);
                dl->AddText(fSmall, 12.5f, ImVec2(bMin.x + 4.0f, bMin.y + 4.0f), linkCol, moreLbl);
                DrawChevronRight(dl, ImVec2(bMin.x + mbW - 8.0f, bMin.y + 12.0f), 4.0f, linkCol);
                leftY += 28.0f;
            }
        }

        if (chartAlbums.empty()) {
            ImGui::SetCursorPos(ImVec2(rightColX, rightY));
            ImGui::PushFont(fBody);
            ImGui::TextColored(ColTextMuted, u8"Нет прослушиваний за выбранный период.");
            ImGui::PopFont();
            rightY += 36.0f;
        } else {
            renderAlbumTilesGrid(chartAlbums, 0, kShowMax, rightColX, kOverviewCols, overviewTileSz, overviewTileGap, rightY);
            if (chartAlbums.size() > kShowMax) {
                const char* moreLbl = u8"Ещё альбомы";
                const ImVec2 mSz = fSmall->CalcTextSizeA(12.5f, 200.0f, 0.0f, moreLbl);
                const float mbW = mSz.x + 22.0f;
                ImGui::SetCursorPos(ImVec2(rightColX + overviewColW - mbW, rightY));
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.06f));
                const ImVec2 bMin = ImGui::GetCursorScreenPos();
                if (ImGui::Button("##MoreAlbumsBtn", ImVec2(mbW, 24.0f))) {
                    subView_ = SubView::AllAlbums;
                    scrollResetPending_ = true;
                }
                const bool mHov = ImGui::IsItemHovered();
                if (mHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::PopStyleColor(2);
                const ImU32 linkCol = U32(mHov ? ColAccentHover : ColAccent);
                dl->AddText(fSmall, 12.5f, ImVec2(bMin.x + 4.0f, bMin.y + 4.0f), linkCol, moreLbl);
                DrawChevronRight(dl, ImVec2(bMin.x + mbW - 8.0f, bMin.y + 12.0f), 4.0f, linkCol);
                rightY += 28.0f;
            }
        }

        curY = std::max(leftY, rightY) + 20.0f;
    }

    // =========================================================================
    // 3. TOP TRACKS (FULL WIDTH, BLUE->CYAN GRADIENT BAR)
    // =========================================================================
    {
        const auto chartTracks = buildTopTracksChart(tracksPeriod_);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Task #9: Last.fm-style weekly plays counter directly under "Топ треков" heading
        int topTracksWeekPlays = 0;
        {
            std::tm wmTm = nowTm;
            wmTm.tm_mday -= todayDowMon0;
            wmTm.tm_hour = 0;
            wmTm.tm_min = 0;
            wmTm.tm_sec = 0;
            wmTm.tm_isdst = -1;
            const std::time_t wmTt = std::mktime(&wmTm);
            const int64_t wmStart = (wmTt > 0) ? static_cast<int64_t>(wmTt) : 0;
            for (const auto& ev : allEvents) {
                if (ev.timestamp >= wmStart && ev.timestamp <= nowSec) {
                    ++topTracksWeekPlays;
                }
            }
        }
        char weekPlaysLine[96];
        std::snprintf(weekPlaysLine, sizeof(weekPlaysLine), u8"Прослушиваний за эту неделю: %d", topTracksWeekPlays);

        ImGui::SetCursorPos(ImVec2(padX, curY));
        const ImVec2 hPos = ImGui::GetCursorScreenPos();
        AddClippedText(dl, fSmall, 12.5f, hPos, pageW - 180.0f, U32(ColTextSecond), weekPlaysLine);
        AddClippedText(dl, fBold, 18.0f, ImVec2(hPos.x, hPos.y + 19.0f), pageW - 180.0f, U32(ColTextPrimary), u8"Топ треков");
        RenderLastFmPeriodCombo("##StatsTracksPerBtn", "##StatsTracksPerPopup", tracksPeriod_, fSmall, padX + pageW, curY + 14.0f);
        curY += 50.0f;

        if (chartTracks.empty()) {
            ImGui::SetCursorPos(ImVec2(padX, curY));
            ImGui::PushFont(fBody);
            ImGui::TextColored(ColTextMuted, u8"Нет прослушиваний за выбранный период.");
            ImGui::PopFont();
            curY += 36.0f;
        } else {
            renderTopTracksRows(chartTracks, 0, 5, curY);

            curY += 8.0f;
            if (chartTracks.size() > 5) {
                const char* moreLbl = u8"Ещё треки";
                const ImVec2 mSz = fSmall->CalcTextSizeA(13.0f, 200.0f, 0.0f, moreLbl);
                const float mbW = mSz.x + 22.0f;
                ImGui::SetCursorPos(ImVec2(padX + pageW - mbW, curY));
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.06f));
                const ImVec2 bMin = ImGui::GetCursorScreenPos();
                if (ImGui::Button("##MoreTracksBtn", ImVec2(mbW, 24.0f))) {
                    subView_ = SubView::AllTracks;
                    scrollResetPending_ = true;
                }
                const bool mHov = ImGui::IsItemHovered();
                if (mHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::PopStyleColor(2);
                const ImU32 linkCol = U32(mHov ? ColAccentHover : ColAccent);
                dl->AddText(fSmall, 13.0f, ImVec2(bMin.x + 4.0f, bMin.y + 4.0f), linkCol, moreLbl);
                DrawChevronRight(dl, ImVec2(bMin.x + mbW - 8.0f, bMin.y + 12.0f), 4.0f, linkCol);
                curY += 28.0f;
            }
        }
        curY += 22.0f;
    }

    // =========================================================================
    // 4. OVERVIEW SUMMARY HEADER + PERIOD SWITCHER + 3 KPI CARDS
    // =========================================================================
    ImGui::SetCursorPos(ImVec2(padX, curY));
    ImGui::PushFont(fHeader);
    ImGui::TextColored(ColTextPrimary, u8"Статистика прослушиваний");
    ImGui::PopFont();

    const float wPerW = CalcPillButtonWidth(fSmall, u8"Неделя##StPerW", 11.0f);
    const float wPerM = CalcPillButtonWidth(fSmall, u8"Месяц##StPerM", 11.0f);
    const float wPerY = CalcPillButtonWidth(fSmall, u8"Год##StPerY", 11.0f);
    const float wPerA = CalcPillButtonWidth(fSmall, u8"Всё время##StPerA", 11.0f);
    const float periodClusterW = wPerW + wPerM + wPerY + wPerA + 18.0f;
    ImGui::SameLine(std::max(padX + 260.0f, padX + pageW - periodClusterW - 16.0f));
    if (RenderSegmentedPillButton(u8"Неделя##StPerW", period_ == Period::Week, fSmall, 28.0f, 11.0f)) {
        period_ = Period::Week;
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (RenderSegmentedPillButton(u8"Месяц##StPerM", period_ == Period::Month, fSmall, 28.0f, 11.0f)) {
        period_ = Period::Month;
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (RenderSegmentedPillButton(u8"Год##StPerY", period_ == Period::Year, fSmall, 28.0f, 11.0f)) {
        period_ = Period::Year;
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (RenderSegmentedPillButton(u8"Всё время##StPerA", period_ == Period::AllTime, fSmall, 28.0f, 11.0f)) {
        period_ = Period::AllTime;
    }

    curY += 42.0f;

    const float kpiGap = 14.0f;
    const float kpiW = (pageW - kpiGap * 2.0f) / 3.0f;
    const float kpiH = 98.0f;

    auto drawKpiCard = [&](int idx, const char* label, const std::string& mainVal, const std::string& sub) {
        ImGui::SetCursorPos(ImVec2(padX + idx * (kpiW + kpiGap), curY));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const ImVec2 pMax(pMin.x + kpiW, pMin.y + kpiH);
        dl->AddRectFilled(pMin, pMax, U32(ColBgCard), 10.0f);
        dl->AddRect(pMin, pMax, U32(ColBorder), 10.0f, 0, 1.0f);

        AddClippedText(dl, fSmall, 12.0f, ImVec2(pMin.x + 18.0f, pMin.y + 14.0f), kpiW - 36.0f, U32(ColTextSecond), label);
        AddClippedText(dl, fStat, 26.0f, ImVec2(pMin.x + 18.0f, pMin.y + 34.0f), kpiW - 36.0f, U32(ColTextPrimary), mainVal.c_str());
        AddClippedText(dl, fSmall, 12.5f, ImVec2(pMin.x + 18.0f, pMin.y + 68.0f), kpiW - 36.0f, U32(ColTextMuted), sub.c_str());
        ImGui::Dummy(ImVec2(kpiW, kpiH));
    };

    const char* perSuffix = (period_ == Period::Week) ? u8"за неделю"
        : (period_ == Period::Month ? u8"за месяц"
        : (period_ == Period::Year ? u8"за год" : u8"за всё время"));
    drawKpiCard(0,
        u8"ВСЕГО ПРОСЛУШАНО",
        FormatMinutesCompactRu(totalSeconds),
        FormatHoursMinsZeroPad(totalSeconds) + " " + perSuffix);

    drawKpiCard(1,
        u8"САМАЯ ДЛИННАЯ СЕРИЯ",
        std::to_string(longestStreak) + u8" дн.",
        std::to_string(longestStreak) + u8" дней — Самая длинная серия");

    const std::string sessSub = u8"Ср. длительность: " + FormatMinutesCompactRu(avgSessionSec) +
        u8" • Самый долгий: " + FormatMinutesCompactRu(maxSessionSec);
    drawKpiCard(2,
        u8"СЕАНСЫ (> 30 МИН ПАУЗА)",
        std::string(u8"Всего: ") + std::to_string(sessionCount),
        sessSub);

    curY += kpiH + 16.0f;

    // Task #10: Exact calendar-week listened tracks counter (Monday 00:00:00 -> today)
    {
        std::tm weekMonTm = nowTm;
        weekMonTm.tm_mday -= todayDowMon0;
        weekMonTm.tm_hour = 0;
        weekMonTm.tm_min = 0;
        weekMonTm.tm_sec = 0;
        weekMonTm.tm_isdst = -1;
        const std::time_t weekStartTt = std::mktime(&weekMonTm);
        const int64_t weekStartSec = (weekStartTt > 0) ? static_cast<int64_t>(weekStartTt) : 0;

        int thisWeekTrackCount = 0;
        for (const auto& ev : allEvents) {
            if (ev.timestamp >= weekStartSec && ev.timestamp <= nowSec) {
                ++thisWeekTrackCount;
            }
        }

        const std::tm monNormTm = (weekStartTt > 0) ? ToLocalTm(weekStartSec) : nowTm;
        char weekRangeBuf[96];
        std::snprintf(weekRangeBuf, sizeof(weekRangeBuf),
            u8"с пн %02d.%02d по %02d.%02d",
            monNormTm.tm_mday, monNormTm.tm_mon + 1,
            nowTm.tm_mday, nowTm.tm_mon + 1);

        const std::string weekTracksText =
            std::string(u8"За эту неделю прослушано: ") +
            TextUtil::FormatTrackCountRu(static_cast<size_t>(thisWeekTrackCount));

        const float weekBannerH = 54.0f;
        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 wMin = ImGui::GetCursorScreenPos();
        const ImVec2 wMax(wMin.x + pageW, wMin.y + weekBannerH);
        dl->AddRectFilled(wMin, wMax, U32(ColBgCard), 10.0f);
        dl->AddRect(wMin, wMax, U32(ColBorder), 10.0f, 0, 1.0f);
        dl->AddRectFilled(
            ImVec2(wMin.x, wMin.y + 10.0f),
            ImVec2(wMin.x + 4.0f, wMax.y - 10.0f),
            U32(ColGreen), 2.0f);

        const ImVec2 rangeSz = fSmall->CalcTextSizeA(12.5f, 260.0f, 0.0f, weekRangeBuf);
        const float leftMaxW = std::max(160.0f, pageW - rangeSz.x - 56.0f);
        AddClippedText(dl, fBold, 16.0f, ImVec2(wMin.x + 20.0f, wMin.y + (weekBannerH - 17.0f) * 0.5f),
            leftMaxW, U32(ColTextPrimary), weekTracksText.c_str());
        dl->AddText(fSmall, 12.5f,
            ImVec2(wMax.x - rangeSz.x - 20.0f, wMin.y + (weekBannerH - 13.0f) * 0.5f),
            U32(ColTextMuted), weekRangeBuf);

        ImGui::Dummy(ImVec2(pageW, weekBannerH));
        curY += weekBannerH + 14.0f;
    }

    // Kinorium-style «Средний балл оценок» block (tracks + auto/manual albums)
    {
        const RatingSummary ovRatings = computeRatingSummary(0);
        ImGui::SetCursorPos(ImVec2(padX, curY));
        const ImVec2 rp0 = ImGui::GetCursorScreenPos();
        const float rCardH = drawRatingSummaryCard(ImGui::GetWindowDrawList(), rp0, pageW, u8"Средний балл оценок (макс. 10)", ovRatings, 73000);
        ImGui::Dummy(ImVec2(pageW, rCardH));
        curY += rCardH + 16.0f;
    }

    // =========================================================================
    // 4.5 WEEKLY ACTIVITY DOT-MATRIX CHART (ПН..ВС x Н-4..Н-1)
    // =========================================================================
    const float matrixH = 228.0f;
    ImGui::SetCursorPos(ImVec2(padX, curY));
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const ImVec2 pMax(pMin.x + pageW, pMin.y + matrixH);
        dl->AddRectFilled(pMin, pMax, U32(ColBgCard), 10.0f);
        dl->AddRect(pMin, pMax, U32(ColBorder), 10.0f, 0, 1.0f);

        const std::string bigHrs = FormatHoursMinsZeroPad(totalSeconds);
        AddClippedText(dl, fStat, 26.0f, ImVec2(pMin.x + 20.0f, pMin.y + 16.0f), 260.0f, U32(ColTextPrimary), bigHrs.c_str());

        const std::string subLine = FormatPlaysRu(static_cast<int>(events.size())) + u8" • " + FormatAlbumsStatRu(uniqueAlbums.size());
        AddClippedText(dl, fSmall, 13.0f, ImVec2(pMin.x + 20.0f, pMin.y + 49.0f), pageW - 40.0f, U32(ColTextMuted), subLine.c_str());

        static const char* kWeekDays[7] = { u8"ПН", u8"ВТ", u8"СР", u8"ЧТ", u8"ПТ", u8"СБ", u8"ВС" };
        static const char* kWeekLabels[4] = { u8"Н-4", u8"Н-3", u8"Н-2", u8"Н-1" };

        const float leftMargin = 66.0f;
        const float rightMargin = 40.0f;
        const float gridW = std::max(280.0f, pageW - leftMargin - rightMargin);
        const float colStep = gridW / 7.0f;
        const float headerY = pMin.y + 78.0f;
        const float rowStartY = pMin.y + 108.0f;
        const float rowStep = 28.0f;

        for (int c = 0; c < 7; ++c) {
            const float cx = pMin.x + leftMargin + (static_cast<float>(c) + 0.5f) * colStep;
            const ImVec2 lsz = fSmall->CalcTextSizeA(12.0f, 60.0f, 0.0f, kWeekDays[c]);
            dl->AddText(fSmall, 12.0f, ImVec2(cx - lsz.x * 0.5f, headerY), U32(ColTextSecond), kWeekDays[c]);
        }

        const ImVec2 mp = ImGui::GetMousePos();
        for (int r = 0; r < 4; ++r) {
            const float ry = rowStartY + static_cast<float>(r) * rowStep;
            dl->AddText(fSmall, 12.0f, ImVec2(pMin.x + 20.0f, ry - 7.0f), U32(ColTextMuted), kWeekLabels[r]);

            for (int c = 0; c < 7; ++c) {
                const size_t idx = static_cast<size_t>(r * 7 + c);
                const DayBucket& db = gridDays[idx];
                const float cx = pMin.x + leftMargin + (static_cast<float>(c) + 0.5f) * colStep;
                const bool isSelected = (!selectedDayKey_.empty() && selectedDayKey_ == db.dateKey);

                float dotR = 3.0f;
                ImU32 dotCol = IM_COL32(62, 74, 92, 180);
                if (db.playCount > 0) {
                    const float norm = std::clamp(static_cast<float>(db.totalSeconds / maxDaySeconds), 0.2f, 1.0f);
                    dotR = 5.5f + norm * 6.5f;
                    dotCol = U32(ColAccent);
                    // Subtle outer halo ring
                    dl->AddCircle(ImVec2(cx, ry), dotR + 3.5f, IM_COL32(59, 130, 246, isSelected ? 220 : 120), 24, isSelected ? 2.0f : 1.2f);
                }
                dl->AddCircleFilled(ImVec2(cx, ry), dotR, dotCol, 24);

                const float hitR = 14.0f;
                const bool hov = (mp.x >= cx - hitR && mp.x <= cx + hitR && mp.y >= ry - hitR && mp.y <= ry + hitR &&
                    ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem));
                if (hov) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    const int mins = static_cast<int>(std::llround(db.totalSeconds / 60.0));
                    ImGui::BeginTooltip();
                    ImGui::Text("%s • %d %s", db.displayRu.c_str(), mins, u8"мин (нажмите для деталей)");
                    ImGui::EndTooltip();
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        if (selectedDayKey_ == db.dateKey) selectedDayKey_.clear();
                        else selectedDayKey_ = db.dateKey;
                    }
                }
            }
        }
        ImGui::Dummy(ImVec2(pageW, matrixH));
    }

    curY += matrixH + 18.0f;

    // =========================================================================
    // 4.8 ACTIVITY FEED SECTION (moved BELOW Top Tracks)
    // =========================================================================
    const float actRowH = 44.0f;
    const size_t visibleActCount = std::min<size_t>(activityRows.size(), 12);
    const float actH = 56.0f + std::max<size_t>(1, visibleActCount) * actRowH + 12.0f;
    ImGui::SetCursorPos(ImVec2(padX, curY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##StatsActivityCard", ImVec2(pageW, actH), ImGuiChildFlags_Border,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    {
        const std::string actTitle = selectedDayKey_.empty()
            ? (std::string(u8"Активность — прослушано: ") + std::to_string(playedCountInFeed) + u8" • оценено: " + std::to_string(ratedCountTotal))
            : (std::string(u8"Активность за ") + selectedDayKey_ + u8" • прослушано: " + std::to_string(playedCountInFeed) + u8" • оценено: " + std::to_string(ratedCountTotal));

        ImGui::SetCursorPos(ImVec2(18.0f, 15.0f));
        ImGui::PushFont(fBold);
        ImGui::TextColored(ColTextPrimary, "%s", actTitle.c_str());
        ImGui::PopFont();

        const float wActAll = CalcPillButtonWidth(fSmall, u8"Все##ActAll", 10.0f);
        const float wActTrk = CalcPillButtonWidth(fSmall, u8"Треки##ActTrk", 10.0f);
        const float wActAlb = CalcPillButtonWidth(fSmall, u8"Альбомы##ActAlb", 10.0f);
        const float wActOst = CalcPillButtonWidth(fSmall, u8"Саундтреки##ActOst", 10.0f);
        const float wActRat = CalcPillButtonWidth(fSmall, u8"Оценённые##ActRat", 10.0f);
        const float filterW = wActAll + wActTrk + wActAlb + wActOst + wActRat + 20.0f;
        const float filterStartX = std::max(280.0f, pageW - filterW - 16.0f);
        ImGui::SetCursorPos(ImVec2(filterStartX, 11.0f));
        if (RenderSegmentedPillButton(u8"Все##ActAll", activityFilter_ == ActivityFilter::All, fSmall, 26.0f, 10.0f)) {
            activityFilter_ = ActivityFilter::All;
        }
        ImGui::SameLine(0.0f, 5.0f);
        if (RenderSegmentedPillButton(u8"Треки##ActTrk", activityFilter_ == ActivityFilter::Tracks, fSmall, 26.0f, 10.0f)) {
            activityFilter_ = ActivityFilter::Tracks;
        }
        ImGui::SameLine(0.0f, 5.0f);
        if (RenderSegmentedPillButton(u8"Альбомы##ActAlb", activityFilter_ == ActivityFilter::Albums, fSmall, 26.0f, 10.0f)) {
            activityFilter_ = ActivityFilter::Albums;
        }
        ImGui::SameLine(0.0f, 5.0f);
        if (RenderSegmentedPillButton(u8"Саундтреки##ActOst", activityFilter_ == ActivityFilter::Soundtracks, fSmall, 26.0f, 10.0f)) {
            activityFilter_ = ActivityFilter::Soundtracks;
        }
        ImGui::SameLine(0.0f, 5.0f);
        if (RenderSegmentedPillButton(u8"Оценённые##ActRat", activityFilter_ == ActivityFilter::Rated, fSmall, 26.0f, 10.0f)) {
            activityFilter_ = ActivityFilter::Rated;
        }

        ImDrawList* adl = ImGui::GetWindowDrawList();
        const ImVec2 aWin = ImGui::GetWindowPos();

        struct PendingHistoryDelete {
            std::string trackPath;
            int64_t timestamp = 0;
            int oldRating = 0;
            int newRating = 0;
        };
        PendingHistoryDelete pendingDelete{};
        bool hasPendingDelete = false;

        if (activityRows.empty()) {
            ImGui::SetCursorPos(ImVec2(18.0f, 58.0f));
            ImGui::PushFont(fBody);
            ImGui::TextColored(ColTextMuted, u8"Пока нет записей прослушиваний за выбранный период. Включите трек и послушайте нужное время.");
            ImGui::PopFont();
        } else {
            for (size_t i = 0; i < visibleActCount; ++i) {
                const auto& row = activityRows[i];
                const float ry = 48.0f + static_cast<float>(i) * actRowH;
                ImGui::SetCursorPos(ImVec2(14.0f, ry));
                ImGui::PushID(static_cast<int>(i));
                const ImVec2 rMin(aWin.x + 14.0f, aWin.y + ry);
                const float rW = pageW - 28.0f;
                const float rH = actRowH - 4.0f;
                const ImVec2 rMax(rMin.x + rW, rMin.y + rH);

                // Compute rating history pills layout (chronological, left of current rating badge)
                float curBadgeW = 0.0f;
                if (row.rating > 0) {
                    char rBuf[8];
                    std::snprintf(rBuf, sizeof(rBuf), "%d", row.rating);
                    const ImVec2 rSz = fBold->CalcTextSizeA(12.0f, 100.0f, 0.0f, rBuf);
                    curBadgeW = std::max(44.0f, 24.0f + rSz.x);
                }

                struct HistPillLayout {
                    RatingChangeEntry entry;
                    float x = 0.0f;
                    float w = 0.0f;
                    std::string label;
                };
                std::vector<HistPillLayout> histPills;
                float pillsTotalW = 0.0f;
                if (!row.isAlbum && !row.trackPath.empty() && row.rating > 0) {
                    const std::string normRowPath = TextUtil::NormalizePathForCompare(row.trackPath);
                    auto hIt = ratingHistoryByPath.find(normRowPath);
                    if (hIt != ratingHistoryByPath.end() && !hIt->second.empty()) {
                        const auto& vec = hIt->second;
                        const size_t maxShow = 4;
                        const size_t startIdx = (vec.size() > maxShow) ? (vec.size() - maxShow) : 0;
                        float cursorRight = rMax.x - 56.0f - curBadgeW - 8.0f;
                        // Iterate newest-to-oldest from right to left, then reverse so oldest is left and newest is strictly furthest right
                        for (size_t hi = vec.size(); hi > startIdx; --hi) {
                            const auto& entry = vec[hi - 1];
                            char pText[64];
                            std::snprintf(pText, sizeof(pText), u8"%d → %d", entry.oldRating, entry.newRating);
                            const ImVec2 pSz = fBold->CalcTextSizeA(12.0f, 160.0f, 0.0f, pText);
                            const float pw = pSz.x + 40.0f; // vector star + padding + close '×'
                            if (cursorRight - pw < rMin.x + 240.0f) break;
                            HistPillLayout pl;
                            pl.entry = entry;
                            pl.x = cursorRight - pw;
                            pl.w = pw;
                            pl.label = pText;
                            histPills.push_back(std::move(pl));
                            cursorRight -= (pw + 6.0f);
                            pillsTotalW += (pw + 6.0f);
                        }
                        std::reverse(histPills.begin(), histPills.end());
                    }
                }

                // Track row interaction (ImGui::Selectable: double-click plays, right-click opens full track context menu)
                const float rowClickW = std::max(80.0f, rW - (histPills.empty() ? 0.0f : (pillsTotalW + curBadgeW + 64.0f)));
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));
                ImGui::SetNextItemAllowOverlap();
                ImGui::Selectable("##ActRow", false,
                    ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                    ImVec2(rowClickW, rH));
                ImGui::PopStyleColor(3);
                const bool hov = ImGui::IsItemHovered();
                const bool dbl = hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                const bool rightClk = hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
                if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

                if (dbl) {
                    if (row.isAlbum && onOpenAlbum) {
                        onOpenAlbum(row.albumTitle, row.albumArtist);
                    } else if (!row.trackPath.empty() && onPlayTrack) {
                        onPlayTrack(row.trackPath);
                    }
                }

                if (!row.isAlbum && !row.trackPath.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    ImGui::SetDragDropPayload("TRACK_PATH", row.trackPath.c_str(), row.trackPath.size() + 1);
                    ImGui::EndDragDropSource();
                }

                if (!row.isAlbum && !row.trackPath.empty() && onTrackContextMenu) {
                    onTrackContextMenu(row.trackPath, rightClk);
                }

                const unsigned int rowAnimKey = ImGui::GetID("##ActRowAnim");
                float& hAnim = hoverAnim_[rowAnimKey];
                hAnim += ((hov ? 1.0f : 0.0f) - hAnim) * hoverSpeed;
                const ImVec4 bgVec(
                    ColBgInner.x + (ColBgCardHover.x - ColBgInner.x) * hAnim,
                    ColBgInner.y + (ColBgCardHover.y - ColBgInner.y) * hAnim,
                    ColBgInner.z + (ColBgCardHover.z - ColBgInner.z) * hAnim,
                    1.0f);

                adl->AddRectFilled(rMin, rMax, U32(bgVec), 7.0f);
                DrawCoverRounded(textures, adl, row.coverPath,
                    ImVec2(rMin.x + 8.0f, rMin.y + 5.0f),
                    ImVec2(rMin.x + 38.0f, rMin.y + 35.0f), 5.0f, row.trackPath);

                const float rightReserve = 128.0f + pillsTotalW;
                const float textW = std::max(80.0f, rW - 50.0f - rightReserve);
                AddClippedText(adl, fBold, 15.0f, ImVec2(rMin.x + 48.0f, rMin.y + 3.0f), textW, U32(ColTextPrimary), row.title.c_str());
                AddClippedText(adl, fSmall, 13.0f, ImVec2(rMin.x + 48.0f, rMin.y + 21.0f), textW, U32(ColTextMuted), row.subtitle.c_str());

                // Render chronological rating history pills with hover tooltip & delete '×'
                for (size_t pi = 0; pi < histPills.size(); ++pi) {
                    const auto& pl = histPills[pi];
                    const float py = rMin.y + 9.0f;
                    const float ph = 22.0f;
                    const ImVec2 pMin(pl.x, py);
                    const ImVec2 pMax(pl.x + pl.w, py + ph);
                    const ImVec4 base = RatingColor(pl.entry.newRating);

                    ImGui::PushID(static_cast<int>(9000 + pi));
                    const float rmW = 18.0f;
                    ImGui::SetCursorScreenPos(pMin);
                    ImGui::InvisibleButton("##HistPillHit", ImVec2(std::max(24.0f, pl.w - rmW), ph));
                    const bool pillHov = ImGui::IsItemHovered();
                    if (pillHov) {
                        const std::string tip = FormatChangedTimestampRu(pl.entry.timestamp);
                        ImGui::SetTooltip("%s", tip.c_str());
                    }

                    ImGui::SetCursorScreenPos(ImVec2(pMax.x - rmW, py));
                    ImGui::InvisibleButton("##HistPillDel", ImVec2(rmW, ph));
                    const bool delHov = ImGui::IsItemHovered();
                    if (delHov) {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        ImGui::SetTooltip(u8"Удалить запись из истории");
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                            pendingDelete = { pl.entry.trackPath, pl.entry.timestamp, pl.entry.oldRating, pl.entry.newRating };
                            hasPendingDelete = true;
                        }
                    }

                    const float fillAlpha = (pillHov || delHov) ? 0.34f : 0.22f;
                    const ImU32 pFill = ImGui::ColorConvertFloat4ToU32(ImVec4(base.x * fillAlpha, base.y * fillAlpha, base.z * fillAlpha, 0.94f));
                    const ImU32 pBrd = ImGui::ColorConvertFloat4ToU32(ImVec4(base.x, base.y, base.z, (pillHov || delHov) ? 0.85f : 0.55f));
                    const ImU32 pFg = U32(base);
                    adl->AddRectFilled(pMin, pMax, pFill, 11.0f);
                    adl->AddRect(pMin, pMax, pBrd, 11.0f, 0, 1.0f);

                    DrawStarFilled(adl, ImVec2(pMin.x + 12.0f, pMin.y + ph * 0.5f), 4.8f, pFg);
                    {
                        char oldBuf[16], newBuf[16];
                        std::snprintf(oldBuf, sizeof(oldBuf), "%d", pl.entry.oldRating);
                        std::snprintf(newBuf, sizeof(newBuf), "%d", pl.entry.newRating);
                        const char* arrowTxt = u8" → ";
                        const ImVec2 oldSz = fBold->CalcTextSizeA(12.0f, 60.0f, 0.0f, oldBuf);
                        const ImVec2 arrSz = fBold->CalcTextSizeA(12.0f, 60.0f, 0.0f, arrowTxt);
                        const float txY = pMin.y + (ph - oldSz.y) * 0.5f - 0.5f;
                        const ImU32 oldCol = U32(pl.entry.oldRating > 0 ? RatingColor(pl.entry.oldRating) : ColTextMuted);
                        const ImU32 newCol = U32(RatingColor(pl.entry.newRating));
                        float txX = pMin.x + 21.0f;
                        adl->AddText(fBold, 12.0f, ImVec2(txX, txY), oldCol, oldBuf);
                        txX += oldSz.x;
                        adl->AddText(fBold, 12.0f, ImVec2(txX, txY), U32(ColTextSecond), arrowTxt);
                        txX += arrSz.x;
                        adl->AddText(fBold, 12.0f, ImVec2(txX, txY), newCol, newBuf);
                    }

                    const ImVec2 xSz = fSmall->CalcTextSizeA(11.0f, 20.0f, 0.0f, u8"×");
                    adl->AddText(fSmall, 11.0f,
                        ImVec2(pMax.x - rmW * 0.5f - xSz.x * 0.5f, pMin.y + (ph - xSz.y) * 0.5f - 0.5f),
                        delHov ? IM_COL32_WHITE : IM_COL32(200, 210, 224, 210), u8"×");
                    ImGui::PopID();
                }

                if (row.rating > 0) {
                    DrawRatingBadge(adl, fBold, 12.0f, ImVec2(rMax.x - 56.0f, rMin.y + 9.0f), row.rating);
                }

                const ImVec2 dsz = fSmall->CalcTextSizeA(12.5f, 80.0f, 0.0f, row.durationText.c_str());
                adl->AddText(fSmall, 12.5f, ImVec2(rMax.x - 12.0f - dsz.x, rMin.y + 12.0f), U32(ColTextSecond), row.durationText.c_str());
                ImGui::PopID();
            }
        }

        if (hasPendingDelete) {
            library.RemoveRatingHistoryEntry(
                pendingDelete.trackPath,
                pendingDelete.timestamp,
                pendingDelete.oldRating,
                pendingDelete.newRating);
        }
    }
    ImGui::EndChild();

    curY += actH + 18.0f;

    // =========================================================================
    // 5. THREE CHARTS ROW: Genres Donut | 24h Activity Dial | Decades Bars
    // =========================================================================
    const float chartGap = 14.0f;
    const float chartW = (pageW - chartGap * 2.0f) / 3.0f;
    const float chartH = 236.0f;

    // 5a. Genres Donut Chart
    ImGui::SetCursorPos(ImVec2(padX, curY));
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const ImVec2 pMax(pMin.x + chartW, pMin.y + chartH);
        dl->AddRectFilled(pMin, pMax, U32(ColBgCard), 10.0f);
        dl->AddRect(pMin, pMax, U32(ColBorder), 10.0f, 0, 1.0f);
        AddClippedText(dl, fBold, 15.0f, ImVec2(pMin.x + 18.0f, pMin.y + 14.0f), chartW - 36.0f, U32(ColTextPrimary), u8"Жанры");

        std::vector<std::pair<std::string, int>> genres(genreCounts.begin(), genreCounts.end());
        std::sort(genres.begin(), genres.end(), [](const auto& a, const auto& b) {
            return a.second > b.second;
        });
        int totalG = 0;
        for (const auto& g : genres) totalG += g.second;

        const ImVec2 center(pMin.x + 80.0f, pMin.y + 132.0f);
        const float outerR = 54.0f;
        const float innerR = 36.0f;

        if (genres.empty() || totalG == 0) {
            dl->AddCircle(center, (outerR + innerR) * 0.5f, IM_COL32(36, 46, 60, 255), 48, outerR - innerR);
            const ImVec2 csz = fSmall->CalcTextSizeA(12.0f, 80.0f, 0.0f, u8"0 жанр.");
            dl->AddText(fSmall, 12.0f, ImVec2(center.x - csz.x * 0.5f, center.y - csz.y * 0.5f), U32(ColTextMuted), u8"0 жанр.");
        } else {
            const float kTwoPi = 6.283185307f;
            const size_t drawCount = std::min<size_t>(genres.size(), kGenrePalette.size());
            const ImVec2 mp = ImGui::GetIO().MousePos;
            const bool winHov = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);

            // Detect hovered sector via polar coordinates OR hovered legend row
            int hoveredGenreIdx = -1;
            {
                const float mdx = mp.x - center.x;
                const float mdy = mp.y - center.y;
                const float dist = std::sqrt(mdx * mdx + mdy * mdy);
                if (winHov && dist >= innerR - 4.0f && dist <= outerR + 6.0f) {
                    float ang = std::atan2(mdy, mdx) + 1.5707963f;
                    if (ang < 0.0f) ang += kTwoPi;
                    if (ang >= kTwoPi) ang -= kTwoPi;
                    float acc = 0.0f;
                    for (size_t i = 0; i < drawCount; ++i) {
                        const float sweep = (static_cast<float>(genres[i].second) / static_cast<float>(totalG)) * kTwoPi;
                        if (ang >= acc && ang <= acc + sweep) {
                            hoveredGenreIdx = static_cast<int>(i);
                            break;
                        }
                        acc += sweep;
                    }
                }
            }

            const float legX = pMin.x + 150.0f;
            const float legStartY = pMin.y + 66.0f;
            const float maxLegW = std::max(60.0f, chartW - 164.0f);
            const size_t legCount = std::min<size_t>(genres.size(), 6);
            if (winHov && hoveredGenreIdx < 0) {
                for (size_t i = 0; i < legCount; ++i) {
                    const float ry = legStartY + static_cast<float>(i) * 22.0f;
                    if (mp.x >= legX - 4.0f && mp.x <= legX + maxLegW + 4.0f && mp.y >= ry - 2.0f && mp.y <= ry + 19.0f) {
                        hoveredGenreIdx = static_cast<int>(i);
                        break;
                    }
                }
            }

            float angle = -1.5707963f;
            for (size_t i = 0; i < drawCount; ++i) {
                const float sweep = (static_cast<float>(genres[i].second) / static_cast<float>(totalG)) * kTwoPi;
                const int segs = std::max(6, static_cast<int>(sweep * 14.0f));
                const bool isHov = (hoveredGenreIdx == static_cast<int>(i));
                const float thick = (outerR - innerR) + (isHov ? 4.5f : 0.0f);
                const float midR = (outerR + innerR) * 0.5f + (isHov ? 1.5f : 0.0f);
                dl->PathArcTo(center, midR, angle, angle + sweep, segs);
                dl->PathStroke(kGenrePalette[i], 0, thick);
                angle += sweep;
            }
            char midBuf[32];
            std::snprintf(midBuf, sizeof(midBuf), "%zu\n\xD0\xB6\xD0\xB0\xD0\xBD\xD1\x80.", genres.size());
            const ImVec2 msz = fBold->CalcTextSizeA(13.0f, 80.0f, 0.0f, midBuf);
            dl->AddText(fBold, 13.0f, ImVec2(center.x - msz.x * 0.5f, center.y - msz.y * 0.5f), U32(ColTextPrimary), midBuf);

            // Legend with hover highlight
            for (size_t i = 0; i < legCount; ++i) {
                const float ly = legStartY + static_cast<float>(i) * 22.0f;
                const bool isHov = (hoveredGenreIdx == static_cast<int>(i));
                if (isHov) {
                    dl->AddRectFilled(ImVec2(legX - 4.0f, ly - 2.0f), ImVec2(legX + maxLegW + 2.0f, ly + 18.0f), IM_COL32(255, 255, 255, 18), 4.0f);
                }
                const int pct = static_cast<int>(std::lround(100.0 * genres[i].second / totalG));
                dl->AddCircleFilled(ImVec2(legX + 4.0f, ly + 8.0f), isHov ? 5.0f : 4.0f, kGenrePalette[i], 12);
                const std::string line = genres[i].first + " (" + std::to_string(pct) + "%)";
                AddClippedText(dl, fSmall, 12.0f, ImVec2(legX + 14.0f, ly), maxLegW - 14.0f, U32(isHov ? ColTextPrimary : ColTextSecond), line.c_str());
            }

            // Rich hover tooltip listing top listened tracks in the hovered genre
            if (hoveredGenreIdx >= 0 && static_cast<size_t>(hoveredGenreIdx) < genres.size()) {
                const auto& gPair = genres[static_cast<size_t>(hoveredGenreIdx)];
                const int pct = static_cast<int>(std::lround(100.0 * gPair.second / totalG));
                ImGui::BeginTooltip();
                ImGui::PushFont(fBold);
                ImGui::TextColored(ColTextPrimary, u8"%s — %d%% (%d просл.)", gPair.first.c_str(), pct, gPair.second);
                ImGui::PopFont();

                auto gtIt = genreTrackMaps.find(gPair.first);
                if (gtIt != genreTrackMaps.end() && !gtIt->second.empty()) {
                    std::vector<HourTrackStat> topGenreTracks;
                    topGenreTracks.reserve(gtIt->second.size());
                    for (const auto& kv : gtIt->second) topGenreTracks.push_back(kv.second);
                    std::sort(topGenreTracks.begin(), topGenreTracks.end(), [](const HourTrackStat& a, const HourTrackStat& b) {
                        if (a.playCount != b.playCount) return a.playCount > b.playCount;
                        return a.title < b.title;
                    });
                    const size_t showN = std::min<size_t>(topGenreTracks.size(), 8);
                    ImGui::Dummy(ImVec2(0.0f, 4.0f));
                    ImDrawList* tipDl = ImGui::GetWindowDrawList();
                    for (size_t ti = 0; ti < showN; ++ti) {
                        const auto& gt = topGenreTracks[ti];
                        const ImVec2 rowStart = ImGui::GetCursorScreenPos();
                        const float tipRowW = 290.0f;
                        const float tipRowH = 36.0f;
                        ImGui::Dummy(ImVec2(tipRowW, tipRowH));
                        DrawCoverRounded(textures, tipDl, gt.coverPath,
                            ImVec2(rowStart.x, rowStart.y + 2.0f),
                            ImVec2(rowStart.x + 32.0f, rowStart.y + 34.0f), 4.0f, gt.trackPath);
                        AddClippedText(tipDl, fBold, 12.5f, ImVec2(rowStart.x + 40.0f, rowStart.y + 2.0f), 202.0f, U32(ColTextPrimary), gt.title.c_str());
                        AddClippedText(tipDl, fSmall, 11.0f, ImVec2(rowStart.x + 40.0f, rowStart.y + 19.0f), 202.0f, U32(ColTextMuted), gt.artist.c_str());
                        char cBuf[24];
                        std::snprintf(cBuf, sizeof(cBuf), u8"×%d", gt.playCount);
                        const ImVec2 cSz = fSmall->CalcTextSizeA(11.5f, 48.0f, 0.0f, cBuf);
                        tipDl->AddText(fSmall, 11.5f, ImVec2(rowStart.x + tipRowW - cSz.x - 4.0f, rowStart.y + 10.0f), U32(ColAccentHover), cBuf);
                    }
                }
                ImGui::EndTooltip();
            }
        }
        ImGui::Dummy(ImVec2(chartW, chartH));
    }

    // 5b. 24-Hour Activity Clock Dial
    ImGui::SetCursorPos(ImVec2(padX + chartW + chartGap, curY));
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const ImVec2 pMax(pMin.x + chartW, pMin.y + chartH);
        dl->AddRectFilled(pMin, pMax, U32(ColBgCard), 10.0f);
        dl->AddRect(pMin, pMax, U32(ColBorder), 10.0f, 0, 1.0f);
        AddClippedText(dl, fBold, 15.0f, ImVec2(pMin.x + 18.0f, pMin.y + 14.0f), chartW - 36.0f, U32(ColTextPrimary), u8"Часы активности (24ч)");

        const ImVec2 center(pMin.x + chartW * 0.5f, pMin.y + 124.0f);
        const float outerR = 72.0f;
        const float innerR = 26.0f;

        int maxHourCnt = 0;
        int peakHour = 0;
        for (int h = 0; h < 24; ++h) {
            if (hourCounts[static_cast<size_t>(h)] > maxHourCnt) {
                maxHourCnt = hourCounts[static_cast<size_t>(h)];
                peakHour = h;
            }
        }

        const float kTwoPi = 6.283185307f;
        const float slice = kTwoPi / 24.0f;

        // Detect hovered hour wedge directly from mouse polar coordinates
        int hoveredHour = -1;
        const ImVec2 mp = ImGui::GetIO().MousePos;
        const float mdx = mp.x - center.x;
        const float mdy = mp.y - center.y;
        const float dist = std::sqrt(mdx * mdx + mdy * mdy);
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
            dist >= innerR && dist <= outerR + 6.0f) {
            float ang = std::atan2(mdy, mdx) + 1.5707963f; // 0 at 12 o'clock (00:00)
            if (ang < 0.0f) ang += kTwoPi;
            if (ang >= kTwoPi) ang -= kTwoPi;
            hoveredHour = std::clamp(static_cast<int>(ang / slice), 0, 23);
        }

        for (int h = 0; h < 24; ++h) {
            const float a0 = -1.5707963f + static_cast<float>(h) * slice;
            const float a1 = a0 + slice - 0.03f;
            const int cnt = hourCounts[static_cast<size_t>(h)];
            const float rOut = (maxHourCnt > 0 && cnt > 0)
                ? (innerR + (outerR - innerR) * (0.35f + 0.65f * static_cast<float>(cnt) / static_cast<float>(maxHourCnt)))
                : outerR;
            const bool isHov = (h == hoveredHour);
            ImU32 fill = (cnt > 0)
                ? (isHov ? IM_COL32(96, 165, 250, 255) : U32(ColAccent))
                : (isHov ? IM_COL32(52, 66, 88, 240) : IM_COL32(28, 36, 48, 220));

            ImVec2 quad[4] = {
                ImVec2(center.x + std::cos(a0) * innerR, center.y + std::sin(a0) * innerR),
                ImVec2(center.x + std::cos(a0) * rOut,   center.y + std::sin(a0) * rOut),
                ImVec2(center.x + std::cos(a1) * rOut,   center.y + std::sin(a1) * rOut),
                ImVec2(center.x + std::cos(a1) * innerR, center.y + std::sin(a1) * innerR)
            };
            dl->AddQuadFilled(quad[0], quad[1], quad[2], quad[3], fill);
        }

        if (hoveredHour >= 0) {
            const size_t hIdx = static_cast<size_t>(hoveredHour);
            const int cnt = hourCounts[hIdx];
            const long long mins = static_cast<long long>(std::llround(hourSeconds[hIdx] / 60.0));
            ImGui::BeginTooltip();
            ImGui::PushFont(fBold);
            ImGui::TextColored(ColTextPrimary, u8"Час %02d:00 — %d треков • %lld мин", hoveredHour, cnt, mins);
            ImGui::PopFont();

            const auto& hMap = hourTrackMaps[hIdx];
            if (!hMap.empty()) {
                std::vector<HourTrackStat> topHourTracks;
                topHourTracks.reserve(hMap.size());
                for (const auto& kv : hMap) topHourTracks.push_back(kv.second);
                std::sort(topHourTracks.begin(), topHourTracks.end(), [](const HourTrackStat& a, const HourTrackStat& b) {
                    if (a.playCount != b.playCount) return a.playCount > b.playCount;
                    return a.title < b.title;
                });
                const size_t showN = std::min<size_t>(topHourTracks.size(), 8);
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
                ImDrawList* tipDl = ImGui::GetWindowDrawList();
                for (size_t ti = 0; ti < showN; ++ti) {
                    const auto& ht = topHourTracks[ti];
                    const ImVec2 rowStart = ImGui::GetCursorScreenPos();
                    const float tipRowW = 290.0f;
                    const float tipRowH = 36.0f;
                    ImGui::Dummy(ImVec2(tipRowW, tipRowH));
                    DrawCoverRounded(textures, tipDl, ht.coverPath,
                        ImVec2(rowStart.x, rowStart.y + 2.0f),
                        ImVec2(rowStart.x + 32.0f, rowStart.y + 34.0f), 4.0f, ht.trackPath);
                    AddClippedText(tipDl, fBold, 12.5f, ImVec2(rowStart.x + 40.0f, rowStart.y + 2.0f), 202.0f, U32(ColTextPrimary), ht.title.c_str());
                    AddClippedText(tipDl, fSmall, 11.0f, ImVec2(rowStart.x + 40.0f, rowStart.y + 19.0f), 202.0f, U32(ColTextMuted), ht.artist.c_str());
                    char cBuf[24];
                    std::snprintf(cBuf, sizeof(cBuf), u8"×%d", ht.playCount);
                    const ImVec2 cSz = fSmall->CalcTextSizeA(11.5f, 48.0f, 0.0f, cBuf);
                    tipDl->AddText(fSmall, 11.5f, ImVec2(rowStart.x + tipRowW - cSz.x - 4.0f, rowStart.y + 10.0f), U32(ColAccentHover), cBuf);
                }
            }
            ImGui::EndTooltip();
        }

        dl->AddCircleFilled(center, innerR, U32(ColBgCard), 32);
        dl->AddCircle(center, outerR, IM_COL32(38, 48, 64, 180), 48, 1.0f);

        auto drawClockNum = [&](const char* txt, float ox, float oy) {
            const ImVec2 sz = fSmall->CalcTextSizeA(11.0f, 30.0f, 0.0f, txt);
            dl->AddText(fSmall, 11.0f, ImVec2(center.x + ox - sz.x * 0.5f, center.y + oy - sz.y * 0.5f), U32(ColTextSecond), txt);
        };
        drawClockNum("00", 0.0f, -15.0f);
        drawClockNum("06", 15.0f, 0.0f);
        drawClockNum("12", 0.0f, 15.0f);
        drawClockNum("18", -15.0f, 0.0f);

        char peakBuf[96];
        if (maxHourCnt > 0) {
            std::snprintf(peakBuf, sizeof(peakBuf), u8"Пиковый час: %02d:00 (%d просл.)", peakHour, maxHourCnt);
        } else {
            std::snprintf(peakBuf, sizeof(peakBuf), u8"Пиковый час: —");
        }
        AddClippedText(dl, fSmall, 12.0f, ImVec2(pMin.x + 18.0f, pMax.y - 26.0f), chartW - 36.0f, U32(ColTextSecond), peakBuf);
        ImGui::Dummy(ImVec2(chartW, chartH));
    }

    // 5c. Music by Decades (Interactive Segmented Green Bars with 32x32 mini-cover tooltip)
    ImGui::SetCursorPos(ImVec2(padX + (chartW + chartGap) * 2.0f, curY));
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const ImVec2 pMax(pMin.x + chartW, pMin.y + chartH);
        dl->AddRectFilled(pMin, pMax, U32(ColBgCard), 10.0f);
        dl->AddRect(pMin, pMax, U32(ColBorder), 10.0f, 0, 1.0f);
        AddClippedText(dl, fBold, 15.0f, ImVec2(pMin.x + 18.0f, pMin.y + 14.0f), chartW - 36.0f, U32(ColTextPrimary), u8"Музыка по десятилетиям");

        static const char* kDecLabels[kDecadeCount] = {
            u8"До 1950", "1950s", "1960s", "1970s", "1980s", "1990s", "2000s", "2010s", u8"2020е"
        };
        int maxDec = 1;
        for (int cnt : decadeCounts) {
            if (cnt > maxDec) maxDec = cnt;
        }

        const float barLeft = pMin.x + 76.0f;
        const float barRight = pMax.x - 38.0f;
        const float barTotalW = std::max(60.0f, barRight - barLeft);
        constexpr int kSegs = 22;
        const float segGap = 2.0f;
        const float segW = std::max(2.0f, (barTotalW - segGap * (kSegs - 1)) / static_cast<float>(kSegs));
        const float decRowStep = 20.0f;
        const ImVec2 mp = ImGui::GetIO().MousePos;

        int hoveredDec = -1;
        for (int i = 0; i < static_cast<int>(kDecadeCount); ++i) {
            const float ry = pMin.y + 42.0f + static_cast<float>(i) * decRowStep;
            const bool isHov = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                               (mp.x >= pMin.x + 10.0f && mp.x <= pMax.x - 10.0f &&
                                mp.y >= ry - 2.0f && mp.y < ry + decRowStep - 2.0f);
            if (isHov) {
                hoveredDec = i;
                dl->AddRectFilled(ImVec2(pMin.x + 10.0f, ry - 2.0f), ImVec2(pMax.x - 10.0f, ry + 15.0f), IM_COL32(255, 255, 255, 16), 4.0f);
            }

            dl->AddText(fSmall, 11.5f, ImVec2(pMin.x + 18.0f, ry - 1.0f), U32(isHov ? ColTextPrimary : ColTextSecond), kDecLabels[i]);

            const int cnt = decadeCounts[static_cast<size_t>(i)];
            const int litSegs = (cnt > 0) ? std::max(1, static_cast<int>(std::lround(static_cast<float>(cnt) / static_cast<float>(maxDec) * kSegs))) : 0;

            for (int s = 0; s < kSegs; ++s) {
                const float sx = barLeft + static_cast<float>(s) * (segW + segGap);
                const ImU32 col = (s < litSegs) ? U32(ColGreen) : IM_COL32(28, 36, 48, 220);
                dl->AddRectFilled(ImVec2(sx, ry + 1.0f), ImVec2(sx + segW, ry + 11.0f), col, 1.5f);
            }
            char cbuf[16];
            std::snprintf(cbuf, sizeof(cbuf), "%d", cnt);
            dl->AddText(fSmall, 11.5f, ImVec2(barRight + 10.0f, ry - 1.0f), U32(cnt > 0 ? ColTextPrimary : ColTextMuted), cbuf);
        }

        if (hoveredDec >= 0 && decadeCounts[static_cast<size_t>(hoveredDec)] > 0) {
            std::vector<DecadeTrackStat> topDec;
            const auto& dmap = decadeTrackMaps[static_cast<size_t>(hoveredDec)];
            topDec.reserve(dmap.size());
            for (const auto& kv : dmap) topDec.push_back(kv.second);
            std::sort(topDec.begin(), topDec.end(), [](const DecadeTrackStat& a, const DecadeTrackStat& b) {
                if (a.playCount != b.playCount) return a.playCount > b.playCount;
                return a.title < b.title;
            });
            const size_t showN = std::min<size_t>(topDec.size(), 5);

            ImGui::BeginTooltip();
            ImGui::PushFont(fBold);
            ImGui::TextColored(ColTextPrimary, u8"%s — топ треки (%d просл.)", kDecLabels[hoveredDec], decadeCounts[static_cast<size_t>(hoveredDec)]);
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0.0f, 4.0f));

            ImDrawList* tipDl = ImGui::GetWindowDrawList();
            for (size_t ti = 0; ti < showN; ++ti) {
                const auto& dtItem = topDec[ti];
                const ImVec2 rowStart = ImGui::GetCursorScreenPos();
                const float tipRowW = 280.0f;
                const float tipRowH = 36.0f;
                ImGui::Dummy(ImVec2(tipRowW, tipRowH));
                DrawCoverRounded(textures, tipDl, dtItem.coverPath,
                    ImVec2(rowStart.x, rowStart.y + 2.0f),
                    ImVec2(rowStart.x + 32.0f, rowStart.y + 34.0f), 4.0f, dtItem.trackPath);
                AddClippedText(tipDl, fBold, 12.5f, ImVec2(rowStart.x + 40.0f, rowStart.y + 2.0f), 192.0f, U32(ColTextPrimary), dtItem.title.c_str());
                char subBuf[192];
                std::snprintf(subBuf, sizeof(subBuf), "%s • %d", dtItem.artist.c_str(), dtItem.year);
                AddClippedText(tipDl, fSmall, 11.0f, ImVec2(rowStart.x + 40.0f, rowStart.y + 19.0f), 192.0f, U32(ColTextMuted), subBuf);
                char cntBuf[24];
                std::snprintf(cntBuf, sizeof(cntBuf), u8"×%d", dtItem.playCount);
                const ImVec2 cSz = fSmall->CalcTextSizeA(11.5f, 48.0f, 0.0f, cntBuf);
                tipDl->AddText(fSmall, 11.5f, ImVec2(rowStart.x + tipRowW - cSz.x - 4.0f, rowStart.y + 10.0f), U32(ColGreen), cntBuf);
            }
            ImGui::EndTooltip();
        }
        ImGui::Dummy(ImVec2(chartW, chartH));
    }

    curY += chartH + 14.0f;

    // =========================================================================
    // TASK #7: INTERACTIVE «ИСТОРИЯ ПОПОЛНЕНИЯ БИБЛИОТЕКИ» (Added + Removed)
    // =========================================================================
    {
        const uint64_t curLibVer = library.GetVersion();
        std::vector<LibraryHistoryEvent> histEventsSnapshot;
        library.GetLibraryHistorySnapshot(histEventsSnapshot);
        int64_t latestHistTs = 0;
        for (const auto& ev : histEventsSnapshot) {
            if (ev.timestamp > latestHistTs) latestHistTs = ev.timestamp;
        }
        const bool needRebuild = (libHistoryCacheLibVer_ != curLibVer ||
                                  libHistoryCacheStatsVer_ != curStatsVersion ||
                                  libHistoryCacheTrackCount_ != allTracks.size() ||
                                  libHistoryCacheEventCount_ != histEventsSnapshot.size() ||
                                  libHistoryCacheLastTs_ != latestHistTs ||
                                  libHistoryCachePeriod_ != libHistoryPeriod_ ||
                                  libHistoryCacheMode_ != libHistoryMode_);
        if (needRebuild) {
            libHistoryCacheLibVer_ = curLibVer;
            libHistoryCacheStatsVer_ = curStatsVersion;
            libHistoryCacheTrackCount_ = allTracks.size();
            libHistoryCacheEventCount_ = histEventsSnapshot.size();
            libHistoryCacheLastTs_ = latestHistTs;
            libHistoryCachePeriod_ = libHistoryPeriod_;
            libHistoryCacheMode_ = libHistoryMode_;
            libHistoryBuckets_.clear();
            libHistoryAdded7d_ = libHistoryRemoved7d_ = 0;
            libHistoryAdded30d_ = libHistoryRemoved30d_ = 0;
            libHistoryAddedAll_ = libHistoryRemovedAll_ = 0;

            std::vector<LibraryHistoryEvent> histEvents = std::move(histEventsSnapshot);

            std::unordered_set<std::string> seenAddedPaths;
            for (const auto& ev : histEvents) {
                if (ev.action == "added" && !ev.trackPath.empty()) {
                    seenAddedPaths.insert(TextUtil::NormalizePathForCompare(ev.trackPath));
                }
            }
            for (const auto& t : allTracks) {
                const std::string normP = TextUtil::NormalizePathForCompare(t.filePath);
                if (!seenAddedPaths.count(normP)) {
                    LibraryHistoryEvent ev;
                    ev.action = "added";
                    ev.trackPath = t.filePath;
                    ev.title = t.title;
                    ev.artist = t.artist;
                    ev.album = t.album;
                    ev.timestamp = (t.addedTimestamp > 0) ? t.addedTimestamp : nowSec;
                    histEvents.push_back(std::move(ev));
                }
            }

            std::sort(histEvents.begin(), histEvents.end(), [](const auto& a, const auto& b) {
                return a.timestamp < b.timestamp;
            });

            const int64_t cut7 = nowSec - 7LL * 86400LL;
            const int64_t cut30 = nowSec - 30LL * 86400LL;
            int64_t periodCut = 0;
            if (libHistoryPeriod_ == LibHistoryPeriod::Days7) periodCut = nowSec - 7LL * 86400LL;
            else if (libHistoryPeriod_ == LibHistoryPeriod::Days30) periodCut = nowSec - 30LL * 86400LL;
            else if (libHistoryPeriod_ == LibHistoryPeriod::Months12) periodCut = nowSec - 365LL * 86400LL;

            auto makeBucketKey = [&](const std::tm& tmv, std::string& outShort, std::string& outFull) -> std::string {
                static const char* kMonRu[12] = { u8"Янв", u8"Фев", u8"Мар", u8"Апр", u8"Май", u8"Июн", u8"Июл", u8"Авг", u8"Сен", u8"Окт", u8"Ноя", u8"Дек" };
                char kBuf[32], sBuf[32], fBuf[48];
                if (libHistoryPeriod_ == LibHistoryPeriod::Days7 || libHistoryPeriod_ == LibHistoryPeriod::Days30) {
                    std::snprintf(kBuf, sizeof(kBuf), "%04d-%02d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
                    std::snprintf(sBuf, sizeof(sBuf), "%02d.%02d", tmv.tm_mday, tmv.tm_mon + 1);
                    std::snprintf(fBuf, sizeof(fBuf), "%02d.%02d.%04d", tmv.tm_mday, tmv.tm_mon + 1, tmv.tm_year + 1900);
                } else {
                    std::snprintf(kBuf, sizeof(kBuf), "%04d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1);
                    std::snprintf(sBuf, sizeof(sBuf), "%s %02d", kMonRu[std::clamp(tmv.tm_mon, 0, 11)], (tmv.tm_year + 1900) % 100);
                    std::snprintf(fBuf, sizeof(fBuf), "%s %04d", kMonRu[std::clamp(tmv.tm_mon, 0, 11)], tmv.tm_year + 1900);
                }
                outShort = sBuf;
                outFull = fBuf;
                return kBuf;
            };

            std::map<std::string, LibHistoryBucket> bmap;
            int priorNet = 0;
            for (const auto& ev : histEvents) {
                const bool isRem = (ev.action == "removed");
                if (isRem) {
                    ++libHistoryRemovedAll_;
                    if (ev.timestamp >= cut7) ++libHistoryRemoved7d_;
                    if (ev.timestamp >= cut30) ++libHistoryRemoved30d_;
                } else {
                    ++libHistoryAddedAll_;
                    if (ev.timestamp >= cut7) ++libHistoryAdded7d_;
                    if (ev.timestamp >= cut30) ++libHistoryAdded30d_;
                }

                if (libHistoryMode_ == LibHistoryMode::AddedOnly && isRem) continue;
                if (libHistoryMode_ == LibHistoryMode::RemovedOnly && !isRem) continue;

                const int64_t ts = (ev.timestamp > 0) ? ev.timestamp : nowSec;
                if (periodCut > 0 && ts < periodCut) {
                    priorNet += isRem ? -1 : 1;
                    continue;
                }
                std::string sLbl, fLbl;
                const std::string key = makeBucketKey(ToLocalTm(ts), sLbl, fLbl);
                auto& b = bmap[key];
                if (b.key.empty()) {
                    b.key = key;
                    b.shortLabel = sLbl;
                    b.fullLabel = fLbl;
                }
                if (isRem) {
                    b.removedCount += 1;
                    b.netDelta -= 1;
                } else {
                    b.addedCount += 1;
                    b.netDelta += 1;
                }
                b.events.push_back(ev);
            }

            int running = std::max(0, priorNet);
            libHistoryBuckets_.reserve(bmap.size());
            for (auto& kv : bmap) {
                running = std::max(0, running + kv.second.netDelta);
                kv.second.cumulativeCount = running;
                libHistoryBuckets_.push_back(std::move(kv.second));
            }
        }

        const float cardFullW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
        const float histH = 344.0f;
        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::BeginChild("##LibHistoryCard", ImVec2(cardFullW, histH), ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar);
        ImDrawList* hdl = ImGui::GetWindowDrawList();
        const ImVec2 hWin = ImGui::GetWindowPos();

        hdl->AddText(fBold, 15.0f, ImVec2(hWin.x + 18.0f, hWin.y + 14.0f), U32(ColTextPrimary), u8"История пополнения библиотеки");

        {
            const struct { LibHistoryPeriod p; const char* lbl; } kPers[4] = {
                { LibHistoryPeriod::Days7, u8"7 дней##LH7" },
                { LibHistoryPeriod::Days30, u8"30 дней##LH30" },
                { LibHistoryPeriod::Months12, u8"12 мес.##LH12" },
                { LibHistoryPeriod::AllTime, u8"Всё время##LHA" }
            };
            float px = cardFullW - 18.0f;
            for (int i = 3; i >= 0; --i) {
                const float pw = CalcPillButtonWidth(fSmall, kPers[i].lbl, 10.0f);
                px -= pw;
                ImGui::SetCursorPos(ImVec2(px, 12.0f));
                if (RenderSegmentedPillButton(kPers[i].lbl, libHistoryPeriod_ == kPers[i].p, fSmall, 26.0f, 10.0f)) {
                    libHistoryPeriod_ = kPers[i].p;
                    selectedLibHistoryKey_.clear();
                }
                px -= 6.0f;
            }
        }

        auto drawLhKpi = [&](float ox, const char* lbl, int added, int removed, int baseCount) {
            const int net = added - removed;
            const double pct = (baseCount > 0) ? (100.0 * static_cast<double>(net) / static_cast<double>(baseCount)) : 0.0;
            char valBuf[32], pctBuf[32];
            std::snprintf(valBuf, sizeof(valBuf), "%s%d", net >= 0 ? "+" : "", net);
            std::snprintf(pctBuf, sizeof(pctBuf), "%s%.1f%%", pct >= 0.0 ? "+" : "", pct);
            const ImU32 valCol = (net >= 0) ? IM_COL32(34, 197, 94, 255) : IM_COL32(239, 68, 68, 255);
            hdl->AddText(fBold, 20.0f, ImVec2(hWin.x + ox, hWin.y + 42.0f), valCol, valBuf);
            const float vw = fBold->CalcTextSizeA(20.0f, 140.0f, 0.0f, valBuf).x;
            const float pw = fSmall->CalcTextSizeA(10.5f, 100.0f, 0.0f, pctBuf).x;
            hdl->AddRectFilled(ImVec2(hWin.x + ox + vw + 8.0f, hWin.y + 44.0f), ImVec2(hWin.x + ox + vw + 8.0f + pw + 12.0f, hWin.y + 62.0f),
                (net >= 0) ? IM_COL32(22, 101, 52, 210) : IM_COL32(127, 29, 29, 210), 6.0f);
            hdl->AddText(fSmall, 10.5f, ImVec2(hWin.x + ox + vw + 14.0f, hWin.y + 47.0f),
                (net >= 0) ? IM_COL32(134, 239, 172, 255) : IM_COL32(252, 165, 165, 255), pctBuf);
            hdl->AddText(fSmall, 11.5f, ImVec2(hWin.x + ox, hWin.y + 66.0f), U32(ColTextMuted), lbl);
        };
        const int baseAll = std::max(1, static_cast<int>(allTracks.size()));
        drawLhKpi(18.0f, u8"7 дней", libHistoryAdded7d_, libHistoryRemoved7d_, baseAll);
        drawLhKpi(188.0f, u8"1 месяц", libHistoryAdded30d_, libHistoryRemoved30d_, baseAll);
        {
            const std::string totalStr = std::to_string(allTracks.size());
            hdl->AddText(fBold, 20.0f, ImVec2(hWin.x + 362.0f, hWin.y + 42.0f), U32(ColTextPrimary), totalStr.c_str());
            char allSub[64];
            std::snprintf(allSub, sizeof(allSub), u8"всего (+%d / -%d)", libHistoryAddedAll_, libHistoryRemovedAll_);
            hdl->AddText(fSmall, 11.5f, ImVec2(hWin.x + 362.0f, hWin.y + 66.0f), U32(ColTextMuted), allSub);
        }

        {
            ImGui::SetCursorPos(ImVec2(18.0f, 88.0f));
            if (RenderSegmentedPillButton(u8"Всё вместе (добавленные и удалённые)##LHMAll", libHistoryMode_ == LibHistoryMode::All, fSmall, 24.0f, 10.0f)) {
                libHistoryMode_ = LibHistoryMode::All;
                selectedLibHistoryKey_.clear();
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (RenderSegmentedPillButton(u8"Только добавленные##LHMAdd", libHistoryMode_ == LibHistoryMode::AddedOnly, fSmall, 24.0f, 10.0f)) {
                libHistoryMode_ = LibHistoryMode::AddedOnly;
                selectedLibHistoryKey_.clear();
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (RenderSegmentedPillButton(u8"Только удалённые##LHMRem", libHistoryMode_ == LibHistoryMode::RemovedOnly, fSmall, 24.0f, 10.0f)) {
                libHistoryMode_ = LibHistoryMode::RemovedOnly;
                selectedLibHistoryKey_.clear();
            }
        }

        const float plotX = hWin.x + 52.0f;
        const float plotY = hWin.y + 124.0f;
        const float plotW = std::max(140.0f, cardFullW - 76.0f);
        const float plotH = 178.0f;
        const float plotBot = plotY + plotH;

        for (int g = 0; g <= 4; ++g) {
            const float gy = plotY + plotH * (static_cast<float>(g) / 4.0f);
            hdl->AddLine(ImVec2(plotX, gy), ImVec2(plotX + plotW, gy), IM_COL32(52, 72, 98, 72), 1.0f);
        }

        if (libHistoryBuckets_.empty()) {
            hdl->AddText(fBody, 13.5f, ImVec2(plotX + 20.0f, plotY + plotH * 0.45f), U32(ColTextMuted), u8"За выбранный период событий нет");
        } else {
            // Multi-point jagged polyline chart (NEVER a single flat diagonal line!).
            // When events span >= 3 days/months AND have real variance (removals or uneven growth),
            // plot cumulative library balance. When events are clustered in 1-2 buckets (e.g. initial
            // folder import in a single day), subdivide into real chronological time intervals
            // (or album batches when timestamps are identical) and plot real per-interval activity
            // so peaks and dips accurately reflect library bursts, gaps, and removals.
            struct CurvePt {
                std::string bucketKey;
                std::string shortLabel;
                std::string fullLabel;
                int added = 0;
                int removed = 0;
                int value = 0;
                int balance = 0;
                int delta = 0;
            };
            std::vector<CurvePt> series;
            bool isActivityMode = false;

            if (libHistoryBuckets_.size() <= 2 || libHistoryMode_ != LibHistoryMode::All) {
                // Collect all real events from current buckets
                std::vector<LibraryHistoryEvent> flatEvs;
                for (const auto& b : libHistoryBuckets_) {
                    for (const auto& ev : b.events) flatEvs.push_back(ev);
                }
                std::sort(flatEvs.begin(), flatEvs.end(), [](const auto& a, const auto& b) {
                    return a.timestamp < b.timestamp;
                });

                if (flatEvs.size() >= 2 && libHistoryBuckets_.size() <= 2) {
                    isActivityMode = (libHistoryMode_ != LibHistoryMode::All);
                    const int64_t tMin = flatEvs.front().timestamp;
                    const int64_t tMax = flatEvs.back().timestamp;
                    const int64_t tSpan = tMax - tMin;

                    if (tSpan >= 60) {
                        // Subdivide real [tMin, tMax] time span into 24 equal slots
                        constexpr size_t kSlots = 24;
                        std::vector<CurvePt> slots(kSlots);
                        for (size_t s = 0; s < kSlots; ++s) {
                            const int64_t sTs = tMin + static_cast<int64_t>((static_cast<double>(s) / static_cast<double>(kSlots - 1)) * static_cast<double>(tSpan));
                            const std::tm tmS = ToLocalTm(sTs);
                            char tBuf[24];
                            std::snprintf(tBuf, sizeof(tBuf), "%02d:%02d", tmS.tm_hour, tmS.tm_min);
                            slots[s].bucketKey = libHistoryBuckets_.front().key;
                            slots[s].shortLabel = (s == 0 || s == kSlots / 3 || s == (2 * kSlots) / 3 || s + 1 == kSlots) ? tBuf : std::string();
                            char fBuf[64];
                            std::snprintf(fBuf, sizeof(fBuf), "%02d.%02d.%04d %02d:%02d", tmS.tm_mday, tmS.tm_mon + 1, tmS.tm_year + 1900, tmS.tm_hour, tmS.tm_min);
                            slots[s].fullLabel = fBuf;
                        }
                        for (const auto& ev : flatEvs) {
                            const double frac = std::clamp(static_cast<double>(ev.timestamp - tMin) / static_cast<double>(tSpan), 0.0, 1.0);
                            const size_t sIdx = std::min<size_t>(kSlots - 1, static_cast<size_t>(frac * static_cast<double>(kSlots)));
                            if (ev.action == "removed") slots[sIdx].removed += 1;
                            else slots[sIdx].added += 1;
                        }
                        int runBal = std::max(0, libHistoryBuckets_.front().cumulativeCount - libHistoryBuckets_.front().netDelta);
                        for (size_t s = 0; s < kSlots; ++s) {
                            runBal = std::max(0, runBal + slots[s].added - slots[s].removed);
                            slots[s].balance = runBal;
                            if (libHistoryMode_ == LibHistoryMode::RemovedOnly) {
                                slots[s].value = slots[s].removed;
                                slots[s].delta = -1;
                            } else if (libHistoryMode_ == LibHistoryMode::AddedOnly) {
                                slots[s].value = slots[s].added;
                                slots[s].delta = 1;
                            } else {
                                slots[s].value = slots[s].balance;
                                slots[s].delta = slots[s].added - slots[s].removed;
                            }
                            series.push_back(std::move(slots[s]));
                        }
                    } else {
                        // All timestamps identical/within 1 min: group sequentially by real album release batch
                        struct AlbBatch { std::string name; int add = 0; int rem = 0; };
                        std::vector<AlbBatch> batches;
                        std::unordered_map<std::string, size_t> batchIdx;
                        for (const auto& ev : flatEvs) {
                            const std::string key = ev.album.empty() ? (ev.artist.empty() ? std::string(u8"Без альбома") : ev.artist) : ev.album;
                            auto it = batchIdx.find(key);
                            if (it == batchIdx.end()) {
                                batchIdx[key] = batches.size();
                                batches.push_back({ key, 0, 0 });
                                it = batchIdx.find(key);
                            }
                            if (ev.action == "removed") batches[it->second].rem += 1;
                            else batches[it->second].add += 1;
                        }
                        // Limit to at most 36 visible points cleanly while preserving real peaks & valleys
                        const size_t nBat = batches.size();
                        const size_t targetPts = std::min<size_t>(36, std::max<size_t>(1, nBat));
                        int runBal = std::max(0, libHistoryBuckets_.front().cumulativeCount - libHistoryBuckets_.front().netDelta);
                        for (size_t i = 0; i < targetPts; ++i) {
                            const size_t bStart = (i * nBat) / targetPts;
                            const size_t bEnd = std::max(bStart + 1, ((i + 1) * nBat) / targetPts);
                            CurvePt p;
                            p.bucketKey = libHistoryBuckets_.front().key;
                            p.fullLabel = batches[bStart].name;
                            p.shortLabel = (i == 0) ? libHistoryBuckets_.front().shortLabel : ((i + 1 == targetPts) ? libHistoryBuckets_.back().shortLabel : std::string());
                            for (size_t bi = bStart; bi < std::min(bEnd, nBat); ++bi) {
                                p.added += batches[bi].add;
                                p.removed += batches[bi].rem;
                            }
                            runBal = std::max(0, runBal + p.added - p.removed);
                            p.balance = runBal;
                            if (libHistoryMode_ == LibHistoryMode::RemovedOnly) {
                                p.value = p.removed;
                                p.delta = -1;
                            } else if (libHistoryMode_ == LibHistoryMode::AddedOnly) {
                                p.value = p.added;
                                p.delta = 1;
                            } else {
                                p.value = p.balance;
                                p.delta = p.added - p.removed;
                            }
                            series.push_back(std::move(p));
                        }
                    }
                }
            }

            if (series.empty()) {
                // Multi-bucket historical view (cumulative balance for All, daily/monthly activity for filters)
                isActivityMode = (libHistoryMode_ != LibHistoryMode::All);
                series.reserve(libHistoryBuckets_.size());
                for (size_t bi = 0; bi < libHistoryBuckets_.size(); ++bi) {
                    const auto& b = libHistoryBuckets_[bi];
                    CurvePt p;
                    p.bucketKey = b.key;
                    p.shortLabel = b.shortLabel;
                    p.fullLabel = b.fullLabel;
                    p.added = b.addedCount;
                    p.removed = b.removedCount;
                    p.balance = b.cumulativeCount;
                    if (libHistoryMode_ == LibHistoryMode::RemovedOnly) {
                        p.value = b.removedCount;
                        p.delta = -1;
                    } else if (libHistoryMode_ == LibHistoryMode::AddedOnly) {
                        p.value = b.addedCount;
                        p.delta = 1;
                    } else {
                        p.value = b.cumulativeCount;
                        p.delta = b.addedCount - b.removedCount;
                    }
                    series.push_back(std::move(p));
                }
            }

            // Guarantee visible vertical baseline & clean padding so peaks and dips read clearly
            int minVal = series.front().value;
            int maxVal = series.front().value;
            int maxDrop = 1;
            for (const auto& s : series) {
                minVal = std::min(minVal, s.value);
                maxVal = std::max(maxVal, s.value);
                if (s.delta < 0) maxDrop = std::max(maxDrop, -s.delta);
            }
            if (isActivityMode && minVal > 0) minVal = 0;
            if (minVal == maxVal) {
                minVal = std::max(0, minVal - 1);
                maxVal = maxVal + 1;
            }
            const int spanVal = std::max(1, maxVal - minVal);
            const int midVal = minVal + spanVal / 2;

            hdl->AddText(fSmall, 10.5f, ImVec2(hWin.x + 8.0f, plotY - 6.0f), U32(ColTextMuted), std::to_string(maxVal).c_str());
            hdl->AddText(fSmall, 10.5f, ImVec2(hWin.x + 8.0f, plotY + plotH * 0.5f - 6.0f), U32(ColTextMuted), std::to_string(midVal).c_str());
            hdl->AddText(fSmall, 10.5f, ImVec2(hWin.x + 8.0f, plotBot - 8.0f), U32(ColTextMuted), std::to_string(minVal).c_str());

            const size_t n = series.size();
            std::vector<ImVec2> pts;
            pts.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                const float tx = (n > 1) ? (static_cast<float>(i) / static_cast<float>(n - 1)) : 0.5f;
                const float px = plotX + tx * plotW;
                const float normY = static_cast<float>(series[i].value - minVal) / static_cast<float>(spanVal);
                const float py = plotBot - 8.0f - normY * (plotH - 22.0f);
                pts.emplace_back(px, py);
            }

            auto segmentColor = [&](int delta, int alpha) -> ImU32 {
                if (libHistoryMode_ == LibHistoryMode::RemovedOnly || (libHistoryMode_ == LibHistoryMode::All && delta < 0)) {
                    const float steep = std::clamp(static_cast<float>(std::abs(delta)) / static_cast<float>(maxDrop), 0.0f, 1.0f);
                    return LerpColorU32(IM_COL32(248, 113, 113, alpha), IM_COL32(220, 38, 38, alpha), steep);
                }
                return IM_COL32(34, 197, 94, alpha);
            };

            // 1. Clean translucent area fill hugging exact polyline segments
            for (size_t i = 1; i < n; ++i) {
                const ImVec2 a = pts[i - 1];
                const ImVec2 b = pts[i];
                const int d = series[i].delta;
                const ImU32 fillCol = segmentColor(d, d < 0 ? 52 : 42);
                hdl->AddQuadFilled(a, b, ImVec2(b.x, plotBot), ImVec2(a.x, plotBot), fillCol);
            }

            // 2. Horizontal gridlines
            for (int g = 0; g <= 4; ++g) {
                const float gy = plotY + plotH * (static_cast<float>(g) / 4.0f);
                hdl->AddLine(ImVec2(plotX, gy), ImVec2(plotX + plotW, gy), IM_COL32(72, 92, 120, 52), 1.0f);
            }

            // 3. Crisp jagged polyline curve (green on rise, red on drop)
            for (size_t i = 1; i < n; ++i) {
                const ImU32 col = segmentColor(series[i].delta, 255);
                hdl->AddLine(pts[i - 1], pts[i], col, 2.5f);
            }

            // 4. Interactive hover / click hit zones across plot
            int hoveredIdx = -1;
            const float segHitW = (n > 1) ? std::max(8.0f, plotW / static_cast<float>(n - 1)) : plotW;
            for (size_t i = 0; i < n; ++i) {
                const ImVec2 p = pts[i];
                const bool isSel = (!selectedLibHistoryKey_.empty() && selectedLibHistoryKey_ == series[i].bucketKey);
                ImGui::SetCursorPos(ImVec2(std::max(plotX - hWin.x, p.x - hWin.x - segHitW * 0.5f), plotY - hWin.y));
                ImGui::PushID(static_cast<int>(78000 + i));
                const bool clicked = ImGui::InvisibleButton("##LhCurveHit", ImVec2(segHitW, plotH + 22.0f));
                const bool hov = ImGui::IsItemHovered();
                ImGui::PopID();
                if (hov) {
                    hoveredIdx = static_cast<int>(i);
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }
                if (clicked) {
                    selectedLibHistoryKey_ = isSel ? std::string() : series[i].bucketKey;
                }
                if (isSel || hov || n <= 14 || i == 0 || i + 1 == n) {
                    const ImU32 dotCol = segmentColor(series[i].delta, 255);
                    hdl->AddCircleFilled(p, hov ? 5.2f : (isSel ? 4.8f : 3.2f), dotCol, 14);
                    hdl->AddCircle(p, hov ? 5.2f : (isSel ? 4.8f : 3.2f), IM_COL32(15, 23, 36, 255), 14, 1.3f);
                }

                if (!series[i].shortLabel.empty()) {
                    const ImVec2 lsz = fSmall->CalcTextSizeA(10.5f, 96.0f, 0.0f, series[i].shortLabel.c_str());
                    const float lx = std::clamp(p.x - lsz.x * 0.5f, plotX, plotX + plotW - lsz.x);
                    hdl->AddText(fSmall, 10.5f, ImVec2(lx, plotBot + 6.0f), U32(ColTextMuted), series[i].shortLabel.c_str());
                }
            }

            if (hoveredIdx >= 0 && hoveredIdx < static_cast<int>(n)) {
                const auto& s = series[static_cast<size_t>(hoveredIdx)];
                const ImVec2 hp = pts[static_cast<size_t>(hoveredIdx)];
                hdl->AddLine(ImVec2(hp.x, plotY), ImVec2(hp.x, plotBot), IM_COL32(226, 232, 240, 90), 1.0f);
                ImGui::BeginTooltip();
                ImGui::Text("%s", s.fullLabel.c_str());
                ImGui::TextColored(ColGreen, u8"+ Добавлено: %d", s.added);
                ImGui::TextColored(ColRed, u8"- Удалено: %d", s.removed);
                ImGui::TextColored(ColTextSecond, u8"Баланс библиотеки: %d", s.balance);
                ImGui::TextDisabled(u8"Нажмите, чтобы открыть список событий");
                ImGui::EndTooltip();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        curY += histH + 12.0f;

        if (!selectedLibHistoryKey_.empty()) {
            const LibHistoryBucket* selBucket = nullptr;
            for (const auto& b : libHistoryBuckets_) {
                if (b.key == selectedLibHistoryKey_) { selBucket = &b; break; }
            }
            if (selBucket && !selBucket->events.empty()) {
                const float listCardH = std::min(280.0f, 52.0f + static_cast<float>(selBucket->events.size()) * 44.0f);
                ImGui::SetCursorPos(ImVec2(padX, curY));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgInner);
                ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
                ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
                ImGui::BeginChild("##LibHistorySelectedList", ImVec2(cardFullW, listCardH), ImGuiChildFlags_Border, ImGuiWindowFlags_AlwaysVerticalScrollbar);
                ImDrawList* ldl = ImGui::GetWindowDrawList();
                const ImVec2 lWin = ImGui::GetWindowPos();
                const std::string hdr = u8"События за " + selBucket->fullLabel +
                    u8"  (+" + std::to_string(selBucket->addedCount) + u8" / -" + std::to_string(selBucket->removedCount) + u8")";
                ldl->AddText(fBold, 13.5f, ImVec2(lWin.x + 16.0f, lWin.y + 12.0f), U32(ColTextPrimary), hdr.c_str());
                ImGui::SetCursorPos(ImVec2(cardFullW - 98.0f, 8.0f));
                if (RenderSegmentedPillButton(u8"Закрыть##CloseLHList", false, fSmall, 24.0f, 10.0f)) {
                    selectedLibHistoryKey_.clear();
                }
                float ry = 42.0f;
                for (size_t k = 0; k < selBucket->events.size(); ++k) {
                    const LibraryHistoryEvent& ev = selBucket->events[k];
                    const bool isRem = (ev.action == "removed");
                    const ImVec2 r0(lWin.x + 12.0f, lWin.y + ry - ImGui::GetScrollY());
                    const ImVec2 r1(r0.x + cardFullW - 36.0f, r0.y + 38.0f);
                    ldl->AddRectFilled(r0, r1, isRem ? IM_COL32(62, 24, 28, 120) : IM_COL32(20, 56, 36, 120), 6.0f);
                    const char* badge = isRem ? u8"- Удалён" : u8"+ Добавлен";
                    ldl->AddText(fBold, 11.5f, ImVec2(r0.x + 10.0f, r0.y + 11.0f), isRem ? IM_COL32(248, 113, 113, 255) : IM_COL32(74, 222, 128, 255), badge);
                    std::string line = ev.title.empty() ? CleanTrackTitleForDisplay("", ev.trackPath) : ev.title;
                    if (!ev.artist.empty()) line += u8"  -  " + ev.artist;
                    if (!ev.album.empty()) line += u8" (" + ev.album + ")";
                    AddClippedText(ldl, fBody, 12.5f, ImVec2(r0.x + 106.0f, r0.y + 11.0f), cardFullW - 165.0f, U32(ColTextPrimary), line.c_str());
                    ry += 44.0f;
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(2);
                curY += listCardH + 14.0f;
            }
        }
    }

    // =========================================================================
    // TASK #3: 30 PROGRESSIVE MULTI-TIER ACHIEVEMENT SERIES (Cached, 144 FPS)
    // =========================================================================
    {
        const uint64_t curLibVer = library.GetVersion();
        const bool needAchRebuild = achCacheDirty_ ||
                                    achCacheStatsVer_ != curStatsVersion ||
                                    achCacheLibVer_ != curLibVer ||
                                    achCacheDiscoCount_ != completedDiscographiesList.size();
        if (needAchRebuild) {
            achCacheDirty_ = false;
            achCacheStatsVer_ = curStatsVersion;
            achCacheLibVer_ = curLibVer;
            achCacheDiscoCount_ = completedDiscographiesList.size();

            std::vector<AchievementRecord> savedAchs;
            library.GetAchievementsSnapshot(savedAchs);
            std::unordered_map<std::string, int64_t> savedMap;
            for (const auto& r : savedAchs) savedMap[r.id] = r.unlockedAt;

            std::vector<CustomTabItem> tabsSnap;
            library.GetTabsSnapshot(tabsSnap);
            size_t customPlaylistCount = 0;
            for (const auto& t : tabsSnap) if (t.kind == "custom") ++customPlaylistCount;

            std::unordered_set<std::string> llPlayedTracks, llPlayedAlbums;
            library.GetListenLaterListenedSnapshot(llPlayedTracks, llPlayedAlbums);

            size_t totalListens = allEvents.size();
            size_t cnt50s = 0, cnt60s = 0, cnt70s = 0, cnt80s = 0, cnt90s = 0, cnt00s = 0, cntModern = 0;
            size_t cntOst = 0, cntClassical = 0, cntEpic = 0, cntShort = 0, cntNight = 0, cntCollab = 0;
            std::unordered_set<std::string> uniqueGenres, uniqueArtists, liveTracks, revivals, gems;
            std::unordered_map<std::string, int> dayTrackCount;
            std::unordered_map<std::string, int> nightTrackSec;
            std::unordered_map<std::string, int> repeatCounts;
            std::unordered_map<std::string, std::unordered_set<std::string>> albumTracksPlayed;
            std::unordered_map<std::string, std::unordered_set<std::string>> dayAlbumsDone;
            std::unordered_map<std::string, int64_t> trackAddedMap;
            std::unordered_map<std::string, bool> trackSkippedMap;
            for (const auto& t : allTracks) {
                trackAddedMap[t.filePath] = t.addedTimestamp;
                trackSkippedMap[t.filePath] = t.isSkipped;
            }
            std::unordered_map<std::string, int> albumTotalTrackCount;
            for (const auto& a : allAlbums) {
                albumTotalTrackCount[a.artistLower + "\n" + a.titleLower] = static_cast<int>(a.trackCount);
            }

            std::vector<AchDetailItem> d50s, d60s, d70s, d80s, d90s, d00s, dMod, dOst, dCls, dEpic, dShort, dCollab, dLive, dNight, dRev, dGem;
            for (const auto& ev : allEvents) {
                const int yr = ev.year;
                const std::string lblTitle = CleanTrackTitleForDisplay(ev.title, ev.trackPath);
                auto addDet = [&](std::vector<AchDetailItem>& vec) {
                    if (vec.size() < 40) vec.push_back({ lblTitle, ev.artist, ev.timestamp });
                };
                if (yr >= 1950 && yr <= 1959) { ++cnt50s; addDet(d50s); }
                else if (yr >= 1960 && yr <= 1969) { ++cnt60s; addDet(d60s); }
                else if (yr >= 1970 && yr <= 1979) { ++cnt70s; addDet(d70s); }
                else if (yr >= 1980 && yr <= 1989) { ++cnt80s; addDet(d80s); }
                else if (yr >= 1990 && yr <= 1999) { ++cnt90s; addDet(d90s); }
                else if (yr >= 2000 && yr <= 2009) { ++cnt00s; addDet(d00s); }
                if (yr > 2015) { ++cntModern; addDet(dMod); }

                if (!ev.genre.empty()) uniqueGenres.insert(TextUtil::ToLowerUtf8(ev.genre));
                if (!IsUnknownArtistName(ev.artist)) uniqueArtists.insert(TextUtil::ToLowerUtf8(ev.artist));
                if (IsSoundtrackMeta(ev.genre, ev.isSoundtrack)) { ++cntOst; addDet(dOst); }
                if (IsClassicalGenre(ev.genre)) { ++cntClassical; addDet(dCls); }
                if (ev.durationSeconds >= 600.0) { ++cntEpic; addDet(dEpic); }
                if (ev.durationSeconds > 0.0 && ev.durationSeconds < 90.0) { ++cntShort; addDet(dShort); }
                if (IsCollabTrack(ev.artist, ev.title)) { ++cntCollab; addDet(dCollab); }
                if (IsLiveTrack(ev.title, ev.album)) {
                    if (liveTracks.insert(ev.trackPath).second) addDet(dLive);
                }

                const std::tm tmE = ToLocalTm(ev.timestamp);
                char dayKey[20];
                std::snprintf(dayKey, sizeof(dayKey), "%04d-%02d-%02d", tmE.tm_year + 1900, tmE.tm_mon + 1, tmE.tm_mday);
                dayTrackCount[dayKey] += 1;
                if (tmE.tm_hour >= 0 && tmE.tm_hour < 5) {
                    ++cntNight;
                    nightTrackSec[dayKey] += static_cast<int>(ev.actualListenedSeconds > 0 ? ev.actualListenedSeconds : ev.durationSeconds);
                    addDet(dNight);
                }
                if (!ev.trackPath.empty()) repeatCounts[ev.trackPath] += 1;
                if (!ev.album.empty() && !IsUnknownArtistName(ev.artist)) {
                    const std::string albKey = TextUtil::ToLowerUtf8(ev.artist) + "\n" + TextUtil::ToLowerUtf8(ev.album);
                    albumTracksPlayed[albKey].insert(ev.trackPath);
                    auto ait = albumTotalTrackCount.find(albKey);
                    if (ait != albumTotalTrackCount.end() && ait->second >= 3 &&
                        static_cast<int>(albumTracksPlayed[albKey].size()) >= ait->second) {
                        dayAlbumsDone[dayKey].insert(albKey);
                    }
                }
                auto sit = trackSkippedMap.find(ev.trackPath);
                if (sit != trackSkippedMap.end() && sit->second) {
                    if (revivals.insert(ev.trackPath).second) addDet(dRev);
                }
                auto adit = trackAddedMap.find(ev.trackPath);
                if (adit != trackAddedMap.end() && adit->second > 0 && ev.timestamp - adit->second > 30LL * 86400LL) {
                    if (gems.insert(ev.trackPath).second) addDet(dGem);
                }
            }

            size_t maxDayTracks = 0;
            for (const auto& kv : dayTrackCount) maxDayTracks = std::max(maxDayTracks, static_cast<size_t>(kv.second));
            size_t maxRepeats = 0;
            for (const auto& kv : repeatCounts) maxRepeats = std::max(maxRepeats, static_cast<size_t>(kv.second));
            size_t completedDistinctAlbums = 0;
            std::vector<AchDetailItem> dAlbDone, dTen, dLow, dDisco;
            for (const auto& kv : albumTracksPlayed) {
                auto ait = albumTotalTrackCount.find(kv.first);
                if (ait != albumTotalTrackCount.end() && ait->second >= 2 &&
                    static_cast<int>(kv.second.size()) >= ait->second) {
                    ++completedDistinctAlbums;
                    if (dAlbDone.size() < 40) dAlbDone.push_back({ kv.first, std::to_string(ait->second) + u8" треков", 0 });
                }
            }
            size_t perfectTens = 0, harshJudges = 0;
            for (const auto& t : allTracks) {
                if (t.rating == 10) { ++perfectTens; if (dTen.size() < 40) dTen.push_back({ t.title, t.artist, 0 }); }
                if (t.rating >= 1 && t.rating <= 3) { ++harshJudges; if (dLow.size() < 40) dLow.push_back({ t.title, t.artist, 0 }); }
            }
            for (const auto& kv : albumRatings) {
                if (kv.second == 10) ++perfectTens;
                if (kv.second >= 1 && kv.second <= 3) ++harshJudges;
            }
            size_t nightMarathons = 0;
            for (const auto& kv : nightTrackSec) if (kv.second >= 7200) ++nightMarathons;
            size_t trilogyDays = 0;
            for (const auto& kv : dayAlbumsDone) if (kv.second.size() >= 3) ++trilogyDays;

            size_t discoCompletedCount = 0;
            for (const auto& d : completedDiscographiesList) {
                if (d.completed) {
                    ++discoCompletedCount;
                    if (dDisco.size() < 40) dDisco.push_back({ d.artist, d.isSoundtrack ? u8"OST / Саундтрек" : u8"Дискография", 0 });
                }
            }

            auto makeSeries = [&](int num, const char* id, const char* title, const char* desc, size_t cur,
                                  std::vector<size_t> tiers, unsigned int col, const std::vector<AchDetailItem>& dets,
                                  bool special = false) -> AchSeriesState {
                AchSeriesState st;
                st.seriesNumber = num;
                st.id = id;
                st.title = title;
                st.description = desc;
                st.current = cur;
                st.tiers = std::move(tiers);
                st.accentColor = col;
                st.details = dets;
                st.isSpecialEnlightened = special;
                st.isGoldGlow = special && cur >= 10000;
                st.tierUnlockDates.assign(st.tiers.size(), 0);
                for (size_t ti = 0; ti < st.tiers.size(); ++ti) {
                    if (cur >= st.tiers[ti]) {
                        st.unlockedTierIdx = static_cast<int>(ti);
                        const std::string key = std::string(id) + "_" + std::to_string(st.tiers[ti]);
                        auto it = savedMap.find(key);
                        if (it != savedMap.end()) {
                            st.tierUnlockDates[ti] = it->second;
                        } else {
                            library.RecordAchievementUnlocked(key, nowSec);
                            st.tierUnlockDates[ti] = nowSec;
                        }
                    }
                }
                return st;
            };

            const std::string mainTitle = (totalListens >= 250) ? u8"Просвященный" : u8"Большая доза";
            achSeries_.clear();
            achSeries_.reserve(30);
            achSeries_.push_back(makeSeries(1,  "enlightened", mainTitle.c_str(), u8"Общее число прослушиваний за всё время", totalListens, { 100, 250, 500, 1000, 5000, 10000, 15000, 20000 }, IM_COL32(56, 189, 248, 255), {}, true));
            achSeries_.push_back(makeSeries(2,  "retro_50s",   u8"Ретро 50-х", u8"Треки 1950–1959 гг.", cnt50s, { 25, 50, 100 }, IM_COL32(217, 119, 6, 255), d50s));
            achSeries_.push_back(makeSeries(3,  "classic_60s", u8"Классика 60-х", u8"Треки 1960–1969 гг.", cnt60s, { 25, 50, 100 }, IM_COL32(245, 158, 11, 255), d60s));
            achSeries_.push_back(makeSeries(4,  "spirit_70s",  u8"Дух 70-х", u8"Треки 1970–1979 гг.", cnt70s, { 25, 50, 100 }, IM_COL32(234, 88, 12, 255), d70s));
            achSeries_.push_back(makeSeries(5,  "wave_80s",    u8"Волна 80-х", u8"Треки 1980–1989 гг.", cnt80s, { 25, 50, 100 }, IM_COL32(236, 72, 153, 255), d80s));
            achSeries_.push_back(makeSeries(6,  "legend_90s",  u8"Легенды 90-х", u8"Треки 1990–1999 гг.", cnt90s, { 25, 50, 100 }, IM_COL32(168, 85, 247, 255), d90s));
            achSeries_.push_back(makeSeries(7,  "zero_00s",    u8"Нулевые (2000-е)", u8"Треки 2000–2009 гг.", cnt00s, { 25, 50, 100 }, IM_COL32(59, 130, 246, 255), d00s));
            achSeries_.push_back(makeSeries(8,  "modern",      u8"Современный", u8"Треки новее 2015 года", cntModern, { 50, 100, 500, 1000 }, IM_COL32(14, 165, 233, 255), dMod));
            achSeries_.push_back(makeSeries(9,  "gourmet",     u8"Музыкальный гурман", u8"Уникальные жанры", uniqueGenres.size(), { 25, 50, 100 }, IM_COL32(20, 184, 166, 255), {}));
            achSeries_.push_back(makeSeries(10, "ost_fan",     u8"Киноман / Игроман", u8"Саундтреки (OST)", cntOst, { 100, 500, 1000, 2000, 3000, 5000 }, IM_COL32(250, 204, 21, 255), dOst));
            achSeries_.push_back(makeSeries(11, "classical",   u8"Ценитель классики", u8"Классическая музыка", cntClassical, { 25, 50, 100, 1000 }, IM_COL32(129, 140, 248, 255), dCls));
            achSeries_.push_back(makeSeries(12, "marathoner",  u8"Марафонец / Эпик", u8"Треки от 10 минут", cntEpic, { 10, 50, 100, 1000 }, IM_COL32(99, 102, 241, 255), dEpic));
            achSeries_.push_back(makeSeries(13, "sprinter",    u8"Спринтер / Миниатюра", u8"Треки короче 90 секунд", cntShort, { 10, 50, 100, 1000 }, IM_COL32(6, 182, 212, 255), dShort));
            achSeries_.push_back(makeSeries(14, "day_lover",   u8"Меломан дня", u8"Макс. треков за один день", maxDayTracks, { 25, 50, 100 }, IM_COL32(16, 185, 129, 255), {}));
            achSeries_.push_back(makeSeries(15, "night_owl",   u8"Полуночник", u8"Прослушивания 00:00–05:00", cntNight, { 25, 100, 500 }, IM_COL32(139, 92, 246, 255), dNight));
            achSeries_.push_back(makeSeries(16, "on_repeat",   u8"На репите", u8"Повторов одного трека", maxRepeats, { 10, 25, 50, 100 }, IM_COL32(244, 63, 94, 255), {}));
            achSeries_.push_back(makeSeries(17, "explorer",    u8"Открыватель талантов", u8"Уникальных исполнителей", uniqueArtists.size(), { 10, 50, 150, 500 }, IM_COL32(56, 189, 248, 255), {}));
            achSeries_.push_back(makeSeries(18, "perfect10",   u8"Перфекционист", u8"Оценка 10/10 трекам и альбомам", perfectTens, { 5, 25, 100 }, IM_COL32(250, 204, 21, 255), dTen));
            achSeries_.push_back(makeSeries(19, "alb_lover",   u8"Ценитель альбомов", u8"Полностью прослушано альбомов", completedDistinctAlbums, { 5, 25, 100 }, IM_COL32(34, 197, 94, 255), dAlbDone));
            achSeries_.push_back(makeSeries(20, "collector",   u8"Коллекционер", u8"Треков в библиотеке", allTracks.size(), { 500, 2000, 5000 }, IM_COL32(59, 130, 246, 255), {}));
            achSeries_.push_back(makeSeries(21, "strict",      u8"Строгий судья", u8"Оценки 1–3 трекам и альбомам", harshJudges, { 5, 20, 50 }, IM_COL32(239, 68, 68, 255), dLow));
            achSeries_.push_back(makeSeries(22, "playlists",   u8"Архитектор плейлистов", u8"Создано пользовательских вкладок", customPlaylistCount, { 5, 15, 50 }, IM_COL32(168, 85, 247, 255), {}));
            achSeries_.push_back(makeSeries(23, "forgotten",   u8"Забытая полка", u8"Из раздела «Слушать позже»", llPlayedTracks.size() + llPlayedAlbums.size(), { 5, 20, 50 }, IM_COL32(249, 115, 22, 255), {}));
            achSeries_.push_back(makeSeries(24, "collab",      u8"Коллаборатор", u8"Совместные треки (feat / &)", cntCollab, { 25, 100, 300 }, IM_COL32(236, 72, 153, 255), dCollab));
            achSeries_.push_back(makeSeries(25, "revival",     u8"Вторая жизнь", u8"Пропущенные, но дослушанные", revivals.size(), { 10, 50, 200 }, IM_COL32(132, 204, 22, 255), dRev));
            achSeries_.push_back(makeSeries(26, "hidden_gem",  u8"Скрытая жемчужина", u8"Ждали >30 дней после добавления", gems.size(), { 10, 50, 150 }, IM_COL32(45, 212, 191, 255), dGem));
            achSeries_.push_back(makeSeries(27, "night_mar",   u8"Ночной марафон", u8"Ночей >= 2 ч после полуночи", nightMarathons, { 3, 10, 25 }, IM_COL32(147, 51, 234, 255), {}));
            achSeries_.push_back(makeSeries(28, "trilogy",     u8"Трилогия без пауз", u8"Дней с 3+ альбомами полностью", trilogyDays, { 3, 10, 25 }, IM_COL32(245, 158, 11, 255), {}));
            achSeries_.push_back(makeSeries(29, "live_hall",   u8"Концертный зал", u8"Уникальные live-треки", liveTracks.size(), { 25, 50, 100 }, IM_COL32(251, 113, 133, 255), dLive));
            achSeries_.push_back(makeSeries(30, "disco_mstr",  u8"Мастер дискографий", u8"Завершённые дискографии и OST", discoCompletedCount, { 5, 10, 25, 50, 100 }, IM_COL32(192, 132, 252, 255), dDisco));
        }

        int unlockedSeriesCnt = 0;
        for (const auto& s : achSeries_) if (s.unlockedTierIdx >= 0) ++unlockedSeriesCnt;

        const float cardFullW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
        const int cols = (cardFullW >= 980.0f) ? 3 : ((cardFullW >= 620.0f) ? 2 : 1);
        const float gap = 12.0f;
        const float tileW = (cardFullW - 36.0f - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float tileH = 92.0f;
        const int rows = (static_cast<int>(achSeries_.size()) + cols - 1) / cols;
        const float achCardH = 62.0f + static_cast<float>(rows) * (tileH + gap);

        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::BeginChild("##AchievementsCard", ImVec2(cardFullW, achCardH), ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar);
        ImDrawList* adl = ImGui::GetWindowDrawList();
        const ImVec2 aWin = ImGui::GetWindowPos();
        adl->AddText(fBold, 16.0f, ImVec2(aWin.x + 18.0f, aWin.y + 16.0f), U32(ColTextPrimary), u8"Достижения (30 серий)");
        char achCntBuf[64];
        std::snprintf(achCntBuf, sizeof(achCntBuf), u8"Открыто серий: %d из %zu", unlockedSeriesCnt, achSeries_.size());
        adl->AddText(fSmall, 12.0f, ImVec2(aWin.x + cardFullW - 185.0f, aWin.y + 18.0f), U32(ColAmber), achCntBuf);

        for (size_t i = 0; i < achSeries_.size(); ++i) {
            const auto& st = achSeries_[i];
            const int r = static_cast<int>(i) / cols;
            const int colIdx = static_cast<int>(i) % cols;
            const float tx = 18.0f + static_cast<float>(colIdx) * (tileW + gap);
            const float ty = 50.0f + static_cast<float>(r) * (tileH + gap);
            const ImVec2 t0(aWin.x + tx, aWin.y + ty);
            const ImVec2 t1(t0.x + tileW, t0.y + tileH);

            ImGui::SetCursorPos(ImVec2(tx, ty));
            ImGui::PushID(static_cast<int>(82000 + i));
            const bool clicked = ImGui::InvisibleButton("##AchTile", ImVec2(tileW, tileH));
            const bool hov = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (clicked) {
                selectedAchIdx_ = static_cast<int>(i);
                achModalOpen_ = true;
            }

            const bool unlocked = (st.unlockedTierIdx >= 0);
            const ImU32 borderCol = st.isGoldGlow
                ? IM_COL32(234, 179, 8, 185)
                : (unlocked ? IM_COL32(56, 189, 248, 165) : IM_COL32(36, 48, 68, 220));
            const ImU32 bgCol = hov ? IM_COL32(26, 34, 48, 255) : IM_COL32(20, 26, 36, 255);
            adl->AddRectFilled(t0, t1, bgCol, 10.0f);
            adl->AddRect(t0, t1, borderCol, 10.0f, 0, st.isGoldGlow ? 1.5f : 1.0f);

            const ImVec2 ic0(t0.x + 12.0f, t0.y + 18.0f);
            const ImVec2 ic1(ic0.x + 56.0f, ic0.y + 56.0f);
            if (st.isSpecialEnlightened) {
                ID3D11ShaderResourceView* tex = nullptr;
                if (st.current >= 250 && achTexEnlightenedEye_) tex = achTexEnlightenedEye_;
                else if (achTexSyringePurple_) tex = achTexSyringePurple_;
                if (tex) {
                    adl->AddImageRounded(reinterpret_cast<ImTextureID>(tex), ic0, ic1, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 8.0f);
                    adl->AddRect(ic0, ic1, borderCol, 8.0f, 0, 1.0f);
                } else {
                    adl->AddRectFilled(ic0, ic1, IM_COL32(27, 36, 51, 255), 8.0f);
                }
            } else {
                const ImU32 badgeBg = IM_COL32(27, 36, 51, 255);
                const ImU32 badgeBorder = unlocked ? IM_COL32(56, 189, 248, 120) : IM_COL32(42, 54, 74, 210);
                const ImU32 iconCol = unlocked ? IM_COL32(125, 211, 252, 245) : IM_COL32(100, 116, 139, 220);
                adl->AddRectFilled(ic0, ic1, badgeBg, 10.0f);
                adl->AddRect(ic0, ic1, badgeBorder, 10.0f, 0, 1.0f);
                DrawAchievementVectorIcon(adl, ImVec2(ic0.x + 28.0f, ic0.y + 28.0f), 14.5f, st.seriesNumber, iconCol);
            }

            const size_t nextTarget = (st.unlockedTierIdx + 1 < static_cast<int>(st.tiers.size()))
                ? st.tiers[static_cast<size_t>(st.unlockedTierIdx + 1)]
                : st.tiers.back();
            const float prog = (nextTarget > 0) ? std::clamp(static_cast<float>(st.current) / static_cast<float>(nextTarget), 0.0f, 1.0f) : 1.0f;

            const float textX = t0.x + 80.0f;
            const float textW = std::max(80.0f, tileW - 94.0f);
            AddClippedText(adl, fBold, 13.5f, ImVec2(textX, t0.y + 11.0f), textW, unlocked ? IM_COL32(248, 250, 252, 255) : IM_COL32(190, 202, 218, 235), st.title.c_str());
            const std::string condLine = BuildAchievementConditionText(st.seriesNumber, nextTarget);
            AddClippedText(adl, fSmall, 11.0f, ImVec2(textX, t0.y + 30.0f), textW, IM_COL32(148, 163, 184, 225), condLine.c_str());

            char progBuf[96];
            std::snprintf(progBuf, sizeof(progBuf), "%s / %s  (Ур. %d/%zu)",
                FormatNumberSpaced(st.current).c_str(),
                FormatNumberSpaced(nextTarget).c_str(),
                st.unlockedTierIdx + 1,
                st.tiers.size());
            AddClippedText(adl, fSmall, 10.5f, ImVec2(textX, t0.y + 47.0f), textW, unlocked ? IM_COL32(125, 211, 252, 220) : IM_COL32(100, 116, 139, 220), progBuf);

            const ImVec2 pb0(textX, t0.y + 66.0f);
            const ImVec2 pb1(t1.x - 14.0f, pb0.y + 6.0f);
            adl->AddRectFilled(pb0, pb1, IM_COL32(15, 20, 29, 255), 3.0f);
            if (prog > 0.005f) {
                const ImU32 fillCol = unlocked ? IM_COL32(56, 189, 248, 215) : IM_COL32(59, 82, 110, 215);
                adl->AddRectFilled(pb0, ImVec2(pb0.x + (pb1.x - pb0.x) * prog, pb1.y), fillCol, 3.0f);
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        curY += achCardH + 20.0f;

        if (achModalOpen_) {
            ImGui::OpenPopup("AchSeriesDetailModal");
            achModalOpen_ = false;
        }
        if (ImGui::BeginPopupModal("AchSeriesDetailModal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
            if (selectedAchIdx_ >= 0 && static_cast<size_t>(selectedAchIdx_) < achSeries_.size()) {
                const auto& st = achSeries_[static_cast<size_t>(selectedAchIdx_)];
                ImGui::PushFont(fHeader);
                ImGui::TextColored(ColTextPrimary, "%s", st.title.c_str());
                ImGui::PopFont();
                ImGui::PushFont(fSmall);
                ImGui::TextColored(ColTextSecond, "%s  |  Текущий прогресс: %s", st.description.c_str(), FormatNumberSpaced(st.current).c_str());
                ImGui::PopFont();
                ImGui::Separator();
                ImGui::BeginChild("##AchModalBody", ImVec2(480.0f, 300.0f), ImGuiChildFlags_Border);
                ImGui::PushFont(fBold);
                ImGui::TextColored(ColAmber, u8"Уровни серии:");
                ImGui::PopFont();
                for (size_t ti = 0; ti < st.tiers.size(); ++ti) {
                    const bool done = (st.current >= st.tiers[ti]);
                    ImGui::PushFont(fSmall);
                    ImGui::TextColored(done ? ColGreen : ColTextMuted, u8"Уровень %zu: %s  -  %s",
                        ti + 1,
                        FormatNumberSpaced(st.tiers[ti]).c_str(),
                        done ? FormatUnlockDateShort(st.tierUnlockDates[ti]).c_str() : u8"не открыто");
                    ImGui::PopFont();
                }
                if (!st.details.empty()) {
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::PushFont(fBold);
                    ImGui::TextColored(ColAccentHover, u8"Зачтённые элементы (%zu):", st.details.size());
                    ImGui::PopFont();
                    for (const auto& di : st.details) {
                        ImGui::PushFont(fSmall);
                        ImGui::TextColored(ColTextPrimary, u8"- %s", di.title.c_str());
                        if (!di.subtitle.empty()) {
                            ImGui::SameLine();
                            ImGui::TextColored(ColTextMuted, u8"(%s)", di.subtitle.c_str());
                        }
                        ImGui::PopFont();
                    }
                }
                ImGui::EndChild();
            }
            ImGui::Spacing();
            if (ImGui::Button(u8"Закрыть##CloseAchModal", ImVec2(120.0f, 32.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    // =========================================================================
    // «ИТОГИ ГОДА» BANNER (Spotify Wrapped entry + Test button)
    // =========================================================================
    {
        if (reviewYear_ <= 0) reviewYear_ = nowTm.tm_year + 1900;
        const float cardFullW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
        const float bannerH = 92.0f;
        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.115f, 0.140f, 0.210f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.961f, 0.659f, 0.133f, 0.72f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::BeginChild("##YearReviewBanner", ImVec2(cardFullW, bannerH), ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar);
        ImDrawList* bdl = ImGui::GetWindowDrawList();
        const ImVec2 bWin = ImGui::GetWindowPos();
        bdl->AddRectFilledMultiColor(
            bWin, ImVec2(bWin.x + cardFullW, bWin.y + bannerH),
            IM_COL32(28, 38, 60, 255), IM_COL32(58, 42, 16, 255),
            IM_COL32(42, 30, 14, 255), IM_COL32(20, 28, 44, 255));
        const std::string yrBannerTitle = u8"Итоги года " + std::to_string(reviewYear_);
        bdl->AddText(fStat, 28.0f, ImVec2(bWin.x + 22.0f, bWin.y + 18.0f), IM_COL32(250, 204, 65, 255), yrBannerTitle.c_str());
        bdl->AddText(fBody, 13.5f, ImVec2(bWin.x + 24.0f, bWin.y + 54.0f), U32(ColTextSecond), u8"Bento-итоги, кольца жанров, начало и финал года, ТОП-10 и турнир «Битва года»");

        const float openBtnW = 148.0f;
        const float testBtnW = 90.0f;
        ImGui::SetCursorPos(ImVec2(cardFullW - 22.0f - openBtnW - testBtnW - 10.0f, 28.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(u8"Тест##YrTestBtn", ImVec2(testBtnW, 36.0f))) {
            subView_ = SubView::YearReview;
            lastYearReviewYear_ = reviewYear_;
            yearReviewPresenting_ = true;
            yearReviewRevealedBlocks_ = 1;
            yearReviewScrollFrames_ = 0;
            for (float& a : yearReviewBlockAnim_) a = 0.0f;
            yearReviewSlideAnim_ = 0.0f;
            yearReviewHeroAnim_ = 0.0f;
            scrollResetPending_ = true;
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);

        ImGui::SameLine(0.0f, 10.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ColAmber);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 0.72f, 0.22f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.08f, 0.10f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(u8"Открыть итоги##YrOpenBtn", ImVec2(openBtnW, 36.0f))) {
            subView_ = SubView::YearReview;
            lastYearReviewYear_ = reviewYear_;
            yearReviewPresenting_ = !TextUtil::IsYearReviewCompleted(appSettings, reviewYear_);
            yearReviewRevealedBlocks_ = 1;
            yearReviewScrollFrames_ = 0;
            for (float& a : yearReviewBlockAnim_) a = 0.0f;
            yearReviewSlideAnim_ = 0.0f;
            yearReviewHeroAnim_ = 0.0f;
            scrollResetPending_ = true;
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        curY += bannerH + 22.0f;
    }

    // =========================================================================
    // MOVED TO BOTTOM OF OVERVIEW: «Сбросить статистику» button + confirm modal
    // =========================================================================
    {
        const float barW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
        const float rstW = 198.0f;
        ImGui::SetCursorPos(ImVec2(padX + barW - rstW, curY));
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(28, 22, 28, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(127, 29, 29, 230));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(153, 27, 27, 255));
        ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(239, 68, 68, 125));
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(252, 165, 165, 255));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushFont(fSmall);
        if (ImGui::Button(u8"Сбросить статистику##ResetStatsBtn", ImVec2(rstW, 32.0f))) {
            resetStatsModalOpen_ = true;
        }
        ImGui::PopFont();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(5);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        if (resetStatsModalOpen_) {
            ImGui::OpenPopup("ResetStatsConfirmModal");
            resetStatsModalOpen_ = false;
        }
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(20, 26, 36, 255));
        ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(56, 70, 96, 255));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 20.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
        if (ImGui::BeginPopupModal("ResetStatsConfirmModal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
            ImGui::PushFont(fHeader);
            ImGui::TextColored(ColTextPrimary, u8"Вы действительно хотите удалить?");
            ImGui::PopFont();
            ImGui::Spacing();
            ImGui::PushFont(fBody);
            ImGui::TextWrapped(u8"Будут очищены все прослушивания, время с музыкой, история пополнения и удаления библиотеки, статус просмотра «Итогов года» и прогресс достижений.");
            ImGui::Spacing();
            ImGui::TextColored(ColGreen, u8"Треки библиотеки, оценки треков и оценки альбомов останутся без изменений.");
            ImGui::PopFont();
            ImGui::Spacing();
            ImGui::Spacing();

            const float btnW = 132.0f;
            ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - btnW * 2.0f - 10.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(220, 38, 38, 255));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(239, 68, 68, 255));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
            ImGui::PushFont(fBold);
            if (ImGui::Button(u8"Удалить##ConfirmResetStats", ImVec2(btnW, 34.0f))) {
                library.ResetStatistics();
                selectedDayKey_.clear();
                selectedLibHistoryKey_.clear();
                libHistoryCacheStatsVer_ = 0;
                libHistoryCacheLibVer_ = 0;
                achCacheDirty_ = true;
                dirty_ = true;
                yearReviewPresenting_ = true;
                yearReviewRevealedBlocks_ = 1;
                yearReviewScrollFrames_ = 0;
                for (float& a : yearReviewBlockAnim_) a = 0.0f;
                battleActive_ = false;
                battleHistory_.clear();
                battleRoundTracks_.clear();
                battleNextRound_.clear();
                battleSemifinalLosers_.clear();
                battleHasRunnerUp_ = false;
                battleHasThirdPlace_ = false;
                battleThirdPlaceMatchActive_ = false;
                battlePairIndex_ = 0;
                statusBannerText_ = u8"Статистика очищена";
                statusBannerTimer_ = 3.0f;
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopFont();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);

            ImGui::SameLine(0.0f, 10.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(36, 48, 68, 255));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(51, 65, 85, 255));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
            ImGui::PushFont(fBold);
            if (ImGui::Button(u8"Отмена##CancelResetStats", ImVec2(btnW, 34.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopFont();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        curY += 54.0f;
    }

    ImGui::SetCursorPosY(curY);
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    ImGui::EndChild();
}

