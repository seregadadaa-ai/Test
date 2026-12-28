#include "TagEditor.h"

#include "AudioEngine.h"
#include "Library.h"
#include "TextureCache.h"

#include <Windows.h>
#include <commdlg.h>
#include <winhttp.h>
#include <nlohmann/json.hpp>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <stb_image.h>

// TagLib headers (static build via TAGLIB_STATIC)
#include <fileref.h>
#include <tag.h>
#include <tbytevector.h>
#include <tstring.h>
#include <tstringlist.h>
#include <mpegfile.h>
#include <id3v2tag.h>
#include <attachedpictureframe.h>
#include <textidentificationframe.h>
#include <flacfile.h>
#include <flacpicture.h>
#include <xiphcomment.h>
#include <mp4file.h>
#include <mp4tag.h>
#include <mp4coverart.h>
#include <mp4item.h>
#include <vorbisfile.h>
#include <opusfile.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxApiJsonBytes = 4 * 1024 * 1024;
constexpr size_t kMaxCoverDownloadBytes = 12 * 1024 * 1024;
constexpr int kMaxPreviewUploadDim = 512;

constexpr ImVec4 TeColModalBg     = ImVec4(0.082f, 0.110f, 0.141f, 1.00f); // #151C24
constexpr ImVec4 TeColCardBg      = ImVec4(0.094f, 0.125f, 0.165f, 1.00f); // #18202A
constexpr ImVec4 TeColCardHover   = ImVec4(0.133f, 0.176f, 0.231f, 1.00f); // #222D3B
constexpr ImVec4 TeColCardSelBg   = ImVec4(0.106f, 0.176f, 0.282f, 1.00f); // #1B2D48
constexpr ImVec4 TeColInputBg     = ImVec4(0.063f, 0.086f, 0.114f, 1.00f); // #10161D
constexpr ImVec4 TeColBorder      = ImVec4(0.161f, 0.212f, 0.278f, 1.00f); // #293647
constexpr ImVec4 TeColBorderSoft  = ImVec4(0.200f, 0.263f, 0.341f, 1.00f); // #334357
constexpr ImVec4 TeColAccent      = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3B82F6
constexpr ImVec4 TeColAccentHover = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60A5FA
constexpr ImVec4 TeColTextPrimary = ImVec4(0.957f, 0.957f, 0.961f, 1.00f); // #F4F4F5
constexpr ImVec4 TeColTextSecond  = ImVec4(0.557f, 0.608f, 0.682f, 1.00f); // #8E9BAE
constexpr ImVec4 TeColTextMuted   = ImVec4(0.420f, 0.494f, 0.592f, 1.00f); // #6B7E97
constexpr ImVec4 TeColDanger      = ImVec4(0.937f, 0.325f, 0.314f, 1.00f); // #EF5350

inline ImU32 TeU32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImTextureID TeToImTex(ID3D11ShaderResourceView* srv) {
    return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(srv));
}

void TeApplyLinearSamplerCallback(const ImDrawList*, const ImDrawCmd* cmd) {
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

void TeDrawNoteIcon(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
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

void TeDrawCloseIcon(ImDrawList* dl, ImVec2 center, float r, ImU32 color) {
    dl->AddLine(ImVec2(center.x - r, center.y - r), ImVec2(center.x + r, center.y + r), color, 1.6f);
    dl->AddLine(ImVec2(center.x + r, center.y - r), ImVec2(center.x - r, center.y + r), color, 1.6f);
}

void TeDrawTruncatedText(ImDrawList* dl, ImFont* font, float fontSize, ImVec2 pos, float maxW, ImU32 color, const std::string& text) {
    if (text.empty() || maxW <= 4.0f) return;
    const ImVec2 fullSz = font->CalcTextSizeA(fontSize, 10000.0f, 0.0f, text.c_str());
    if (fullSz.x <= maxW) {
        dl->AddText(font, fontSize, pos, color, text.c_str());
        return;
    }
    const ImVec4 clip(pos.x, pos.y - 1.0f, pos.x + maxW, pos.y + fontSize + 5.0f);
    static const char* kEllipsis = u8"…";
    const float ellW = font->CalcTextSizeA(fontSize, 100.0f, 0.0f, kEllipsis).x;
    const float avail = std::max(4.0f, maxW - ellW);
    size_t len = text.size();
    while (len > 0) {
        // Step back to valid UTF-8 codepoint boundary
        --len;
        while (len > 0 && (static_cast<unsigned char>(text[len]) & 0xC0) == 0x80) --len;
        if (len == 0) break;
        const float w = font->CalcTextSizeA(fontSize, 10000.0f, 0.0f, text.c_str(), text.c_str() + len).x;
        if (w <= avail) {
            std::string out = text.substr(0, len) + kEllipsis;
            dl->AddText(font, fontSize, pos, color, out.c_str(), nullptr, 0.0f, &clip);
            return;
        }
    }
    dl->AddText(font, fontSize, pos, color, kEllipsis, nullptr, 0.0f, &clip);
}

std::string TeToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string TeUrlEncodeUtf8(const std::string& value) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(value.size() * 3);
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            encoded.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            encoded.push_back('+');
        } else {
            encoded.push_back('%');
            encoded.push_back(kHex[(c >> 4) & 0xF]);
            encoded.push_back(kHex[c & 0xF]);
        }
    }
    return encoded;
}

std::string TeReplaceAll(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

int TeParseYear(const std::string& s) {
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

unsigned int TeParsePositiveInt(const std::string& s) {
    const std::string trimmed = TextUtil::Trim(s);
    if (trimmed.empty()) return 0;
    const long v = std::strtol(trimmed.c_str(), nullptr, 10);
    return (v > 0 && v < 100000) ? static_cast<unsigned int>(v) : 0;
}

bool TeDetectImageFormat(const std::vector<unsigned char>& bytes, std::string& outMime, bool& outIsPng) {
    if (bytes.size() >= 8 &&
        bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47) {
        outMime = "image/png";
        outIsPng = true;
        return true;
    }
    outMime = "image/jpeg";
    outIsPng = false;
    return bytes.size() >= 3;
}

bool TeReadWholeFileWide(const std::wstring& path, std::vector<unsigned char>& out) {
    out.clear();
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long long sz = _ftelli64(f);
    if (sz <= 0 || static_cast<size_t>(sz) > kMaxCoverDownloadBytes) {
        std::fclose(f);
        return false;
    }
    if (std::fseek(f, 0, SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    const size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    return got == out.size();
}

void TeResizeRgbaMaxDim(
    const unsigned char* src, int srcW, int srcH,
    std::vector<unsigned char>& dst, int& dstW, int& dstH, int maxDim) {
    if (srcW <= maxDim && srcH <= maxDim) {
        dstW = srcW;
        dstH = srcH;
        dst.assign(src, src + static_cast<size_t>(srcW) * static_cast<size_t>(srcH) * 4);
        return;
    }
    const float scale = static_cast<float>(maxDim) / static_cast<float>(std::max(srcW, srcH));
    dstW = std::max(1, static_cast<int>(std::lround(srcW * scale)));
    dstH = std::max(1, static_cast<int>(std::lround(srcH * scale)));
    dst.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);

    const float xRatio = static_cast<float>(srcW - 1) / static_cast<float>(std::max(1, dstW - 1));
    const float yRatio = static_cast<float>(srcH - 1) / static_cast<float>(std::max(1, dstH - 1));
    for (int y = 0; y < dstH; ++y) {
        const float gy = y * yRatio;
        const int y0 = std::min(srcH - 1, static_cast<int>(gy));
        const int y1 = std::min(srcH - 1, y0 + 1);
        const float dy = gy - static_cast<float>(y0);
        const float wy0 = 1.0f - dy;
        for (int x = 0; x < dstW; ++x) {
            const float gx = x * xRatio;
            const int x0 = std::min(srcW - 1, static_cast<int>(gx));
            const int x1 = std::min(srcW - 1, x0 + 1);
            const float dx = gx - static_cast<float>(x0);
            const float wx0 = 1.0f - dx;
            const size_t i00 = (static_cast<size_t>(y0) * srcW + x0) * 4;
            const size_t i10 = (static_cast<size_t>(y0) * srcW + x1) * 4;
            const size_t i01 = (static_cast<size_t>(y1) * srcW + x0) * 4;
            const size_t i11 = (static_cast<size_t>(y1) * srcW + x1) * 4;
            const size_t di = (static_cast<size_t>(y) * dstW + x) * 4;
            for (int c = 0; c < 4; ++c) {
                const float top = src[i00 + c] * wx0 + src[i10 + c] * dx;
                const float bot = src[i01 + c] * wx0 + src[i11 + c] * dx;
                dst[di + c] = static_cast<unsigned char>(std::clamp(top * wy0 + bot * dy + 0.5f, 0.0f, 255.0f));
            }
        }
    }
}

ID3D11ShaderResourceView* TeCreateSrvFromRgba(ID3D11Device* device, const unsigned char* rgba, int width, int height) {
    if (!device || !rgba || width <= 0 || height <= 0) return nullptr;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 0;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

    ID3D11Texture2D* tex = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &tex)) || !tex) return nullptr;

    ID3D11DeviceContext* ctx = nullptr;
    device->GetImmediateContext(&ctx);
    if (!ctx) {
        tex->Release();
        return nullptr;
    }

    ctx->UpdateSubresource(tex, 0, nullptr, rgba, static_cast<UINT>(width * 4), 0);

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = static_cast<UINT>(-1);
    srvDesc.Texture2D.MostDetailedMip = 0;

    ID3D11ShaderResourceView* srv = nullptr;
    const HRESULT hr = device->CreateShaderResourceView(tex, &srvDesc, &srv);
    if (SUCCEEDED(hr) && srv) {
        ctx->GenerateMips(srv);
    }
    ctx->Release();
    tex->Release();
    return SUCCEEDED(hr) ? srv : nullptr;
}

bool TeHttpGetBytes(const std::wstring& urlWide, std::string& outBytes, size_t maxBytes) {
    outBytes.clear();
    if (urlWide.empty()) return false;

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = static_cast<DWORD>(-1);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(urlWide.c_str(), static_cast<DWORD>(urlWide.size()), 0, &uc)) {
        return false;
    }

    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0 && uc.lpszExtraInfo) {
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    if (path.empty()) path = L"/";

    const bool useTls = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    const INTERNET_PORT port = uc.nPort != 0
        ? uc.nPort
        : (useTls ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);

    HINTERNET hSession = WinHttpOpen(
        L"MusicPlayerTagEditor/1.0 (WinHTTP)",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 5000, 6000, 6000, 10000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        useTls ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (WinHttpQueryHeaders(
                hRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &statusCode,
                &statusSize,
                WINHTTP_NO_HEADER_INDEX) &&
            statusCode >= 200 && statusCode < 300) {
            std::vector<char> chunk(8192);
            ok = true;
            while (true) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
                    ok = false;
                    break;
                }
                if (avail == 0) break;
                if (outBytes.size() + avail > maxBytes) {
                    ok = false;
                    break;
                }
                if (chunk.size() < avail) chunk.resize(avail);
                DWORD readNow = 0;
                if (!WinHttpReadData(hRequest, chunk.data(), avail, &readNow)) {
                    ok = false;
                    break;
                }
                if (readNow == 0) break;
                outBytes.append(chunk.data(), readNow);
            }
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok && !outBytes.empty();
}

void TeReadExistingTagsViaTagLib(
    const std::wstring& wpath,
    std::string& title,
    std::string& album,
    std::string& artist,
    std::string& albumArtist,
    std::string& yearStr,
    std::string& genre,
    std::string& trackNumStr,
    std::vector<unsigned char>& outCoverBytes) {
    const std::string ext = TeToLowerAscii(TextUtil::WideToUtf8(fs::path(wpath).extension().wstring()));
    TagLib::FileName fn(wpath.c_str());

    auto fillCommon = [&](TagLib::Tag* tag) {
        if (!tag) return;
        const std::string t = TextUtil::Trim(tag->title().to8Bit(true));
        const std::string al = TextUtil::Trim(tag->album().to8Bit(true));
        const std::string ar = TextUtil::Trim(tag->artist().to8Bit(true));
        const std::string g = TextUtil::Trim(tag->genre().to8Bit(true));
        if (!t.empty()) title = t;
        if (!al.empty()) album = al;
        if (!ar.empty()) artist = ar;
        if (!g.empty()) genre = g;
        if (tag->year() > 0) yearStr = std::to_string(tag->year());
        if (tag->track() > 0) trackNumStr = std::to_string(tag->track());
    };

    if (ext == ".mp3") {
        TagLib::MPEG::File file(fn, false);
        if (file.isValid()) {
            fillCommon(file.tag());
            if (auto* id3v2 = file.ID3v2Tag()) {
                const auto& tpe2 = id3v2->frameListMap()["TPE2"];
                if (!tpe2.isEmpty()) {
                    albumArtist = TextUtil::Trim(tpe2.front()->toString().to8Bit(true));
                }
                const auto& apic = id3v2->frameListMap()["APIC"];
                if (!apic.isEmpty()) {
                    if (auto* pic = dynamic_cast<TagLib::ID3v2::AttachedPictureFrame*>(apic.front())) {
                        const auto bv = pic->picture();
                        if (!bv.isEmpty()) {
                            outCoverBytes.assign(
                                reinterpret_cast<const unsigned char*>(bv.data()),
                                reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                        }
                    }
                }
            }
            return;
        }
    } else if (ext == ".flac") {
        TagLib::FLAC::File file(fn, false);
        if (file.isValid()) {
            fillCommon(file.tag());
            if (auto* xiph = file.xiphComment()) {
                const auto& fm = xiph->fieldListMap();
                if (fm.contains("ALBUMARTIST") && !fm["ALBUMARTIST"].isEmpty()) {
                    albumArtist = TextUtil::Trim(fm["ALBUMARTIST"].front().to8Bit(true));
                }
            }
            const auto pics = file.pictureList();
            if (!pics.isEmpty() && pics.front()) {
                const auto bv = pics.front()->data();
                if (!bv.isEmpty()) {
                    outCoverBytes.assign(
                        reinterpret_cast<const unsigned char*>(bv.data()),
                        reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                }
            }
            return;
        }
    } else if (ext == ".m4a" || ext == ".mp4" || ext == ".aac") {
        TagLib::MP4::File file(fn, false);
        if (file.isValid()) {
            fillCommon(file.tag());
            if (auto* mp4Tag = file.tag()) {
                if (mp4Tag->contains("aART")) {
                    const auto list = mp4Tag->item("aART").toStringList();
                    if (!list.isEmpty()) {
                        albumArtist = TextUtil::Trim(list.front().to8Bit(true));
                    }
                }
                if (mp4Tag->contains("covr")) {
                    const auto covr = mp4Tag->item("covr").toCoverArtList();
                    if (!covr.isEmpty()) {
                        const auto bv = covr.front().data();
                        if (!bv.isEmpty()) {
                            outCoverBytes.assign(
                                reinterpret_cast<const unsigned char*>(bv.data()),
                                reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                        }
                    }
                }
            }
            return;
        }
    } else if (ext == ".ogg") {
        TagLib::Ogg::Vorbis::File file(fn, false);
        if (file.isValid()) {
            fillCommon(file.tag());
            if (auto* xiph = file.tag()) {
                const auto& fm = xiph->fieldListMap();
                if (fm.contains("ALBUMARTIST") && !fm["ALBUMARTIST"].isEmpty()) {
                    albumArtist = TextUtil::Trim(fm["ALBUMARTIST"].front().to8Bit(true));
                }
                const auto pics = xiph->pictureList();
                if (!pics.isEmpty() && pics.front()) {
                    const auto bv = pics.front()->data();
                    if (!bv.isEmpty()) {
                        outCoverBytes.assign(
                            reinterpret_cast<const unsigned char*>(bv.data()),
                            reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                    }
                }
            }
            return;
        }
    } else if (ext == ".opus") {
        TagLib::Ogg::Opus::File file(fn, false);
        if (file.isValid()) {
            fillCommon(file.tag());
            if (auto* xiph = file.tag()) {
                const auto& fm = xiph->fieldListMap();
                if (fm.contains("ALBUMARTIST") && !fm["ALBUMARTIST"].isEmpty()) {
                    albumArtist = TextUtil::Trim(fm["ALBUMARTIST"].front().to8Bit(true));
                }
                const auto pics = xiph->pictureList();
                if (!pics.isEmpty() && pics.front()) {
                    const auto bv = pics.front()->data();
                    if (!bv.isEmpty()) {
                        outCoverBytes.assign(
                            reinterpret_cast<const unsigned char*>(bv.data()),
                            reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                    }
                }
            }
            return;
        }
    }

    TagLib::FileRef ref(fn, false);
    if (!ref.isNull()) {
        fillCommon(ref.tag());
    }
}

TagLib::FLAC::Picture* TeBuildFlacPicture(const std::vector<unsigned char>& bytes) {
    std::string mime;
    bool isPng = false;
    if (!TeDetectImageFormat(bytes, mime, isPng)) return nullptr;

    int w = 0, h = 0, comp = 0;
    unsigned char* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (px) stbi_image_free(px);

    auto* pic = new TagLib::FLAC::Picture();
    pic->setType(TagLib::FLAC::Picture::FrontCover);
    pic->setMimeType(TagLib::String(mime, TagLib::String::UTF8));
    pic->setDescription(TagLib::String("Cover", TagLib::String::UTF8));
    pic->setWidth(w > 0 ? w : 0);
    pic->setHeight(h > 0 ? h : 0);
    pic->setColorDepth(24);
    pic->setData(TagLib::ByteVector(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<unsigned int>(bytes.size())));
    return pic;
}

bool TeWriteTagsViaTagLib(
    const std::wstring& wpath,
    const std::string& title,
    const std::string& album,
    const std::string& artist,
    const std::string& albumArtist,
    unsigned int year,
    const std::string& genre,
    unsigned int trackNum,
    bool coverModified,
    bool coverRemoved,
    const std::vector<unsigned char>& coverBytes) {
    const DWORD attrs = GetFileAttributesW(wpath.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY)) {
        SetFileAttributesW(wpath.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    }

    const std::string ext = TeToLowerAscii(TextUtil::WideToUtf8(fs::path(wpath).extension().wstring()));
    TagLib::FileName fn(wpath.c_str());

    auto setCommon = [&](TagLib::Tag* tag) {
        if (!tag) return;
        tag->setTitle(TagLib::String(title, TagLib::String::UTF8));
        tag->setAlbum(TagLib::String(album, TagLib::String::UTF8));
        tag->setArtist(TagLib::String(artist, TagLib::String::UTF8));
        tag->setGenre(TagLib::String(genre, TagLib::String::UTF8));
        tag->setYear(year);
        tag->setTrack(trackNum);
    };

    if (ext == ".mp3") {
        TagLib::MPEG::File file(fn, false);
        if (file.isValid()) {
            if (auto* id3v2 = file.ID3v2Tag(true)) {
                setCommon(id3v2);
                id3v2->removeFrames("TPE2");
                if (!albumArtist.empty()) {
                    auto* frame = new TagLib::ID3v2::TextIdentificationFrame("TPE2", TagLib::String::UTF8);
                    frame->setText(TagLib::String(albumArtist, TagLib::String::UTF8));
                    id3v2->addFrame(frame);
                }

                if (coverModified) {
                    id3v2->removeFrames("APIC");
                    if (!coverRemoved && !coverBytes.empty()) {
                        std::string mime;
                        bool isPng = false;
                        if (TeDetectImageFormat(coverBytes, mime, isPng)) {
                            auto* apic = new TagLib::ID3v2::AttachedPictureFrame();
                            apic->setMimeType(TagLib::String(mime, TagLib::String::UTF8));
                            apic->setType(TagLib::ID3v2::AttachedPictureFrame::FrontCover);
                            apic->setDescription(TagLib::String("Cover", TagLib::String::UTF8));
                            apic->setTextEncoding(TagLib::String::UTF8);
                            apic->setPicture(TagLib::ByteVector(
                                reinterpret_cast<const char*>(coverBytes.data()),
                                static_cast<unsigned int>(coverBytes.size())));
                            id3v2->addFrame(apic);
                        }
                    }
                }
                if (file.save(TagLib::MPEG::File::ID3v2 | TagLib::MPEG::File::ID3v1, TagLib::File::StripNone, TagLib::ID3v2::v3)) {
                    return true;
                }
            }
        }
    } else if (ext == ".flac") {
        TagLib::FLAC::File file(fn, false);
        if (file.isValid()) {
            if (auto* xiph = file.xiphComment(true)) {
                setCommon(xiph);
                xiph->removeFields("ALBUMARTIST");
                if (!albumArtist.empty()) {
                    xiph->addField("ALBUMARTIST", TagLib::String(albumArtist, TagLib::String::UTF8), true);
                }
                if (coverModified) {
                    file.removePictures();
                    if (!coverRemoved && !coverBytes.empty()) {
                        if (auto* pic = TeBuildFlacPicture(coverBytes)) {
                            file.addPicture(pic);
                        }
                    }
                }
                if (file.save()) return true;
            }
        }
    } else if (ext == ".m4a" || ext == ".mp4" || ext == ".aac") {
        TagLib::MP4::File file(fn, false);
        if (file.isValid()) {
            if (auto* mp4Tag = file.tag()) {
                setCommon(mp4Tag);
                if (!albumArtist.empty()) {
                    mp4Tag->setItem("aART", TagLib::MP4::Item(TagLib::StringList(TagLib::String(albumArtist, TagLib::String::UTF8))));
                } else {
                    mp4Tag->removeItem("aART");
                }
                if (coverModified) {
                    mp4Tag->removeItem("covr");
                    if (!coverRemoved && !coverBytes.empty()) {
                        std::string mime;
                        bool isPng = false;
                        if (TeDetectImageFormat(coverBytes, mime, isPng)) {
                            TagLib::MP4::CoverArt::Format fmt = isPng ? TagLib::MP4::CoverArt::PNG : TagLib::MP4::CoverArt::JPEG;
                            TagLib::MP4::CoverArtList list;
                            list.append(TagLib::MP4::CoverArt(fmt, TagLib::ByteVector(
                                reinterpret_cast<const char*>(coverBytes.data()),
                                static_cast<unsigned int>(coverBytes.size()))));
                            mp4Tag->setItem("covr", TagLib::MP4::Item(list));
                        }
                    }
                }
                if (file.save()) return true;
            }
        }
    } else if (ext == ".ogg") {
        TagLib::Ogg::Vorbis::File file(fn, false);
        if (file.isValid()) {
            if (auto* xiph = file.tag()) {
                setCommon(xiph);
                xiph->removeFields("ALBUMARTIST");
                if (!albumArtist.empty()) {
                    xiph->addField("ALBUMARTIST", TagLib::String(albumArtist, TagLib::String::UTF8), true);
                }
                if (coverModified) {
                    xiph->removeAllPictures();
                    if (!coverRemoved && !coverBytes.empty()) {
                        if (auto* pic = TeBuildFlacPicture(coverBytes)) {
                            xiph->addPicture(pic);
                        }
                    }
                }
                if (file.save()) return true;
            }
        }
    } else if (ext == ".opus") {
        TagLib::Ogg::Opus::File file(fn, false);
        if (file.isValid()) {
            if (auto* xiph = file.tag()) {
                setCommon(xiph);
                xiph->removeFields("ALBUMARTIST");
                if (!albumArtist.empty()) {
                    xiph->addField("ALBUMARTIST", TagLib::String(albumArtist, TagLib::String::UTF8), true);
                }
                if (coverModified) {
                    xiph->removeAllPictures();
                    if (!coverRemoved && !coverBytes.empty()) {
                        if (auto* pic = TeBuildFlacPicture(coverBytes)) {
                            xiph->addPicture(pic);
                        }
                    }
                }
                if (file.save()) return true;
            }
        }
    }

    // Fallback to generic TagLib::FileRef if format-specific open/save failed
    TagLib::FileRef ref(fn, false);
    if (ref.isNull() || !ref.tag()) return false;
    setCommon(ref.tag());
    return ref.save();
}

} // namespace

TagEditor::TagEditor() = default;

TagEditor::~TagEditor() {
    Shutdown();
}

void TagEditor::Shutdown() {
    stop_.store(true);
    CancelWorkers();
    ReleaseCandidateSrvs();
    ReleasePreviewSrv();
}

void TagEditor::CancelWorkers() {
    searchGen_.fetch_add(1);
    std::vector<std::thread> toJoin;
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        toJoin = std::move(activeThreads_);
    }
    for (auto& t : toJoin) {
        if (t.joinable()) t.join();
    }
    searchRunning_.store(false);
    fullCoverDownloading_.store(false);
}

void TagEditor::ReleaseCandidateSrvs() {
    for (auto& c : candidates_) {
        if (c.srv) {
            c.srv->Release();
            c.srv = nullptr;
        }
    }
    candidates_.clear();
    selectedCandidateIdx_ = -1;
}

void TagEditor::ReleasePreviewSrv() {
    if (previewSrv_) {
        previewSrv_->Release();
        previewSrv_ = nullptr;
    }
}

void TagEditor::UpdatePreviewSrvFromBytes(ID3D11Device* device, const std::vector<unsigned char>& bytes) {
    ReleasePreviewSrv();
    if (!device || bytes.empty()) return;

    int w = 0, h = 0, comp = 0;
    unsigned char* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return;
    }

    std::vector<unsigned char> resized;
    int dw = 0, dh = 0;
    TeResizeRgbaMaxDim(pixels, w, h, resized, dw, dh, kMaxPreviewUploadDim);
    stbi_image_free(pixels);

    previewSrv_ = TeCreateSrvFromRgba(device, resized.data(), dw, dh);
}

void TagEditor::Open(const TrackItem& track) {
    stop_.store(false);
    CancelWorkers();
    ReleaseCandidateSrvs();
    ReleasePreviewSrv();

    {
        std::lock_guard<std::mutex> lock(resultsMutex_);
        readySearches_.clear();
        readyThumbs_.clear();
        readyFullCovers_.clear();
    }

    targetFilePath_ = track.filePath;
    originalCoverPath_ = track.coverPath;
    title_ = track.title;
    album_ = track.album;
    artist_ = track.artist;
    albumArtist_.clear();
    yearStr_ = track.year > 0 ? std::to_string(track.year) : std::string();
    genre_ = track.genre;
    trackNumStr_.clear();
    pendingCoverBytes_.clear();
    coverModified_ = false;
    coverRemoved_ = false;
    previewNeedsUpload_ = false;
    editorErrorText_.clear();

    // Load exact tags & embedded cover art from the physical audio file via TagLib
    const std::wstring wpath = TextUtil::Utf8ToWide(track.filePath);
    if (!wpath.empty()) {
        TeReadExistingTagsViaTagLib(
            wpath,
            title_, album_, artist_, albumArtist_, yearStr_, genre_, trackNumStr_,
            pendingCoverBytes_);
    }

    // Fallback to cached cover thumbnail file for preview if audio has no embedded artwork
    if (pendingCoverBytes_.empty() && !track.coverPath.empty()) {
        TeReadWholeFileWide(TextUtil::Utf8ToWide(track.coverPath), pendingCoverBytes_);
    }
    previewNeedsUpload_ = !pendingCoverBytes_.empty();

    searchArtist_ = artist_;
    searchTitle_ = title_;
    searchStatusText_.clear();
    pickerOpen_ = false;
    closePickerRequested_ = false;
    closeMainRequested_ = false;
    isOpen_ = true;
    openMainModalRequested_ = true;
}

std::string TagEditor::PickLocalImageDialog() {
    wchar_t fileBuf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Изображения (*.jpg;*.jpeg;*.png)\0*.jpg;*.jpeg;*.png\0Все файлы (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrTitle = L"Выберите обложку";
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn)) {
        return TextUtil::WideToUtf8(fileBuf);
    }
    return {};
}

void TagEditor::StartOnlineSearch() {
    const std::string qArtist = TextUtil::Trim(searchArtist_);
    const std::string qTitle = TextUtil::Trim(searchTitle_);
    const std::string combined = TextUtil::Trim(qArtist + " " + qTitle);
    if (combined.empty()) {
        searchStatusText_ = u8"Введите исполнителя или название трека";
        return;
    }

    // Increment generation so any in-flight previous requests discard their results
    const uint64_t gen = searchGen_.fetch_add(1) + 1;
    ReleaseCandidateSrvs();
    {
        std::lock_guard<std::mutex> lock(resultsMutex_);
        readySearches_.clear();
        readyThumbs_.clear();
        readyFullCovers_.clear();
    }

    searchRunning_.store(true);
    searchStatusText_ = u8"Поиск в iTunes / Deezer…";

    const std::string encodedQuery = TeUrlEncodeUtf8(combined);

    std::lock_guard<std::mutex> lock(workerMutex_);
    activeThreads_.emplace_back([this, gen, encodedQuery]() {
        SearchPayload payload;
        payload.generation = gen;

        if (!stop_.load() && searchGen_.load() == gen) {
            // 1. iTunes Search API (high-res 1200x1200bb artwork + release year + genre)
            const std::string itunesUrl = "https://itunes.apple.com/search?term=" + encodedQuery + "&entity=song&limit=12";
            std::string body;
            if (TeHttpGetBytes(TextUtil::Utf8ToWide(itunesUrl), body, kMaxApiJsonBytes)) {
                const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
                if (doc.is_object() && doc.contains("results") && doc["results"].is_array()) {
                    for (const auto& r : doc["results"]) {
                        if (!r.is_object()) continue;
                        std::string art100 = r.value("artworkUrl100", "");
                        if (art100.empty()) continue;

                        OnlineCandidate c;
                        c.source = "iTunes";
                        c.title = TextUtil::Trim(r.value("trackName", ""));
                        c.artist = TextUtil::Trim(r.value("artistName", ""));
                        c.album = TextUtil::Trim(r.value("collectionName", ""));
                        c.genre = TextUtil::Trim(r.value("primaryGenreName", ""));
                        c.year = TeParseYear(r.value("releaseDate", ""));
                        c.thumbUrl = TeReplaceAll(art100, "100x100bb", "400x400bb");
                        c.fullCoverUrl = TeReplaceAll(art100, "100x100bb", "1200x1200bb");
                        c.expectedW = 1200;
                        c.expectedH = 1200;
                        if (!c.title.empty() || !c.album.empty()) {
                            payload.items.push_back(std::move(c));
                        }
                    }
                }
            }
        }

        if (!stop_.load() && searchGen_.load() == gen) {
            // 2. Deezer Search API (cover_xl / cover_big artwork)
            const std::string deezerUrl = "https://api.deezer.com/search?q=" + encodedQuery + "&limit=6";
            std::string body;
            if (TeHttpGetBytes(TextUtil::Utf8ToWide(deezerUrl), body, kMaxApiJsonBytes)) {
                const nlohmann::json doc = nlohmann::json::parse(body, nullptr, false);
                if (doc.is_object() && doc.contains("data") && doc["data"].is_array()) {
                    for (const auto& d : doc["data"]) {
                        if (!d.is_object()) continue;
                        OnlineCandidate c;
                        c.source = "Deezer";
                        c.title = TextUtil::Trim(d.value("title", ""));
                        if (d.contains("artist") && d["artist"].is_object()) {
                            c.artist = TextUtil::Trim(d["artist"].value("name", ""));
                        }
                        if (d.contains("album") && d["album"].is_object()) {
                            const auto& alb = d["album"];
                            c.album = TextUtil::Trim(alb.value("title", ""));
                            c.fullCoverUrl = alb.value("cover_xl", "");
                            if (c.fullCoverUrl.empty()) c.fullCoverUrl = alb.value("cover_big", "");
                            c.thumbUrl = alb.value("cover_medium", "");
                            if (c.thumbUrl.empty()) c.thumbUrl = c.fullCoverUrl;
                        }
                        c.expectedW = 1000;
                        c.expectedH = 1000;
                        if (!c.fullCoverUrl.empty() && (!c.title.empty() || !c.album.empty())) {
                            payload.items.push_back(std::move(c));
                        }
                    }
                }
            }
        }

        if (stop_.load() || searchGen_.load() != gen) {
            return;
        }

        // Snapshot thumb URLs before pushing payload
        std::vector<std::string> thumbUrls;
        thumbUrls.reserve(payload.items.size());
        for (const auto& item : payload.items) {
            thumbUrls.push_back(item.thumbUrl);
        }

        payload.ok = !payload.items.empty();
        {
            std::lock_guard<std::mutex> rlock(resultsMutex_);
            readySearches_.push_back(std::move(payload));
        }
        searchRunning_.store(false);

        // Fetch card thumbnails sequentially on the same worker (lightweight, zero UI stutter)
        for (size_t i = 0; i < thumbUrls.size(); ++i) {
            if (stop_.load() || searchGen_.load() != gen) return;
            ThumbPayload tp;
            tp.generation = gen;
            tp.index = i;

            std::string imgBytes;
            if (!thumbUrls[i].empty() && TeHttpGetBytes(TextUtil::Utf8ToWide(thumbUrls[i]), imgBytes, kMaxCoverDownloadBytes)) {
                int w = 0, h = 0, comp = 0;
                unsigned char* px = stbi_load_from_memory(
                    reinterpret_cast<const unsigned char*>(imgBytes.data()),
                    static_cast<int>(imgBytes.size()),
                    &w, &h, &comp, 4);
                if (px && w > 0 && h > 0) {
                    int dw = 0, dh = 0;
                    TeResizeRgbaMaxDim(px, w, h, tp.rgba, dw, dh, 256);
                    stbi_image_free(px);
                    tp.width = dw;
                    tp.height = dh;
                    tp.ok = true;
                } else if (px) {
                    stbi_image_free(px);
                }
            }

            if (stop_.load() || searchGen_.load() != gen) return;
            std::lock_guard<std::mutex> rlock(resultsMutex_);
            readyThumbs_.push_back(std::move(tp));
        }
    });
}

void TagEditor::ApplyCandidateMetadataAndStartFullDownload(const OnlineCandidate& cand) {
    if (!cand.title.empty()) title_ = cand.title;
    if (!cand.album.empty()) album_ = cand.album;
    if (!cand.artist.empty()) artist_ = cand.artist;
    if (cand.year > 0) yearStr_ = std::to_string(cand.year);
    if (addGenre_ && !cand.genre.empty()) genre_ = cand.genre;

    if (!addCover_ || cand.fullCoverUrl.empty()) {
        closePickerRequested_ = true;
        return;
    }

    const uint64_t gen = searchGen_.load();
    const std::string fullUrl = cand.fullCoverUrl;
    const std::string fallbackUrl = cand.thumbUrl;
    fullCoverDownloading_.store(true);
    searchStatusText_ = u8"Загрузка обложки в высоком качестве…";

    std::lock_guard<std::mutex> lock(workerMutex_);
    activeThreads_.emplace_back([this, gen, fullUrl, fallbackUrl]() {
        FullCoverPayload fp;
        fp.generation = gen;
        std::string bytes;
        if (TeHttpGetBytes(TextUtil::Utf8ToWide(fullUrl), bytes, kMaxCoverDownloadBytes) ||
            (!fallbackUrl.empty() && TeHttpGetBytes(TextUtil::Utf8ToWide(fallbackUrl), bytes, kMaxCoverDownloadBytes))) {
            fp.bytes.assign(bytes.begin(), bytes.end());
            fp.ok = !fp.bytes.empty();
        }
        if (stop_.load() || searchGen_.load() != gen) {
            fullCoverDownloading_.store(false);
            return;
        }
        std::lock_guard<std::mutex> rlock(resultsMutex_);
        readyFullCovers_.push_back(std::move(fp));
    });
}

void TagEditor::PumpAsyncResults(ID3D11Device* device) {
    if (previewNeedsUpload_ && device) {
        previewNeedsUpload_ = false;
        UpdatePreviewSrvFromBytes(device, pendingCoverBytes_);
    }

    std::vector<SearchPayload> searches;
    std::vector<ThumbPayload> thumbs;
    std::vector<FullCoverPayload> fullCovers;
    {
        std::lock_guard<std::mutex> lock(resultsMutex_);
        if (!readySearches_.empty()) searches.swap(readySearches_);
        if (!readyThumbs_.empty()) thumbs.swap(readyThumbs_);
        if (!readyFullCovers_.empty()) fullCovers.swap(readyFullCovers_);
    }

    const uint64_t curGen = searchGen_.load();

    for (auto& sp : searches) {
        if (sp.generation != curGen) continue;
        ReleaseCandidateSrvs();
        candidates_ = std::move(sp.items);
        if (!candidates_.empty()) {
            selectedCandidateIdx_ = 0;
            searchStatusText_ = std::to_string(candidates_.size()) + u8" вариантов • iTunes / Deezer";
        } else {
            selectedCandidateIdx_ = -1;
            searchStatusText_ = u8"Ничего не найдено";
        }
    }

    for (auto& tp : thumbs) {
        if (tp.generation != curGen || tp.index >= candidates_.size()) continue;
        auto& cand = candidates_[tp.index];
        if (tp.ok && device && !tp.rgba.empty() && tp.width > 0 && tp.height > 0) {
            if (cand.srv) cand.srv->Release();
            cand.srv = TeCreateSrvFromRgba(device, tp.rgba.data(), tp.width, tp.height);
            cand.actualW = tp.width;
            cand.actualH = tp.height;
            cand.thumbFailed = (cand.srv == nullptr);
        } else {
            cand.thumbFailed = true;
        }
    }

    for (auto& fp : fullCovers) {
        if (fp.generation != curGen) continue;
        fullCoverDownloading_.store(false);
        if (fp.ok && !fp.bytes.empty()) {
            pendingCoverBytes_ = std::move(fp.bytes);
            coverModified_ = true;
            coverRemoved_ = false;
            UpdatePreviewSrvFromBytes(device, pendingCoverBytes_);
            searchStatusText_ = u8"Обложка загружена";
            closePickerRequested_ = true;
        } else {
            searchStatusText_ = u8"Не удалось скачать обложку";
        }
    }
}

void TagEditor::SaveChangesToFileAndLibrary(
    ID3D11Device* device,
    TextureCache& textures,
    Library& library,
    AudioEngine& audio,
    const std::function<void(const std::string& filePath, const std::string& oldCoverPath, const std::string& newCoverPath)>& onSaved) {
    (void)device;
    editorErrorText_.clear();

    const std::string trimmedTitle = TextUtil::Trim(title_);
    const std::string trimmedAlbum = TextUtil::Trim(album_);
    const std::string trimmedArtist = TextUtil::Trim(artist_);
    const std::string trimmedAlbumArtist = TextUtil::Trim(albumArtist_);
    const std::string trimmedGenre = TextUtil::Trim(genre_);
    const unsigned int year = static_cast<unsigned int>(TeParseYear(yearStr_));
    const unsigned int trackNum = TeParsePositiveInt(trackNumStr_);

    // Synchronously release any OS file handle held by miniaudio before TagLib writes.
    const bool isCurrentAudio = (audio.HasActiveSound() &&
        TextUtil::NormalizePathForCompare(audio.GetCurrentFilePath()) ==
        TextUtil::NormalizePathForCompare(targetFilePath_));
    const bool wasPlaying = isCurrentAudio && audio.IsPlaying();
    const double savedPosSec = isCurrentAudio ? audio.GetCurrentSeconds() : 0.0;
    audio.FadeOutAndReleaseFileLock(targetFilePath_);

    const bool fileSaved = TeWriteTagsViaTagLib(
        TextUtil::Utf8ToWide(targetFilePath_),
        trimmedTitle,
        trimmedAlbum,
        trimmedArtist,
        trimmedAlbumArtist,
        year,
        trimmedGenre,
        trackNum,
        coverModified_,
        coverRemoved_,
        pendingCoverBytes_);

    // Restore playback position at exact silence with clickless fade-in even if saving failed
    if (isCurrentAudio) {
        audio.PlayFileAtPosition(targetFilePath_, savedPosSec, wasPlaying);
    }

    if (!fileSaved) {
        editorErrorText_ = u8"Не удалось записать теги в файл (проверьте права доступа или формат).";
        return;
    }

    std::string oldCoverPath;
    std::string newCoverPath;
    const std::vector<unsigned char>* coverPtr = (coverModified_ && !coverRemoved_ && !pendingCoverBytes_.empty())
        ? &pendingCoverBytes_
        : nullptr;
    library.UpdateTrackMetadata(
        targetFilePath_,
        trimmedTitle,
        trimmedAlbum,
        trimmedArtist,
        static_cast<int>(year),
        trimmedGenre,
        coverPtr,
        coverModified_,
        &newCoverPath,
        &oldCoverPath);

    if (!oldCoverPath.empty()) textures.Invalidate(oldCoverPath);
    if (!newCoverPath.empty()) textures.Invalidate(newCoverPath);
    if (!originalCoverPath_.empty()) textures.Invalidate(originalCoverPath_);

    if (onSaved) {
        onSaved(targetFilePath_, oldCoverPath, newCoverPath);
    }

    closeMainRequested_ = true;
}

void TagEditor::Render(
    ID3D11Device* device,
    TextureCache& textures,
    Library& library,
    AudioEngine& audio,
    const TagEditorFonts& fonts,
    const std::function<void(const std::string& filePath, const std::string& oldCoverPath, const std::string& newCoverPath)>& onSaved) {
    if (!isOpen_) return;

    PumpAsyncResults(device);

    constexpr const char* kMainModalId = "TagEditorModal";
    if (openMainModalRequested_) {
        openMainModalRequested_ = false;
        ImGui::OpenPopup(kMainModalId);
    }

    ImFont* fBody = fonts.body ? fonts.body : ImGui::GetFont();
    ImFont* fBold = fonts.bold ? fonts.bold : fBody;
    ImFont* fSmall = fonts.caption ? fonts.caption : fBody;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(456.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, TeColModalBg);
    ImGui::PushStyleColor(ImGuiCol_Border, TeColBorderSoft);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.02f, 0.03f, 0.05f, 0.68f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kMainModalId, &open, flags)) {
        const ImVec2 winPos = ImGui::GetWindowPos();
        const float winW = ImGui::GetWindowWidth();
        const float innerW = winW - 44.0f;
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Title + Close X
        ImGui::PushFont(fBold);
        ImGui::TextColored(TeColTextPrimary, u8"Редактор тегов");
        ImGui::PopFont();

        ImGui::SetCursorScreenPos(ImVec2(winPos.x + winW - 38.0f, winPos.y + 12.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, TeColCardHover);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 13.0f);
        if (ImGui::Button("##TeCloseMain", ImVec2(26.0f, 26.0f))) {
            closeMainRequested_ = true;
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        TeDrawCloseIcon(dl, ImVec2(winPos.x + winW - 25.0f, winPos.y + 25.0f), 4.2f, TeU32(TeColTextSecond));

        // Centered 160x160 rounded cover preview
        constexpr float kPreviewSz = 160.0f;
        ImGui::SetCursorPos(ImVec2((winW - kPreviewSz) * 0.5f, 52.0f));
        const ImVec2 covMin = ImGui::GetCursorScreenPos();
        const ImVec2 covMax(covMin.x + kPreviewSz, covMin.y + kPreviewSz);
        if (previewSrv_) {
            if (ID3D11SamplerState* linearSamp = textures.GetLinearSampler()) {
                dl->AddCallback(TeApplyLinearSamplerCallback, linearSamp);
                dl->AddImageRounded(TeToImTex(previewSrv_), covMin, covMax,
                    ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, 8.0f);
                dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
            } else {
                dl->AddImageRounded(TeToImTex(previewSrv_), covMin, covMax,
                    ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, 8.0f);
            }
        } else {
            dl->AddRectFilled(covMin, covMax, TeU32(TeColCardBg), 8.0f);
            TeDrawNoteIcon(dl, ImVec2(covMin.x + kPreviewSz * 0.5f, covMin.y + kPreviewSz * 0.5f),
                kPreviewSz * 0.48f, TeU32(TeColTextMuted));
        }
        dl->AddRect(covMin, covMax, TeU32(TeColBorder), 8.0f, 0, 1.0f);
        ImGui::Dummy(ImVec2(kPreviewSz, kPreviewSz));

        // Row of 3 centered buttons: "Свой файл" | "Выбрать обложку" | "Удалить"
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 12.0f);
        const float b1W = 94.0f;
        const float b2W = 136.0f;
        const float b3W = 84.0f;
        const float bGap = 8.0f;
        const float rowW = b1W + b2W + b3W + bGap * 2.0f;
        ImGui::SetCursorPosX((winW - rowW) * 0.5f);

        ImGui::PushStyleColor(ImGuiCol_Button, TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, TeColCardHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, TeColCardSelBg);
        ImGui::PushStyleColor(ImGuiCol_Border, TeColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushFont(fSmall);

        if (ImGui::Button(u8"Свой файл", ImVec2(b1W, 30.0f))) {
            const std::string picked = PickLocalImageDialog();
            if (!picked.empty()) {
                std::vector<unsigned char> fileBytes;
                if (TeReadWholeFileWide(TextUtil::Utf8ToWide(picked), fileBytes)) {
                    pendingCoverBytes_ = std::move(fileBytes);
                    coverModified_ = true;
                    coverRemoved_ = false;
                    UpdatePreviewSrvFromBytes(device, pendingCoverBytes_);
                }
            }
        }
        ImGui::SameLine(0.0f, bGap);
        if (ImGui::Button(u8"Выбрать обложку", ImVec2(b2W, 30.0f))) {
            searchArtist_ = artist_;
            searchTitle_ = title_;
            pickerOpen_ = true;
            openPickerModalRequested_ = true;
            if (candidates_.empty() && !searchRunning_.load()) {
                StartOnlineSearch();
            }
        }
        ImGui::SameLine(0.0f, bGap);
        if (ImGui::Button(u8"Удалить", ImVec2(b3W, 30.0f))) {
            pendingCoverBytes_.clear();
            ReleasePreviewSrv();
            coverModified_ = true;
            coverRemoved_ = true;
        }

        ImGui::PopFont();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);

        // Wide blue CTA: "Загрузить теги и обложки"
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 10.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, TeColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, TeColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, TeColAccent);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(u8"Загрузить теги и обложки", ImVec2(innerW, 36.0f))) {
            searchArtist_ = artist_;
            searchTitle_ = title_;
            pickerOpen_ = true;
            openPickerModalRequested_ = true;
            StartOnlineSearch();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        // Metadata section
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 12.0f);
        ImGui::PushFont(fSmall);
        ImGui::TextColored(TeColTextSecond, u8"Метаданные трека");
        ImGui::PopFont();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);

        const float labelW = 148.0f;
        const float fieldW = std::max(140.0f, innerW - labelW);

        auto renderMetaRow = [&](const char* label, const char* id, std::string& value) {
            const float rowStartY = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(rowStartY + 6.0f);
            ImGui::PushFont(fSmall);
            ImGui::TextColored(TeColTextSecond, "%s", label);
            ImGui::PopFont();

            ImGui::SameLine(22.0f + labelW);
            ImGui::SetCursorPosY(rowStartY);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, TeColInputBg);
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, TeColCardBg);
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, TeColCardBg);
            ImGui::PushStyleColor(ImGuiCol_Border, TeColBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
            ImGui::SetNextItemWidth(fieldW);
            ImGui::InputText(id, &value);
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(4);
            ImGui::SetCursorPosY(rowStartY + 38.0f);
        };

        renderMetaRow(u8"Название трека", "##TeTitle", title_);
        renderMetaRow(u8"Альбом", "##TeAlbum", album_);
        renderMetaRow(u8"Исполнитель", "##TeArtist", artist_);
        renderMetaRow(u8"Исполнитель альбома", "##TeAlbumArtist", albumArtist_);
        renderMetaRow(u8"Год", "##TeYear", yearStr_);
        renderMetaRow(u8"Жанр", "##TeGenre", genre_);
        renderMetaRow(u8"Номер трека", "##TeTrackNum", trackNumStr_);

        if (!editorErrorText_.empty()) {
            ImGui::PushFont(fSmall);
            ImGui::TextColored(TeColDanger, "%s", editorErrorText_.c_str());
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
        }

        // Bottom-right actions: "Отмена" + blue "Сохранить теги"
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6.0f);
        constexpr float kCancelW = 92.0f;
        constexpr float kSaveW = 136.0f;
        ImGui::SetCursorPosX(winW - 22.0f - kCancelW - 8.0f - kSaveW);

        ImGui::PushStyleColor(ImGuiCol_Button, TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, TeColCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, TeColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена", ImVec2(kCancelW, 34.0f))) {
            closeMainRequested_ = true;
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);

        ImGui::SameLine(0.0f, 8.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, TeColAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, TeColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, TeColAccent);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(u8"Сохранить теги", ImVec2(kSaveW, 34.0f))) {
            SaveChangesToFileAndLibrary(device, textures, library, audio, onSaved);
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        // Nested online cover & tags picker modal (dims Modal 1 underneath, matching reference screenshot)
        RenderPickerModal(device, textures, fonts);

        if (closeMainRequested_ || !open) {
            closeMainRequested_ = false;
            isOpen_ = false;
            pickerOpen_ = false;
            CancelWorkers();
            ReleaseCandidateSrvs();
            ReleasePreviewSrv();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (!open) {
        isOpen_ = false;
        CancelWorkers();
        ReleaseCandidateSrvs();
        ReleasePreviewSrv();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);
}

void TagEditor::RenderPickerModal(ID3D11Device* device, TextureCache& textures, const TagEditorFonts& fonts) {
    (void)device;
    constexpr const char* kPickerModalId = "CoverPickerModal";
    if (openPickerModalRequested_) {
        openPickerModalRequested_ = false;
        ImGui::OpenPopup(kPickerModalId);
    }

    ImFont* fBody = fonts.body ? fonts.body : ImGui::GetFont();
    ImFont* fBold = fonts.bold ? fonts.bold : fBody;
    ImFont* fSmall = fonts.caption ? fonts.caption : fBody;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float modalW = std::clamp(vp->Size.x - 100.0f, 580.0f, 704.0f);
    const float modalH = std::clamp(vp->Size.y - 80.0f, 480.0f, 620.0f);
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(modalW, modalH), ImGuiCond_Always);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, TeColModalBg);
    ImGui::PushStyleColor(ImGuiCol_Border, TeColBorderSoft);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.02f, 0.03f, 0.05f, 0.58f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 16.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    bool open = true;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;

    if (ImGui::BeginPopupModal(kPickerModalId, &open, flags)) {
        const float winW = ImGui::GetWindowWidth();
        const float innerW = winW - 40.0f;

        // Header: title left, status right ("7 вариантов • iTunes / Deezer")
        ImGui::PushFont(fBold);
        ImGui::TextColored(TeColTextPrimary, u8"Выберите обложку и теги");
        ImGui::PopFont();

        if (!searchStatusText_.empty()) {
            const ImVec2 stSz = fSmall->CalcTextSizeA(12.5f, 400.0f, 0.0f, searchStatusText_.c_str());
            ImGui::SameLine(winW - 20.0f - stSz.x);
            ImGui::PushFont(fSmall);
            ImGui::TextColored(TeColTextSecond, "%s", searchStatusText_.c_str());
            ImGui::PopFont();
        }

        // Editable search inputs: [Исполнитель] [Название трека] [Найти]
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 8.0f);
        const float findBtnW = 86.0f;
        const float gap = 8.0f;
        const float inputW = std::floor((innerW - findBtnW - gap * 2.0f) * 0.5f);

        ImGui::PushStyleColor(ImGuiCol_FrameBg, TeColInputBg);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_Border, TeColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 7.0f));

        bool triggerSearch = false;
        ImGui::SetNextItemWidth(inputW);
        if (ImGui::InputTextWithHint("##PkArtist", u8"Исполнитель", &searchArtist_, ImGuiInputTextFlags_EnterReturnsTrue)) {
            triggerSearch = true;
        }
        ImGui::SameLine(0.0f, gap);
        ImGui::SetNextItemWidth(inputW);
        if (ImGui::InputTextWithHint("##PkTitle", u8"Название трека", &searchTitle_, ImGuiInputTextFlags_EnterReturnsTrue)) {
            triggerSearch = true;
        }
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(4);

        ImGui::SameLine(0.0f, gap);
        ImGui::PushStyleColor(ImGuiCol_Button, TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, TeColCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, TeColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 7.0f));
        if (ImGui::Button(u8"Найти", ImVec2(findBtnW, 0.0f))) {
            triggerSearch = true;
        }
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(3);

        if (triggerSearch && !fullCoverDownloading_.load()) {
            StartOnlineSearch();
        }

        // Scrollable 3x2 card grid
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 10.0f);
        const float footerH = 46.0f;
        const float gridH = std::max(180.0f, ImGui::GetContentRegionAvail().y - footerH - 8.0f);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("##PickerCardsGrid", ImVec2(innerW, gridH), ImGuiChildFlags_None);
        ImGui::PopStyleColor();

        if (candidates_.empty()) {
            const char* emptyMsg = searchRunning_.load() ? u8"Идёт поиск обложек и тегов…" : u8"Результатов пока нет. Нажмите «Найти».";
            const ImVec2 esz = fBody->CalcTextSizeA(14.5f, 400.0f, 0.0f, emptyMsg);
            ImGui::SetCursorPos(ImVec2(std::max(12.0f, (innerW - esz.x) * 0.5f), std::max(24.0f, gridH * 0.42f)));
            ImGui::TextColored(TeColTextSecond, "%s", emptyMsg);
        } else {
            ImDrawList* gdl = ImGui::GetWindowDrawList();
            constexpr int kCols = 3;
            constexpr float kCardGap = 12.0f;
            const float availW = std::max(300.0f, ImGui::GetContentRegionAvail().x - 6.0f);
            const float cardW = std::floor((availW - kCardGap * (kCols - 1)) / kCols);
            const float imgSz = cardW - 14.0f;
            const float cardH = imgSz + 68.0f;

            for (int i = 0; i < static_cast<int>(candidates_.size()); ++i) {
                const auto& c = candidates_[static_cast<size_t>(i)];
                const int col = i % kCols;
                if (col > 0) ImGui::SameLine(0.0f, kCardGap);

                ImGui::PushID(i);
                const ImVec2 pMin = ImGui::GetCursorScreenPos();
                const ImVec2 pMax(pMin.x + cardW, pMin.y + cardH);
                const bool isSel = (i == selectedCandidateIdx_);

                if (ImGui::InvisibleButton("##CandCard", ImVec2(cardW, cardH))) {
                    selectedCandidateIdx_ = i;
                }
                const bool hovered = ImGui::IsItemHovered();
                if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

                const ImVec4 fillCol = isSel ? TeColCardSelBg : (hovered ? TeColCardHover : TeColCardBg);
                const ImVec4 brdCol = isSel ? TeColAccent : (hovered ? TeColBorderSoft : TeColBorder);
                gdl->AddRectFilled(pMin, pMax, TeU32(fillCol), 8.0f);

                const ImVec2 imgMin(pMin.x + 7.0f, pMin.y + 7.0f);
                const ImVec2 imgMax(imgMin.x + imgSz, imgMin.y + imgSz);
                if (c.srv) {
                    if (ID3D11SamplerState* linearSamp = textures.GetLinearSampler()) {
                        gdl->AddCallback(TeApplyLinearSamplerCallback, linearSamp);
                        gdl->AddImageRounded(TeToImTex(c.srv), imgMin, imgMax,
                            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, 6.0f);
                        gdl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
                    } else {
                        gdl->AddImageRounded(TeToImTex(c.srv), imgMin, imgMax,
                            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE, 6.0f);
                    }
                } else {
                    gdl->AddRectFilled(imgMin, imgMax, TeU32(TeColInputBg), 6.0f);
                    TeDrawNoteIcon(gdl, ImVec2(imgMin.x + imgSz * 0.5f, imgMin.y + imgSz * 0.5f),
                        imgSz * 0.36f, TeU32(TeColTextMuted));
                }

                const float textX = pMin.x + 8.0f;
                const float textMaxW = cardW - 16.0f;
                TeDrawTruncatedText(gdl, fBold, 13.5f, ImVec2(textX, imgMax.y + 6.0f), textMaxW,
                    TeU32(TeColTextPrimary), c.title.empty() ? c.album : c.title);

                std::string resLine = c.artist;
                const int rw = c.expectedW > 0 ? c.expectedW : c.actualW;
                const int rh = c.expectedH > 0 ? c.expectedH : c.actualH;
                if (rw > 0 && rh > 0) {
                    if (!resLine.empty()) resLine += u8" • ";
                    resLine += std::to_string(rw) + u8"×" + std::to_string(rh);
                }
                TeDrawTruncatedText(gdl, fSmall, 11.8f, ImVec2(textX, imgMax.y + 24.0f), textMaxW,
                    TeU32(TeColTextSecond), resLine);

                std::string srcLine = c.source;
                if (!c.album.empty()) srcLine += u8" • " + c.album;
                if (c.year > 0) srcLine += u8" • " + std::to_string(c.year);
                TeDrawTruncatedText(gdl, fSmall, 11.2f, ImVec2(textX, imgMax.y + 41.0f), textMaxW,
                    TeU32(TeColTextMuted), srcLine);

                gdl->AddRect(pMin, pMax, TeU32(brdCol), 8.0f, 0, isSel ? 2.0f : 1.0f);

                if (col == kCols - 1 && i + 1 < static_cast<int>(candidates_.size())) {
                    ImGui::Dummy(ImVec2(0.0f, kCardGap - 2.0f));
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

        // Bottom footer: left checkbox "Добавить жанр", right "Отмена" + blue "Использовать обложку и теги"
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, TeColInputBg);
        ImGui::PushStyleColor(ImGuiCol_CheckMark, TeColAccentHover);
        ImGui::PushStyleColor(ImGuiCol_Border, TeColBorderSoft);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::Checkbox(u8"Добавить жанр", &addGenre_);
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::Checkbox(u8"Добавить обложку", &addCover_);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);

        constexpr float kCancelW = 92.0f;
        constexpr float kApplyW = 224.0f;
        ImGui::SameLine(winW - 20.0f - kCancelW - 8.0f - kApplyW);

        ImGui::PushStyleColor(ImGuiCol_Button, TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, TeColCardHover);
        ImGui::PushStyleColor(ImGuiCol_Border, TeColBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        if (ImGui::Button(u8"Отмена", ImVec2(kCancelW, 34.0f))) {
            closePickerRequested_ = true;
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);

        const bool canApply = (selectedCandidateIdx_ >= 0 &&
                               selectedCandidateIdx_ < static_cast<int>(candidates_.size()) &&
                               !fullCoverDownloading_.load());
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, canApply ? TeColAccent : TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, canApply ? TeColAccentHover : TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, canApply ? TeColAccent : TeColCardBg);
        ImGui::PushStyleColor(ImGuiCol_Text, canApply ? ImVec4(1.0f, 1.0f, 1.0f, 1.0f) : TeColTextMuted);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushFont(fBold);
        if (ImGui::Button(fullCoverDownloading_.load() ? u8"Загрузка…" : u8"Использовать обложку и теги", ImVec2(kApplyW, 34.0f)) && canApply) {
            ApplyCandidateMetadataAndStartFullDownload(candidates_[static_cast<size_t>(selectedCandidateIdx_)]);
        }
        ImGui::PopFont();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);

        if (closePickerRequested_ || !open) {
            closePickerRequested_ = false;
            pickerOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (!open) {
        pickerOpen_ = false;
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);
}

