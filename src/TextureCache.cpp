#include "TextureCache.h"

#include "Models.h"

// TagLib headers (static build via TAGLIB_STATIC)
#include <tbytevector.h>
#include <tstring.h>
#include <tstringlist.h>
#include <mpegfile.h>
#include <id3v2tag.h>
#include <attachedpictureframe.h>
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
#include <cstring>
#include <filesystem>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_FAILURE_STRINGS
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace fs = std::filesystem;

namespace {

constexpr int kMaxCoverUploadDim = 400;
constexpr int kMaxCoverHdUploadDim = 512;
constexpr int kMaxOriginalUploadDim = 2048;
constexpr int kCoverJpegQuality = 90;
constexpr int kMaxSourceDim = 8192;
constexpr size_t kMaxCoverFileBytes = 32 * 1024 * 1024;

std::string ToLowerAsciiLocal(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool ReadWholeFileWide(const std::wstring& path, std::vector<unsigned char>& out) {
    out.clear();
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;

    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long long sz = _ftelli64(f);
    if (sz <= 0 || static_cast<size_t>(sz) > kMaxCoverFileBytes) {
        std::fclose(f);
        return false;
    }
    if (std::fseek(f, 0, SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }

    out.resize(static_cast<size_t>(sz));
    const size_t readBytes = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    return readBytes == out.size();
}

void ResizeRgbaBilinear(
    const unsigned char* src, int srcW, int srcH,
    std::vector<unsigned char>& dst, int& dstW, int& dstH,
    int maxDim) {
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
                const float val = top * wy0 + bot * dy;
                dst[di + c] = static_cast<unsigned char>(std::clamp(val + 0.5f, 0.0f, 255.0f));
            }
        }
    }
}

void ResizeExactRgbaBilinear(
    const unsigned char* src, int srcW, int srcH,
    std::vector<unsigned char>& dst, int dstW, int dstH) {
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

            for (int c = 0; c < 3; ++c) {
                const float top = src[i00 + c] * wx0 + src[i10 + c] * dx;
                const float bot = src[i01 + c] * wx0 + src[i11 + c] * dx;
                const float val = top * wy0 + bot * dy;
                dst[di + c] = static_cast<unsigned char>(std::clamp(val + 0.5f, 0.0f, 255.0f));
            }
            dst[di + 3] = 255;
        }
    }
}

void SeparableBoxBlur1DHorizontal(
    const unsigned char* src, unsigned char* dst, int w, int h, int radius) {
    const int win = radius * 2 + 1;
    for (int y = 0; y < h; ++y) {
        const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
        int sumR = 0, sumG = 0, sumB = 0;
        for (int k = -radius; k <= radius; ++k) {
            const int x = std::clamp(k, 0, w - 1);
            const size_t idx = rowBase + static_cast<size_t>(x) * 4;
            sumR += src[idx + 0];
            sumG += src[idx + 1];
            sumB += src[idx + 2];
        }
        for (int x = 0; x < w; ++x) {
            const size_t outIdx = rowBase + static_cast<size_t>(x) * 4;
            dst[outIdx + 0] = static_cast<unsigned char>((sumR + win / 2) / win);
            dst[outIdx + 1] = static_cast<unsigned char>((sumG + win / 2) / win);
            dst[outIdx + 2] = static_cast<unsigned char>((sumB + win / 2) / win);
            dst[outIdx + 3] = 255;

            const int xOld = std::clamp(x - radius, 0, w - 1);
            const int xNew = std::clamp(x + radius + 1, 0, w - 1);
            const size_t oldIdx = rowBase + static_cast<size_t>(xOld) * 4;
            const size_t newIdx = rowBase + static_cast<size_t>(xNew) * 4;
            sumR += static_cast<int>(src[newIdx + 0]) - static_cast<int>(src[oldIdx + 0]);
            sumG += static_cast<int>(src[newIdx + 1]) - static_cast<int>(src[oldIdx + 1]);
            sumB += static_cast<int>(src[newIdx + 2]) - static_cast<int>(src[oldIdx + 2]);
        }
    }
}

void SeparableBoxBlur1DVertical(
    const unsigned char* src, unsigned char* dst, int w, int h, int radius) {
    const int win = radius * 2 + 1;
    const size_t stride = static_cast<size_t>(w) * 4;
    for (int x = 0; x < w; ++x) {
        const size_t colOff = static_cast<size_t>(x) * 4;
        int sumR = 0, sumG = 0, sumB = 0;
        for (int k = -radius; k <= radius; ++k) {
            const int y = std::clamp(k, 0, h - 1);
            const size_t idx = static_cast<size_t>(y) * stride + colOff;
            sumR += src[idx + 0];
            sumG += src[idx + 1];
            sumB += src[idx + 2];
        }
        for (int y = 0; y < h; ++y) {
            const size_t outIdx = static_cast<size_t>(y) * stride + colOff;
            dst[outIdx + 0] = static_cast<unsigned char>((sumR + win / 2) / win);
            dst[outIdx + 1] = static_cast<unsigned char>((sumG + win / 2) / win);
            dst[outIdx + 2] = static_cast<unsigned char>((sumB + win / 2) / win);
            dst[outIdx + 3] = 255;

            const int yOld = std::clamp(y - radius, 0, h - 1);
            const int yNew = std::clamp(y + radius + 1, 0, h - 1);
            const size_t oldIdx = static_cast<size_t>(yOld) * stride + colOff;
            const size_t newIdx = static_cast<size_t>(yNew) * stride + colOff;
            sumR += static_cast<int>(src[newIdx + 0]) - static_cast<int>(src[oldIdx + 0]);
            sumG += static_cast<int>(src[newIdx + 1]) - static_cast<int>(src[oldIdx + 1]);
            sumB += static_cast<int>(src[newIdx + 2]) - static_cast<int>(src[oldIdx + 2]);
        }
    }
}

void BoxBlur3PassesAndBoostSaturation(std::vector<unsigned char>& rgba, int w, int h, float satBoost = 1.18f, int radius = 9) {
    if (w <= 1 || h <= 1 || rgba.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 4) return;
    const int safeRadius = std::clamp(radius, 1, std::max(1, std::min(w, h) / 4));
    std::vector<unsigned char> tmp(rgba.size());

    // 2 separable running-sum box passes yield a gentle, soft blur while keeping cover artwork recognizable
    for (int pass = 0; pass < 2; ++pass) {
        SeparableBoxBlur1DHorizontal(rgba.data(), tmp.data(), w, h, safeRadius);
        SeparableBoxBlur1DVertical(tmp.data(), rgba.data(), w, h, safeRadius);
    }

    // Saturation boost so blurred covers remain vivid under dark UI overlays
    const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < pxCount; ++i) {
        const size_t idx = i * 4;
        const float r = static_cast<float>(rgba[idx + 0]);
        const float g = static_cast<float>(rgba[idx + 1]);
        const float b = static_cast<float>(rgba[idx + 2]);
        const float gray = 0.299f * r + 0.587f * g + 0.114f * b;
        rgba[idx + 0] = static_cast<unsigned char>(std::clamp(gray + (r - gray) * satBoost + 0.5f, 0.0f, 255.0f));
        rgba[idx + 1] = static_cast<unsigned char>(std::clamp(gray + (g - gray) * satBoost + 0.5f, 0.0f, 255.0f));
        rgba[idx + 2] = static_cast<unsigned char>(std::clamp(gray + (b - gray) * satBoost + 0.5f, 0.0f, 255.0f));
        rgba[idx + 3] = 255;
    }
}

void StbiWriteToFileCallback(void* context, void* data, int size) {
    FILE* f = static_cast<FILE*>(context);
    if (f && data && size > 0) {
        std::fwrite(data, 1, static_cast<size_t>(size), f);
    }
}

bool TryReadFolderCoverBytes(const fs::path& audioPath, std::vector<unsigned char>& outBytes) {
    if (!audioPath.has_parent_path()) return false;
    static const wchar_t* kNames[] = {
        L"cover.jpg", L"cover.jpeg", L"cover.png",
        L"folder.jpg", L"folder.jpeg", L"folder.png",
        L"front.jpg", L"front.png"
    };
    const fs::path dir = audioPath.parent_path();
    std::error_code ec;
    for (const wchar_t* name : kNames) {
        const fs::path candidate = dir / name;
        if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
            if (ReadWholeFileWide(candidate.wstring(), outBytes) && !outBytes.empty()) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TextureCache::TextureCache() = default;

TextureCache::~TextureCache() {
    Shutdown();
}

void TextureCache::Init(ID3D11Device* device) {
    Shutdown();
    device_ = device;
    if (!device_) return;

    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.MipLODBias = 0.0f;
    sampDesc.MaxAnisotropy = 1;
    sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampDesc.MinLOD = 0.0f;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
    device_->CreateSamplerState(&sampDesc, &linearSampler_);

    stop_.store(false);
    workers_.reserve(2);
    for (int i = 0; i < 2; ++i) {
        workers_.emplace_back(&TextureCache::WorkerLoop, this);
    }
}

void TextureCache::Shutdown() {
    stop_.store(true);
    reqCv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();

    {
        std::lock_guard<std::mutex> lock(reqMutex_);
        while (!requests_.empty()) requests_.pop();
    }
    {
        std::lock_guard<std::mutex> lock(doneMutex_);
        while (!decoded_.empty()) decoded_.pop();
    }

    Clear();
    if (linearSampler_) {
        linearSampler_->Release();
        linearSampler_ = nullptr;
    }
    device_ = nullptr;
}

void TextureCache::Clear() {
    for (auto& kv : srvs_) {
        if (kv.second) {
            kv.second->Release();
        }
    }
    srvs_.clear();
    failedPaths_.clear();
    pendingPaths_.clear();
    upgradeAttemptedPaths_.clear();

    for (auto& kv : blurredSrvs_) {
        if (kv.second) {
            kv.second->Release();
        }
    }
    blurredSrvs_.clear();
    blurredFailedPaths_.clear();
    blurredPendingPaths_.clear();

    for (auto& kv : hdSrvs_) {
        if (kv.second) {
            kv.second->Release();
        }
    }
    hdSrvs_.clear();
    hdFailedPaths_.clear();
    hdPendingPaths_.clear();

    if (originalSrv_) {
        originalSrv_->Release();
        originalSrv_ = nullptr;
    }
    originalTargetAudioPath_.clear();
    originalLoadedAudioPath_.clear();
    originalPending_ = false;
    originalFailed_ = false;
}

void TextureCache::Invalidate(const std::string& utf8Path) {
    if (utf8Path.empty()) return;

    auto it = srvs_.find(utf8Path);
    if (it != srvs_.end()) {
        if (it->second) it->second->Release();
        srvs_.erase(it);
    }
    failedPaths_.erase(utf8Path);
    pendingPaths_.erase(utf8Path);
    upgradeAttemptedPaths_.erase(utf8Path);

    auto bit = blurredSrvs_.find(utf8Path);
    if (bit != blurredSrvs_.end()) {
        if (bit->second) bit->second->Release();
        blurredSrvs_.erase(bit);
    }
    blurredFailedPaths_.erase(utf8Path);
    blurredPendingPaths_.erase(utf8Path);

    auto hit = hdSrvs_.find(utf8Path);
    if (hit != hdSrvs_.end()) {
        if (hit->second) hit->second->Release();
        hdSrvs_.erase(hit);
    }
    hdFailedPaths_.erase(utf8Path);
    hdPendingPaths_.erase(utf8Path);

    if (originalTargetAudioPath_ == utf8Path || originalLoadedAudioPath_ == utf8Path) {
        if (originalSrv_) {
            originalSrv_->Release();
            originalSrv_ = nullptr;
        }
        originalLoadedAudioPath_.clear();
        originalPending_ = false;
        originalFailed_ = false;
    }
}

ID3D11ShaderResourceView* TextureCache::GetOrRequest(const std::string& utf8Path, const std::string& fallbackAudioPath) {
    if (!device_ || utf8Path.empty()) return nullptr;

    auto it = srvs_.find(utf8Path);
    if (it != srvs_.end()) {
        return it->second;
    }

    if (failedPaths_.find(utf8Path) != failedPaths_.end()) {
        return nullptr;
    }

    if (pendingPaths_.find(utf8Path) == pendingPaths_.end()) {
        pendingPaths_.insert(utf8Path);
        std::string audioForUpgrade;
        if (!fallbackAudioPath.empty() && upgradeAttemptedPaths_.insert(utf8Path).second) {
            audioForUpgrade = fallbackAudioPath;
        }
        {
            std::lock_guard<std::mutex> lock(reqMutex_);
            requests_.push({ utf8Path, std::move(audioForUpgrade), Variant::Normal });
        }
        reqCv_.notify_one();
    }

    return nullptr;
}

ID3D11ShaderResourceView* TextureCache::GetOrRequestHD(const std::string& utf8Path) {
    if (!device_ || utf8Path.empty()) return nullptr;

    auto it = hdSrvs_.find(utf8Path);
    if (it != hdSrvs_.end()) {
        return it->second;
    }

    if (hdFailedPaths_.find(utf8Path) != hdFailedPaths_.end()) {
        return nullptr;
    }

    if (hdPendingPaths_.find(utf8Path) == hdPendingPaths_.end()) {
        hdPendingPaths_.insert(utf8Path);
        {
            std::lock_guard<std::mutex> lock(reqMutex_);
            requests_.push({ utf8Path, {}, Variant::HD });
        }
        reqCv_.notify_one();
    }

    return nullptr;
}

ID3D11ShaderResourceView* TextureCache::GetOriginalCoverTexture(const std::string& audioFilePath) {
    if (!device_ || audioFilePath.empty()) return nullptr;

    if (originalTargetAudioPath_ != audioFilePath) {
        if (originalSrv_) {
            originalSrv_->Release();
            originalSrv_ = nullptr;
        }
        originalTargetAudioPath_ = audioFilePath;
        originalLoadedAudioPath_.clear();
        originalPending_ = false;
        originalFailed_ = false;
    }

    if (originalSrv_ && originalLoadedAudioPath_ == audioFilePath) {
        return originalSrv_;
    }
    if (originalFailed_) {
        return nullptr;
    }
    if (!originalPending_) {
        originalPending_ = true;
        {
            std::lock_guard<std::mutex> lock(reqMutex_);
            requests_.push({ audioFilePath, audioFilePath, Variant::Original });
        }
        reqCv_.notify_one();
    }
    return nullptr;
}

ID3D11ShaderResourceView* TextureCache::GetBlurredTexture(const std::string& utf8Path, const std::string& fallbackAudioPath) {
    if (!device_ || (utf8Path.empty() && fallbackAudioPath.empty())) return nullptr;
    const std::string cacheKey = utf8Path.empty() ? fallbackAudioPath : utf8Path;

    auto it = blurredSrvs_.find(cacheKey);
    if (it != blurredSrvs_.end()) {
        return it->second;
    }

    if (blurredFailedPaths_.find(cacheKey) != blurredFailedPaths_.end()) {
        return nullptr;
    }

    if (blurredPendingPaths_.find(cacheKey) == blurredPendingPaths_.end()) {
        blurredPendingPaths_.insert(cacheKey);
        {
            std::lock_guard<std::mutex> lock(reqMutex_);
            requests_.push({ cacheKey, fallbackAudioPath, Variant::Blurred });
        }
        reqCv_.notify_one();
    }

    return nullptr;
}

void TextureCache::PumpUploads(int maxPerFrame) {
    if (!device_ || maxPerFrame <= 0) return;

    int uploaded = 0;
    while (uploaded < maxPerFrame) {
        DecodedImage item;
        {
            std::lock_guard<std::mutex> lock(doneMutex_);
            if (decoded_.empty()) break;
            item = std::move(decoded_.front());
            decoded_.pop();
        }

        if (item.variant == Variant::Original) {
            if (item.path != originalTargetAudioPath_) {
                continue;
            }
            originalPending_ = false;
            if (!item.ok || item.width <= 0 || item.height <= 0 || item.rgba.empty()) {
                originalFailed_ = true;
                continue;
            }
            ID3D11ShaderResourceView* srv = CreateSrvFromRgba(item.rgba.data(), item.width, item.height);
            if (srv) {
                if (originalSrv_) originalSrv_->Release();
                originalSrv_ = srv;
                originalLoadedAudioPath_ = item.path;
                originalFailed_ = false;
                ++uploaded;
            } else {
                originalFailed_ = true;
            }
            continue;
        }

        auto& pendingSet = (item.variant == Variant::Blurred)
            ? blurredPendingPaths_
            : ((item.variant == Variant::HD) ? hdPendingPaths_ : pendingPaths_);
        auto& failedSet = (item.variant == Variant::Blurred)
            ? blurredFailedPaths_
            : ((item.variant == Variant::HD) ? hdFailedPaths_ : failedPaths_);
        auto& srvMap = (item.variant == Variant::Blurred)
            ? blurredSrvs_
            : ((item.variant == Variant::HD) ? hdSrvs_ : srvs_);

        pendingSet.erase(item.path);

        if (!item.ok || item.width <= 0 || item.height <= 0 || item.rgba.empty()) {
            failedSet.insert(item.path);
            continue;
        }

        ID3D11ShaderResourceView* srv = CreateSrvFromRgba(item.rgba.data(), item.width, item.height);
        if (srv) {
            auto existing = srvMap.find(item.path);
            if (existing != srvMap.end() && existing->second) {
                existing->second->Release();
            }
            srvMap[item.path] = srv;
            ++uploaded;
        } else {
            failedSet.insert(item.path);
        }
    }
}

void TextureCache::WorkerLoop() {
    while (true) {
        DecodeRequest req;
        {
            std::unique_lock<std::mutex> lock(reqMutex_);
            reqCv_.wait(lock, [this]() { return stop_.load() || !requests_.empty(); });
            if (stop_.load() && requests_.empty()) {
                return;
            }
            req = std::move(requests_.front());
            requests_.pop();
        }

        if (stop_.load()) return;

        DecodedImage result;
        result.path = req.path;
        result.variant = req.variant;

        if (req.variant == Variant::Original) {
            std::vector<unsigned char> coverBytes;
            const std::wstring audioWide = TextUtil::Utf8ToWide(req.path);
            if (!audioWide.empty() && ExtractOriginalCoverBytes(audioWide, coverBytes)) {
                int w = 0;
                int h = 0;
                int comp = 0;
                unsigned char* pixels = stbi_load_from_memory(
                    coverBytes.data(),
                    static_cast<int>(coverBytes.size()),
                    &w, &h, &comp, 4);
                if (pixels && w > 0 && h > 0 && w <= kMaxSourceDim && h <= kMaxSourceDim) {
                    ResizeRgbaBilinear(pixels, w, h, result.rgba, result.width, result.height, kMaxOriginalUploadDim);
                    result.ok = true;
                }
                if (pixels) stbi_image_free(pixels);
            }
            std::lock_guard<std::mutex> lock(doneMutex_);
            decoded_.push(std::move(result));
            continue;
        }

        std::vector<unsigned char> fileBytes;
        const std::wstring wpath = TextUtil::Utf8ToWide(req.path);
        bool decodedOk = false;

        if (ReadWholeFileWide(wpath, fileBytes)) {
            int w = 0;
            int h = 0;
            int comp = 0;
            unsigned char* pixels = stbi_load_from_memory(
                fileBytes.data(),
                static_cast<int>(fileBytes.size()),
                &w, &h, &comp, 4);

            if (pixels && w > 0 && h > 0 && w <= kMaxSourceDim && h <= kMaxSourceDim) {
                if (req.variant == Variant::Blurred) {
                    constexpr int kBlurDim = 200;
                    ResizeExactRgbaBilinear(pixels, w, h, result.rgba, kBlurDim, kBlurDim);
                    BoxBlur3PassesAndBoostSaturation(result.rgba, kBlurDim, kBlurDim, 1.18f, 3);
                    result.width = kBlurDim;
                    result.height = kBlurDim;
                    decodedOk = true;
                } else if (req.variant == Variant::HD) {
                    ResizeRgbaBilinear(pixels, w, h, result.rgba, result.width, result.height, kMaxCoverHdUploadDim);
                    decodedOk = true;
                } else {
                    // Auto-upgrade legacy cached thumbnails < 400 px from the original audio file
                    bool upgraded = false;
                    if (std::max(w, h) < kMaxCoverUploadDim && !req.fallbackAudioPath.empty()) {
                        std::vector<unsigned char> origBytes;
                        const std::wstring audioWide = TextUtil::Utf8ToWide(req.fallbackAudioPath);
                        if (!audioWide.empty() && ExtractOriginalCoverBytes(audioWide, origBytes)) {
                            int ow = 0;
                            int oh = 0;
                            int ocomp = 0;
                            unsigned char* origPixels = stbi_load_from_memory(
                                origBytes.data(),
                                static_cast<int>(origBytes.size()),
                                &ow, &oh, &ocomp, 4);
                            if (origPixels && ow > 0 && oh > 0 && ow <= kMaxSourceDim && oh <= kMaxSourceDim &&
                                std::max(ow, oh) > std::max(w, h)) {
                                ResizeRgbaBilinear(origPixels, ow, oh, result.rgba, result.width, result.height, kMaxCoverUploadDim);
                                SaveThumbnailJpeg(origBytes.data(), origBytes.size(), wpath, kMaxCoverUploadDim);
                                upgraded = true;
                                decodedOk = true;
                            }
                            if (origPixels) stbi_image_free(origPixels);
                        }
                    }
                    if (!upgraded) {
                        ResizeRgbaBilinear(pixels, w, h, result.rgba, result.width, result.height, kMaxCoverUploadDim);
                        decodedOk = true;
                    }
                }
            }
            if (pixels) {
                stbi_image_free(pixels);
            }
        }

        // If cached file was missing/corrupt on disk, try extracting directly from audio file
        if (!decodedOk && (req.variant == Variant::Normal || req.variant == Variant::Blurred) && !req.fallbackAudioPath.empty()) {
            std::vector<unsigned char> origBytes;
            const std::wstring audioWide = TextUtil::Utf8ToWide(req.fallbackAudioPath);
            if (!audioWide.empty() && ExtractOriginalCoverBytes(audioWide, origBytes)) {
                int ow = 0;
                int oh = 0;
                int ocomp = 0;
                unsigned char* origPixels = stbi_load_from_memory(
                    origBytes.data(),
                    static_cast<int>(origBytes.size()),
                    &ow, &oh, &ocomp, 4);
                if (origPixels && ow > 0 && oh > 0 && ow <= kMaxSourceDim && oh <= kMaxSourceDim) {
                    if (req.variant == Variant::Blurred) {
                        constexpr int kBlurDim = 200;
                        ResizeExactRgbaBilinear(origPixels, ow, oh, result.rgba, kBlurDim, kBlurDim);
                        BoxBlur3PassesAndBoostSaturation(result.rgba, kBlurDim, kBlurDim, 1.18f, 3);
                        result.width = kBlurDim;
                        result.height = kBlurDim;
                        decodedOk = true;
                    } else {
                        ResizeRgbaBilinear(origPixels, ow, oh, result.rgba, result.width, result.height, kMaxCoverUploadDim);
                        SaveThumbnailJpeg(origBytes.data(), origBytes.size(), wpath, kMaxCoverUploadDim);
                        decodedOk = true;
                    }
                }
                if (origPixels) stbi_image_free(origPixels);
            }
        }

        result.ok = decodedOk;
        std::lock_guard<std::mutex> lock(doneMutex_);
        decoded_.push(std::move(result));
    }
}

ID3D11ShaderResourceView* TextureCache::CreateSrvFromRgba(const unsigned char* rgba, int width, int height) {
    if (!device_ || !rgba || width <= 0 || height <= 0) return nullptr;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 0; // Full mipmap chain for razor-sharp covers under D3D11_FILTER_MIN_MAG_MIP_LINEAR
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

    ID3D11Texture2D* tex = nullptr;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &tex)) || !tex) {
        return nullptr;
    }

    ID3D11DeviceContext* ctx = nullptr;
    device_->GetImmediateContext(&ctx);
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
    const HRESULT hr = device_->CreateShaderResourceView(tex, &srvDesc, &srv);
    if (SUCCEEDED(hr) && srv) {
        ctx->GenerateMips(srv);
    }
    ctx->Release();
    tex->Release();
    if (FAILED(hr)) {
        return nullptr;
    }
    return srv;
}

bool TextureCache::SaveThumbnailJpeg(
    const unsigned char* data,
    size_t size,
    const std::wstring& outPath,
    int maxDim) {
    if (!data || size == 0 || outPath.empty() || size > kMaxCoverFileBytes) {
        return false;
    }

    int w = 0;
    int h = 0;
    int comp = 0;
    unsigned char* pixels = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0 || w > kMaxSourceDim || h > kMaxSourceDim) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }

    std::vector<unsigned char> resized;
    int dstW = 0;
    int dstH = 0;
    ResizeRgbaBilinear(pixels, w, h, resized, dstW, dstH, std::max(32, maxDim));
    stbi_image_free(pixels);

    // Composite alpha over dark card background (#1C2530) so transparent PNGs look clean in JPEG.
    std::vector<unsigned char> rgb(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 3);
    for (size_t i = 0; i < static_cast<size_t>(dstW) * static_cast<size_t>(dstH); ++i) {
        const unsigned char r = resized[i * 4 + 0];
        const unsigned char g = resized[i * 4 + 1];
        const unsigned char b = resized[i * 4 + 2];
        const float a = static_cast<float>(resized[i * 4 + 3]) / 255.0f;
        rgb[i * 3 + 0] = static_cast<unsigned char>(r * a + 28.0f * (1.0f - a));
        rgb[i * 3 + 1] = static_cast<unsigned char>(g * a + 37.0f * (1.0f - a));
        rgb[i * 3 + 2] = static_cast<unsigned char>(b * a + 48.0f * (1.0f - a));
    }

    FILE* f = _wfopen(outPath.c_str(), L"wb");
    if (!f) return false;

    const int ok = stbi_write_jpg_to_func(StbiWriteToFileCallback, f, dstW, dstH, 3, rgb.data(), kCoverJpegQuality);
    std::fclose(f);
    return ok != 0;
}

bool TextureCache::GetImageFileDimensions(const std::wstring& pathWide, int& outW, int& outH) {
    outW = 0;
    outH = 0;
    if (pathWide.empty()) return false;

    std::vector<unsigned char> bytes;
    if (!ReadWholeFileWide(pathWide, bytes) || bytes.empty()) {
        return false;
    }

    int comp = 0;
    if (stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &outW, &outH, &comp) != 0) {
        return outW > 0 && outH > 0;
    }
    return false;
}

bool TextureCache::ExtractOriginalCoverBytes(const std::wstring& audioPathWide, std::vector<unsigned char>& outBytes) {
    outBytes.clear();
    if (audioPathWide.empty()) return false;

    std::error_code ec;
    const fs::path p(audioPathWide);
    if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) {
        return false;
    }

    const std::string ext = ToLowerAsciiLocal(TextUtil::WideToUtf8(p.extension().wstring()));
    TagLib::FileName fn(audioPathWide.c_str());

    if (ext == ".mp3") {
        TagLib::MPEG::File file(fn, false);
        if (file.isValid()) {
            if (auto* id3v2 = file.ID3v2Tag()) {
                const auto& apic = id3v2->frameListMap()["APIC"];
                if (!apic.isEmpty()) {
                    // Prefer FrontCover if multiple pictures exist, otherwise first APIC frame
                    TagLib::ID3v2::AttachedPictureFrame* chosen = nullptr;
                    for (auto* frame : apic) {
                        auto* pic = dynamic_cast<TagLib::ID3v2::AttachedPictureFrame*>(frame);
                        if (!pic || pic->picture().isEmpty()) continue;
                        if (!chosen) chosen = pic;
                        if (pic->type() == TagLib::ID3v2::AttachedPictureFrame::FrontCover) {
                            chosen = pic;
                            break;
                        }
                    }
                    if (chosen) {
                        const auto bv = chosen->picture();
                        outBytes.assign(
                            reinterpret_cast<const unsigned char*>(bv.data()),
                            reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                        return !outBytes.empty();
                    }
                }
            }
        }
    } else if (ext == ".flac") {
        TagLib::FLAC::File file(fn, false);
        if (file.isValid()) {
            const auto pics = file.pictureList();
            if (!pics.isEmpty()) {
                TagLib::FLAC::Picture* chosen = nullptr;
                for (auto* pic : pics) {
                    if (!pic || pic->data().isEmpty()) continue;
                    if (!chosen) chosen = pic;
                    if (pic->type() == TagLib::FLAC::Picture::FrontCover) {
                        chosen = pic;
                        break;
                    }
                }
                if (chosen) {
                    const auto bv = chosen->data();
                    outBytes.assign(
                        reinterpret_cast<const unsigned char*>(bv.data()),
                        reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                    return !outBytes.empty();
                }
            }
        }
    } else if (ext == ".m4a" || ext == ".mp4" || ext == ".aac") {
        TagLib::MP4::File file(fn, false);
        if (file.isValid()) {
            if (auto* mp4Tag = file.tag()) {
                if (mp4Tag->contains("covr")) {
                    const auto covr = mp4Tag->item("covr").toCoverArtList();
                    if (!covr.isEmpty()) {
                        const auto bv = covr.front().data();
                        if (!bv.isEmpty()) {
                            outBytes.assign(
                                reinterpret_cast<const unsigned char*>(bv.data()),
                                reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                            return !outBytes.empty();
                        }
                    }
                }
            }
        }
    } else if (ext == ".ogg") {
        TagLib::Ogg::Vorbis::File file(fn, false);
        if (file.isValid()) {
            if (auto* xiph = file.tag()) {
                const auto pics = xiph->pictureList();
                if (!pics.isEmpty() && pics.front()) {
                    const auto bv = pics.front()->data();
                    if (!bv.isEmpty()) {
                        outBytes.assign(
                            reinterpret_cast<const unsigned char*>(bv.data()),
                            reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                        return !outBytes.empty();
                    }
                }
            }
        }
    } else if (ext == ".opus") {
        TagLib::Ogg::Opus::File file(fn, false);
        if (file.isValid()) {
            if (auto* xiph = file.tag()) {
                const auto pics = xiph->pictureList();
                if (!pics.isEmpty() && pics.front()) {
                    const auto bv = pics.front()->data();
                    if (!bv.isEmpty()) {
                        outBytes.assign(
                            reinterpret_cast<const unsigned char*>(bv.data()),
                            reinterpret_cast<const unsigned char*>(bv.data()) + bv.size());
                        return !outBytes.empty();
                    }
                }
            }
        }
    }

    // Strictly forbid borrowing folder images onto tracks that lack their own embedded cover art.
    return false;
}

