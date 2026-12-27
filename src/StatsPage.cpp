#include "StatsPage.h"

#include "ArtistPhotoService.h"
#include "Library.h"
#include "TextureCache.h"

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
constexpr ImVec4 ColAmber       = ImVec4(0.961f, 0.620f, 0.043f, 1.00f); // #F59E0B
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

void DrawCoverRounded(TextureCache& textures, ImDrawList* dl, const std::string& path, ImVec2 pMin, ImVec2 pMax, float rounding, const std::string& fallbackAudioPath = {}) {
    ID3D11ShaderResourceView* srv = textures.GetOrRequest(path, fallbackAudioPath);
    if (srv) {
        if (ID3D11SamplerState* samp = textures.GetLinearSampler()) {
            dl->AddCallback(StatsApplyLinearSampler, samp);
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rounding);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rounding);
        }
    } else {
        dl->AddRectFilled(pMin, pMax, IM_COL32(22, 30, 42, 255), rounding);
        const ImVec2 center((pMin.x + pMax.x) * 0.5f, (pMin.y + pMax.y) * 0.5f);
        const float sz = std::min(pMax.x - pMin.x, pMax.y - pMin.y) * 0.5f;
        dl->AddCircle(center, sz * 0.48f, IM_COL32(60, 74, 92, 255), 24, 1.4f);
        DrawMiniNote(dl, center, sz * 0.68f, IM_COL32(84, 100, 122, 255));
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

void BlitCoverTileRgba(
    std::vector<unsigned char>& canvas, int canvasW, int canvasH,
    int dstX, int dstY, int tileSize,
    const std::wstring& pathWide) {
    FILE* f = _wfopen(pathWide.c_str(), L"rb");
    if (!f) return;
    std::fseek(f, 0, SEEK_END);
    const long long sz = _ftelli64(f);
    if (sz <= 0 || sz > 20 * 1024 * 1024) {
        std::fclose(f);
        return;
    }
    std::fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> buf(static_cast<size_t>(sz));
    if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) {
        std::fclose(f);
        return;
    }
    std::fclose(f);

    int w = 0, h = 0, comp = 0;
    unsigned char* src = stbi_load_from_memory(buf.data(), static_cast<int>(buf.size()), &w, &h, &comp, 4);
    if (!src || w <= 0 || h <= 0) {
        if (src) stbi_image_free(src);
        return;
    }

    // Center square crop
    const int sq = std::min(w, h);
    const int ox = (w - sq) / 2;
    const int oy = (h - sq) / 2;

    for (int y = 0; y < tileSize; ++y) {
        const int cy = dstY + y;
        if (cy < 0 || cy >= canvasH) continue;
        const float gy = static_cast<float>(oy) + (static_cast<float>(y) + 0.5f) / static_cast<float>(tileSize) * static_cast<float>(sq) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(gy)), 0, h - 1);
        const int y1 = std::min(h - 1, y0 + 1);
        const float dy = std::clamp(gy - static_cast<float>(y0), 0.0f, 1.0f);

        for (int x = 0; x < tileSize; ++x) {
            const int cx = dstX + x;
            if (cx < 0 || cx >= canvasW) continue;
            const float gx = static_cast<float>(ox) + (static_cast<float>(x) + 0.5f) / static_cast<float>(tileSize) * static_cast<float>(sq) - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(gx)), 0, w - 1);
            const int x1 = std::min(w - 1, x0 + 1);
            const float dx = std::clamp(gx - static_cast<float>(x0), 0.0f, 1.0f);

            const size_t i00 = (static_cast<size_t>(y0) * w + x0) * 4;
            const size_t i10 = (static_cast<size_t>(y0) * w + x1) * 4;
            const size_t i01 = (static_cast<size_t>(y1) * w + x0) * 4;
            const size_t i11 = (static_cast<size_t>(y1) * w + x1) * 4;
            const size_t di = (static_cast<size_t>(cy) * canvasW + cx) * 4;

            for (int c = 0; c < 3; ++c) {
                const float top = src[i00 + c] * (1.0f - dx) + src[i10 + c] * dx;
                const float bot = src[i01 + c] * (1.0f - dx) + src[i11 + c] * dx;
                canvas[di + c] = static_cast<unsigned char>(std::clamp(top * (1.0f - dy) + bot * dy + 0.5f, 0.0f, 255.0f));
            }
            canvas[di + 3] = 255;
        }
    }
    stbi_image_free(src);
}

void DrawCollageFallbackOnCanvas(
    std::vector<unsigned char>& canvas, int canvasW, int canvasH,
    int dstX, int dstY, int tileSize) {
    for (int y = 0; y < tileSize; ++y) {
        const int cy = dstY + y;
        if (cy < 0 || cy >= canvasH) continue;
        for (int x = 0; x < tileSize; ++x) {
            const int cx = dstX + x;
            if (cx < 0 || cx >= canvasW) continue;
            const size_t di = (static_cast<size_t>(cy) * canvasW + cx) * 4;
            canvas[di + 0] = 20;
            canvas[di + 1] = 27;
            canvas[di + 2] = 36;
            canvas[di + 3] = 255;
        }
    }
}

void StbiWritePngCallback(void* ctx, void* data, int size) {
    FILE* f = static_cast<FILE*>(ctx);
    if (f && data && size > 0) {
        std::fwrite(data, 1, static_cast<size_t>(size), f);
    }
}

std::string PickSavePngDialog(HWND hwnd) {
    wchar_t fileBuf[MAX_PATH] = L"music_collage_3x3.png";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"PNG Image (*.png)\0*.png\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"png";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return {};
    return TextUtil::WideToUtf8(fileBuf);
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

} // namespace

void StatsPage::RebuildCollageOrder(const std::vector<RankedEntry>& items, CollageMode mode) {
    auto& keys = (mode == CollageMode::Albums) ? albumCollageKeys_ : trackCollageKeys_;
    std::vector<std::string> avail;
    avail.reserve(items.size());
    for (const auto& it : items) {
        avail.push_back(it.key);
    }

    // Remove stale keys
    keys.erase(std::remove_if(keys.begin(), keys.end(), [&](const std::string& k) {
        return std::find(avail.begin(), avail.end(), k) == avail.end();
    }), keys.end());

    // Append new keys up to 9
    for (const auto& k : avail) {
        if (keys.size() >= 9) break;
        if (std::find(keys.begin(), keys.end(), k) == keys.end()) {
            keys.push_back(k);
        }
    }
}

bool StatsPage::ExportCollagePng(HWND hwnd, const std::vector<RankedEntry>& orderedTiles) {
    const std::string savePathUtf8 = PickSavePngDialog(hwnd);
    if (savePathUtf8.empty()) return false;

    constexpr int kTile = 300;
    constexpr int kGap = 15;
    constexpr int kPad = 24;
    constexpr int kCols = 3;
    constexpr int kRows = 3;
    constexpr int kCanvasW = kPad * 2 + kCols * kTile + (kCols - 1) * kGap;
    constexpr int kCanvasH = kPad * 2 + kRows * kTile + (kRows - 1) * kGap;

    std::vector<unsigned char> canvas(static_cast<size_t>(kCanvasW) * static_cast<size_t>(kCanvasH) * 4);
    for (size_t i = 0; i < static_cast<size_t>(kCanvasW) * static_cast<size_t>(kCanvasH); ++i) {
        canvas[i * 4 + 0] = 13; // #0D1218
        canvas[i * 4 + 1] = 18;
        canvas[i * 4 + 2] = 24;
        canvas[i * 4 + 3] = 255;
    }

    for (int i = 0; i < 9; ++i) {
        const int r = i / kCols;
        const int c = i % kCols;
        const int dx = kPad + c * (kTile + kGap);
        const int dy = kPad + r * (kTile + kGap);
        DrawCollageFallbackOnCanvas(canvas, kCanvasW, kCanvasH, dx, dy, kTile);
        if (i < static_cast<int>(orderedTiles.size()) && !orderedTiles[static_cast<size_t>(i)].coverPath.empty()) {
            BlitCoverTileRgba(canvas, kCanvasW, kCanvasH, dx, dy, kTile,
                TextUtil::Utf8ToWide(orderedTiles[static_cast<size_t>(i)].coverPath));
        }
    }

    const std::wstring outWide = TextUtil::Utf8ToWide(savePathUtf8);
    FILE* f = _wfopen(outWide.c_str(), L"wb");
    if (!f) {
        statusBannerText_ = u8"Не удалось открыть файл для записи PNG";
        statusBannerTimer_ = 4.0f;
        return false;
    }
    const int ok = stbi_write_png_to_func(StbiWritePngCallback, f, kCanvasW, kCanvasH, 4, canvas.data(), kCanvasW * 4);
    std::fclose(f);

    if (ok) {
        statusBannerText_ = u8"Коллаж сохранён в PNG";
    } else {
        statusBannerText_ = u8"Ошибка при сохранении PNG";
    }
    statusBannerTimer_ = 4.0f;
    return ok != 0;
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
    size_t completedDiscographiesCount) {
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

    // Build collage candidates (fill remaining slots from library albums/tracks so 3x3 is always rich & usable)
    std::vector<RankedEntry> collageCandidates = (collageMode_ == CollageMode::Albums) ? topAlbums : topTracks;
    if (collageCandidates.size() < 9) {
        if (collageMode_ == CollageMode::Albums) {
            for (const auto& al : allAlbums) {
                if (collageCandidates.size() >= 9) break;
                const std::string k = al.artistLower + "\n" + al.titleLower;
                const bool exists = std::any_of(collageCandidates.begin(), collageCandidates.end(),
                    [&](const RankedEntry& e) { return e.key == k; });
                if (exists) continue;
                RankedEntry re;
                re.key = k;
                re.title = al.title;
                re.subtitle = al.artist;
                re.artist = al.artist;
                re.album = al.title;
                re.coverPath = al.coverPath;
                auto rit = albumRatings.find(k);
                if (rit != albumRatings.end()) re.rating = rit->second;
                collageCandidates.push_back(std::move(re));
            }
        } else {
            for (const auto& tr : allTracks) {
                if (collageCandidates.size() >= 9) break;
                const bool exists = std::any_of(collageCandidates.begin(), collageCandidates.end(),
                    [&](const RankedEntry& e) { return e.key == tr.filePath; });
                if (exists) continue;
                RankedEntry re;
                re.key = tr.filePath;
                re.title = tr.title;
                re.subtitle = tr.artist;
                re.artist = tr.artist;
                re.album = tr.album;
                re.coverPath = tr.coverPath;
                re.trackPath = tr.filePath;
                re.rating = tr.rating;
                collageCandidates.push_back(std::move(re));
            }
        }
    }

    RebuildCollageOrder(collageCandidates, collageMode_);
    const auto& activeOrderKeys = (collageMode_ == CollageMode::Albums) ? albumCollageKeys_ : trackCollageKeys_;
    std::vector<RankedEntry> orderedCollage;
    orderedCollage.reserve(activeOrderKeys.size());
    for (const auto& k : activeOrderKeys) {
        for (const auto& c : collageCandidates) {
            if (c.key == k) {
                orderedCollage.push_back(c);
                break;
            }
        }
    }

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

            // Collect available years from events + current year
            std::set<int> availYears;
            availYears.insert(nowTm.tm_year + 1900);
            availYears.insert(reviewYear_);
            for (const auto& ev : allEvents) {
                const std::tm tmE = ToLocalTm(ev.timestamp);
                const int yr = tmE.tm_year + 1900;
                if (yr >= 2000 && yr <= 2100) availYears.insert(yr);
            }

            // Year selector top-right
            {
                const float selBtnW = 64.0f;
                const float selGap = 6.0f;
                const float totalSelW = static_cast<float>(availYears.size()) * selBtnW + std::max(0, static_cast<int>(availYears.size()) - 1) * selGap;
                const float selAvailW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
                float sx = padX + selAvailW - totalSelW;
                if (sx < padX + 120.0f) sx = padX + 120.0f;
                for (int yr : availYears) {
                    const bool active = (yr == reviewYear_);
                    ImGui::SetCursorPos(ImVec2(sx, curY - 44.0f));
                    ImGui::PushStyleColor(ImGuiCol_Button, active ? ColAmber : ColBgCard);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(1.0f, 0.72f, 0.2f, 1.0f) : ColBgCardHover);
                    ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(0.08f, 0.08f, 0.08f, 1.0f) : ColTextPrimary);
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 14.0f);
                    ImGui::PushFont(fSmall);
                    const std::string yLbl = std::to_string(yr) + "##YrSel";
                    if (ImGui::Button(yLbl.c_str(), ImVec2(selBtnW, 28.0f))) {
                        reviewYear_ = yr;
                    }
                    ImGui::PopFont();
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(3);
                    sx += selBtnW + selGap;
                }
            }

            // Compute Year Review stats strictly from real user events & library
            std::vector<ListenEvent> yearEvents;
            std::unordered_set<std::string> prevArtists, prevTracks, prevAlbums, prevGenres;
            std::unordered_set<std::string> yrArtists, yrTracks, yrAlbums, yrGenres;
            double yrTotalSec = 0.0;
            ListenEvent firstEv{}, lastEv{};
            bool hasFirst = false;

            for (const auto& ev : allEvents) {
                const std::tm tmE = ToLocalTm(ev.timestamp);
                const int yr = tmE.tm_year + 1900;
                const std::string aKey = TextUtil::ToLowerUtf8(TextUtil::Trim(ev.artist));
                const std::string tKey = ev.trackPath.empty() ? (aKey + "\n" + TextUtil::ToLowerUtf8(ev.title)) : ev.trackPath;
                const std::string alKey = aKey + "\n" + TextUtil::ToLowerUtf8(TextUtil::Trim(ev.album));
                const std::string gKey = TextUtil::ToLowerUtf8(TextUtil::Trim(ev.genre));

                if (yr < reviewYear_) {
                    if (!aKey.empty()) prevArtists.insert(aKey);
                    if (!tKey.empty()) prevTracks.insert(tKey);
                    if (!alKey.empty()) prevAlbums.insert(alKey);
                    if (!gKey.empty()) prevGenres.insert(gKey);
                } else if (yr == reviewYear_) {
                    yearEvents.push_back(ev);
                    yrTotalSec += eventListenedSec(ev);
                    if (!aKey.empty()) yrArtists.insert(aKey);
                    if (!tKey.empty()) yrTracks.insert(tKey);
                    if (!alKey.empty()) yrAlbums.insert(alKey);
                    if (!gKey.empty()) yrGenres.insert(gKey);
                    if (!hasFirst || ev.timestamp < firstEv.timestamp) { firstEv = ev; hasFirst = true; }
                    if (ev.timestamp >= lastEv.timestamp) { lastEv = ev; }
                }
            }

            size_t newArtists = 0, newTracks = 0, newAlbums = 0, newGenres = 0;
            for (const auto& k : yrArtists) if (!prevArtists.count(k)) ++newArtists;
            for (const auto& k : yrTracks) if (!prevTracks.count(k)) ++newTracks;
            for (const auto& k : yrAlbums) if (!prevAlbums.count(k)) ++newAlbums;
            for (const auto& k : yrGenres) if (!prevGenres.count(k)) ++newGenres;

            // Year Top-10 Artists / Albums / Tracks
            std::unordered_map<std::string, RankedEntry> yrArtMap, yrAlbMap, yrTrkMap;
            for (const auto& ev : yearEvents) {
                const std::string aLow = TextUtil::ToLowerUtf8(ev.artist);
                const std::string alLow = TextUtil::ToLowerUtf8(ev.album);
                const std::string alKey = aLow + "\n" + alLow;
                const std::string tKey = ev.trackPath.empty() ? (aLow + "\n" + TextUtil::ToLowerUtf8(ev.title)) : ev.trackPath;

                auto& ae = yrArtMap[aLow];
                if (ae.key.empty()) {
                    ae.key = aLow;
                    ae.title = ev.artist.empty() ? u8"Неизвестный" : ev.artist;
                    ae.artist = ae.title;
                }
                ae.playCount++;

                auto& ale = yrAlbMap[alKey];
                if (ale.key.empty()) {
                    ale.key = alKey;
                    ale.title = ev.album.empty() ? u8"Неизвестный альбом" : ev.album;
                    ale.artist = ev.artist;
                    ale.album = ev.album;
                    ale.subtitle = ev.artist;
                    auto rit = albumRatings.find(alKey);
                    if (rit != albumRatings.end()) ale.rating = rit->second;
                    for (const auto& al : allAlbums) {
                        if (al.artistLower == aLow && al.titleLower == alLow) {
                            ale.coverPath = al.coverPath;
                            break;
                        }
                    }
                    if (ale.coverPath.empty()) {
                        auto pit = pathToIndex.find(ev.trackPath);
                        if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                            ale.coverPath = allTracks[pit->second].coverPath;
                            ale.trackPath = ev.trackPath;
                        }
                    }
                }
                ale.playCount++;

                auto& te = yrTrkMap[tKey];
                if (te.key.empty()) {
                    te.key = tKey;
                    te.title = ev.title;
                    te.artist = ev.artist;
                    te.album = ev.album;
                    te.subtitle = ev.artist;
                    te.trackPath = ev.trackPath;
                    auto pit = pathToIndex.find(ev.trackPath);
                    if (pit != pathToIndex.end() && pit->second < allTracks.size()) {
                        te.coverPath = allTracks[pit->second].coverPath;
                        te.rating = allTracks[pit->second].rating;
                    }
                }
                te.playCount++;
            }

            std::vector<RankedEntry> yrTopArtists, yrTopAlbums, yrTopTracks;
            for (auto& kv : yrArtMap) yrTopArtists.push_back(std::move(kv.second));
            for (auto& kv : yrAlbMap) yrTopAlbums.push_back(std::move(kv.second));
            for (auto& kv : yrTrkMap) yrTopTracks.push_back(std::move(kv.second));
            auto sortByPlays = [](const RankedEntry& a, const RankedEntry& b) {
                if (a.playCount != b.playCount) return a.playCount > b.playCount;
                return a.title < b.title;
            };
            std::sort(yrTopArtists.begin(), yrTopArtists.end(), sortByPlays);
            std::sort(yrTopAlbums.begin(), yrTopAlbums.end(), sortByPlays);
            std::sort(yrTopTracks.begin(), yrTopTracks.end(), sortByPlays);

            // Highest & lowest rated album of the year
            RankedEntry bestRatedAlb{}, worstRatedAlb{};
            bool hasBestAlb = false, hasWorstAlb = false;
            for (const auto& al : yrTopAlbums) {
                if (al.rating <= 0) continue;
                if (!hasBestAlb || al.rating > bestRatedAlb.rating || (al.rating == bestRatedAlb.rating && al.playCount > bestRatedAlb.playCount)) {
                    bestRatedAlb = al;
                    hasBestAlb = true;
                }
                if (!hasWorstAlb || al.rating < worstRatedAlb.rating || (al.rating == worstRatedAlb.rating && al.playCount > worstRatedAlb.playCount)) {
                    worstRatedAlb = al;
                    hasWorstAlb = true;
                }
            }

            const float cw = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
            ImDrawList* ydl = ImGui::GetWindowDrawList();
            const ImVec2 yWin = ImGui::GetWindowPos();
            const float scrollY = ImGui::GetScrollY();
            auto winToScr = [&](float lx, float ly) -> ImVec2 {
                return ImVec2(yWin.x + lx, yWin.y + ly - scrollY);
            };

            // 1. HERO BLOCK: Giant Year "2026" + summary counters
            {
                const float hCard = 178.0f;
                const ImVec2 p0 = winToScr(padX, curY);
                const ImVec2 p1(p0.x + cw, p0.y + hCard);
                ydl->AddRectFilledMultiColor(p0, p1, IM_COL32(24, 34, 52, 255), IM_COL32(42, 32, 18, 255), IM_COL32(14, 20, 32, 255), IM_COL32(18, 26, 40, 255));
                ydl->AddRect(p0, p1, IM_COL32(245, 168, 34, 120), 14.0f, 0, 1.4f);

                const std::string yrStr = std::to_string(reviewYear_);
                const ImVec2 yrSz = fStat->CalcTextSizeA(76.0f, 400.0f, 0.0f, yrStr.c_str());
                ydl->AddText(fStat, 76.0f, ImVec2(p0.x + (cw - yrSz.x) * 0.5f, p0.y + 18.0f), IM_COL32(250, 204, 65, 255), yrStr.c_str());

                const std::string subHero = u8"ТВОИ МУЗЫКАЛЬНЫЕ ИТОГИ ГОДА";
                const ImVec2 subSz = fBold->CalcTextSizeA(13.0f, cw, 0.0f, subHero.c_str());
                ydl->AddText(fBold, 13.0f, ImVec2(p0.x + (cw - subSz.x) * 0.5f, p0.y + 98.0f), IM_COL32(215, 224, 236, 220), subHero.c_str());

                const char* labels[4] = { u8"Прослушиваний", u8"Альбомов", u8"Исполнителей", u8"Дискографий" };
                const std::string vals[4] = {
                    std::to_string(yearEvents.size()),
                    std::to_string(yrAlbums.size()),
                    std::to_string(yrArtists.size()),
                    std::to_string(completedDiscographiesCount)
                };
                const float colW = cw / 4.0f;
                for (int i = 0; i < 4; ++i) {
                    const float cx = p0.x + colW * (static_cast<float>(i) + 0.5f);
                    const ImVec2 vsz = fBold->CalcTextSizeA(22.0f, colW, 0.0f, vals[i].c_str());
                    const ImVec2 lsz = fSmall->CalcTextSizeA(12.0f, colW, 0.0f, labels[i]);
                    ydl->AddText(fBold, 22.0f, ImVec2(cx - vsz.x * 0.5f, p0.y + 122.0f), IM_COL32(255, 255, 255, 255), vals[i].c_str());
                    ydl->AddText(fSmall, 12.0f, ImVec2(cx - lsz.x * 0.5f, p0.y + 148.0f), IM_COL32(158, 174, 198, 255), labels[i]);
                }
                curY += hCard + 18.0f;
            }

            // 2. DISCOVERIES (% and counts of newly discovered music)
            {
                const float dH = 104.0f;
                const ImVec2 p0 = winToScr(padX, curY);
                const ImVec2 p1(p0.x + cw, p0.y + dH);
                ydl->AddRectFilled(p0, p1, U32(ColBgCard), 12.0f);
                ydl->AddRect(p0, p1, U32(ColBorder), 12.0f, 0, 1.0f);
                ydl->AddText(fBold, 15.0f, ImVec2(p0.x + 20.0f, p0.y + 14.0f), U32(ColTextPrimary), u8"Открытия года");

                auto pctStr = [](size_t part, size_t total) -> std::string {
                    if (total == 0) return "0%";
                    return std::to_string(static_cast<int>(std::lround((static_cast<double>(part) * 100.0) / static_cast<double>(total)))) + "%";
                };
                const std::string dItems[4][3] = {
                    { u8"Новых исполнителей", std::to_string(newArtists), pctStr(newArtists, yrArtists.size()) },
                    { u8"Новых треков", std::to_string(newTracks), pctStr(newTracks, yrTracks.size()) },
                    { u8"Новых альбомов", std::to_string(newAlbums), pctStr(newAlbums, yrAlbums.size()) },
                    { u8"Новых жанров", std::to_string(newGenres), pctStr(newGenres, yrGenres.size()) }
                };
                const float colW = (cw - 40.0f) / 4.0f;
                for (int i = 0; i < 4; ++i) {
                    const float x = p0.x + 20.0f + colW * static_cast<float>(i);
                    ydl->AddText(fBold, 22.0f, ImVec2(x, p0.y + 42.0f), IM_COL32(96, 165, 250, 255), dItems[i][1].c_str());
                    const ImVec2 numSz = fBold->CalcTextSizeA(22.0f, colW, 0.0f, dItems[i][1].c_str());
                    ydl->AddText(fBold, 14.0f, ImVec2(x + numSz.x + 8.0f, p0.y + 48.0f), IM_COL32(34, 197, 94, 255), dItems[i][2].c_str());
                    ydl->AddText(fSmall, 12.0f, ImVec2(x, p0.y + 72.0f), U32(ColTextSecond), dItems[i][0].c_str());
                }
                curY += dH + 18.0f;
            }

            // 3. GIANT LISTENING CLOCK (DD : HH : MM)
            {
                const long long totalMin = static_cast<long long>(std::floor(yrTotalSec / 60.0));
                const long long dd = totalMin / (24 * 60);
                const long long hh = (totalMin % (24 * 60)) / 60;
                const long long mm = totalMin % 60;
                char clockBuf[64];
                std::snprintf(clockBuf, sizeof(clockBuf), "%02lld  :  %02lld  :  %02lld", dd, hh, mm);

                const float cH = 128.0f;
                const ImVec2 p0 = winToScr(padX, curY);
                const ImVec2 p1(p0.x + cw, p0.y + cH);
                ydl->AddRectFilled(p0, p1, IM_COL32(18, 28, 44, 255), 12.0f);
                ydl->AddRect(p0, p1, U32(ColBorderSoft), 12.0f, 0, 1.0f);

                const char* cTitle = u8"ВРЕМЯ ВМЕСТЕ С МУЗЫКОЙ";
                const ImVec2 tsz = fBold->CalcTextSizeA(13.0f, cw, 0.0f, cTitle);
                ydl->AddText(fBold, 13.0f, ImVec2(p0.x + (cw - tsz.x) * 0.5f, p0.y + 18.0f), U32(ColTextSecond), cTitle);

                const ImVec2 csz = fStat->CalcTextSizeA(54.0f, cw, 0.0f, clockBuf);
                ydl->AddText(fStat, 54.0f, ImVec2(p0.x + (cw - csz.x) * 0.5f, p0.y + 38.0f), IM_COL32(255, 255, 255, 255), clockBuf);

                const char* cSub = u8"ДНЕЙ             ЧАСОВ             МИНУТ";
                const ImVec2 ssz = fSmall->CalcTextSizeA(11.5f, cw, 0.0f, cSub);
                ydl->AddText(fSmall, 11.5f, ImVec2(p0.x + (cw - ssz.x) * 0.5f, p0.y + 98.0f), U32(ColTextMuted), cSub);
                curY += cH + 18.0f;
            }

            // 4. FIRST & LAST TRACK OF THE YEAR (Kinorium poster card style)
            if (hasFirst) {
                const float cardGap = 16.0f;
                const float cardW = (cw - cardGap) * 0.5f;
                const float cardH = 148.0f;
                auto drawMilestoneCard = [&](float x, const char* heading, const ListenEvent& ev) {
                    const ImVec2 p0 = winToScr(x, curY);
                    const ImVec2 p1(p0.x + cardW, p0.y + cardH);
                    ydl->AddRectFilled(p0, p1, U32(ColBgCard), 12.0f);
                    ydl->AddRect(p0, p1, U32(ColBorder), 12.0f, 0, 1.0f);
                    ydl->AddText(fBold, 13.0f, ImVec2(p0.x + 16.0f, p0.y + 12.0f), U32(ColAmber), heading);
                    std::string cov;
                    auto pit = pathToIndex.find(ev.trackPath);
                    if (pit != pathToIndex.end() && pit->second < allTracks.size()) cov = allTracks[pit->second].coverPath;
                    DrawCoverRounded(textures, ydl, cov, ImVec2(p0.x + 16.0f, p0.y + 38.0f), ImVec2(p0.x + 110.0f, p0.y + 132.0f), 8.0f, ev.trackPath);
                    const float tx = p0.x + 126.0f;
                    const float tw = std::max(60.0f, cardW - 142.0f);
                    AddClippedText(ydl, fBold, 17.0f, ImVec2(tx, p0.y + 44.0f), tw, U32(ColTextPrimary), ev.title.c_str());
                    AddClippedText(ydl, fBody, 14.0f, ImVec2(tx, p0.y + 70.0f), tw, U32(ColTextSecond), ev.artist.c_str());
                    const std::string dtStr = MakeDisplayDateRu(ToLocalTm(ev.timestamp));
                    AddClippedText(ydl, fSmall, 12.5f, ImVec2(tx, p0.y + 98.0f), tw, U32(ColTextMuted), dtStr.c_str());
                };
                drawMilestoneCard(padX, u8"ТВОЙ ПЕРВЫЙ ТРЕК ГОДА", firstEv);
                drawMilestoneCard(padX + cardW + cardGap, u8"ТВОЙ ПОСЛЕДНИЙ ТРЕК ГОДА", lastEv);
                curY += cardH + 18.0f;
            }

            // 5. TOP-10 PODIUM HELPER (giant outlined 1 / 2 / 3 + 4..10 row)
            auto drawPodiumSection = [&](const char* heading, const std::vector<RankedEntry>& list, bool isArtist) {
                if (list.empty()) return;
                const float secTop = curY;
                ydl->AddText(fBold, 17.0f, winToScr(padX, secTop), U32(ColTextPrimary), heading);
                curY += 32.0f;

                const size_t podCount = std::min<size_t>(3, list.size());
                const float pGap = 14.0f;
                const float pW = (cw - pGap * 2.0f) / 3.0f;
                const float pH = 112.0f;
                for (size_t i = 0; i < podCount; ++i) {
                    const auto& item = list[i];
                    const ImVec2 p0 = winToScr(padX + static_cast<float>(i) * (pW + pGap), curY);
                    const ImVec2 p1(p0.x + pW, p0.y + pH);
                    ydl->AddRectFilled(p0, p1, U32(ColBgCard), 12.0f);
                    const ImU32 rankCol = (i == 0) ? IM_COL32(250, 204, 21, 255) : ((i == 1) ? IM_COL32(196, 208, 224, 255) : IM_COL32(217, 138, 84, 255));
                    ydl->AddRect(p0, p1, rankCol, 12.0f, 0, 1.3f);

                    const std::string num = std::to_string(i + 1);
                    ydl->AddText(fStat, 62.0f, ImVec2(p0.x + 16.0f, p0.y + 18.0f), IM_COL32(rankCol & 0xFF, (rankCol >> 8) & 0xFF, (rankCol >> 16) & 0xFF, 220), num.c_str());

                    const float covX = p0.x + 62.0f;
                    const float covSz = 78.0f;
                    if (isArtist) {
                        const std::string onlinePhoto = artistPhotos.GetOrRequestPhotoPath(item.artist);
                        ID3D11ShaderResourceView* psrv = !onlinePhoto.empty() ? textures.GetOrRequest(onlinePhoto) : nullptr;
                        if (psrv) {
                            ydl->AddImageRounded(ToImTex(psrv), ImVec2(covX, p0.y + 17.0f), ImVec2(covX + covSz, p0.y + 17.0f + covSz), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, covSz * 0.5f);
                        } else {
                            ydl->AddCircleFilled(ImVec2(covX + covSz * 0.5f, p0.y + 17.0f + covSz * 0.5f), covSz * 0.5f, IM_COL32(28, 40, 58, 255), 32);
                            const std::string init = item.artist.empty() ? "?" : item.artist.substr(0, 1);
                            const ImVec2 isz = fHeader->CalcTextSizeA(26.0f, covSz, 0.0f, init.c_str());
                            ydl->AddText(fHeader, 26.0f, ImVec2(covX + (covSz - isz.x) * 0.5f, p0.y + 17.0f + (covSz - isz.y) * 0.5f), U32(ColTextSecond), init.c_str());
                        }
                    } else {
                        DrawCoverRounded(textures, ydl, item.coverPath, ImVec2(covX, p0.y + 17.0f), ImVec2(covX + covSz, p0.y + 17.0f + covSz), 8.0f, item.trackPath);
                    }

                    const float tx = covX + covSz + 12.0f;
                    const float tw = std::max(40.0f, p1.x - tx - 12.0f);
                    AddClippedText(ydl, fBold, 15.0f, ImVec2(tx, p0.y + 28.0f), tw, U32(ColTextPrimary), item.title.c_str());
                    if (!isArtist) {
                        AddClippedText(ydl, fSmall, 12.5f, ImVec2(tx, p0.y + 52.0f), tw, U32(ColTextSecond), item.artist.c_str());
                    }
                    const std::string pc = FormatPlaysRu(item.playCount);
                    AddClippedText(ydl, fSmall, 12.0f, ImVec2(tx, p0.y + 74.0f), tw, rankCol, pc.c_str());
                }
                curY += pH + 10.0f;

                if (list.size() > 3) {
                    const size_t restCount = std::min<size_t>(7, list.size() - 3);
                    const float rGap = 8.0f;
                    const float rW = (cw - rGap * 6.0f) / 7.0f;
                    const float rH = 54.0f;
                    for (size_t i = 0; i < restCount; ++i) {
                        const auto& item = list[3 + i];
                        const ImVec2 p0 = winToScr(padX + static_cast<float>(i) * (rW + rGap), curY);
                        const ImVec2 p1(p0.x + rW, p0.y + rH);
                        ydl->AddRectFilled(p0, p1, U32(ColBgInner), 8.0f);
                        ydl->AddRect(p0, p1, U32(ColBorder), 8.0f, 0, 1.0f);
                        const std::string nm = std::to_string(4 + i) + ". " + item.title;
                        AddClippedText(ydl, fBold, 12.5f, ImVec2(p0.x + 8.0f, p0.y + 10.0f), rW - 16.0f, U32(ColTextPrimary), nm.c_str());
                        AddClippedText(ydl, fSmall, 11.5f, ImVec2(p0.x + 8.0f, p0.y + 30.0f), rW - 16.0f, U32(ColTextMuted), FormatPlaysRu(item.playCount).c_str());
                    }
                    curY += rH + 18.0f;
                } else {
                    curY += 10.0f;
                }
            };

            drawPodiumSection(u8"ТОП-10 ИСПОЛНИТЕЛЕЙ ГОДА", yrTopArtists, true);
            drawPodiumSection(u8"ТОП-10 АЛЬБОМОВ ГОДА", yrTopAlbums, false);

            // 6. HIGHLIGHT CARDS: Most played track / Highest rated album / Lowest rated album
            {
                const float hGap = 14.0f;
                const float hW = (cw - hGap * 2.0f) / 3.0f;
                const float hH = 112.0f;
                auto drawHighlight = [&](float x, const char* title, const RankedEntry* entry, const std::string& badgeText, ImU32 badgeCol) {
                    const ImVec2 p0 = winToScr(x, curY);
                    const ImVec2 p1(p0.x + hW, p0.y + hH);
                    ydl->AddRectFilled(p0, p1, U32(ColBgCard), 12.0f);
                    ydl->AddRect(p0, p1, U32(ColBorder), 12.0f, 0, 1.0f);
                    ydl->AddText(fBold, 12.0f, ImVec2(p0.x + 14.0f, p0.y + 10.0f), badgeCol, title);
                    if (entry) {
                        DrawCoverRounded(textures, ydl, entry->coverPath, ImVec2(p0.x + 14.0f, p0.y + 32.0f), ImVec2(p0.x + 78.0f, p0.y + 96.0f), 8.0f, entry->trackPath);
                        const float tx = p0.x + 88.0f;
                        const float tw = std::max(40.0f, hW - 102.0f);
                        AddClippedText(ydl, fBold, 14.0f, ImVec2(tx, p0.y + 36.0f), tw, U32(ColTextPrimary), entry->title.c_str());
                        AddClippedText(ydl, fSmall, 12.0f, ImVec2(tx, p0.y + 58.0f), tw, U32(ColTextSecond), entry->artist.c_str());
                        AddClippedText(ydl, fBold, 12.5f, ImVec2(tx, p0.y + 78.0f), tw, badgeCol, badgeText.c_str());
                    } else {
                        ydl->AddText(fSmall, 12.5f, ImVec2(p0.x + 14.0f, p0.y + 54.0f), U32(ColTextMuted), u8"Недостаточно данных за год");
                    }
                };
                const RankedEntry* topTrkPtr = yrTopTracks.empty() ? nullptr : &yrTopTracks.front();
                drawHighlight(padX, u8"САМЫЙ ПРОСЛУШИВАЕМЫЙ ТРЕК", topTrkPtr, topTrkPtr ? FormatPlaysRu(topTrkPtr->playCount) : "", IM_COL32(96, 165, 250, 255));
                drawHighlight(padX + hW + hGap, u8"САМЫЙ ВЫСОКООЦЕНЁННЫЙ АЛЬБОМ", hasBestAlb ? &bestRatedAlb : nullptr, hasBestAlb ? (std::to_string(bestRatedAlb.rating) + " / 10") : "", IM_COL32(34, 197, 94, 255));
                drawHighlight(padX + (hW + hGap) * 2.0f, u8"САМЫЙ НИЗКООЦЕНЁННЫЙ АЛЬБОМ", hasWorstAlb ? &worstRatedAlb : nullptr, hasWorstAlb ? (std::to_string(worstRatedAlb.rating) + " / 10") : "", IM_COL32(239, 68, 68, 255));
                curY += hH + 20.0f;
            }

            // 7. ACHIEVEMENTS UNLOCKED THIS YEAR
            {
                std::vector<AchievementRecord> achRecs;
                library.GetAchievementsSnapshot(achRecs);
                std::vector<std::string> yrAchIds;
                for (const auto& ar : achRecs) {
                    const std::tm tmA = ToLocalTm(ar.unlockedAt);
                    if (tmA.tm_year + 1900 == reviewYear_) yrAchIds.push_back(ar.id);
                }
                const float aH = 104.0f;
                const ImVec2 p0 = winToScr(padX, curY);
                const ImVec2 p1(p0.x + cw, p0.y + aH);
                ydl->AddRectFilled(p0, p1, U32(ColBgCard), 12.0f);
                ydl->AddRect(p0, p1, U32(ColBorder), 12.0f, 0, 1.0f);
                const std::string hdr = u8"ДОСТИЖЕНИЯ " + std::to_string(reviewYear_) + u8" ГОДА: " + std::to_string(yrAchIds.size());
                ydl->AddText(fBold, 15.0f, ImVec2(p0.x + 20.0f, p0.y + 16.0f), U32(ColAmber), hdr.c_str());
                if (yrAchIds.empty()) {
                    ydl->AddText(fBody, 13.5f, ImVec2(p0.x + 20.0f, p0.y + 52.0f), U32(ColTextSecond), u8"Слушайте альбомы, ставьте оценки и завершайте дискографии, чтобы открыть бейджи.");
                } else {
                    float bx = p0.x + 20.0f;
                    for (size_t i = 0; i < yrAchIds.size() && bx + 56.0f < p1.x - 16.0f; ++i) {
                        ydl->AddCircleFilled(ImVec2(bx + 22.0f, p0.y + 62.0f), 20.0f, IM_COL32(245, 168, 34, 210), 24);
                        ydl->AddCircle(ImVec2(bx + 22.0f, p0.y + 62.0f), 20.0f, IM_COL32(255, 224, 130, 255), 24, 1.6f);
                        ydl->AddText(fBold, 12.0f, ImVec2(bx + 14.0f, p0.y + 55.0f), IM_COL32(20, 24, 32, 255), "OK");
                        bx += 54.0f;
                    }
                }
                curY += aH + 24.0f;
            }

            ImGui::SetCursorPosY(curY + 12.0f);
            ImGui::Dummy(ImVec2(1.0f, 1.0f));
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
    // 1 & 2. TOP ARTISTS (LEFT) + TOP ALBUMS (RIGHT) — 2 COLUMNS, EACH 4x2 (8 CARDS)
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

        ImGui::SetCursorPos(ImVec2(padX, curY));
        const ImVec2 hPos = ImGui::GetCursorScreenPos();
        AddClippedText(dl, fBold, 18.0f, hPos, pageW - 180.0f, U32(ColTextPrimary), u8"Топ треков");
        RenderLastFmPeriodCombo("##StatsTracksPerBtn", "##StatsTracksPerPopup", tracksPeriod_, fSmall, padX + pageW, curY - 2.0f);
        curY += 34.0f;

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
    // 6. FULL-WIDTH INTERACTIVE 3x3 COLLAGE (old StatsTopList removed)
    // =========================================================================
    const float rightBotW = pageW;
    const float botH = 448.0f;

    // 6b. Right: Interactive 3x3 Collage
    ImGui::SetCursorPos(ImVec2(padX, curY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##StatsCollageCard", ImVec2(rightBotW, botH), ImGuiChildFlags_Border,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    {
        const float wColAlb = CalcPillButtonWidth(fSmall, u8"Альбомы##ColAlb", 10.0f);
        const float wColTrk = CalcPillButtonWidth(fSmall, u8"Треки##ColTrk", 10.0f);
        const float modeClusterW = wColAlb + wColTrk + 6.0f;

        ImGui::SetCursorPos(ImVec2(16.0f, 15.0f));
        ImGui::PushFont(fBold);
        const float maxTitleW = std::max(80.0f, rightBotW - modeClusterW - 44.0f);
        ImDrawList* colHdrDl = ImGui::GetWindowDrawList();
        const ImVec2 cHdrWin = ImGui::GetWindowPos();
        AddClippedText(colHdrDl, fBold, 15.0f, ImVec2(cHdrWin.x + 16.0f, cHdrWin.y + 15.0f), maxTitleW, U32(ColTextPrimary), u8"Коллаж 3×3");
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(std::max(160.0f, rightBotW - modeClusterW - 16.0f), 11.0f));
        if (RenderSegmentedPillButton(u8"Альбомы##ColAlb", collageMode_ == CollageMode::Albums, fSmall, 26.0f, 10.0f)) {
            collageMode_ = CollageMode::Albums;
            collageClickSwapIdx_ = -1;
        }
        ImGui::SameLine(0.0f, 6.0f);
        if (RenderSegmentedPillButton(u8"Треки##ColTrk", collageMode_ == CollageMode::Tracks, fSmall, 26.0f, 10.0f)) {
            collageMode_ = CollageMode::Tracks;
            collageClickSwapIdx_ = -1;
        }

        // Checkboxes strictly anchored to left edge + 16px, Download PNG strictly anchored right edge - 16px
        const float dlBtnW = 114.0f;
        const float dlBtnX = rightBotW - dlBtnW - 16.0f;
        ImGui::SetCursorPos(ImVec2(16.0f, 46.0f));
        ImGui::PushFont(fSmall);
        ImGui::PushClipRect(
            ImVec2(cHdrWin.x + 12.0f, cHdrWin.y + 40.0f),
            ImVec2(cHdrWin.x + std::max(120.0f, dlBtnX - 10.0f), cHdrWin.y + 76.0f),
            true);
        ImGui::Checkbox(u8"Названия и оценки", &collageShowLabels_);
        const float afterFirstCbW = ImGui::GetItemRectSize().x;
        if (16.0f + afterFirstCbW + 14.0f + 190.0f < dlBtnX) {
            ImGui::SameLine(0.0f, 14.0f);
            ImGui::Checkbox(u8"Показывать прослушивания", &collageShowPlays_);
        }
        ImGui::PopClipRect();
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(dlBtnX, 42.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fSmall);
        if (ImGui::Button(u8"Скачать PNG", ImVec2(dlBtnW, 28.0f))) {
            ExportCollagePng(hwnd, orderedCollage);
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        if (16.0f + afterFirstCbW + 14.0f + 190.0f >= dlBtnX) {
            ImGui::SetCursorPos(ImVec2(16.0f, 70.0f));
            ImGui::PushFont(fSmall);
            ImGui::Checkbox(u8"Показывать прослушивания", &collageShowPlays_);
            ImGui::PopFont();
        }

        if (!statusBannerText_.empty()) {
            const float bannerY = (16.0f + afterFirstCbW + 14.0f + 190.0f >= dlBtnX) ? 94.0f : 74.0f;
            ImGui::SetCursorPos(ImVec2(16.0f, bannerY));
            ImGui::PushFont(fSmall);
            ImGui::TextColored(ColGreen, "%s", statusBannerText_.c_str());
            ImGui::PopFont();
        }

        // Interactive 3x3 grid of covers
        const float gridTopY = (16.0f + afterFirstCbW + 14.0f + 190.0f >= dlBtnX) ? 102.0f : 86.0f;
        const float tileGap = 10.0f;
        const float maxGridH = botH - gridTopY - 18.0f;
        const float maxGridW = rightBotW - 32.0f;
        const float tileSz = std::min((maxGridW - tileGap * 2.0f) / 3.0f, (maxGridH - tileGap * 2.0f) / 3.0f);
        const float gridTotalW = tileSz * 3.0f + tileGap * 2.0f;
        const float gridStartX = (rightBotW - gridTotalW) * 0.5f;

        ImDrawList* cdl = ImGui::GetWindowDrawList();
        const ImVec2 cWin = ImGui::GetWindowPos();

        int swapA = -1;
        int swapB = -1;

        for (int i = 0; i < 9; ++i) {
            const int r = i / 3;
            const int c = i % 3;
            const float tx = gridStartX + static_cast<float>(c) * (tileSz + tileGap);
            const float ty = gridTopY + static_cast<float>(r) * (tileSz + tileGap);
            const ImVec2 tMin(cWin.x + tx, cWin.y + ty);
            const ImVec2 tMax(tMin.x + tileSz, tMin.y + tileSz);

            ImGui::SetCursorPos(ImVec2(tx, ty));
            ImGui::PushID(500 + i);
            const bool clicked = ImGui::InvisibleButton("##CollageTile", ImVec2(tileSz, tileSz));
            const bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            const bool hasTile = (i < static_cast<int>(orderedCollage.size()));
            if (hasTile && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                ImGui::SetDragDropPayload("COLLAGE_TILE_IDX", &i, sizeof(int));
                ImGui::EndDragDropSource();
            }
            if (hasTile && ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("COLLAGE_TILE_IDX")) {
                    swapA = *static_cast<const int*>(p->Data);
                    swapB = i;
                }
                ImGui::EndDragDropTarget();
            }
            if (hasTile && clicked) {
                if (collageClickSwapIdx_ < 0) {
                    collageClickSwapIdx_ = i;
                } else if (collageClickSwapIdx_ == i) {
                    collageClickSwapIdx_ = -1;
                } else {
                    swapA = collageClickSwapIdx_;
                    swapB = i;
                    collageClickSwapIdx_ = -1;
                }
            }

            if (hasTile) {
                const auto& tile = orderedCollage[static_cast<size_t>(i)];
                DrawCoverRounded(textures, cdl, tile.coverPath, tMin, tMax, 8.0f, tile.trackPath);
                const bool isPicked = (collageClickSwapIdx_ == i);
                cdl->AddRect(tMin, tMax, isPicked ? U32(ColAccent) : (hov ? U32(ColAccentHover) : U32(ColBorderSoft)),
                    8.0f, 0, isPicked ? 2.2f : 1.0f);

                if (collageShowLabels_ || collageShowPlays_) {
                    cdl->AddRectFilled(
                        ImVec2(tMin.x, tMax.y - 32.0f), tMax,
                        IM_COL32(8, 12, 18, 195), 8.0f, ImDrawFlags_RoundCornersBottom);
                    if (collageShowLabels_) {
                        std::string lbl = tile.title;
                        if (tile.rating > 0) lbl += " (" + std::to_string(tile.rating) + "/10)";
                        AddClippedText(cdl, fSmall, 11.5f, ImVec2(tMin.x + 6.0f, tMax.y - 28.0f), tileSz - 12.0f, U32(ColTextPrimary), lbl.c_str());
                    }
                    if (collageShowPlays_) {
                        const std::string pStr = std::to_string(tile.playCount) + u8" просл.";
                        AddClippedText(cdl, fSmall, 11.0f, ImVec2(tMin.x + 6.0f, tMax.y - 14.0f), tileSz - 12.0f, U32(ColTextSecond), pStr.c_str());
                    }
                }

                if (hov) {
                    ImGui::BeginTooltip();
                    ImGui::Text("%d. %s — %s", i + 1, tile.title.c_str(), tile.subtitle.c_str());
                    ImGui::TextDisabled(u8"Перетащите или кликните две плитки, чтобы поменять местами");
                    ImGui::EndTooltip();
                }
            } else {
                cdl->AddRectFilled(tMin, tMax, U32(ColBgInner), 8.0f);
                cdl->AddRect(tMin, tMax, U32(ColBorder), 8.0f, 0, 1.0f);
            }
            ImGui::PopID();
        }

        auto& keys = (collageMode_ == CollageMode::Albums) ? albumCollageKeys_ : trackCollageKeys_;
        if (swapA >= 0 && swapB >= 0 && swapA != swapB &&
            static_cast<size_t>(swapA) < keys.size() &&
            static_cast<size_t>(swapB) < keys.size()) {
            std::swap(keys[static_cast<size_t>(swapA)], keys[static_cast<size_t>(swapB)]);
        }
    }
    ImGui::EndChild();

    ImGui::SetCursorPosY(curY + botH + 22.0f);
    curY += botH + 22.0f;

    // =========================================================================
    // TASK #10: INTERACTIVE «ИСТОРИЯ ПОПОЛНЕНИЯ БИБЛИОТЕКИ» (Bar + Trend Line)
    // =========================================================================
    {
        const uint64_t curLibVer = library.GetVersion();
        const bool needRebuild = (libHistoryCacheLibVer_ != curLibVer ||
                                  libHistoryCacheTrackCount_ != allTracks.size() ||
                                  libHistoryCachePeriod_ != libHistoryPeriod_);
        if (needRebuild) {
            libHistoryCacheLibVer_ = curLibVer;
            libHistoryCacheTrackCount_ = allTracks.size();
            libHistoryCachePeriod_ = libHistoryPeriod_;
            libHistoryBuckets_.clear();
            libHistoryAdded7d_ = 0;
            libHistoryAdded30d_ = 0;

            const int64_t cut7 = nowSec - 7LL * 86400LL;
            const int64_t cut30 = nowSec - 30LL * 86400LL;
            for (const auto& t : allTracks) {
                if (t.addedTimestamp >= cut7) ++libHistoryAdded7d_;
                if (t.addedTimestamp >= cut30) ++libHistoryAdded30d_;
            }

            std::map<std::string, LibHistoryBucket> bmap;
            int priorCount = 0;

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

            int64_t periodCut = 0;
            if (libHistoryPeriod_ == LibHistoryPeriod::Days7) periodCut = nowSec - 7LL * 86400LL;
            else if (libHistoryPeriod_ == LibHistoryPeriod::Days30) periodCut = nowSec - 30LL * 86400LL;
            else if (libHistoryPeriod_ == LibHistoryPeriod::Months12) periodCut = nowSec - 365LL * 86400LL;

            for (size_t i = 0; i < allTracks.size(); ++i) {
                const int64_t ts = (allTracks[i].addedTimestamp > 0) ? allTracks[i].addedTimestamp : nowSec;
                if (periodCut > 0 && ts < periodCut) {
                    ++priorCount;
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
                b.addedCount += 1;
                b.trackIndices.push_back(i);
            }

            int running = priorCount;
            libHistoryBuckets_.reserve(bmap.size());
            for (auto& kv : bmap) {
                running += kv.second.addedCount;
                kv.second.cumulativeCount = running;
                libHistoryBuckets_.push_back(std::move(kv.second));
            }
        }

        const float cardFullW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
        const float histH = 310.0f;
        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::BeginChild("##LibHistoryCard", ImVec2(cardFullW, histH), ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar);

        ImDrawList* hdl = ImGui::GetWindowDrawList();
        const ImVec2 hWin = ImGui::GetWindowPos();

        // Title + KPI row
        hdl->AddText(fBold, 15.0f, ImVec2(hWin.x + 18.0f, hWin.y + 14.0f), U32(ColTextPrimary), u8"История пополнения библиотеки");

        const std::string kpi7 = std::to_string(libHistoryAdded7d_);
        const std::string kpi30 = std::to_string(libHistoryAdded30d_);
        const std::string kpiAll = std::to_string(allTracks.size());
        hdl->AddText(fBold, 20.0f, ImVec2(hWin.x + 18.0f, hWin.y + 40.0f), IM_COL32(34, 197, 94, 255), kpi7.c_str());
        hdl->AddText(fSmall, 11.5f, ImVec2(hWin.x + 18.0f, hWin.y + 62.0f), U32(ColTextMuted), u8"за 7 дней");

        hdl->AddText(fBold, 20.0f, ImVec2(hWin.x + 128.0f, hWin.y + 40.0f), IM_COL32(96, 165, 250, 255), kpi30.c_str());
        hdl->AddText(fSmall, 11.5f, ImVec2(hWin.x + 128.0f, hWin.y + 62.0f), U32(ColTextMuted), u8"за месяц");

        hdl->AddText(fBold, 20.0f, ImVec2(hWin.x + 238.0f, hWin.y + 40.0f), U32(ColTextPrimary), kpiAll.c_str());
        hdl->AddText(fSmall, 11.5f, ImVec2(hWin.x + 238.0f, hWin.y + 62.0f), U32(ColTextMuted), u8"всего треков");

        // Period selector pills top-right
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
                ImGui::SetCursorPos(ImVec2(px, 14.0f));
                if (RenderSegmentedPillButton(kPers[i].lbl, libHistoryPeriod_ == kPers[i].p, fSmall, 26.0f, 10.0f)) {
                    libHistoryPeriod_ = kPers[i].p;
                    selectedLibHistoryKey_.clear();
                }
                px -= 6.0f;
            }
        }

        // Combined Bar + Cumulative Smooth Line Chart
        const float plotX = hWin.x + 48.0f;
        const float plotY = hWin.y + 92.0f;
        const float plotW = std::max(140.0f, cardFullW - 102.0f);
        const float plotH = 178.0f;

        for (int g = 0; g <= 4; ++g) {
            const float gy = plotY + plotH * (static_cast<float>(g) / 4.0f);
            hdl->AddLine(ImVec2(plotX, gy), ImVec2(plotX + plotW, gy), IM_COL32(52, 72, 98, 95), 1.0f);
        }

        if (libHistoryBuckets_.empty()) {
            hdl->AddText(fBody, 13.5f, ImVec2(plotX + 20.0f, plotY + plotH * 0.45f), U32(ColTextMuted), u8"За выбранный период нет добавленных треков");
        } else {
            int maxAdded = 1;
            int minCum = libHistoryBuckets_.front().cumulativeCount;
            int maxCum = libHistoryBuckets_.back().cumulativeCount;
            for (const auto& b : libHistoryBuckets_) {
                if (b.addedCount > maxAdded) maxAdded = b.addedCount;
                if (b.cumulativeCount < minCum) minCum = b.cumulativeCount;
                if (b.cumulativeCount > maxCum) maxCum = b.cumulativeCount;
            }
            const int cumSpan = std::max(1, maxCum - std::min(0, minCum));
            const size_t n = libHistoryBuckets_.size();
            const float slotW = plotW / static_cast<float>(n);
            const float barW = std::clamp(slotW * 0.56f, 6.0f, 32.0f);

            std::vector<ImVec2> linePts;
            linePts.reserve(n);

            // Left Y-axis (cumulative total) & Right Y-axis (added per period)
            hdl->AddText(fSmall, 10.5f, ImVec2(hWin.x + 8.0f, plotY - 6.0f), U32(ColTextMuted), std::to_string(maxCum).c_str());
            hdl->AddText(fSmall, 10.5f, ImVec2(hWin.x + 8.0f, plotY + plotH - 8.0f), U32(ColTextMuted), "0");
            hdl->AddText(fSmall, 10.5f, ImVec2(plotX + plotW + 8.0f, plotY - 6.0f), IM_COL32(74, 222, 128, 220), std::to_string(maxAdded).c_str());

            for (size_t i = 0; i < n; ++i) {
                const auto& b = libHistoryBuckets_[i];
                const float cx = plotX + slotW * (static_cast<float>(i) + 0.5f);
                const float barFrac = static_cast<float>(b.addedCount) / static_cast<float>(maxAdded);
                const float bh = std::max(2.0f, barFrac * plotH * 0.90f);
                const bool isSel = (!selectedLibHistoryKey_.empty() && selectedLibHistoryKey_ == b.key);

                ImGui::SetCursorPos(ImVec2(cx - hWin.x - slotW * 0.48f, plotY - hWin.y));
                ImGui::PushID(static_cast<int>(78000 + i));
                const bool clicked = ImGui::InvisibleButton("##LhBar", ImVec2(std::max(10.0f, slotW * 0.96f), plotH + 22.0f));
                const bool hov = ImGui::IsItemHovered();
                ImGui::PopID();

                if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (clicked) {
                    selectedLibHistoryKey_ = isSel ? std::string() : b.key;
                }

                const ImU32 barCol = isSel
                    ? IM_COL32(34, 197, 94, 240)
                    : (hov ? IM_COL32(74, 222, 128, 210) : IM_COL32(74, 222, 128, 128));
                hdl->AddRectFilled(
                    ImVec2(cx - barW * 0.5f, plotY + plotH - bh),
                    ImVec2(cx + barW * 0.5f, plotY + plotH),
                    barCol, 3.0f, ImDrawFlags_RoundCornersTop);

                const float cumFrac = static_cast<float>(b.cumulativeCount - std::min(0, minCum)) / static_cast<float>(cumSpan);
                const float ly = plotY + plotH - cumFrac * plotH * 0.88f;
                linePts.emplace_back(cx, ly);

                // Sparse X-axis labels so text never overlaps
                const size_t stepLbl = (n <= 12) ? 1 : (n / 10 + 1);
                if (i % stepLbl == 0 || i + 1 == n) {
                    const ImVec2 lsz = fSmall->CalcTextSizeA(10.5f, slotW * 2.5f, 0.0f, b.shortLabel.c_str());
                    hdl->AddText(fSmall, 10.5f, ImVec2(cx - lsz.x * 0.5f, plotY + plotH + 6.0f), U32(ColTextMuted), b.shortLabel.c_str());
                }

                if (hov) {
                    ImGui::BeginTooltip();
                    ImGui::Text("%s", b.fullLabel.c_str());
                    ImGui::TextColored(ColGreen, u8"Добавлено: +%d", b.addedCount);
                    ImGui::TextColored(ColTextSecond, u8"Всего в библиотеке: %d", b.cumulativeCount);
                    ImGui::TextDisabled(u8"Нажмите, чтобы увидеть список треков");
                    ImGui::EndTooltip();
                }
            }

            // Smooth cumulative line overlay
            if (linePts.size() >= 2) {
                hdl->AddPolyline(linePts.data(), static_cast<int>(linePts.size()), IM_COL32(22, 163, 74, 255), ImDrawFlags_None, 2.4f);
            }
            for (const auto& pt : linePts) {
                hdl->AddCircleFilled(pt, 3.2f, IM_COL32(34, 197, 94, 255), 12);
                hdl->AddCircle(pt, 3.2f, IM_COL32(15, 23, 36, 255), 12, 1.0f);
            }
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        curY += histH + 12.0f;

        // Expandable track list when user clicks any bar/point
        if (!selectedLibHistoryKey_.empty()) {
            const LibHistoryBucket* selBucket = nullptr;
            for (const auto& b : libHistoryBuckets_) {
                if (b.key == selectedLibHistoryKey_) { selBucket = &b; break; }
            }
            if (selBucket && !selBucket->trackIndices.empty()) {
                const float maxShowRows = std::min<float>(static_cast<float>(selBucket->trackIndices.size()), 6.0f);
                const float listCardH = 52.0f + maxShowRows * 48.0f + 12.0f;
                ImGui::SetCursorPos(ImVec2(padX, curY));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgInner);
                ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
                ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
                ImGui::BeginChild("##LibHistorySelectedList", ImVec2(cardFullW, listCardH), ImGuiChildFlags_Border, ImGuiWindowFlags_AlwaysVerticalScrollbar);

                ImGui::SetCursorPos(ImVec2(14.0f, 12.0f));
                ImGui::PushFont(fBold);
                ImGui::TextColored(ColGreen, u8"Добавлено %s (%zu)", selBucket->fullLabel.c_str(), selBucket->trackIndices.size());
                ImGui::PopFont();
                ImGui::SameLine(cardFullW - 104.0f);
                if (ImGui::SmallButton(u8"Закрыть##CloseLHList")) {
                    selectedLibHistoryKey_.clear();
                }

                float ry = 44.0f;
                ImDrawList* ldl = ImGui::GetWindowDrawList();
                const ImVec2 lWin = ImGui::GetWindowPos();
                const float lScrY = ImGui::GetScrollY();
                for (size_t k = 0; k < selBucket->trackIndices.size(); ++k) {
                    const size_t tIdx = selBucket->trackIndices[k];
                    if (tIdx >= allTracks.size()) continue;
                    const auto& tr = allTracks[tIdx];
                    const ImVec2 r0(lWin.x + 12.0f, lWin.y + ry - lScrY);
                    const ImVec2 r1(lWin.x + cardFullW - 26.0f, r0.y + 42.0f);
                    ImGui::SetCursorPos(ImVec2(12.0f, ry));
                    ImGui::PushID(static_cast<int>(88000 + k));
                    if (ImGui::InvisibleButton("##LhTrkRow", ImVec2(cardFullW - 38.0f, 42.0f)) && onPlayTrack) {
                        onPlayTrack(tr.filePath);
                    }
                    const bool rhov = ImGui::IsItemHovered();
                    if (rhov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    ImGui::PopID();
                    if (rhov) ldl->AddRectFilled(r0, r1, U32(ColBgCardHover), 6.0f);
                    DrawCoverRounded(textures, ldl, tr.coverPath, ImVec2(r0.x + 6.0f, r0.y + 4.0f), ImVec2(r0.x + 40.0f, r0.y + 38.0f), 5.0f, tr.filePath);
                    AddClippedText(ldl, fBold, 13.0f, ImVec2(r0.x + 50.0f, r0.y + 5.0f), cardFullW - 180.0f, U32(ColTextPrimary), tr.title.c_str());
                    AddClippedText(ldl, fSmall, 11.5f, ImVec2(r0.x + 50.0f, r0.y + 23.0f), cardFullW - 180.0f, U32(ColTextSecond), tr.artist.c_str());
                    AddClippedText(ldl, fSmall, 12.0f, ImVec2(r1.x - 56.0f, r0.y + 13.0f), 50.0f, U32(ColAccentHover), u8"Играть");
                    ry += 48.0f;
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(2);
                curY += listCardH + 14.0f;
            }
        }
    }

    // =========================================================================
    // TASK #9A: ACHIEVEMENTS SYSTEM (modern circular colorful badges)
    // =========================================================================
    {
        struct AchDef {
            const char* id;
            const char* title;
            size_t current;
            size_t target;
            ImU32 color;
            int tierStars;
        };

        // Compute real counters from library & stats
        size_t totalRated = 0;
        for (const auto& t : allTracks) if (t.rating > 0) ++totalRated;
        for (const auto& kv : albumRatings) if (kv.second > 0) ++totalRated;

        const size_t totalAlbums = allAlbums.size();
        const size_t totalTracksCnt = allTracks.size();
        const size_t streakCnt = static_cast<size_t>(std::max(0, longestStreak));

        const AchDef defs[] = {
            { "disco_5",   u8"5 дискографий",   completedDiscographiesCount, 5,     IM_COL32(236, 72, 153, 255), 1 },
            { "disco_10",  u8"10 дискографий",  completedDiscographiesCount, 10,    IM_COL32(249, 115, 22, 255), 2 },
            { "disco_25",  u8"25 дискографий",  completedDiscographiesCount, 25,    IM_COL32(234, 179, 8, 255),  3 },
            { "disco_50",  u8"50 дискографий",  completedDiscographiesCount, 50,    IM_COL32(59, 130, 246, 255), 4 },
            { "disco_100", u8"100 дискографий", completedDiscographiesCount, 100,   IM_COL32(168, 85, 247, 255), 5 },
            { "alb_10",    u8"10 альбомов",     totalAlbums,                 10,    IM_COL32(34, 197, 94, 255),  1 },
            { "alb_50",    u8"50 альбомов",     totalAlbums,                 50,    IM_COL32(14, 165, 233, 255), 2 },
            { "alb_100",   u8"100 альбомов",    totalAlbums,                 100,   IM_COL32(99, 102, 241, 255), 3 },
            { "trk_1000",  u8"1 000 треков",    totalTracksCnt,              1000,  IM_COL32(20, 184, 166, 255), 1 },
            { "trk_5000",  u8"5 000 треков",    totalTracksCnt,              5000,  IM_COL32(59, 130, 246, 255), 2 },
            { "trk_10000", u8"10 000 треков",   totalTracksCnt,              10000, IM_COL32(245, 158, 11, 255), 3 },
            { "streak_7",  u8"Серия 7 дней",    streakCnt,                   7,     IM_COL32(244, 63, 94, 255),  1 },
            { "streak_30", u8"Серия 30 дней",   streakCnt,                   30,    IM_COL32(217, 70, 239, 255), 2 },
            { "rate_10",   u8"10 оценок",       totalRated,                  10,    IM_COL32(132, 204, 22, 255), 1 },
            { "rate_50",   u8"50 оценок",       totalRated,                  50,    IM_COL32(245, 158, 11, 255), 2 },
            { "rate_100",  u8"100 оценок",      totalRated,                  100,   IM_COL32(239, 68, 68, 255),  3 }
        };

        std::vector<AchievementRecord> achSnap;
        library.GetAchievementsSnapshot(achSnap);
        std::unordered_map<std::string, int64_t> unlockedMap;
        for (const auto& a : achSnap) unlockedMap[a.id] = a.unlockedAt;

        int unlockedCount = 0;
        for (const auto& d : defs) {
            if (d.current >= d.target) {
                if (!unlockedMap.count(d.id)) {
                    library.RecordAchievementUnlocked(d.id, nowSec);
                    unlockedMap[d.id] = nowSec;
                }
                ++unlockedCount;
            }
        }

        const float cardFullW = std::max(320.0f, ImGui::GetWindowWidth() - padX * 2.0f - 18.0f);
        const int cols = (cardFullW >= 960.0f) ? 8 : ((cardFullW >= 640.0f) ? 4 : 2);
        const int totalDefs = static_cast<int>(sizeof(defs) / sizeof(defs[0]));
        const int rows = (totalDefs + cols - 1) / cols;
        const float badgeCellH = 112.0f;
        const float achCardH = 52.0f + static_cast<float>(rows) * badgeCellH + 14.0f;

        ImGui::SetCursorPos(ImVec2(padX, curY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::BeginChild("##AchievementsCard", ImVec2(cardFullW, achCardH), ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar);

        ImDrawList* adl = ImGui::GetWindowDrawList();
        const ImVec2 aWin = ImGui::GetWindowPos();
        const std::string aTitle = u8"Достижения";
        adl->AddText(fBold, 15.0f, ImVec2(aWin.x + 18.0f, aWin.y + 14.0f), U32(ColTextPrimary), aTitle.c_str());
        const std::string aCnt = u8"Открыто: " + std::to_string(unlockedCount) + " / " + std::to_string(totalDefs);
        const ImVec2 aCntSz = fSmall->CalcTextSizeA(12.0f, 220.0f, 0.0f, aCnt.c_str());
        adl->AddText(fSmall, 12.0f, ImVec2(aWin.x + cardFullW - 18.0f - aCntSz.x, aWin.y + 16.0f), U32(ColAmber), aCnt.c_str());

        const float cellW = (cardFullW - 36.0f) / static_cast<float>(cols);
        for (int i = 0; i < totalDefs; ++i) {
            const auto& d = defs[i];
            const bool unlocked = (d.current >= d.target);
            const int r = i / cols;
            const int c = i % cols;
            const float cx = aWin.x + 18.0f + cellW * (static_cast<float>(c) + 0.5f);
            const float cy = aWin.y + 52.0f + static_cast<float>(r) * badgeCellH + 34.0f;

            const ImU32 circleCol = unlocked ? d.color : IM_COL32(44, 56, 74, 255);
            adl->AddCircleFilled(ImVec2(cx, cy), 26.0f, circleCol, 28);
            adl->AddCircle(ImVec2(cx, cy), 26.0f, unlocked ? IM_COL32(255, 255, 255, 190) : IM_COL32(74, 90, 114, 220), 28, unlocked ? 2.0f : 1.2f);
            adl->AddCircle(ImVec2(cx, cy), 21.0f, unlocked ? IM_COL32(255, 255, 255, 70) : IM_COL32(60, 74, 96, 90), 24, 1.0f);

            // Clean vector star tier indicator inside badge (no rare Unicode glyphs!)
            const std::string tText = unlocked ? (std::to_string(d.tierStars)) : "-";
            const ImVec2 ts = fBold->CalcTextSizeA(18.0f, 40.0f, 0.0f, tText.c_str());
            adl->AddText(fBold, 18.0f, ImVec2(cx - ts.x * 0.5f, cy - ts.y * 0.5f), unlocked ? IM_COL32(18, 22, 30, 255) : U32(ColTextMuted), tText.c_str());

            // Label & progress bar below badge
            const ImVec2 lsz = fSmall->CalcTextSizeA(11.5f, cellW - 8.0f, 0.0f, d.title);
            adl->AddText(fSmall, 11.5f, ImVec2(cx - lsz.x * 0.5f, cy + 32.0f), unlocked ? U32(ColTextPrimary) : U32(ColTextMuted), d.title);

            const float pbW = std::min(88.0f, cellW - 18.0f);
            const float pbFrac = std::clamp(static_cast<float>(d.current) / static_cast<float>(std::max<size_t>(1, d.target)), 0.0f, 1.0f);
            const ImVec2 pb0(cx - pbW * 0.5f, cy + 50.0f);
            const ImVec2 pb1(cx + pbW * 0.5f, cy + 56.0f);
            adl->AddRectFilled(pb0, pb1, IM_COL32(26, 36, 52, 255), 3.0f);
            if (pbFrac > 0.0f) {
                adl->AddRectFilled(pb0, ImVec2(pb0.x + pbW * pbFrac, pb1.y), unlocked ? d.color : U32(ColAccent), 3.0f);
            }
            const std::string pStr = unlocked
                ? (unlockedMap.count(d.id) ? MakeDisplayDateRu(ToLocalTm(unlockedMap[d.id])) : std::string(u8"Открыто"))
                : (std::to_string(d.current) + " / " + std::to_string(d.target));
            const ImVec2 ps = fSmall->CalcTextSizeA(10.0f, cellW - 6.0f, 0.0f, pStr.c_str());
            adl->AddText(fSmall, 10.0f, ImVec2(cx - ps.x * 0.5f, cy + 59.0f), unlocked ? U32(ColGreen) : U32(ColTextMuted), pStr.c_str());
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        curY += achCardH + 20.0f;
    }

    // =========================================================================
    // TASK #9B: «ИТОГИ ГОДА» BANNER WITH TEST BUTTON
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
        bdl->AddText(fBody, 13.5f, ImVec2(bWin.x + 24.0f, bWin.y + 54.0f), U32(ColTextSecond), u8"Персональная страница с открытиями, часами, подиумом ТОП-10 и бейджами года");

        const float openBtnW = 148.0f;
        const float testBtnW = 90.0f;
        ImGui::SetCursorPos(ImVec2(cardFullW - 22.0f - openBtnW - testBtnW - 10.0f, 28.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(u8"Тест##YrTestBtn", ImVec2(testBtnW, 36.0f))) {
            subView_ = SubView::YearReview;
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
            scrollResetPending_ = true;
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        curY += bannerH + 24.0f;
    }

    ImGui::SetCursorPosY(curY);
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    ImGui::EndChild();
}
