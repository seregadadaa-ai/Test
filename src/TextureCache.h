#pragma once

#include <d3d11.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class TextureCache {
public:
    TextureCache();
    ~TextureCache();

    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    void Init(ID3D11Device* device);
    void Shutdown();

    // Call ONLY from the DX11 render thread.
    // Returns cached 400x400 SRV immediately, or schedules an async background decode and returns nullptr.
    // If fallbackAudioPath is provided and an existing cached cover on disk is smaller than 400 px,
    // it is automatically regenerated at 400x400 (JPEG 90%) from the audio file's embedded/folder cover.
    ID3D11ShaderResourceView* GetOrRequest(const std::string& utf8Path, const std::string& fallbackAudioPath = {});

    // Returns cached 512x512 HD SRV immediately, or schedules async decode and returns nullptr.
    ID3D11ShaderResourceView* GetOrRequestHD(const std::string& utf8Path);

    // Returns cached original full-resolution cover texture (500–1500+ px) extracted directly
    // from audioFilePath's embedded tags (or folder cover). Keeps only the active track's HD texture in RAM/VRAM.
    ID3D11ShaderResourceView* GetOriginalCoverTexture(const std::string& audioFilePath);

    // Returns cached 160x160 multi-pass blurred SRV immediately, or schedules async decode+blur and returns nullptr.
    // If fallbackAudioPath is provided and cached thumbnail is missing on disk, extracts cover from audio file.
    ID3D11ShaderResourceView* GetBlurredTexture(const std::string& utf8Path, const std::string& fallbackAudioPath = {});

    // Releases normal, HD, original & blurred cached textures for utf8Path so the next request reloads fresh pixels.
    void Invalidate(const std::string& utf8Path);

    // Uploads up to maxPerFrame decoded RGBA textures to DX11. Call once per frame on render thread.
    void PumpUploads(int maxPerFrame = 6);

    ID3D11Device* GetDevice() const { return device_; }
    ID3D11SamplerState* GetLinearSampler() const { return linearSampler_; }

    void Clear();

    // Decodes an image from memory, downsamples proportionally to <= maxDim, and saves as JPEG quality 90% (Unicode path).
    static bool SaveThumbnailJpeg(
        const unsigned char* data,
        size_t size,
        const std::wstring& outPath,
        int maxDim = 400);

    // Fast header-only dimension probe for an image file on disk (Unicode path).
    static bool GetImageFileDimensions(const std::wstring& pathWide, int& outW, int& outH);

    // Extracts raw original cover image bytes directly from an audio file via TagLib
    // (MP3 APIC, FLAC Picture, MP4 covr, Ogg Vorbis/Opus Picture), or falls back to folder cover.
    static bool ExtractOriginalCoverBytes(const std::wstring& audioPathWide, std::vector<unsigned char>& outBytes);

private:
    enum class Variant {
        Normal,
        Blurred,
        HD,
        Original
    };

    struct DecodeRequest {
        std::string path;
        std::string fallbackAudioPath;
        Variant variant = Variant::Normal;
    };

    struct DecodedImage {
        std::string path;
        Variant variant = Variant::Normal;
        int width = 0;
        int height = 0;
        std::vector<unsigned char> rgba;
        bool ok = false;
    };

    void WorkerLoop();
    ID3D11ShaderResourceView* CreateSrvFromRgba(const unsigned char* rgba, int width, int height);

    ID3D11Device* device_ = nullptr;
    ID3D11SamplerState* linearSampler_ = nullptr;

    // Render-thread owned GPU resources
    std::unordered_map<std::string, ID3D11ShaderResourceView*> srvs_;
    std::unordered_set<std::string> failedPaths_;
    std::unordered_set<std::string> pendingPaths_;
    std::unordered_set<std::string> upgradeAttemptedPaths_;

    std::unordered_map<std::string, ID3D11ShaderResourceView*> blurredSrvs_;
    std::unordered_set<std::string> blurredFailedPaths_;
    std::unordered_set<std::string> blurredPendingPaths_;

    std::unordered_map<std::string, ID3D11ShaderResourceView*> hdSrvs_;
    std::unordered_set<std::string> hdFailedPaths_;
    std::unordered_set<std::string> hdPendingPaths_;

    // Single active original full-resolution cover texture (for mini-player)
    std::string originalTargetAudioPath_;
    std::string originalLoadedAudioPath_;
    ID3D11ShaderResourceView* originalSrv_ = nullptr;
    bool originalPending_ = false;
    bool originalFailed_ = false;

    // Background worker sync
    std::mutex reqMutex_;
    std::condition_variable reqCv_;
    std::queue<DecodeRequest> requests_;
    std::atomic<bool> stop_{ false };
    std::vector<std::thread> workers_;

    // Decoded results waiting for DX11 upload
    std::mutex doneMutex_;
    std::queue<DecodedImage> decoded_;
};

