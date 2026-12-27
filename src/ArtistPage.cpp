#include "ArtistPage.h"

#include "TextureCache.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

namespace {

struct ArtistAlbumDragPayload {
    char titleLower[256];
    char artistLower[256];
};

constexpr ImVec4 ColBgMain      = ImVec4(0.059f, 0.090f, 0.141f, 1.00f); // #0F1724
constexpr ImVec4 ColBgBanner    = ImVec4(0.082f, 0.125f, 0.188f, 1.00f); // #152030
constexpr ImVec4 ColBgCard      = ImVec4(0.102f, 0.153f, 0.231f, 1.00f); // #1A273B
constexpr ImVec4 ColBgCardHover = ImVec4(0.137f, 0.204f, 0.302f, 1.00f); // #23344D
constexpr ImVec4 ColBgCardSel   = ImVec4(0.098f, 0.176f, 0.290f, 1.00f); // #192D4A
constexpr ImVec4 ColBorder      = ImVec4(0.141f, 0.204f, 0.294f, 1.00f); // #24344B
constexpr ImVec4 ColBorderSoft  = ImVec4(0.188f, 0.271f, 0.384f, 1.00f); // #304562
constexpr ImVec4 ColAccent      = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3B82F6
constexpr ImVec4 ColAccentHover = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60A5FA
constexpr ImVec4 ColSkipOffBg   = ImVec4(0.118f, 0.165f, 0.235f, 1.00f); // #1E2A3C
constexpr ImVec4 ColSkipOffHov  = ImVec4(0.165f, 0.227f, 0.314f, 1.00f); // #2A3A50
constexpr ImVec4 ColSkipOffTxt  = ImVec4(0.729f, 0.776f, 0.843f, 1.00f); // #BAC6D7
constexpr ImVec4 ColSkipOnBg    = ImVec4(0.863f, 0.149f, 0.149f, 1.00f); // #DC2626
constexpr ImVec4 ColSkipOnHov   = ImVec4(0.937f, 0.267f, 0.267f, 1.00f); // #EF4444
constexpr ImVec4 ColTextPrimary = ImVec4(0.957f, 0.965f, 0.976f, 1.00f); // #F4F6F9
constexpr ImVec4 ColTextSecond  = ImVec4(0.580f, 0.651f, 0.745f, 1.00f); // #94A6BE
constexpr ImVec4 ColTextMuted   = ImVec4(0.392f, 0.471f, 0.573f, 1.00f); // #647892

inline ImU32 ToU32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImVec4 LerpVec4(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
        a.w + (b.w - a.w) * t);
}

inline float LerpFloat(float a, float b, float t) {
    return a + (b - a) * t;
}

inline ImTextureID ToImTex(ID3D11ShaderResourceView* srv) {
    return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(srv));
}

void ComputeArtistAspectFillUv(ID3D11ShaderResourceView* srv, float dstW, float dstH, ImVec2& outUv0, ImVec2& outUv1) {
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

std::string FormatCompactHoursMinsRu(double totalSeconds) {
    const long long totalMinutes = static_cast<long long>(std::round(std::max(0.0, totalSeconds) / 60.0));
    const long long hrs = totalMinutes / 60;
    const long long mins = totalMinutes % 60;
    if (hrs > 0) {
        return std::to_string(hrs) + u8"ч " + std::to_string(mins) + u8"м";
    }
    return std::to_string(mins) + u8"м";
}

void DrawVectorNote(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float r = size * 0.14f;
    const float dx = size * 0.18f;
    const float topY = center.y - size * 0.24f;
    const float botY = center.y + size * 0.18f;
    dl->AddCircleFilled(ImVec2(center.x - dx, botY), r, color, 14);
    dl->AddCircleFilled(ImVec2(center.x + dx, botY - size * 0.05f), r, color, 14);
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

void DrawVectorPlay(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddTriangleFilled(
        ImVec2(center.x - r * 0.55f, center.y - r * 0.78f),
        ImVec2(center.x + r * 0.86f, center.y),
        ImVec2(center.x - r * 0.55f, center.y + r * 0.78f),
        color);
}

void DrawVectorPlus(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddLine(ImVec2(center.x - r, center.y), ImVec2(center.x + r, center.y), color, 1.8f);
    dl->AddLine(ImVec2(center.x, center.y - r), ImVec2(center.x, center.y + r), color, 1.8f);
}

void DrawVectorBackArrow(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddLine(ImVec2(center.x - r * 0.72f, center.y), ImVec2(center.x + r * 0.78f, center.y), color, 1.7f);
    dl->AddLine(ImVec2(center.x - r * 0.72f, center.y), ImVec2(center.x - r * 0.14f, center.y - r * 0.56f), color, 1.7f);
    dl->AddLine(ImVec2(center.x - r * 0.72f, center.y), ImVec2(center.x - r * 0.14f, center.y + r * 0.56f), color, 1.7f);
}

ImVec4 RatingAccentColor(int rating) {
    if (rating >= 8) return ImVec4(0.133f, 0.773f, 0.369f, 1.00f); // #22C55E green
    if (rating >= 5) return ImVec4(0.961f, 0.620f, 0.043f, 1.00f); // #F59E0B amber/orange
    if (rating >= 1) return ImVec4(0.937f, 0.267f, 0.267f, 1.00f); // #EF4444 red
    return ColTextMuted;
}

void DrawVectorStar(ImDrawList* dl, ImVec2 center, float outerR, ImU32 color, bool filled) {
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
        // Fan triangles from center so concave star always rasterizes cleanly without convexity artifacts
        for (int i = 0; i < kPts; ++i) {
            dl->AddTriangleFilled(center, pts[i], pts[(i + 1) % kPts], color);
        }
    } else {
        dl->AddPolyline(pts, kPts, color, ImDrawFlags_Closed, 1.35f);
    }
}

void AddClippedText(ImDrawList* dl, ImFont* font, float fontSize, ImVec2 pos, float maxW, ImU32 color, const char* text) {
    if (!text || maxW <= 2.0f) return;
    const ImVec4 clip(pos.x, pos.y - 1.0f, pos.x + maxW, pos.y + fontSize + 5.0f);
    dl->AddText(font, fontSize, pos, color, text, nullptr, 0.0f, &clip);
}

void SplitAndAddGenres(const std::string& raw, std::unordered_set<std::string>& seenLower, std::vector<std::string>& ordered) {
    if (raw.empty()) return;
    size_t start = 0;
    while (start < raw.size()) {
        size_t sep = raw.find_first_of(";,/", start);
        std::string token = (sep == std::string::npos)
            ? raw.substr(start)
            : raw.substr(start, sep - start);
        token = TextUtil::Trim(token);
        if (!token.empty()) {
            const std::string lower = TextUtil::ToLowerUtf8(token);
            if (seenLower.insert(lower).second) {
                ordered.push_back(std::move(token));
            }
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
}

float ShortestWrappedDiff(float from, float to, int n) {
    if (n <= 1) return 0.0f;
    float d = to - from;
    const float half = static_cast<float>(n) * 0.5f;
    while (d > half) d -= static_cast<float>(n);
    while (d < -half) d += static_cast<float>(n);
    return d;
}

} // namespace

void ArtistPage::Clear() {
    isOpen_ = false;
    artistName_.clear();
    artistLower_.clear();
    avatarCoverPath_.clear();
    albumsHeaderLabel_.clear();
    albumCountText_.clear();
    trackCountText_.clear();
    totalDurationText_.clear();
    genresText_.clear();
    albums_.clear();
    topTracks_.clear();
    allTrackPaths_.clear();
    albumCardHoverAnim_.clear();
    trackRowHoverAnim_.clear();
    selectedAlbumIdx_ = 0;
    visualAlbumIndex_ = 0.0f;
}

void ArtistPage::SelectAlbum(int newIdx) {
    const int nAlb = static_cast<int>(albums_.size());
    if (nAlb <= 0) return;
    const int wrapped = ((newIdx % nAlb) + nAlb) % nAlb;
    if (wrapped == selectedAlbumIdx_) return;

    selectedAlbumIdx_ = wrapped;
    trackRowHoverAnim_.assign(albums_[static_cast<size_t>(wrapped)].tracks.size(), 0.0f);
}

void ArtistPage::Open(const std::string& artistName, const std::vector<TrackItem>& allTracks) {
    const std::string prevArtistLower = artistLower_;
    std::string prevAlbumLower;
    if (selectedAlbumIdx_ >= 0 && selectedAlbumIdx_ < static_cast<int>(albums_.size())) {
        prevAlbumLower = albums_[static_cast<size_t>(selectedAlbumIdx_)].titleLower;
    }

    artistName_ = artistName.empty() ? u8"Неизвестный исполнитель" : artistName;
    artistLower_ = TextUtil::ToLowerUtf8(artistName_);
    avatarCoverPath_.clear();
    albums_.clear();
    topTracks_.clear();
    allTrackPaths_.clear();

    std::unordered_map<std::string, size_t> albumMap;
    std::unordered_set<std::string> seenGenresLower;
    std::vector<std::string> uniqueGenres;
    double totalSeconds = 0.0;
    size_t totalTrackCount = 0;

    for (const auto& t : allTracks) {
        const std::string primaryLower = TextUtil::ToLowerUtf8(TextUtil::ExtractPrimaryArtist(t.artist));
        if (primaryLower != artistLower_ && t.artistLower != artistLower_) continue;

        ++totalTrackCount;
        totalSeconds += t.durationSeconds;
        allTrackPaths_.push_back(t.filePath);
        SplitAndAddGenres(t.genre, seenGenresLower, uniqueGenres);

        if (avatarCoverPath_.empty() && !t.coverPath.empty()) {
            avatarCoverPath_ = t.coverPath;
        }

        auto it = albumMap.find(t.albumLower);
        if (it == albumMap.end()) {
            ArtistAlbumGroup grp;
            grp.title = t.album;
            grp.titleLower = t.albumLower;
            grp.coverPath = t.coverPath;
            grp.year = t.year;
            grp.tracks.push_back(t);
            albumMap.emplace(t.albumLower, albums_.size());
            albums_.push_back(std::move(grp));
        } else {
            auto& grp = albums_[it->second];
            grp.tracks.push_back(t);
            if (grp.coverPath.empty() && !t.coverPath.empty()) {
                grp.coverPath = t.coverPath;
            }
            if (grp.year == 0 && t.year > 0) {
                grp.year = t.year;
            }
        }
    }

    std::sort(albums_.begin(), albums_.end(), [](const ArtistAlbumGroup& a, const ArtistAlbumGroup& b) {
        return a.titleLower < b.titleLower;
    });

    for (auto& grp : albums_) {
        std::sort(grp.tracks.begin(), grp.tracks.end(), [](const TrackItem& a, const TrackItem& b) {
            return a.titleLower < b.titleLower;
        });
        grp.trackPaths.clear();
        grp.trackPaths.reserve(grp.tracks.size());
        for (const auto& t : grp.tracks) {
            grp.trackPaths.push_back(t.filePath);
        }
        grp.countLabel = TextUtil::FormatTrackCountRu(grp.tracks.size());
    }

    if (!albums_.empty() && !albums_.front().coverPath.empty()) {
        avatarCoverPath_ = albums_.front().coverPath;
    }

    topTracks_.reserve(std::min<size_t>(10, totalTrackCount));
    for (const auto& t : allTracks) {
        const std::string primaryLower = TextUtil::ToLowerUtf8(TextUtil::ExtractPrimaryArtist(t.artist));
        if (primaryLower != artistLower_ && t.artistLower != artistLower_) continue;
        topTracks_.push_back(t);
    }
    std::sort(topTracks_.begin(), topTracks_.end(), [](const TrackItem& a, const TrackItem& b) {
        return a.titleLower < b.titleLower;
    });
    if (topTracks_.size() > 8) {
        topTracks_.resize(8);
    }

    // Preserve active album if refreshing the same artist
    selectedAlbumIdx_ = 0;
    if (prevArtistLower == artistLower_ && !prevAlbumLower.empty()) {
        for (int i = 0; i < static_cast<int>(albums_.size()); ++i) {
            if (albums_[static_cast<size_t>(i)].titleLower == prevAlbumLower) {
                selectedAlbumIdx_ = i;
                break;
            }
        }
    } else {
        visualAlbumIndex_ = 0.0f;
    }

    albumCardHoverAnim_.assign(albums_.size(), 0.0f);
    trackRowHoverAnim_.assign(
        albums_.empty() ? 0 : albums_[static_cast<size_t>(selectedAlbumIdx_)].tracks.size(),
        0.0f);

    albumsHeaderLabel_ = u8"АЛЬБОМЫ — " + std::to_string(albums_.size());
    albumCountText_ = std::to_string(albums_.size());
    trackCountText_ = std::to_string(totalTrackCount);
    totalDurationText_ = FormatCompactHoursMinsRu(totalSeconds);

    if (uniqueGenres.empty()) {
        genresText_ = u8"Не указан";
    } else {
        std::sort(uniqueGenres.begin(), uniqueGenres.end(), [](const std::string& a, const std::string& b) {
            return TextUtil::ToLowerUtf8(a) < TextUtil::ToLowerUtf8(b);
        });
        genresText_.clear();
        for (size_t i = 0; i < uniqueGenres.size(); ++i) {
            if (i > 0) genresText_ += u8" • ";
            genresText_ += uniqueGenres[i];
        }
    }

    isOpen_ = true;
}

void ApplyLinearSamplerCallback(const ImDrawList*, const ImDrawCmd* cmd) {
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

void ArtistPage::DrawCover(
    TextureCache& textures,
    const std::string& coverPath,
    float x, float y, float size,
    float rounding,
    uint32_t tint,
    uint32_t borderCol,
    float borderThickness) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 pMin(x, y);
    const ImVec2 pMax(x + size, y + size);
    ID3D11ShaderResourceView* srv = textures.GetOrRequest(coverPath);

    if (srv) {
        if (ID3D11SamplerState* linearSamp = textures.GetLinearSampler()) {
            dl->AddCallback(ApplyLinearSamplerCallback, linearSamp);
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint, rounding);
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        } else {
            dl->AddImageRounded(ToImTex(srv), pMin, pMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint, rounding);
        }
    } else {
        const int alpha = static_cast<int>((tint >> 24) & 0xFF);
        const ImU32 bgCol = IM_COL32(22, 30, 40, alpha);
        dl->AddRectFilled(pMin, pMax, bgCol, rounding);
        DrawVectorNote(dl, ImVec2(x + size * 0.5f, y + size * 0.5f), size * 0.52f,
            IM_COL32(107, 126, 151, alpha));
    }

    if (borderCol != 0 && borderThickness > 0.0f) {
        dl->AddRect(pMin, pMax, borderCol, rounding, 0, borderThickness);
    }
}

void ArtistPage::Render(
    TextureCache& textures,
    const std::string& currentPlayingPath,
    const std::string& artistPhotoOverridePath,
    const std::vector<TrackItem>& allTracks,
    const std::unordered_map<std::string, size_t>& pathToIndex,
    const ArtistPageFonts& fonts,
    const ArtistPageCallbacks& callbacks) {
    if (!isOpen_) return;

    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    const float smoothFactor = std::min(1.0f, dt * 12.0f);
    const float hoverSpeed = std::min(1.0f, dt * 14.0f);

    auto getIsSkippedLive = [&](const std::string& filePath, bool fallback) -> bool {
        auto it = pathToIndex.find(filePath);
        if (it != pathToIndex.end() && it->second < allTracks.size()) {
            return allTracks[it->second].isSkipped;
        }
        return fallback;
    };

    auto getRatingLive = [&](const std::string& filePath, int fallback) -> int {
        auto it = pathToIndex.find(filePath);
        if (it != pathToIndex.end() && it->second < allTracks.size()) {
            return allTracks[it->second].rating;
        }
        return fallback;
    };

    ImFont* fBody   = fonts.body ? fonts.body : ImGui::GetFont();
    ImFont* fBold   = fonts.bold ? fonts.bold : fBody;
    ImFont* fHeader = fonts.header ? fonts.header : fBold;
    ImFont* fSmall  = fonts.caption ? fonts.caption : fBody;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColBgMain);
    ImGui::BeginChild("##ArtistPageRoot", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    const float padX = 16.0f;
    const float padY = 12.0f;
    const float totalW = ImGui::GetContentRegionAvail().x;
    const float totalH = ImGui::GetContentRegionAvail().y;
    const float innerW = std::max(320.0f, totalW - padX * 2.0f);
    const int nAlb = static_cast<int>(albums_.size());
    if (nAlb > 0 && (selectedAlbumIdx_ < 0 || selectedAlbumIdx_ >= nAlb)) {
        selectedAlbumIdx_ = 0;
    }

    // Constant dark palette across main page, top banner, center carousel, and right info panel
    const ImVec4 colPanelDark = ImGui::ColorConvertU32ToFloat4(IM_COL32(20, 27, 36, 255)); // #141B24
    const ImVec4 colPanelBorder = ImGui::ColorConvertU32ToFloat4(IM_COL32(36, 46, 61, 255));

    // =========================================================================
    // 1. TOP HEADER BANNER
    // =========================================================================
    const float bannerH = 98.0f;
    ImGui::SetCursorPos(ImVec2(padX, padY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colPanelDark);
    ImGui::PushStyleColor(ImGuiCol_Border, colPanelBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##ArtistHeaderBanner", ImVec2(innerW, bannerH), ImGuiChildFlags_Border,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImDrawList* bdl = ImGui::GetWindowDrawList();
    const ImVec2 bPos = ImGui::GetWindowPos();
    const ImVec2 bMax(bPos.x + innerW, bPos.y + bannerH);

    // Subtle atmospheric blurred artist header banner strictly clipped inside ##ArtistHeaderBanner
    {
        const std::string& resolvedBannerCover = !artistPhotoOverridePath.empty()
            ? artistPhotoOverridePath
            : (!avatarCoverPath_.empty()
                ? avatarCoverPath_
                : ((!albums_.empty() && selectedAlbumIdx_ >= 0 && selectedAlbumIdx_ < nAlb)
                    ? albums_[static_cast<size_t>(selectedAlbumIdx_)].coverPath
                    : std::string{}));
        ID3D11ShaderResourceView* bannerSrv = resolvedBannerCover.empty()
            ? nullptr
            : textures.GetBlurredTexture(resolvedBannerCover);
        const ImVec2 bClipMin(bPos.x + 1.0f, bPos.y + 1.0f);
        const ImVec2 bClipMax(bMax.x - 1.0f, bMax.y - 1.0f);
        bdl->PushClipRect(bClipMin, bClipMax, true);
        if (bannerSrv) {
            ImVec2 uv0(0.0f, 0.0f);
            ImVec2 uv1(1.0f, 1.0f);
            ComputeArtistAspectFillUv(bannerSrv, innerW, bannerH, uv0, uv1);
            if (ID3D11SamplerState* linearSamp = textures.GetLinearSampler()) {
                bdl->AddCallback(ApplyLinearSamplerCallback, linearSamp);
                bdl->AddImageRounded(ToImTex(bannerSrv), bPos, bMax, uv0, uv1, IM_COL32(255, 255, 255, 195), 10.0f);
                bdl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
            } else {
                bdl->AddImageRounded(ToImTex(bannerSrv), bPos, bMax, uv0, uv1, IM_COL32(255, 255, 255, 195), 10.0f);
            }
            bdl->AddRectFilledMultiColor(
                bPos, bMax,
                IM_COL32(12, 16, 24, 150), IM_COL32(12, 16, 24, 128),
                IM_COL32(14, 19, 27, 212), IM_COL32(14, 19, 27, 198));
        }
        bdl->PopClipRect();
    }

    const float avatarSize = 64.0f;
    const float avatarX = bPos.x + 20.0f;
    const float avatarY = bPos.y + (bannerH - avatarSize) * 0.5f;
    const std::string& resolvedAvatar = !artistPhotoOverridePath.empty() ? artistPhotoOverridePath : avatarCoverPath_;
    DrawCover(textures, resolvedAvatar, avatarX, avatarY, avatarSize, avatarSize * 0.5f,
        IM_COL32_WHITE, ToU32(ColBorderSoft), 1.5f);

    const float nameX = avatarX + avatarSize + 18.0f;
    const float maxNameW = std::max(120.0f, innerW - (avatarSize + 340.0f));
    AddClippedText(bdl, fHeader, 24.0f, ImVec2(nameX, bPos.y + 18.0f), maxNameW, ToU32(ColTextPrimary), artistName_.c_str());

    const float btnY = 52.0f;
    ImGui::SetCursorPos(ImVec2(20.0f + avatarSize + 18.0f, btnY));
    ImGui::PushStyleColor(ImGuiCol_Button, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushFont(fBold);
    if (ImGui::Button(u8"    Слушать всё", ImVec2(138.0f, 30.0f))) {
        if (callbacks.onPlayAll && !allTrackPaths_.empty()) {
            callbacks.onPlayAll(allTrackPaths_);
        }
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    DrawVectorPlay(bdl, ImVec2(nameX + 19.0f, bPos.y + btnY + 15.0f), 5.5f, IM_COL32_WHITE);

    ImGui::SetCursorPos(ImVec2(20.0f + avatarSize + 18.0f + 146.0f, btnY));
    ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::Button("##EnqueueArtistPlus", ImVec2(32.0f, 30.0f))) {
        if (callbacks.onEnqueueAll && !allTrackPaths_.empty()) {
            callbacks.onEnqueueAll(allTrackPaths_);
        }
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    DrawVectorPlus(bdl, ImVec2(nameX + 146.0f + 16.0f, bPos.y + btnY + 15.0f), 5.2f, ToU32(ColTextPrimary));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(u8"Добавить все треки в плейлист");
    }

    const float backBtnW = 98.0f;
    const float backBtnX = innerW - backBtnW - 18.0f;
    ImGui::SetCursorPos(ImVec2(backBtnX, 16.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushFont(fSmall);
    if (ImGui::Button(u8"    Назад", ImVec2(backBtnW, 28.0f))) {
        if (callbacks.onBack) callbacks.onBack();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    DrawVectorBackArrow(bdl, ImVec2(bPos.x + backBtnX + 16.0f, bPos.y + 30.0f), 5.2f, ToU32(ColTextSecond));

    // Manual artist photo management buttons (right side below Back button)
    {
        const float photoBtnH = 26.0f;
        const float photoBtnY = 54.0f;
        const float resetW = 64.0f;
        const float pickW = 86.0f;
        const float refreshW = 108.0f;
        const float pGap = 6.0f;
        const float resetX = innerW - resetW - 18.0f;
        const float pickX = resetX - pGap - pickW;
        const float refreshX = pickX - pGap - refreshW;

        ImGui::PushFont(fSmall);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.08f, 0.12f, 0.19f, 0.86f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);

        ImGui::SetCursorPos(ImVec2(refreshX, photoBtnY));
        if (ImGui::Button(u8"Обновить фото##RefArtPhoto", ImVec2(refreshW, photoBtnH))) {
            if (callbacks.onRefreshPhoto) callbacks.onRefreshPhoto(artistName_);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(u8"Очистить кэш и повторно загрузить фото артиста");
        }

        ImGui::SetCursorPos(ImVec2(pickX, photoBtnY));
        if (ImGui::Button(u8"Свое фото##PickArtPhoto", ImVec2(pickW, photoBtnH))) {
            if (callbacks.onPickCustomPhoto) callbacks.onPickCustomPhoto(artistName_);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(u8"Выбрать своё фото исполнителя с диска");
        }

        ImGui::SetCursorPos(ImVec2(resetX, photoBtnY));
        if (ImGui::Button(u8"Сброс##ClrArtPhoto", ImVec2(resetW, photoBtnH))) {
            if (callbacks.onResetPhoto) callbacks.onResetPhoto(artistName_);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(u8"Удалить кэшированное фото этого исполнителя");
        }

        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
        ImGui::PopFont();
    }

    ImGui::EndChild();

    // =========================================================================
    // 2. THREE-COLUMN WORKSPACE
    // =========================================================================
    const float bodyY = padY + bannerH + 14.0f;
    const float bodyH = std::max(140.0f, totalH - bodyY - 12.0f);
    const float colGap = 14.0f;

    const float leftW = std::clamp(innerW * 0.255f, 236.0f, 300.0f);
    const float rightW = std::clamp(innerW * 0.27f, 260.0f, 316.0f);
    const float centerW = std::max(260.0f, innerW - leftW - rightW - colGap * 2.0f);

    if (nAlb > 0) {
        if (selectedAlbumIdx_ < 0 || selectedAlbumIdx_ >= nAlb) selectedAlbumIdx_ = 0;
        // Exponentially smooth visualAlbumIndex_ toward selectedAlbumIdx_ (shortest circular wrap)
        const float diff = ShortestWrappedDiff(visualAlbumIndex_, static_cast<float>(selectedAlbumIdx_), nAlb);
        if (std::fabs(diff) < 0.001f) {
            visualAlbumIndex_ = static_cast<float>(selectedAlbumIdx_);
        } else {
            visualAlbumIndex_ += diff * smoothFactor;
            while (visualAlbumIndex_ < 0.0f) visualAlbumIndex_ += static_cast<float>(nAlb);
            while (visualAlbumIndex_ >= static_cast<float>(nAlb)) visualAlbumIndex_ -= static_cast<float>(nAlb);
        }
    }

    // ---- LEFT COLUMN: АЛЬБОМЫ — N (each album card has its own individual clipped blurred cover) ----
    ImGui::SetCursorPos(ImVec2(padX, bodyY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colPanelDark);
    ImGui::PushStyleColor(ImGuiCol_Border, colPanelBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##ArtistLeftCol", ImVec2(leftW, bodyH), ImGuiChildFlags_Border,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::SetCursorPos(ImVec2(12.0f, 9.0f));
    ImGui::PushFont(fSmall);
    ImGui::TextColored(ColTextSecond, "%s", albumsHeaderLabel_.c_str());
    ImGui::PopFont();

    ImGui::SetCursorPos(ImVec2(6.0f, 30.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("##ArtistAlbumsList", ImVec2(std::max(80.0f, leftW - 12.0f), std::max(60.0f, bodyH - 36.0f)), ImGuiChildFlags_None);
    ImGui::PopStyleColor();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

    ImDrawList* ldl = ImGui::GetWindowDrawList();
    if (albumCardHoverAnim_.size() != albums_.size()) {
        albumCardHoverAnim_.assign(albums_.size(), 0.0f);
    }

    const float cardH = 62.0f;
    const float cardGap = 6.0f;
    const float rowStep = cardH + cardGap;

    ImGuiListClipper albClipper;
    albClipper.Begin(nAlb, rowStep);
    while (albClipper.Step()) {
        for (int i = albClipper.DisplayStart; i < albClipper.DisplayEnd; ++i) {
            const auto& grp = albums_[static_cast<size_t>(i)];
            const bool isSelected = (i == selectedAlbumIdx_);

            ImGui::PushID(i);
            const ImVec2 cMin = ImGui::GetCursorScreenPos();
            const float cW = std::max(80.0f, ImGui::GetContentRegionAvail().x - 4.0f);
            const ImVec2 cMax(cMin.x + cW, cMin.y + cardH);

            if (ImGui::InvisibleButton("##AlbCard", ImVec2(cW, cardH))) {
                SelectAlbum(i);
            }
            const bool hovered = ImGui::IsItemHovered();
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                ArtistAlbumDragPayload payload{};
                std::snprintf(payload.titleLower, sizeof(payload.titleLower), "%s", grp.titleLower.c_str());
                std::snprintf(payload.artistLower, sizeof(payload.artistLower), "%s", artistLower_.c_str());
                ImGui::SetDragDropPayload("ALBUM_KEY", &payload, sizeof(payload));

                // Sleek floating glass drag preview card
                ImDrawList* fdl = ImGui::GetForegroundDrawList();
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const float pw = 248.0f;
                const float ph = 58.0f;
                const ImVec2 pMin(std::floor(mp.x + 14.0f), std::floor(mp.y + 12.0f));
                const ImVec2 pMax(pMin.x + pw, pMin.y + ph);
                fdl->AddRectFilled(ImVec2(pMin.x + 2.0f, pMin.y + 5.0f), ImVec2(pMax.x + 2.0f, pMax.y + 5.0f), IM_COL32(0, 0, 0, 120), 10.0f);
                fdl->AddRectFilled(pMin, pMax, IM_COL32(18, 25, 36, 240), 10.0f);
                fdl->AddRect(pMin, pMax, IM_COL32(59, 130, 246, 220), 10.0f, 0, 1.6f);

                const float covSz = 42.0f;
                const ImVec2 cPMin(pMin.x + 8.0f, pMin.y + 8.0f);
                const ImVec2 cPMax(cPMin.x + covSz, cPMin.y + covSz);
                if (ID3D11ShaderResourceView* pSrv = textures.GetOrRequest(grp.coverPath)) {
                    fdl->AddImageRounded(ToImTex(pSrv), cPMin, cPMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6.0f);
                } else {
                    fdl->AddRectFilled(cPMin, cPMax, IM_COL32(28, 38, 52, 255), 6.0f);
                    DrawVectorNote(fdl, ImVec2(cPMin.x + covSz * 0.5f, cPMin.y + covSz * 0.5f), covSz * 0.45f, IM_COL32(107, 126, 151, 255));
                }
                AddClippedText(fdl, fBold, 13.5f, ImVec2(pMin.x + 58.0f, pMin.y + 11.0f), pw - 68.0f, ToU32(ColTextPrimary), grp.title.c_str());
                const std::string subTxt = artistName_ + u8" • " + grp.countLabel;
                AddClippedText(fdl, fSmall, 12.2f, ImVec2(pMin.x + 58.0f, pMin.y + 30.0f), pw - 68.0f, IM_COL32(158, 184, 218, 255), subTxt.c_str());
                ImGui::EndDragDropSource();
            }

            if (ImGui::BeginPopupContextItem("##ArtistAlbumCtx")) {
                if (ImGui::MenuItem(u8"Добавить альбом в „Слушать позже“") && callbacks.onAddAlbumListenLater) {
                    SavedAlbumRef ref;
                    ref.titleLower = grp.titleLower;
                    ref.artistLower = artistLower_;
                    ref.title = grp.title;
                    ref.artist = artistName_;
                    callbacks.onAddAlbumListenLater(ref);
                }
                if (ImGui::MenuItem(u8"Добавить альбом в плейлист") && callbacks.onEnqueueAll) {
                    callbacks.onEnqueueAll(grp.trackPaths);
                }
                ImGui::EndPopup();
            }

            float& anim = albumCardHoverAnim_[static_cast<size_t>(i)];
            anim += ((hovered ? 1.0f : 0.0f) - anim) * hoverSpeed;

            // Resolve this album's own cover for its individual blurred card background
            std::string cardCoverPath = grp.coverPath;
            if (cardCoverPath.empty()) {
                for (const auto& t : grp.tracks) {
                    if (!t.coverPath.empty()) {
                        cardCoverPath = t.coverPath;
                        break;
                    }
                }
            }
            ID3D11ShaderResourceView* cardBlurSrv = cardCoverPath.empty()
                ? nullptr
                : textures.GetBlurredTexture(cardCoverPath);

            const float cardRounding = 8.0f;

            // Strict per-card clipping so blurred image always moves & clips strictly inside this card
            ldl->PushClipRect(cMin, cMax, true);

            if (cardBlurSrv) {
                ImVec2 uv0(0.0f, 0.0f);
                ImVec2 uv1(1.0f, 1.0f);
                ComputeArtistAspectFillUv(cardBlurSrv, cW, cardH, uv0, uv1);
                const int imgAlpha = isSelected ? 235 : static_cast<int>(LerpFloat(185.0f, 220.0f, anim));
                const ImU32 imgTint = IM_COL32(255, 255, 255, imgAlpha);
                if (ID3D11SamplerState* linearSamp = textures.GetLinearSampler()) {
                    ldl->AddCallback(ApplyLinearSamplerCallback, linearSamp);
                    ldl->AddImageRounded(ToImTex(cardBlurSrv), cMin, cMax, uv0, uv1, imgTint, cardRounding);
                    ldl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
                } else {
                    ldl->AddImageRounded(ToImTex(cardBlurSrv), cMin, cMax, uv0, uv1, imgTint, cardRounding);
                }

                // Contrast scrim over blurred cover so white album title & count remain razor-sharp
                const ImU32 scrimLeft = isSelected
                    ? IM_COL32(14, 24, 42, 165)
                    : IM_COL32(10, 14, 20, static_cast<int>(LerpFloat(176.0f, 146.0f, anim)));
                const ImU32 scrimRight = isSelected
                    ? IM_COL32(16, 28, 48, 128)
                    : IM_COL32(10, 14, 20, static_cast<int>(LerpFloat(142.0f, 112.0f, anim)));
                ldl->AddRectFilledMultiColor(cMin, cMax, scrimLeft, scrimRight, scrimRight, scrimLeft);
            } else {
                const ImVec4 cardBase = ImGui::ColorConvertU32ToFloat4(IM_COL32(22, 30, 42, 235));
                const ImVec4 cardHov(30.0f / 255.0f, 41.0f / 255.0f, 56.0f / 255.0f, 245.0f / 255.0f);
                const ImVec4 cardSel(24.0f / 255.0f, 40.0f / 255.0f, 64.0f / 255.0f, 250.0f / 255.0f);
                const ImVec4 fillCol = isSelected
                    ? LerpVec4(cardSel, cardHov, anim * 0.35f)
                    : LerpVec4(cardBase, cardHov, anim);
                ldl->AddRectFilled(cMin, cMax, ToU32(fillCol), cardRounding);
            }

            if (isSelected) {
                ldl->AddRectFilled(
                    ImVec2(cMin.x, cMin.y + 8.0f),
                    ImVec2(cMin.x + 3.5f, cMax.y - 8.0f),
                    ToU32(ColAccent), 2.0f);
            }

            DrawCover(textures, cardCoverPath, cMin.x + 9.0f, cMin.y + 9.0f, 44.0f, 6.0f,
                IM_COL32_WHITE, IM_COL32(255, 255, 255, 36), 1.0f);
            AddClippedText(ldl, fBold, 15.0f, ImVec2(cMin.x + 62.0f, cMin.y + 11.0f), std::max(40.0f, cW - 72.0f),
                IM_COL32(250, 252, 255, 255), grp.title.c_str());
            AddClippedText(ldl, fSmall, 12.8f, ImVec2(cMin.x + 62.0f, cMin.y + 34.0f), std::max(40.0f, cW - 72.0f),
                isSelected ? IM_COL32(204, 222, 248, 245) : IM_COL32(190, 204, 222, 220), grp.countLabel.c_str());

            ldl->PopClipRect();

            const ImVec4 brdCol = isSelected
                ? ColAccent
                : LerpVec4(ImVec4(1.0f, 1.0f, 1.0f, 0.14f), ImVec4(1.0f, 1.0f, 1.0f, 0.36f), anim);
            ldl->AddRect(cMin, cMax, ToU32(brdCol), cardRounding, 0, isSelected ? 1.8f : 1.0f);

            ImGui::Dummy(ImVec2(0.0f, cardGap));
            ImGui::PopID();
        }
    }

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();

    // ---- CENTER COLUMN: Smooth Animated 3D Carousel + Tracklist ----
    const float centerX = padX + leftW + colGap;
    ImGui::SetCursorPos(ImVec2(centerX, bodyY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colPanelDark);
    ImGui::PushStyleColor(ImGuiCol_Border, colPanelBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("##ArtistCenterCard", ImVec2(centerW, bodyH), ImGuiChildFlags_Border,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    if (albums_.empty()) {
        ImGui::SetCursorPos(ImVec2(24.0f, bodyH * 0.42f));
        ImGui::PushFont(fBody);
        ImGui::TextColored(ColTextSecond, u8"У этого исполнителя пока нет треков в библиотеке.");
        ImGui::PopFont();
    } else {
        const auto& activeAlb = albums_[static_cast<size_t>(selectedAlbumIdx_)];
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        const ImVec2 winPos = ImGui::GetWindowPos();

        const float showcaseH = 238.0f;
        const float cx = winPos.x + centerW * 0.5f;
        const float midY = winPos.y + 98.0f;

        // Collect all albums within carousel visibility window and sort back-to-front by |offset|
        struct CarouselCard {
            int albumIdx;
            float offset;
            float absOff;
        };
        std::vector<CarouselCard> visibleCards;
        visibleCards.reserve(std::min(nAlb, 7));
        for (int i = 0; i < nAlb; ++i) {
            const float off = ShortestWrappedDiff(visualAlbumIndex_, static_cast<float>(i), nAlb);
            const float absOff = std::fabs(off);
            if (absOff <= 2.35f) {
                visibleCards.push_back({ i, off, absOff });
            }
        }
        std::sort(visibleCards.begin(), visibleCards.end(), [](const CarouselCard& a, const CarouselCard& b) {
            return a.absOff > b.absOff;
        });

        for (const auto& card : visibleCards) {
            const float absOff = card.absOff;
            float sz = 154.0f;
            float xOff = 0.0f;
            float bright = 1.0f;
            float alpha = 1.0f;

            if (absOff <= 1.0f) {
                sz = LerpFloat(154.0f, 112.0f, absOff);
                xOff = card.offset * 96.0f;
                bright = LerpFloat(1.0f, 0.63f, absOff);
                alpha = LerpFloat(1.0f, 0.88f, absOff);
            } else {
                const float t2 = std::clamp(absOff - 1.0f, 0.0f, 1.35f);
                sz = LerpFloat(112.0f, 82.0f, std::min(1.0f, t2));
                const float sign = card.offset >= 0.0f ? 1.0f : -1.0f;
                xOff = sign * (96.0f + t2 * 56.0f);
                bright = LerpFloat(0.63f, 0.42f, std::min(1.0f, t2));
                alpha = std::clamp(LerpFloat(0.88f, 0.0f, std::max(0.0f, (absOff - 1.75f) / 0.6f)), 0.0f, 1.0f);
            }

            if (alpha <= 0.02f) continue;

            const float drawX = cx + xOff - sz * 0.5f;
            const float drawY = midY - sz * 0.5f;
            const int bVal = std::clamp(static_cast<int>(bright * 255.0f), 40, 255);
            const int aVal = std::clamp(static_cast<int>(alpha * 255.0f), 0, 255);
            const ImU32 tint = IM_COL32(bVal, bVal, bVal, aVal);

            // Soft drop shadow for the center-most album
            if (absOff < 0.65f) {
                const int shadowAlpha = static_cast<int>((1.0f - absOff / 0.65f) * 115.0f);
                cdl->AddRectFilled(
                    ImVec2(drawX - 4.0f, drawY + 5.0f),
                    ImVec2(drawX + sz + 4.0f, drawY + sz + 9.0f),
                    IM_COL32(0, 0, 0, shadowAlpha), 10.0f);
            }

            const ImU32 brd = (absOff < 0.25f)
                ? IM_COL32(62, 82, 108, aVal)
                : IM_COL32(42, 54, 70, std::min(200, aVal));
            DrawCover(textures, albums_[static_cast<size_t>(card.albumIdx)].coverPath,
                drawX, drawY, sz, absOff < 0.5f ? 8.0f : 7.0f, tint, brd, absOff < 0.5f ? 1.3f : 1.0f);
        }

        // Clickable left / right zones strictly outside the central cover (no hover tooltips)
        if (nAlb >= 2) {
            const float centerHalf = 77.0f;
            const float availSide = std::max(0.0f, centerW * 0.5f - centerHalf - 10.0f);
            const float sideZoneW = std::min(100.0f, availSide);
            if (sideZoneW >= 24.0f) {
                ImGui::SetCursorScreenPos(ImVec2(cx - centerHalf - sideZoneW, midY - 62.0f));
                if (ImGui::InvisibleButton("##CarouselPrev", ImVec2(sideZoneW, 124.0f))) {
                    SelectAlbum(selectedAlbumIdx_ - 1);
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }

                ImGui::SetCursorScreenPos(ImVec2(cx + centerHalf, midY - 62.0f));
                if (ImGui::InvisibleButton("##CarouselNext", ImVec2(sideZoneW, 124.0f))) {
                    SelectAlbum(selectedAlbumIdx_ + 1);
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }
            }
        }

        // Centered selected album title locked strictly below the max 154px central cover
        constexpr float kTitleFontSize = 16.5f;
        const float maxTitleW = std::max(80.0f, centerW - 36.0f);
        const ImVec2 titleSz = fBold->CalcTextSizeA(kTitleFontSize, 10000.0f, 0.0f, activeAlb.title.c_str());
        const float titleDrawX = winPos.x + (centerW - std::min(titleSz.x, maxTitleW)) * 0.5f;
        const float titleDrawY = winPos.y + 190.0f;
        AddClippedText(cdl, fBold, kTitleFontSize, ImVec2(titleDrawX, titleDrawY),
            maxTitleW, ToU32(ColTextPrimary), activeAlb.title.c_str());

        cdl->AddLine(
            ImVec2(winPos.x + 14.0f, winPos.y + showcaseH - 6.0f),
            ImVec2(winPos.x + centerW - 14.0f, winPos.y + showcaseH - 6.0f),
            ToU32(ColBorder), 1.0f);

        // Selected album tracklist with remembered selection & smooth scroll
        ImGui::SetCursorPos(ImVec2(10.0f, showcaseH));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("##ArtistAlbumTracks", ImVec2(centerW - 20.0f, std::max(60.0f, bodyH - showcaseH - 10.0f)), ImGuiChildFlags_None);
        ImGui::PopStyleColor();

        ImDrawList* tdl = ImGui::GetWindowDrawList();
        const auto& currentAlb = albums_[static_cast<size_t>(selectedAlbumIdx_)];
        if (trackRowHoverAnim_.size() != currentAlb.tracks.size()) {
            trackRowHoverAnim_.assign(currentAlb.tracks.size(), 0.0f);
        }

        int rememberedTrackIdx = -1;
        auto memIt = lastSelectedTrackByAlbum_.find(currentAlb.titleLower);
        if (memIt != lastSelectedTrackByAlbum_.end() &&
            memIt->second >= 0 &&
            memIt->second < static_cast<int>(currentAlb.tracks.size())) {
            rememberedTrackIdx = memIt->second;
        }

        constexpr float kRowH = 42.0f;

        for (int row = 0; row < static_cast<int>(currentAlb.tracks.size()); ++row) {
            const TrackItem& tr = currentAlb.tracks[static_cast<size_t>(row)];
            const bool isPlaying = (!currentPlayingPath.empty() && tr.filePath == currentPlayingPath);
            const bool isRemembered = (row == rememberedTrackIdx);
            const bool isSkipped = getIsSkippedLive(tr.filePath, tr.isSkipped);
            const int rating = getRatingLive(tr.filePath, tr.rating);

            ImGui::PushID(row);
            const ImVec2 rMin = ImGui::GetCursorScreenPos();
            const float rW = std::max(120.0f, ImGui::GetContentRegionAvail().x - 4.0f);
            const float rH = 40.0f;

            const float starW = (rating > 0) ? 40.0f : 28.0f;
            const float starH = 24.0f;
            const float durW = 50.0f;
            const float skipW = 48.0f;
            const float skipH = 24.0f;
            const float starX = rMin.x + rW - starW - 6.0f;
            const float starY = rMin.y + (rH - starH) * 0.5f;
            const float durRightX = starX - 8.0f;
            const float skipX = durRightX - durW - skipW - 6.0f;
            const float skipY = rMin.y + (rH - skipH) * 0.5f;

            const float rowPlayW = std::max(60.0f, skipX - rMin.x - 6.0f);
            if (ImGui::InvisibleButton("##TrackRowPlay", ImVec2(rowPlayW, rH))) {
                lastSelectedTrackByAlbum_[currentAlb.titleLower] = row;
                if (callbacks.onPlayTrack) {
                    callbacks.onPlayTrack(tr.filePath, currentAlb.trackPaths);
                }
            }
            const bool rowHover = ImGui::IsItemHovered();
            if (rowHover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                ImGui::SetDragDropPayload("TRACK_PATH", tr.filePath.c_str(), tr.filePath.size() + 1);
                ImDrawList* fdl = ImGui::GetForegroundDrawList();
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const float pw = 228.0f;
                const float ph = 46.0f;
                const ImVec2 pMin(std::floor(mp.x + 14.0f), std::floor(mp.y + 12.0f));
                const ImVec2 pMax(pMin.x + pw, pMin.y + ph);
                fdl->AddRectFilled(ImVec2(pMin.x + 2.0f, pMin.y + 4.0f), ImVec2(pMax.x + 2.0f, pMax.y + 4.0f), IM_COL32(0, 0, 0, 110), 8.0f);
                fdl->AddRectFilled(pMin, pMax, IM_COL32(18, 25, 36, 238), 8.0f);
                fdl->AddRect(pMin, pMax, IM_COL32(59, 130, 246, 210), 8.0f, 0, 1.4f);
                DrawVectorNote(fdl, ImVec2(pMin.x + 20.0f, pMin.y + ph * 0.5f), 18.0f, ToU32(ColAccentHover));
                AddClippedText(fdl, fBold, 13.0f, ImVec2(pMin.x + 36.0f, pMin.y + 8.0f), pw - 46.0f, ToU32(ColTextPrimary), tr.title.c_str());
                AddClippedText(fdl, fSmall, 12.0f, ImVec2(pMin.x + 36.0f, pMin.y + 25.0f), pw - 46.0f, ToU32(ColTextSecond), artistName_.c_str());
                ImGui::EndDragDropSource();
            }

            if (ImGui::BeginPopupContextItem("##ArtistTrackCtx")) {
                if (ImGui::MenuItem(u8"Добавить трек в „Слушать позже“") && callbacks.onAddTrackListenLater) {
                    callbacks.onAddTrackListenLater(tr.filePath);
                }
                if (ImGui::MenuItem(u8"Добавить альбом в „Слушать позже“") && callbacks.onAddAlbumListenLater) {
                    SavedAlbumRef ref;
                    ref.titleLower = currentAlb.titleLower;
                    ref.artistLower = artistLower_;
                    ref.title = currentAlb.title;
                    ref.artist = artistName_;
                    callbacks.onAddAlbumListenLater(ref);
                }
                if (ImGui::MenuItem(u8"Добавить трек в плейлист") && callbacks.onEnqueueAll) {
                    callbacks.onEnqueueAll({ tr.filePath });
                }
                if (callbacks.onEditTags) {
                    ImGui::Separator();
                    if (ImGui::MenuItem(u8"Редактор тегов / Поставить обложку...")) {
                        callbacks.onEditTags(tr.filePath);
                    }
                }
                ImGui::EndPopup();
            }

            float& hAnim = trackRowHoverAnim_[static_cast<size_t>(row)];
            hAnim += ((rowHover ? 1.0f : 0.0f) - hAnim) * hoverSpeed;

            const ImVec2 rMax(rMin.x + rW, rMin.y + rH);
            if (isPlaying) {
                tdl->AddRectFilled(rMin, rMax, ToU32(LerpVec4(ColBgCardSel, ColBgCardHover, hAnim * 0.35f)), 6.0f);
                tdl->AddRect(rMin, rMax, ToU32(ImVec4(0.231f, 0.510f, 0.965f, 0.45f)), 6.0f, 0, 1.0f);
            } else if (isRemembered) {
                tdl->AddRectFilled(rMin, rMax, ToU32(LerpVec4(ImVec4(0.10f, 0.145f, 0.21f, 0.95f), ColBgCardHover, hAnim * 0.4f)), 6.0f);
                tdl->AddRect(rMin, rMax, ToU32(ImVec4(0.231f, 0.510f, 0.965f, 0.32f)), 6.0f, 0, 1.0f);
            } else if (hAnim > 0.01f) {
                const ImVec4 hovBg = ImVec4(ColBgCardHover.x, ColBgCardHover.y, ColBgCardHover.z, hAnim);
                tdl->AddRectFilled(rMin, rMax, ToU32(hovBg), 6.0f);
            }

            char numBuf[16];
            std::snprintf(numBuf, sizeof(numBuf), "%d", row + 1);
            AddClippedText(tdl, fSmall, 14.0f, ImVec2(rMin.x + 10.0f, rMin.y + 12.0f), 28.0f,
                ToU32(isPlaying ? ColAccentHover : ColTextMuted), numBuf);

            const ImVec4 titleCol = isPlaying ? ColAccentHover : (isSkipped ? ColTextMuted : ColTextPrimary);
            AddClippedText(tdl, isPlaying ? fBold : fBody, 15.5f, ImVec2(rMin.x + 40.0f, rMin.y + 11.0f),
                std::max(40.0f, rowPlayW - 46.0f), ToU32(titleCol), tr.title.c_str());

            // Smart Skip button (#1E2631 off / #DC2626 on)
            ImGui::SetCursorScreenPos(ImVec2(skipX, skipY));
            ImGui::PushStyleColor(ImGuiCol_Button, isSkipped ? ColSkipOnBg : ColSkipOffBg);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, isSkipped ? ColSkipOnHov : ColSkipOffHov);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, isSkipped ? ColSkipOnBg : ColSkipOffHov);
            ImGui::PushStyleColor(ImGuiCol_Border, isSkipped ? ColSkipOnHov : ColBorderSoft);
            ImGui::PushStyleColor(ImGuiCol_Text, isSkipped ? ImVec4(1, 1, 1, 1) : ColSkipOffTxt);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
            ImGui::PushFont(fSmall);
            if (ImGui::Button("Skip##track_skip", ImVec2(skipW, skipH))) {
                if (callbacks.onToggleSkip) {
                    callbacks.onToggleSkip(tr.filePath, !isSkipped);
                }
            }
            ImGui::PopFont();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(5);

            // Duration
            const float dTextW = fSmall->CalcTextSizeA(14.0f, 100.0f, 0.0f, tr.durationText.c_str()).x;
            AddClippedText(tdl, fSmall, 14.0f, ImVec2(durRightX - dTextW, rMin.y + 12.0f),
                durW, ToU32(ColTextSecond), tr.durationText.c_str());

            // Star rating button
            ImGui::SetCursorScreenPos(ImVec2(starX, starY));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColBgCardSel);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
            if (ImGui::Button("##RateStar", ImVec2(starW, starH))) {
                if (callbacks.onOpenRating) {
                    callbacks.onOpenRating(tr.filePath);
                }
            }
            const bool starHov = ImGui::IsItemHovered();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);

            const ImVec4 rCol = (rating > 0) ? RatingAccentColor(rating) : (starHov ? ColTextPrimary : ColTextMuted);
            if (rating > 0) {
                DrawVectorStar(tdl, ImVec2(starX + 11.0f, starY + starH * 0.5f), 5.6f, ToU32(rCol), true);
                char rBuf[8];
                std::snprintf(rBuf, sizeof(rBuf), "%d", rating);
                const ImVec2 rSz = fSmall->CalcTextSizeA(12.0f, 40.0f, 0.0f, rBuf);
                tdl->AddText(fSmall, 12.0f, ImVec2(starX + 20.0f, starY + (starH - rSz.y) * 0.5f), ToU32(rCol), rBuf);
            } else {
                DrawVectorStar(tdl, ImVec2(starX + starW * 0.5f, starY + starH * 0.5f), 5.8f, ToU32(rCol), false);
            }

            ImGui::SetCursorScreenPos(ImVec2(rMin.x, rMin.y + kRowH));
            ImGui::Dummy(ImVec2(0.0f, 0.0f));
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    ImGui::EndChild();

    // ---- RIGHT COLUMN: ИНФОРМАЦИЯ ----
    const float rightX = centerX + centerW + colGap;
    ImGui::SetCursorPos(ImVec2(rightX, bodyY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("##ArtistRightInfo", ImVec2(rightW, bodyH), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    ImDrawList* rdl = ImGui::GetWindowDrawList();
    const ImVec2 rwPos = ImGui::GetWindowPos();

    ImGui::SetCursorPos(ImVec2(2.0f, 0.0f));
    ImGui::PushFont(fSmall);
    ImGui::TextColored(ColTextMuted, u8"ИНФОРМАЦИЯ");
    ImGui::PopFont();

    const float mGap = 8.0f;
    const float mH = 74.0f;
    const float mY = rwPos.y + 24.0f;
    const float cardW = std::floor((rightW - 16.0f) / 3.0f);
    const float gRight = rwPos.x + rightW;
    const float genreX = rwPos.x + (cardW + mGap) * 2.0f;
    const float lastCardW = std::max(40.0f, gRight - genreX);

    auto drawMetricCard = [&](float mx, float w, const char* value, const char* label) {
        rdl->AddRectFilled(ImVec2(mx, mY), ImVec2(mx + w, mY + mH), ToU32(ColBgCard), 8.0f);
        rdl->AddRect(ImVec2(mx, mY), ImVec2(mx + w, mY + mH), ToU32(ColBorder), 8.0f, 0, 1.0f);

        const ImVec2 vSz = fBold->CalcTextSizeA(15.5f, w - 8.0f, 0.0f, value);
        rdl->AddText(fBold, 15.5f, ImVec2(mx + (w - vSz.x) * 0.5f, mY + 18.0f), ToU32(ColTextPrimary), value);

        const ImVec2 lSz = fSmall->CalcTextSizeA(12.0f, w - 6.0f, 0.0f, label);
        rdl->AddText(fSmall, 12.0f, ImVec2(mx + (w - lSz.x) * 0.5f, mY + 43.0f), ToU32(ColTextMuted), label);
    };

    drawMetricCard(rwPos.x, cardW, trackCountText_.c_str(), u8"ТРЕКОВ");
    drawMetricCard(rwPos.x + cardW + mGap, cardW, totalDurationText_.c_str(), u8"ДЛИТ.");

    // ЖАНРЫ card: exact same width as first two cards, right edge aligned with rightW
    rdl->AddRectFilled(ImVec2(genreX, mY), ImVec2(gRight, mY + mH), ToU32(ColBgCard), 8.0f);
    rdl->AddRect(ImVec2(genreX, mY), ImVec2(gRight, mY + mH), ToU32(ColBorder), 8.0f, 0, 1.0f);
    AddClippedText(rdl, fSmall, 12.0f, ImVec2(genreX + 8.0f, mY + 9.0f), std::max(20.0f, lastCardW - 16.0f), ToU32(ColTextMuted), u8"ЖАНРЫ");

    const ImVec2 gClipMin(genreX + 8.0f, mY + 26.0f);
    const ImVec2 gClipMax(gRight - 8.0f, mY + mH - 6.0f);
    const float wrapW = std::max(20.0f, gClipMax.x - gClipMin.x);
    const float maxTextH = std::max(14.0f, gClipMax.y - gClipMin.y);

    // Build cleanly fitted genre text (max 2 lines, never overflowing the right border even on long single words)
    auto truncateSingleLine = [&](const std::string& s, float maxW) -> std::string {
        if (fSmall->CalcTextSizeA(11.5f, FLT_MAX, 0.0f, s.c_str()).x <= maxW) return s;
        std::string cur = s;
        while (!cur.empty()) {
            // Pop one UTF-8 codepoint
            do { cur.pop_back(); } while (!cur.empty() && (static_cast<unsigned char>(cur.back()) & 0xC0) == 0x80);
            std::string candidate = cur + "...";
            if (fSmall->CalcTextSizeA(11.5f, FLT_MAX, 0.0f, candidate.c_str()).x <= maxW) {
                return candidate;
            }
        }
        return "...";
    };

    const std::string displayGenresRaw = genresText_.empty() ? std::string(u8"Не указан") : genresText_;
    std::vector<std::string> gLines;
    bool genreTruncated = false;
    {
        // Split by " • " first, then greedily pack tokens into up to 2 lines
        std::vector<std::string> tokens;
        const std::string sep = u8" • ";
        size_t start = 0;
        while (start < displayGenresRaw.size()) {
            const size_t pos = displayGenresRaw.find(sep, start);
            const std::string tok = (pos == std::string::npos)
                ? displayGenresRaw.substr(start)
                : displayGenresRaw.substr(start, pos - start);
            const std::string trimmedTok = TextUtil::Trim(tok);
            if (!trimmedTok.empty()) tokens.push_back(trimmedTok);
            if (pos == std::string::npos) break;
            start = pos + sep.size();
        }
        if (tokens.empty()) tokens.push_back(displayGenresRaw);

        std::string line;
        for (size_t i = 0; i < tokens.size(); ++i) {
            const std::string& tok = tokens[i];
            const std::string candidate = line.empty() ? tok : (line + u8", " + tok);
            const float cw = fSmall->CalcTextSizeA(11.5f, FLT_MAX, 0.0f, candidate.c_str()).x;
            if (cw <= wrapW) {
                line = candidate;
            } else {
                if (line.empty()) {
                    gLines.push_back(truncateSingleLine(tok, wrapW));
                    if (gLines.back() != tok) genreTruncated = true;
                } else {
                    gLines.push_back(line);
                    line = tok;
                    if (gLines.size() >= 2) {
                        genreTruncated = true;
                        break;
                    }
                    if (fSmall->CalcTextSizeA(11.5f, FLT_MAX, 0.0f, line.c_str()).x > wrapW) {
                        line = truncateSingleLine(line, wrapW);
                        genreTruncated = true;
                    }
                }
                if (gLines.size() >= 2) {
                    genreTruncated = true;
                    break;
                }
            }
        }
        if (!line.empty() && gLines.size() < 2) {
            gLines.push_back(line);
        } else if (!line.empty()) {
            genreTruncated = true;
        }
        if (genreTruncated && !gLines.empty()) {
            std::string& last = gLines.back();
            if (last.size() < 3 || last.substr(last.size() - 3) != "...") {
                last = truncateSingleLine(last + "...", wrapW);
            }
        }
    }

    const float lineStep = 14.5f;
    const int maxLinesFit = std::max(1, static_cast<int>(maxTextH / lineStep));
    if (static_cast<int>(gLines.size()) > maxLinesFit) {
        gLines.resize(static_cast<size_t>(maxLinesFit));
        genreTruncated = true;
        gLines.back() = truncateSingleLine(gLines.back() + "...", wrapW);
    }

    rdl->PushClipRect(gClipMin, gClipMax, true);
    for (size_t li = 0; li < gLines.size(); ++li) {
        rdl->AddText(fSmall, 11.5f, ImVec2(gClipMin.x, gClipMin.y + static_cast<float>(li) * lineStep),
            ToU32(ColTextPrimary), gLines[li].c_str());
    }
    rdl->PopClipRect();

    // Always allow hovering to read the full genre list cleanly when truncated or multi-genre
    if (!displayGenresRaw.empty() && displayGenresRaw != u8"Не указан") {
        ImGui::SetCursorPos(ImVec2((cardW + mGap) * 2.0f, 24.0f));
        ImGui::InvisibleButton("##ArtistGenresHover", ImVec2(lastCardW, mH));
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(320.0f);
            ImGui::TextUnformatted(displayGenresRaw.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    float cursorY = 114.0f;
    ImGui::SetCursorPos(ImVec2(2.0f, cursorY));
    ImGui::PushFont(fSmall);
    ImGui::TextColored(ColTextMuted, u8"ТОП ТРЕКИ ИСПОЛНИТЕЛЯ");
    ImGui::PopFont();
    cursorY += 22.0f;

    ImGui::SetCursorPos(ImVec2(0.0f, cursorY));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colPanelDark);
    ImGui::PushStyleColor(ImGuiCol_Border, colPanelBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    const float topBoxH = std::max(80.0f, bodyH - cursorY);
    ImGui::BeginChild("##ArtistTopTracksBox", ImVec2(rightW, topBoxH), ImGuiChildFlags_Border);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);

    ImDrawList* topDl = ImGui::GetWindowDrawList();
    for (int i = 0; i < static_cast<int>(topTracks_.size()); ++i) {
        const TrackItem& tr = topTracks_[static_cast<size_t>(i)];
        const bool isPlaying = (!currentPlayingPath.empty() && tr.filePath == currentPlayingPath);

        ImGui::PushID(1000 + i);
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const float pW = std::max(100.0f, ImGui::GetContentRegionAvail().x);
        const float pH = 34.0f;

        ImGui::InvisibleButton("##TopTrackRow", ImVec2(pW, pH));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (callbacks.onPlayTrack) {
                callbacks.onPlayTrack(tr.filePath, allTrackPaths_);
            }
        }
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
            ImGui::SetDragDropPayload("TRACK_PATH", tr.filePath.c_str(), tr.filePath.size() + 1);
            ImDrawList* fdl = ImGui::GetForegroundDrawList();
            const ImVec2 mp = ImGui::GetIO().MousePos;
            const float pw = 228.0f;
            const float ph = 46.0f;
            const ImVec2 pMin(std::floor(mp.x + 14.0f), std::floor(mp.y + 12.0f));
            const ImVec2 pMax(pMin.x + pw, pMin.y + ph);
            fdl->AddRectFilled(ImVec2(pMin.x + 2.0f, pMin.y + 4.0f), ImVec2(pMax.x + 2.0f, pMax.y + 4.0f), IM_COL32(0, 0, 0, 110), 8.0f);
            fdl->AddRectFilled(pMin, pMax, IM_COL32(18, 25, 36, 238), 8.0f);
            fdl->AddRect(pMin, pMax, IM_COL32(59, 130, 246, 210), 8.0f, 0, 1.4f);
            DrawVectorNote(fdl, ImVec2(pMin.x + 20.0f, pMin.y + ph * 0.5f), 18.0f, ToU32(ColAccentHover));
            AddClippedText(fdl, fBold, 13.0f, ImVec2(pMin.x + 36.0f, pMin.y + 8.0f), pw - 46.0f, ToU32(ColTextPrimary), tr.title.c_str());
            AddClippedText(fdl, fSmall, 12.0f, ImVec2(pMin.x + 36.0f, pMin.y + 25.0f), pw - 46.0f, ToU32(ColTextSecond), artistName_.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginPopupContextItem("##ArtistTopTrackCtx")) {
            if (ImGui::MenuItem(u8"Добавить трек в „Слушать позже“") && callbacks.onAddTrackListenLater) {
                callbacks.onAddTrackListenLater(tr.filePath);
            }
            if (ImGui::MenuItem(u8"Добавить альбом в „Слушать позже“") && callbacks.onAddAlbumListenLater) {
                SavedAlbumRef ref;
                ref.titleLower = tr.albumLower;
                ref.artistLower = tr.artistLower;
                ref.title = tr.album;
                ref.artist = tr.artist;
                callbacks.onAddAlbumListenLater(ref);
            }
            ImGui::EndPopup();
        }

        const ImVec2 pMax(pMin.x + pW, pMin.y + pH);
        if (isPlaying) {
            topDl->AddRectFilled(pMin, pMax, ToU32(ColBgCardSel), 5.0f);
        } else if (hovered) {
            topDl->AddRectFilled(pMin, pMax, ToU32(ColBgCardHover), 5.0f);
        }

        char idxBuf[12];
        std::snprintf(idxBuf, sizeof(idxBuf), "%d", i + 1);
        AddClippedText(topDl, fSmall, 13.0f, ImVec2(pMin.x + 8.0f, pMin.y + 9.0f), 20.0f,
            ToU32(isPlaying ? ColAccentHover : ColTextMuted), idxBuf);

        ImGui::PushFont(fSmall);
        const float dW = ImGui::CalcTextSize(tr.durationText.c_str()).x;
        ImGui::PopFont();

        AddClippedText(topDl, isPlaying ? fBold : fSmall, 14.5f, ImVec2(pMin.x + 28.0f, pMin.y + 9.0f),
            std::max(30.0f, pW - 42.0f - dW), ToU32(isPlaying ? ColAccentHover : ColTextPrimary), tr.title.c_str());

        AddClippedText(topDl, fSmall, 13.0f, ImVec2(pMin.x + pW - dW - 8.0f, pMin.y + 9.0f),
            dW + 4.0f, ToU32(ColTextSecond), tr.durationText.c_str());

        ImGui::PopID();
    }

    ImGui::EndChild();
    ImGui::EndChild();

    ImGui::EndChild();
}
