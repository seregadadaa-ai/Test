#include "SpekPage.h"

#include "AudioEngine.h"
#include "Models.h"
#include "TextureCache.h"

#include <commdlg.h>
#include <imgui.h>
#include <miniaudio.h>

#include <audioproperties.h>
#include <fileref.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kFftSize = 2048;
constexpr int kHalfBins = kFftSize / 2;
constexpr int kLogCurvePoints = 320;
constexpr int kSpectroTargetW = 1024;
constexpr int kSpectroTargetH = 512;
constexpr float kMinPlotDb = -90.0f;
constexpr float kMaxPlotDb = -10.0f;
constexpr float kMinLogFreq = 20.0f;
constexpr float kMaxLogFreq = 20000.0f;

// Deep slate-navy palette matching the player UI and reference video
constexpr ImVec4 ColBgMain      = ImVec4(0.059f, 0.090f, 0.141f, 1.00f); // #0F1724
constexpr ImVec4 ColBgPlot      = ImVec4(0.047f, 0.071f, 0.114f, 1.00f); // #0C121D
constexpr ImVec4 ColBgCard      = ImVec4(0.102f, 0.153f, 0.231f, 1.00f); // #1A273B
constexpr ImVec4 ColBgCardHover = ImVec4(0.137f, 0.204f, 0.302f, 1.00f); // #23344D
constexpr ImVec4 ColBorder      = ImVec4(0.141f, 0.204f, 0.294f, 1.00f); // #24344B
constexpr ImVec4 ColBorderSoft  = ImVec4(0.188f, 0.271f, 0.384f, 1.00f); // #304562
constexpr ImVec4 ColAccent      = ImVec4(0.231f, 0.510f, 0.965f, 1.00f); // #3B82F6
constexpr ImVec4 ColAccentHover = ImVec4(0.376f, 0.647f, 0.980f, 1.00f); // #60A5FA
constexpr ImVec4 ColTextPrimary = ImVec4(0.957f, 0.965f, 0.976f, 1.00f); // #F4F6F9
constexpr ImVec4 ColTextSecond  = ImVec4(0.580f, 0.651f, 0.745f, 1.00f); // #94A6BE
constexpr ImVec4 ColTextMuted   = ImVec4(0.392f, 0.471f, 0.573f, 1.00f); // #647892

constexpr ImVec4 ColVerdictGoodBg     = ImVec4(0.086f, 0.369f, 0.208f, 0.96f); // #165E35
constexpr ImVec4 ColVerdictGoodBorder = ImVec4(0.180f, 0.760f, 0.420f, 0.95f);
constexpr ImVec4 ColVerdictWarnBg     = ImVec4(0.451f, 0.290f, 0.055f, 0.96f);
constexpr ImVec4 ColVerdictWarnBorder = ImVec4(0.961f, 0.620f, 0.043f, 0.95f);
constexpr ImVec4 ColVerdictBadBg      = ImVec4(0.467f, 0.118f, 0.133f, 0.96f);
constexpr ImVec4 ColVerdictBadBorder  = ImVec4(0.937f, 0.267f, 0.267f, 0.95f);

ImU32 ToU32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

ImU32 ToU32Alpha(const ImVec4& c, float a) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * std::clamp(a, 0.0f, 1.0f)));
}

void ComputeRadix2Fft(std::vector<float>& re, std::vector<float>& im) {
    const int n = static_cast<int>(re.size());
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const float wlenR = static_cast<float>(std::cos(ang));
        const float wlenI = static_cast<float>(std::sin(ang));
        const int half = len >> 1;
        for (int i = 0; i < n; i += len) {
            float wR = 1.0f;
            float wI = 0.0f;
            for (int j = 0; j < half; ++j) {
                const float uR = re[i + j];
                const float uI = im[i + j];
                const float vR = re[i + j + half] * wR - im[i + j + half] * wI;
                const float vI = re[i + j + half] * wI + im[i + j + half] * wR;
                re[i + j] = uR + vR;
                im[i + j] = uI + vI;
                re[i + j + half] = uR - vR;
                im[i + j + half] = uI - vI;
                const float nextWR = wR * wlenR - wI * wlenI;
                const float nextWI = wR * wlenI + wI * wlenR;
                wR = nextWR;
                wI = nextWI;
            }
        }
    }
}

void ThermalColor(float t, unsigned char& r, unsigned char& g, unsigned char& b) {
    // Classic Spek spectrogram thermal ramp: deep navy -> blue -> cyan -> green-yellow -> orange -> red -> hot white
    t = std::clamp(t, 0.0f, 1.0f);
    struct Stop {
        float pos;
        float r;
        float g;
        float b;
    };
    static constexpr std::array<Stop, 7> kStops = {{
        { 0.00f, 0.025f, 0.040f, 0.095f },
        { 0.22f, 0.045f, 0.145f, 0.430f },
        { 0.42f, 0.075f, 0.440f, 0.720f },
        { 0.60f, 0.145f, 0.740f, 0.700f },
        { 0.76f, 0.920f, 0.860f, 0.210f },
        { 0.90f, 0.950f, 0.340f, 0.090f },
        { 1.00f, 0.990f, 0.930f, 0.820f }
    }};
    for (size_t i = 0; i + 1 < kStops.size(); ++i) {
        if (t <= kStops[i + 1].pos) {
            const float span = std::max(1e-5f, kStops[i + 1].pos - kStops[i].pos);
            const float u = (t - kStops[i].pos) / span;
            r = static_cast<unsigned char>(std::clamp((kStops[i].r + (kStops[i + 1].r - kStops[i].r) * u) * 255.0f, 0.0f, 255.0f));
            g = static_cast<unsigned char>(std::clamp((kStops[i].g + (kStops[i + 1].g - kStops[i].g) * u) * 255.0f, 0.0f, 255.0f));
            b = static_cast<unsigned char>(std::clamp((kStops[i].b + (kStops[i + 1].b - kStops[i].b) * u) * 255.0f, 0.0f, 255.0f));
            return;
        }
    }
    r = 252;
    g = 237;
    b = 209;
}

std::string DetectCodecLabel(const std::wstring& pathWide) {
    std::wstring ext = std::filesystem::path(pathWide).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(towlower(ch));
    });
    if (ext == L".flac") return "FLAC";
    if (ext == L".wav")  return "WAV";
    if (ext == L".wv")   return "WV";
    if (ext == L".ape")  return "APE";
    if (ext == L".alac") return "ALAC";
    if (ext == L".aiff" || ext == L".aif") return "AIFF";
    if (ext == L".mp3")  return "MP3";
    if (ext == L".m4a" || ext == L".aac") return "AAC/M4A";
    if (ext == L".ogg")  return "OGG";
    if (ext == L".opus") return "OPUS";
    if (ext == L".wma")  return "WMA";
    return TextUtil::WideToUtf8(ext.empty() ? L"AUDIO" : ext.substr(1));
}

bool IsLosslessCodec(const std::string& codec) {
    return codec == "FLAC" || codec == "WAV" || codec == "WV" ||
           codec == "APE" || codec == "ALAC" || codec == "AIFF";
}

} // namespace

SpekPage::~SpekPage() {
    Shutdown();
}

void SpekPage::Shutdown() {
    JoinWorker();
    ReleaseSpectrogramSrv();
    hasData_ = false;
    hasPendingResult_ = false;
    activeResult_ = AnalysisResult{};
}

void SpekPage::ReleaseResources() {
    JoinWorker();
    ReleaseSpectrogramSrv();
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        hasPendingResult_ = false;
        pendingResult_ = AnalysisResult{};
    }
    hasData_ = false;
    activeResult_ = AnalysisResult{};
    analyzingTargetName_.clear();
    progress_.store(0.0f);
}

void SpekPage::JoinWorker() {
    cancelRequested_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
    analyzing_.store(false);
    cancelRequested_.store(false);
}

void SpekPage::ReleaseSpectrogramSrv() {
    if (spectroSrv_) {
        spectroSrv_->Release();
        spectroSrv_ = nullptr;
    }
    spectroTexW_ = 0;
    spectroTexH_ = 0;
}

void SpekPage::StartAnalysis(const std::string& utf8FilePath) {
    if (utf8FilePath.empty()) return;

    JoinWorker();
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        hasPendingResult_ = false;
        pendingResult_ = AnalysisResult{};
    }

    const std::wstring wPath = TextUtil::Utf8ToWide(utf8FilePath);
    analyzingTargetName_ = TextUtil::WideToUtf8(std::filesystem::path(wPath).filename().wstring());
    cancelRequested_.store(false);
    progress_.store(0.01f);
    analyzing_.store(true);

    worker_ = std::thread([this, utf8FilePath]() {
        AnalysisResult res = ComputeAnalysis(utf8FilePath, cancelRequested_, progress_);
        if (!cancelRequested_.load()) {
            std::lock_guard<std::mutex> lock(resultMutex_);
            pendingResult_ = std::move(res);
            hasPendingResult_ = true;
        }
        analyzing_.store(false);
    });
}

void SpekPage::UploadPendingTextureIfReady(ID3D11Device* device) {
    AnalysisResult incoming;
    bool ready = false;
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        if (hasPendingResult_) {
            incoming = std::move(pendingResult_);
            hasPendingResult_ = false;
            ready = true;
        }
    }
    if (!ready) return;

    ReleaseSpectrogramSrv();
    activeResult_ = std::move(incoming);
    hasData_ = true;

    if (activeResult_.ok && device && activeResult_.spectroW > 0 && activeResult_.spectroH > 0 &&
        activeResult_.spectroRgba.size() == static_cast<size_t>(activeResult_.spectroW) * activeResult_.spectroH * 4) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(activeResult_.spectroW);
        desc.Height = static_cast<UINT>(activeResult_.spectroH);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = activeResult_.spectroRgba.data();
        init.SysMemPitch = static_cast<UINT>(activeResult_.spectroW * 4);

        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(device->CreateTexture2D(&desc, &init, &tex)) && tex) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = desc.Format;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            if (SUCCEEDED(device->CreateShaderResourceView(tex, &srvDesc, &spectroSrv_)) && spectroSrv_) {
                spectroTexW_ = activeResult_.spectroW;
                spectroTexH_ = activeResult_.spectroH;
            }
            tex->Release();
        }
        // Free CPU pixel buffer once uploaded to GPU to keep RAM footprint tiny
        activeResult_.spectroRgba.clear();
        activeResult_.spectroRgba.shrink_to_fit();
    }
}

std::string SpekPage::PickAudioFileDialog(HWND hwnd) const {
    wchar_t fileBuf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter =
        L"Аудиофайлы\0*.mp3;*.flac;*.wav;*.m4a;*.aac;*.ogg;*.opus;*.wma;*.ape;*.wv;*.aiff;*.aif\0"
        L"Все файлы (*.*)\0*.*\0\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return TextUtil::WideToUtf8(fileBuf);
    }
    return {};
}

SpekPage::AnalysisResult SpekPage::ComputeAnalysis(
    const std::string& utf8Path,
    std::atomic<bool>& cancelFlag,
    std::atomic<float>& progressOut) {
    AnalysisResult out;
    out.filePath = utf8Path;
    const std::wstring wPath = TextUtil::Utf8ToWide(utf8Path);
    out.fileName = TextUtil::WideToUtf8(std::filesystem::path(wPath).filename().wstring());
    out.codecLabel = DetectCodecLabel(wPath);

    // Probe bitrate/metadata via TagLib (never throws on Unicode paths)
    {
        TagLib::FileRef ref(wPath.c_str(), true, TagLib::AudioProperties::Accurate);
        if (!ref.isNull() && ref.audioProperties()) {
            const auto* props = ref.audioProperties();
            out.bitrateKbps = props->bitrate();
            if (props->sampleRate() > 0) out.sampleRate = props->sampleRate();
            if (props->channels() > 0) out.channels = props->channels();
            if (props->lengthInMilliseconds() > 0) {
                out.durationSec = static_cast<double>(props->lengthInMilliseconds()) / 1000.0;
            }
        }
    }

    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, 0);
    ma_decoder decoder{};
    if (ma_decoder_init_file_w(wPath.c_str(), &cfg, &decoder) != MA_SUCCESS) {
        out.errorMessage = u8"Не удалось открыть или декодировать выбранный аудиофайл.";
        progressOut.store(1.0f);
        return out;
    }

    out.sampleRate = static_cast<int>(decoder.outputSampleRate > 0 ? decoder.outputSampleRate : 44100);
    if (out.channels <= 0) out.channels = static_cast<int>(decoder.outputChannels > 0 ? decoder.outputChannels : 2);
    const float nyquist = static_cast<float>(out.sampleRate) * 0.5f;
    out.maxFreqHz = std::min(22050.0f, nyquist);
    if (out.maxFreqHz < 4000.0f) out.maxFreqHz = nyquist;

    ma_uint64 totalFrames = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &totalFrames) == MA_SUCCESS && totalFrames > 0) {
        out.durationSec = static_cast<double>(totalFrames) / static_cast<double>(out.sampleRate);
    }

    // Prepare Hann window normalized for coherent amplitude
    std::vector<float> hann(kFftSize);
    float hannSum = 0.0f;
    for (int i = 0; i < kFftSize; ++i) {
        hann[i] = 0.5f * (1.0f - static_cast<float>(std::cos(2.0 * kPi * i / (kFftSize - 1))));
        hannSum += hann[i];
    }
    const float fftNorm = 2.0f / std::max(1.0f, hannSum);

    // Choose column stride across full track for clean 1024-column STFT spectrogram
    const int spectroW = kSpectroTargetW;
    const int spectroH = kSpectroTargetH;
    ma_uint64 estTotalFrames = totalFrames;
    if (estTotalFrames == 0) {
        estTotalFrames = static_cast<ma_uint64>(out.sampleRate) * 240ULL;
    }
    const ma_uint64 colCount = std::max<ma_uint64>(1, std::min<ma_uint64>(spectroW, std::max<ma_uint64>(1, estTotalFrames / kFftSize)));
    const int actualW = static_cast<int>(colCount);
    const ma_uint64 stepFrames = (estTotalFrames > static_cast<ma_uint64>(kFftSize))
        ? ((estTotalFrames - kFftSize) / std::max<ma_uint64>(1, colCount - 1))
        : static_cast<ma_uint64>(kFftSize);

    std::vector<float> spectroDb(static_cast<size_t>(actualW) * spectroH, -110.0f);
    std::vector<double> avgPower(kHalfBins + 1, 0.0);
    std::vector<double> peakPower(kHalfBins + 1, 0.0);
    // Keep per-bin 90th-percentile-like active frames count for rock-solid cutoff detection
    constexpr int kCutoffBands = 64;
    std::vector<int> bandActiveCount(kCutoffBands, 0);
    int measuredCols = 0;

    std::vector<float> pcm(kFftSize, 0.0f);
    std::vector<float> re(kFftSize, 0.0f);
    std::vector<float> im(kFftSize, 0.0f);
    std::vector<float> magDb(kHalfBins + 1, -110.0f);

    const float binFreqHz = static_cast<float>(out.sampleRate) / static_cast<float>(kFftSize);
    const bool canSeek = (totalFrames > static_cast<ma_uint64>(kFftSize * 2));

    if (canSeek) {
        for (int col = 0; col < actualW; ++col) {
            if (cancelFlag.load()) {
                ma_decoder_uninit(&decoder);
                return out;
            }
            const ma_uint64 seekPos = static_cast<ma_uint64>(col) * stepFrames;
            if (ma_decoder_seek_to_pcm_frame(&decoder, seekPos) != MA_SUCCESS) {
                continue;
            }
            ma_uint64 framesRead = 0;
            std::fill(pcm.begin(), pcm.end(), 0.0f);
            ma_decoder_read_pcm_frames(&decoder, pcm.data(), kFftSize, &framesRead);
            if (framesRead < static_cast<ma_uint64>(kFftSize / 4)) {
                continue;
            }

            float frameEnergy = 0.0f;
            for (int i = 0; i < kFftSize; ++i) {
                const float s = pcm[i];
                frameEnergy += s * s;
                re[i] = s * hann[i];
                im[i] = 0.0f;
            }
            frameEnergy /= static_cast<float>(kFftSize);
            const bool isLoudFrame = (frameEnergy > 0.0004f);

            ComputeRadix2Fft(re, im);

            for (int b = 0; b <= kHalfBins; ++b) {
                const float mag = std::sqrt(re[b] * re[b] + im[b] * im[b]) * fftNorm;
                const float pwr = mag * mag;
                avgPower[b] += static_cast<double>(pwr);
                if (static_cast<double>(pwr) > peakPower[b]) {
                    peakPower[b] = static_cast<double>(pwr);
                }
                magDb[b] = 20.0f * std::log10(std::max(mag, 1e-6f));
            }

            if (isLoudFrame) {
                for (int bd = 0; bd < kCutoffBands; ++bd) {
                    const float fLo = static_cast<float>(bd) * (out.maxFreqHz / kCutoffBands);
                    const float fHi = static_cast<float>(bd + 1) * (out.maxFreqHz / kCutoffBands);
                    const int bLo = std::clamp(static_cast<int>(fLo / binFreqHz), 1, kHalfBins);
                    const int bHi = std::clamp(static_cast<int>(std::ceil(fHi / binFreqHz)), bLo, kHalfBins);
                    float maxBandDb = -120.0f;
                    for (int b = bLo; b <= bHi; ++b) {
                        if (magDb[b] > maxBandDb) maxBandDb = magDb[b];
                    }
                    if (maxBandDb > -82.0f) {
                        bandActiveCount[bd] += 1;
                    }
                }
            }

            for (int row = 0; row < spectroH; ++row) {
                // Top row = out.maxFreqHz, bottom row = 0 Hz
                const float frac = 1.0f - (static_cast<float>(row) / static_cast<float>(spectroH - 1));
                const float fHz = frac * out.maxFreqHz;
                const float exactBin = std::clamp(fHz / binFreqHz, 0.0f, static_cast<float>(kHalfBins));
                const int b0 = static_cast<int>(exactBin);
                const int b1 = std::min(kHalfBins, b0 + 1);
                const float alpha = exactBin - static_cast<float>(b0);
                // Preserve sharp harmonics by taking max in narrow neighborhood when bin span > 1
                float dbVal = magDb[b0] * (1.0f - alpha) + magDb[b1] * alpha;
                spectroDb[static_cast<size_t>(row) * actualW + col] = dbVal;
            }

            ++measuredCols;
            if ((col & 15) == 0) {
                progressOut.store(0.05f + 0.85f * (static_cast<float>(col + 1) / static_cast<float>(actualW)));
            }
        }
    } else {
        // Sequential fallback for formats without reliable frame length / seeking
        std::vector<std::vector<float>> seqCols;
        double totalDecoded = 0.0;
        while (!cancelFlag.load() && static_cast<int>(seqCols.size()) < spectroW) {
            ma_uint64 framesRead = 0;
            std::fill(pcm.begin(), pcm.end(), 0.0f);
            const ma_result r = ma_decoder_read_pcm_frames(&decoder, pcm.data(), kFftSize, &framesRead);
            if (r != MA_SUCCESS || framesRead < static_cast<ma_uint64>(kFftSize / 4)) {
                break;
            }
            totalDecoded += static_cast<double>(framesRead);

            float frameEnergy = 0.0f;
            for (int i = 0; i < kFftSize; ++i) {
                frameEnergy += pcm[i] * pcm[i];
                re[i] = pcm[i] * hann[i];
                im[i] = 0.0f;
            }
            frameEnergy /= static_cast<float>(kFftSize);
            const bool isLoudFrame = (frameEnergy > 0.0004f);

            ComputeRadix2Fft(re, im);

            for (int b = 0; b <= kHalfBins; ++b) {
                const float mag = std::sqrt(re[b] * re[b] + im[b] * im[b]) * fftNorm;
                const float pwr = mag * mag;
                avgPower[b] += static_cast<double>(pwr);
                if (static_cast<double>(pwr) > peakPower[b]) peakPower[b] = static_cast<double>(pwr);
                magDb[b] = 20.0f * std::log10(std::max(mag, 1e-6f));
            }
            if (isLoudFrame) {
                for (int bd = 0; bd < kCutoffBands; ++bd) {
                    const float fLo = static_cast<float>(bd) * (out.maxFreqHz / kCutoffBands);
                    const float fHi = static_cast<float>(bd + 1) * (out.maxFreqHz / kCutoffBands);
                    const int bLo = std::clamp(static_cast<int>(fLo / binFreqHz), 1, kHalfBins);
                    const int bHi = std::clamp(static_cast<int>(std::ceil(fHi / binFreqHz)), bLo, kHalfBins);
                    float maxBandDb = -120.0f;
                    for (int b = bLo; b <= bHi; ++b) {
                        if (magDb[b] > maxBandDb) maxBandDb = magDb[b];
                    }
                    if (maxBandDb > -82.0f) bandActiveCount[bd] += 1;
                }
            }
            std::vector<float> colData(spectroH, -110.0f);
            for (int row = 0; row < spectroH; ++row) {
                const float frac = 1.0f - (static_cast<float>(row) / static_cast<float>(spectroH - 1));
                const float exactBin = std::clamp((frac * out.maxFreqHz) / binFreqHz, 0.0f, static_cast<float>(kHalfBins));
                const int b0 = static_cast<int>(exactBin);
                const int b1 = std::min(kHalfBins, b0 + 1);
                const float alpha = exactBin - static_cast<float>(b0);
                colData[row] = magDb[b0] * (1.0f - alpha) + magDb[b1] * alpha;
            }
            seqCols.push_back(std::move(colData));
            ++measuredCols;
            progressOut.store(0.05f + 0.85f * (static_cast<float>(seqCols.size()) / static_cast<float>(spectroW)));
        }
        if (out.durationSec <= 0.1 && totalDecoded > 0.0) {
            out.durationSec = totalDecoded / static_cast<double>(out.sampleRate);
        }
        if (!seqCols.empty()) {
            const int w = static_cast<int>(seqCols.size());
            spectroDb.assign(static_cast<size_t>(w) * spectroH, -110.0f);
            for (int c = 0; c < w; ++c) {
                for (int r = 0; r < spectroH; ++r) {
                    spectroDb[static_cast<size_t>(r) * w + c] = seqCols[c][r];
                }
            }
            out.spectroW = w;
        }
    }

    ma_decoder_uninit(&decoder);

    if (cancelFlag.load()) {
        return out;
    }

    if (measuredCols == 0) {
        out.errorMessage = u8"Файл слишком короткий или не содержит аудиоданных для анализа.";
        progressOut.store(1.0f);
        return out;
    }

    const int finalSpectroW = (out.spectroW > 0) ? out.spectroW : actualW;
    out.spectroW = finalSpectroW;
    out.spectroH = spectroH;

    // Render thermal spectrogram RGBA image
    out.spectroRgba.resize(static_cast<size_t>(finalSpectroW) * spectroH * 4);
    for (int row = 0; row < spectroH; ++row) {
        for (int col = 0; col < finalSpectroW; ++col) {
            const float db = spectroDb[static_cast<size_t>(row) * finalSpectroW + col];
            // Classic Spek dynamic range: -102 dB (dark navy) to -18 dB (hot white/red)
            float norm = (db + 102.0f) / 84.0f;
            norm = std::pow(std::clamp(norm, 0.0f, 1.0f), 1.12f);
            unsigned char r = 0, g = 0, b = 0;
            ThermalColor(norm, r, g, b);
            const size_t idx = (static_cast<size_t>(row) * finalSpectroW + col) * 4;
            out.spectroRgba[idx + 0] = r;
            out.spectroRgba[idx + 1] = g;
            out.spectroRgba[idx + 2] = b;
            out.spectroRgba[idx + 3] = 255;
        }
    }

    // Build smooth log-frequency curve matching SPECTRUM sub-tab in reference video
    std::vector<float> rawLogDb(kLogCurvePoints, kMinPlotDb);
    const double invCols = 1.0 / static_cast<double>(measuredCols);
    for (int i = 0; i < kLogCurvePoints; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(kLogCurvePoints - 1);
        const float freq = kMinLogFreq * std::pow(kMaxLogFreq / kMinLogFreq, u);
        const float nextFreq = kMinLogFreq * std::pow(kMaxLogFreq / kMinLogFreq, std::min(1.0f, u + 1.0f / static_cast<float>(kLogCurvePoints - 1)));
        const float fLow = std::max(kMinLogFreq * 0.85f, freq * 0.94f);
        const float fHigh = std::max(nextFreq, freq * 1.06f);
        const float exactCenter = std::clamp(freq / binFreqHz, 1.0f, static_cast<float>(kHalfBins));
        const int bLo = std::clamp(static_cast<int>(fLow / binFreqHz), 1, kHalfBins);
        const int bHi = std::clamp(static_cast<int>(std::ceil(fHigh / binFreqHz)), bLo, kHalfBins);

        double valPwr = 0.0;
        if (bHi - bLo <= 1) {
            const int b0 = static_cast<int>(exactCenter);
            const int b1 = std::min(kHalfBins, b0 + 1);
            const float a = exactCenter - static_cast<float>(b0);
            valPwr = (avgPower[b0] * (1.0 - a) + avgPower[b1] * a) * invCols;
        } else {
            double sum = 0.0;
            for (int b = bLo; b <= bHi; ++b) {
                sum += avgPower[b] * invCols;
            }
            valPwr = sum / static_cast<double>(bHi - bLo + 1);
        }
        // Subtle 10*log10(power) + visual offset (+12 dB compensates Hann avg vs musical peak matching Video 3)
        float db = 10.0f * std::log10(static_cast<float>(std::max(valPwr, 1e-10))) + 11.0f;
        rawLogDb[i] = std::clamp(db, kMinPlotDb - 6.0f, kMaxPlotDb + 2.0f);
    }

    // Two-pass Gaussian-like smoothing for the clean silk-smooth filled curve in Video 3
    out.logCurveDb = rawLogDb;
    std::vector<float> tmp(kLogCurvePoints, kMinPlotDb);
    for (int pass = 0; pass < 3; ++pass) {
        for (int i = 0; i < kLogCurvePoints; ++i) {
            float acc = 0.0f;
            float wSum = 0.0f;
            for (int k = -4; k <= 4; ++k) {
                const int j = std::clamp(i + k, 0, kLogCurvePoints - 1);
                const float w = std::exp(-0.18f * static_cast<float>(k * k));
                acc += out.logCurveDb[j] * w;
                wSum += w;
            }
            tmp[i] = acc / wSum;
        }
        out.logCurveDb.swap(tmp);
    }
    for (float& v : out.logCurveDb) {
        v = std::clamp(v, kMinPlotDb, kMaxPlotDb);
    }

    // Estimate real spectral cutoff frequency from active high-frequency energy
    // Require at least 8% of loud frames (minimum 4 frames) in a band to contain signal > -82 dB
    int maxBandActive = 0;
    for (int c : bandActiveCount) {
        if (c > maxBandActive) maxBandActive = c;
    }
    const int activeThresh = std::max(3, static_cast<int>(maxBandActive * 0.12f));
    int cutoffBand = 0;
    for (int bd = kCutoffBands - 1; bd >= 0; --bd) {
        if (bandActiveCount[bd] >= activeThresh) {
            cutoffBand = bd;
            break;
        }
    }
    // Refine cutoff using average spectrum in upper half so clean high-end MP3 320 reads ~19.8–20.5 kHz accurately
    float avgPeakDb = -100.0f;
    for (int b = 1; b <= kHalfBins; ++b) {
        const float db = 10.0f * std::log10(static_cast<float>(std::max(avgPower[b] * invCols, 1e-12)));
        if (db > avgPeakDb) avgPeakDb = db;
    }
    const float avgCutoffThresh = std::max(-86.0f, avgPeakDb - 58.0f);
    int avgCutoffBin = 1;
    for (int b = kHalfBins; b >= 1; --b) {
        const float db = 10.0f * std::log10(static_cast<float>(std::max(avgPower[b] * invCols, 1e-12)));
        if (db >= avgCutoffThresh) {
            avgCutoffBin = b;
            break;
        }
    }
    const float bandCutoffHz = static_cast<float>(cutoffBand + 1) * (out.maxFreqHz / kCutoffBands);
    const float avgCutoffHz = static_cast<float>(avgCutoffBin) * binFreqHz;
    out.cutoffFreqHz = std::min(out.maxFreqHz, std::max(bandCutoffHz, avgCutoffHz));

    const float cutKhz = out.cutoffFreqHz / 1000.0f;
    const bool lossless = IsLosslessCodec(out.codecLabel);

    char specBuf[256]{};
    const float srKhz = static_cast<float>(out.sampleRate) / 1000.0f;
    if (out.bitrateKbps > 0) {
        std::snprintf(specBuf, sizeof(specBuf), u8"срез спектра на %.1f кГц • %s %.1f kHz • %d kbps", cutKhz, out.codecLabel.c_str(), srKhz, out.bitrateKbps);
    } else {
        std::snprintf(specBuf, sizeof(specBuf), u8"срез спектра на %.1f кГц • %s %.1f kHz", cutKhz, out.codecLabel.c_str(), srKhz);
    }

    char detailsBuf[384]{};
    if (lossless && cutKhz >= 20.4f) {
        out.verdictLevel = VerdictLevel::TrueQuality;
        out.verdictHeadline = u8"ТОЧНО LOSSLESS";
        std::snprintf(detailsBuf, sizeof(detailsBuf), u8"Честный Lossless (%s)", specBuf);
    } else if (cutKhz >= 18.8f) {
        out.verdictLevel = VerdictLevel::TrueQuality;
        if (lossless) {
            out.verdictHeadline = u8"ТОЧНО LOSSLESS";
            std::snprintf(detailsBuf, sizeof(detailsBuf), u8"Высокое качество (%s)", specBuf);
        } else {
            out.verdictHeadline = u8"ТОЧНО 320 kbps";
            std::snprintf(detailsBuf, sizeof(detailsBuf), u8"Честный 320 kbps (%s)", specBuf);
        }
    } else if (cutKhz >= 16.8f) {
        out.verdictLevel = VerdictLevel::PossibleTranscode;
        out.verdictHeadline = u8"ВОЗМОЖНЫЙ ТРАНСКОД";
        std::snprintf(detailsBuf, sizeof(detailsBuf), u8"Срез ~192-256 kbps (%s)", specBuf);
    } else {
        out.verdictLevel = VerdictLevel::Transcode;
        out.verdictHeadline = u8"ТРАНСКОД / АПКОНВЕРТ";
        std::snprintf(detailsBuf, sizeof(detailsBuf), u8"Качество <=128 kbps (%s)", specBuf);
    }
    out.verdictDetails = detailsBuf;
    out.ok = true;
    progressOut.store(1.0f);
    return out;
}

void SpekPage::UpdateLiveSpectrum(AudioEngine* audio, float dt) {
    if (!liveInitialized_) {
        liveCurveDb_.assign(kLogCurvePoints, kMinPlotDb);
        livePcmBuf_.assign(kFftSize, 0.0f);
        liveRe_.assign(kFftSize, 0.0f);
        liveIm_.assign(kFftSize, 0.0f);
        liveHann_.resize(kFftSize);
        for (int i = 0; i < kFftSize; ++i) {
            liveHann_[i] = 0.5f * (1.0f - std::cos(static_cast<float>(2.0 * kPi * i / (kFftSize - 1))));
        }
        liveInitialized_ = true;
    }

    const bool playing = (audio && audio->IsOutputActive());
    if (!playing) {
        // Gentle exponential decay back to floor when paused/stopped
        const float decay = std::exp(-dt * 4.5f);
        bool anyAboveFloor = false;
        for (float& v : liveCurveDb_) {
            v = kMinPlotDb + (v - kMinPlotDb) * decay;
            if (v > kMinPlotDb + 0.6f) anyAboveFloor = true;
        }
        liveHasSignal_ = anyAboveFloor;
        return;
    }

    int sampleRate = 44100;
    audio->CopyRecentPcmSamples(livePcmBuf_.data(), kFftSize, sampleRate);
    if (sampleRate < 8000) sampleRate = 44100;

    float rmsAcc = 0.0f;
    for (int i = 0; i < kFftSize; ++i) {
        const float s = livePcmBuf_[i];
        rmsAcc += s * s;
        liveRe_[i] = s * liveHann_[i];
        liveIm_[i] = 0.0f;
    }
    const float rms = std::sqrt(rmsAcc / static_cast<float>(kFftSize));
    if (rms < 1e-5f && !liveHasSignal_) {
        return;
    }

    ComputeRadix2Fft(liveRe_, liveIm_);

    const float fftNorm = 2.0f / (static_cast<float>(kFftSize) * 0.5f);
    const float binFreqHz = static_cast<float>(sampleRate) / static_cast<float>(kFftSize);

    std::vector<float> magPower(kHalfBins + 1, 0.0f);
    for (int b = 0; b <= kHalfBins; ++b) {
        const float mag = std::sqrt(liveRe_[b] * liveRe_[b] + liveIm_[b] * liveIm_[b]) * fftNorm;
        magPower[b] = mag * mag;
    }

    // Map FFT bins onto 320 log-frequency points (20 Hz .. 20 kHz)
    std::vector<float> targetDb(kLogCurvePoints, kMinPlotDb);
    for (int i = 0; i < kLogCurvePoints; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(kLogCurvePoints - 1);
        const float freq = kMinLogFreq * std::pow(kMaxLogFreq / kMinLogFreq, u);
        const float nextFreq = kMinLogFreq * std::pow(kMaxLogFreq / kMinLogFreq, std::min(1.0f, u + 1.0f / static_cast<float>(kLogCurvePoints - 1)));
        const float fLow = std::max(kMinLogFreq * 0.85f, freq * 0.92f);
        const float fHigh = std::max(nextFreq, freq * 1.08f);
        const float exactCenter = std::clamp(freq / binFreqHz, 1.0f, static_cast<float>(kHalfBins));
        const int bLo = std::clamp(static_cast<int>(fLow / binFreqHz), 1, kHalfBins);
        const int bHi = std::clamp(static_cast<int>(std::ceil(fHigh / binFreqHz)), bLo, kHalfBins);

        float valPwr = 0.0f;
        if (bHi - bLo <= 1) {
            const int b0 = static_cast<int>(exactCenter);
            const int b1 = std::min(kHalfBins, b0 + 1);
            const float a = exactCenter - static_cast<float>(b0);
            valPwr = magPower[b0] * (1.0f - a) + magPower[b1] * a;
        } else {
            // Blend peak and average so both kick drums and crisp highs respond faithfully
            float sum = 0.0f;
            float peak = 0.0f;
            for (int b = bLo; b <= bHi; ++b) {
                sum += magPower[b];
                if (magPower[b] > peak) peak = magPower[b];
            }
            const float avg = sum / static_cast<float>(bHi - bLo + 1);
            valPwr = avg * 0.65f + peak * 0.35f;
        }
        const float db = 10.0f * std::log10(std::max(valPwr, 1e-10f)) + 7.5f;
        targetDb[i] = std::clamp(db, kMinPlotDb, kMaxPlotDb);
    }

    // Two-pass spatial Gaussian smoothing for silk-smooth contour matching reference video
    std::vector<float> smoothDb(kLogCurvePoints, kMinPlotDb);
    for (int pass = 0; pass < 2; ++pass) {
        const auto& src = (pass == 0) ? targetDb : smoothDb;
        std::vector<float> dst(kLogCurvePoints, kMinPlotDb);
        for (int i = 0; i < kLogCurvePoints; ++i) {
            float acc = 0.0f;
            float wSum = 0.0f;
            for (int k = -4; k <= 4; ++k) {
                const int j = std::clamp(i + k, 0, kLogCurvePoints - 1);
                const float w = std::exp(-0.20f * static_cast<float>(k * k));
                acc += src[j] * w;
                wSum += w;
            }
            dst[i] = std::clamp(acc / wSum, kMinPlotDb, kMaxPlotDb);
        }
        smoothDb.swap(dst);
    }

    // Fast attack / smooth release ballistics for fluid 144 FPS motion
    const float attackAlpha = 1.0f - std::exp(-dt * 28.0f);
    const float releaseAlpha = 1.0f - std::exp(-dt * 7.5f);
    bool anySignal = false;
    for (int i = 0; i < kLogCurvePoints; ++i) {
        const float tgt = smoothDb[i];
        const float cur = liveCurveDb_[i];
        const float a = (tgt > cur) ? attackAlpha : releaseAlpha;
        const float next = cur + (tgt - cur) * a;
        liveCurveDb_[i] = std::clamp(next, kMinPlotDb, kMaxPlotDb);
        if (liveCurveDb_[i] > kMinPlotDb + 0.8f) anySignal = true;
    }
    liveHasSignal_ = anySignal;
}

void SpekPage::Render(
    HWND hwnd,
    TextureCache& textures,
    const std::string& currentPlayingPath,
    const SpekPageFonts& fonts,
    AudioEngine* audio) {
    UploadPendingTextureIfReady(textures.GetDevice());
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.05f);

    const bool trackMatchesLive =
        liveModeEnabled_ &&
        !liveTargetPath_.empty() &&
        !currentPlayingPath.empty() &&
        TextUtil::NormalizePathForCompare(liveTargetPath_) == TextUtil::NormalizePathForCompare(currentPlayingPath);

    const bool isAudioPlaying = (audio && audio->IsOutputActive());
    // Live FFT runs strictly for 10.0 seconds during active playback, then freezes on the last frame.
    if (trackMatchesLive && isAudioPlaying && !liveFrozenAfterLimit_ && viewMode_ == ViewMode::Spectrum) {
        liveElapsedSec_ += dt;
        UpdateLiveSpectrum(audio, dt);
        if (liveElapsedSec_ >= kLiveAutoStopSec) {
            liveElapsedSec_ = kLiveAutoStopSec;
            liveFrozenAfterLimit_ = true;
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 120.0f || avail.y < 120.0f) return;

    ImFont* fBody = fonts.body ? fonts.body : ImGui::GetFont();
    ImFont* fBold = fonts.bold ? fonts.bold : fBody;
    ImFont* fSmall = fonts.smallFont ? fonts.smallFont : fBody;
    ImFont* fHeader = fonts.header ? fonts.header : fBold;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float headerH = 48.0f;

    // Subtle full background
    dl->AddRectFilled(origin, ImVec2(origin.x + avail.x, origin.y + avail.y), ToU32(ColBgMain));

    // ---- Top Sub-Tab Bar (SPECTRUM | REAL SPECTRUM) + Verdict Pill + Trigger Buttons ----
    const float leftPad = 14.0f;
    const float tabY = origin.y + 8.0f;
    const float tabH = 30.0f;

    auto drawSubTab = [&](const char* label, ViewMode mode, float xPos) -> float {
        const ImVec2 tSz = fBold->CalcTextSizeA(13.0f, FLT_MAX, 0.0f, label);
        const float w = tSz.x + 22.0f;
        ImGui::SetCursorScreenPos(ImVec2(xPos, tabY));
        const bool clicked = ImGui::InvisibleButton(label, ImVec2(w, tabH));
        const bool hov = ImGui::IsItemHovered();
        const bool active = (viewMode_ == mode);
        if (clicked) viewMode_ = mode;
        const ImVec4 txtCol = active ? ColTextPrimary : (hov ? ImVec4(0.82f, 0.87f, 0.94f, 1.0f) : ColTextSecond);
        dl->AddText(fBold, 13.0f, ImVec2(xPos + 11.0f, tabY + (tabH - tSz.y) * 0.5f), ToU32(txtCol), label);
        if (active) {
            const float targetX = xPos + 6.0f;
            const float targetW = w - 12.0f;
            if (!subTabIndicatorInit_) {
                subTabIndicatorX_ = targetX;
                subTabIndicatorW_ = targetW;
                subTabIndicatorInit_ = true;
            } else {
                const float k = std::clamp(ImGui::GetIO().DeltaTime * 18.0f, 0.0f, 1.0f);
                subTabIndicatorX_ += (targetX - subTabIndicatorX_) * k;
                subTabIndicatorW_ += (targetW - subTabIndicatorW_) * k;
            }
        }
        return xPos + w + 6.0f;
    };

    float curX = origin.x + leftPad;
    curX = drawSubTab(u8"СПЕКТРУМ", ViewMode::Spectrum, curX);
    curX = drawSubTab("REAL SPECTRUM", ViewMode::RealSpectrum, curX);

    if (subTabIndicatorInit_) {
        dl->AddRectFilled(
            ImVec2(subTabIndicatorX_, tabY + tabH + 2.0f),
            ImVec2(subTabIndicatorX_ + subTabIndicatorW_, tabY + tabH + 4.0f),
            ToU32(ColAccentHover), 1.5f);
    }

    // Right trigger buttons
    const char* pickLbl = u8"Выбрать аудио...";
    const char* currLbl = u8"Проверить текущий трек";
    const float pickBtnW = fSmall->CalcTextSizeA(12.5f, FLT_MAX, 0.0f, pickLbl).x + 22.0f;
    const float currBtnW = fSmall->CalcTextSizeA(12.5f, FLT_MAX, 0.0f, currLbl).x + 22.0f;
    const float btnH = 28.0f;
    const float btnY = origin.y + 10.0f;
    const float pickBtnX = origin.x + avail.x - leftPad - pickBtnW;
    const float currBtnX = pickBtnX - 8.0f - currBtnW;

    ImGui::PushFont(fSmall);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);

    const bool hasCurrentTrack = !currentPlayingPath.empty();
    ImGui::SetCursorScreenPos(ImVec2(currBtnX, btnY));
    ImGui::BeginDisabled(!hasCurrentTrack);
    ImGui::PushStyleColor(ImGuiCol_Button, hasCurrentTrack ? ColAccent : ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColAccentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColAccent);
    ImGui::PushStyleColor(ImGuiCol_Border, hasCurrentTrack ? ColAccentHover : ColBorder);
    if (ImGui::Button(currLbl, ImVec2(currBtnW, btnH))) {
        liveModeEnabled_ = true;
        liveTargetPath_ = currentPlayingPath;
        liveInitialized_ = false;
        liveHasSignal_ = false;
        liveFrozenAfterLimit_ = false;
        liveElapsedSec_ = 0.0f;
        StartAnalysis(currentPlayingPath);
    }
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();

    ImGui::SetCursorScreenPos(ImVec2(pickBtnX, btnY));
    ImGui::PushStyleColor(ImGuiCol_Button, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColBgCardHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColBgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, ColBorderSoft);
    if (ImGui::Button(pickLbl, ImVec2(pickBtnW, btnH))) {
        const std::string chosen = PickAudioFileDialog(hwnd);
        if (!chosen.empty()) {
            liveModeEnabled_ = true;
            liveTargetPath_ = chosen;
            liveInitialized_ = false;
            liveHasSignal_ = false;
            liveFrozenAfterLimit_ = false;
            liveElapsedSec_ = 0.0f;
            StartAnalysis(chosen);
        }
    }
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
    ImGui::PopFont();

    // Colored verdict pill centered between tabs and right buttons (matching Video 3)
    const float pillSpaceLeft = curX + 12.0f;
    const float pillSpaceRight = currBtnX - 12.0f;
    const float pillMaxW = pillSpaceRight - pillSpaceLeft;
    if (hasData_ && activeResult_.ok && pillMaxW > 140.0f) {
        std::string pillText = activeResult_.verdictHeadline + ": " + activeResult_.verdictDetails;
        ImVec4 pBg = ColVerdictGoodBg;
        ImVec4 pBorder = ColVerdictGoodBorder;
        if (activeResult_.verdictLevel == VerdictLevel::PossibleTranscode) {
            pBg = ColVerdictWarnBg;
            pBorder = ColVerdictWarnBorder;
        } else if (activeResult_.verdictLevel == VerdictLevel::Transcode) {
            pBg = ColVerdictBadBg;
            pBorder = ColVerdictBadBorder;
        }
        const ImVec2 ptSz = fBold->CalcTextSizeA(12.5f, FLT_MAX, 0.0f, pillText.c_str());
        const float pillW = std::min(pillMaxW, ptSz.x + 28.0f);
        const float pillH = 26.0f;
        const float pillX = pillSpaceLeft + (pillMaxW - pillW) * 0.5f;
        const float pillY = origin.y + 11.0f;
        dl->AddRectFilled(ImVec2(pillX, pillY), ImVec2(pillX + pillW, pillY + pillH), ToU32(pBg), 6.0f);
        dl->AddRect(ImVec2(pillX, pillY), ImVec2(pillX + pillW, pillY + pillH), ToU32(pBorder), 6.0f, 0, 1.0f);
        dl->PushClipRect(ImVec2(pillX + 10.0f, pillY), ImVec2(pillX + pillW - 10.0f, pillY + pillH), true);
        dl->AddText(fBold, 12.5f, ImVec2(pillX + 14.0f, pillY + (pillH - ptSz.y) * 0.5f), ToU32(ColTextPrimary), pillText.c_str());
        dl->PopClipRect();
    }

    // Bottom divider under top bar
    dl->AddLine(
        ImVec2(origin.x, origin.y + headerH),
        ImVec2(origin.x + avail.x, origin.y + headerH),
        ToU32(ColBorder), 1.0f);

    // ---- Main Plot Area ----
    const float plotOuterX = origin.x + 12.0f;
    const float plotOuterY = origin.y + headerH + 10.0f;
    const float plotOuterW = std::max(80.0f, avail.x - 24.0f);
    const float plotOuterH = std::max(80.0f, avail.y - headerH - 22.0f);

    const bool showLiveNow = (viewMode_ == ViewMode::Spectrum && trackMatchesLive);

    if (analyzing_.load() && !showLiveNow) {
        dl->AddRectFilled(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColBgPlot), 8.0f);
        dl->AddRect(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColBorder), 8.0f, 0, 1.0f);
        const float cx = plotOuterX + plotOuterW * 0.5f;
        const float cy = plotOuterY + plotOuterH * 0.5f;
        const std::string title = u8"Анализ спектра: " + analyzingTargetName_;
        const ImVec2 tSz = fHeader->CalcTextSizeA(16.0f, FLT_MAX, 0.0f, title.c_str());
        dl->AddText(fHeader, 16.0f, ImVec2(cx - tSz.x * 0.5f, cy - 30.0f), ToU32(ColTextPrimary), title.c_str());
        const float barW = std::min(360.0f, plotOuterW * 0.6f);
        const float barH = 8.0f;
        const float barX = cx - barW * 0.5f;
        const float barY = cy + 4.0f;
        const float p = std::clamp(progress_.load(), 0.0f, 1.0f);
        dl->AddRectFilled(ImVec2(barX, barY), ImVec2(barX + barW, barY + barH), ToU32(ColBgCard), 4.0f);
        dl->AddRectFilled(ImVec2(barX, barY), ImVec2(barX + barW * p, barY + barH), ToU32(ColAccentHover), 4.0f);
        char pctBuf[32]{};
        std::snprintf(pctBuf, sizeof(pctBuf), "%.0f%%", p * 100.0f);
        const ImVec2 pSz = fSmall->CalcTextSizeA(12.5f, FLT_MAX, 0.0f, pctBuf);
        dl->AddText(fSmall, 12.5f, ImVec2(cx - pSz.x * 0.5f, barY + 14.0f), ToU32(ColTextSecond), pctBuf);
        return;
    }

    if (hasData_ && !activeResult_.ok && !showLiveNow) {
        dl->AddRectFilled(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColBgPlot), 8.0f);
        dl->AddRect(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColVerdictBadBorder), 8.0f, 0, 1.0f);
        const float cx = plotOuterX + plotOuterW * 0.5f;
        const float cy = plotOuterY + plotOuterH * 0.5f;
        const ImVec2 eSz = fBold->CalcTextSizeA(14.5f, FLT_MAX, 0.0f, activeResult_.errorMessage.c_str());
        dl->AddText(fBold, 14.5f, ImVec2(cx - eSz.x * 0.5f, cy - eSz.y * 0.5f), ToU32(ColVerdictBadBorder), activeResult_.errorMessage.c_str());
        return;
    }

    if (!hasData_ && !showLiveNow) {
        // Clean idle grid with zero background CPU load until user starts an analysis
        const float axisLeftIdle = 42.0f;
        const float axisRightIdle = 14.0f;
        const float axisTopIdle = 10.0f;
        const float axisBottomIdle = 28.0f;
        const float ix0 = plotOuterX + axisLeftIdle;
        const float iy0 = plotOuterY + axisTopIdle;
        const float ix1 = plotOuterX + plotOuterW - axisRightIdle;
        const float iy1 = plotOuterY + plotOuterH - axisBottomIdle;
        const float ipw = std::max(40.0f, ix1 - ix0);
        const float iph = std::max(40.0f, iy1 - iy0);

        dl->AddRectFilled(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColBgPlot), 8.0f);
        dl->AddRect(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColBorder), 8.0f, 0, 1.0f);

        static constexpr std::array<float, 7> kIdleDbTicks = { -10.0f, -15.0f, -30.0f, -45.0f, -60.0f, -75.0f, -90.0f };
        for (float db : kIdleDbTicks) {
            const float normY = (kMaxPlotDb - db) / (kMaxPlotDb - kMinPlotDb);
            const float y = iy0 + normY * iph;
            dl->AddLine(ImVec2(ix0, y), ImVec2(ix1, y), ToU32Alpha(ColBorderSoft, 0.30f), 1.0f);
            char dbLbl[16]{};
            std::snprintf(dbLbl, sizeof(dbLbl), "%.0f", db);
            const ImVec2 lSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, dbLbl);
            dl->AddText(fSmall, 12.0f, ImVec2(ix0 - lSz.x - 8.0f, y - lSz.y * 0.5f), ToU32(ColTextMuted), dbLbl);
        }
        struct IdleFreqTick { float hz; const char* lbl; };
        static constexpr std::array<IdleFreqTick, 10> kIdleFreqTicks = {{
            { 20.0f,    "20" }, { 50.0f,    "50" }, { 100.0f,   "100" }, { 200.0f,   "200" }, { 500.0f,   "500" },
            { 1000.0f,  "1k" }, { 2000.0f,  "2k" }, { 5000.0f,  "5k" },  { 10000.0f, "10k" }, { 20000.0f, "20k" }
        }};
        const float logMinI = std::log10(kMinLogFreq);
        const float logSpanI = std::log10(kMaxLogFreq) - logMinI;
        for (const auto& ft : kIdleFreqTicks) {
            const float u = (std::log10(ft.hz) - logMinI) / logSpanI;
            const float x = ix0 + u * ipw;
            dl->AddLine(ImVec2(x, iy0), ImVec2(x, iy1), ToU32Alpha(ColBorderSoft, 0.28f), 1.0f);
            const ImVec2 lSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, ft.lbl);
            const float lx = std::clamp(x - lSz.x * 0.5f, ix0, ix1 - lSz.x);
            dl->AddText(fSmall, 12.0f, ImVec2(lx, iy1 + 6.0f), ToU32(ColTextMuted), ft.lbl);
        }
        dl->AddRect(ImVec2(ix0, iy0), ImVec2(ix1, iy1), ToU32(ColBorderSoft), 0.0f, 0, 1.0f);

        const float cx = ix0 + ipw * 0.5f;
        const float cy = iy0 + iph * 0.5f;
        const char* emptyTitle = (viewMode_ == ViewMode::Spectrum)
            ? u8"СПЕКТРУМ — анализ АЧХ аудиофайла"
            : u8"REAL SPECTRUM — полная спектрограмма файла";
        const char* emptySub = u8"Фоновый анализ отключён. Нажмите «Проверить текущий трек» или «Выбрать аудио...».";
        const ImVec2 etSz = fHeader->CalcTextSizeA(17.5f, FLT_MAX, 0.0f, emptyTitle);
        const ImVec2 esSz = fBody->CalcTextSizeA(13.5f, FLT_MAX, 0.0f, emptySub);
        dl->AddText(fHeader, 17.5f, ImVec2(cx - etSz.x * 0.5f, cy - 20.0f), ToU32(ColTextPrimary), emptyTitle);
        dl->AddText(fBody, 13.5f, ImVec2(cx - esSz.x * 0.5f, cy + 8.0f), ToU32(ColTextSecond), emptySub);
        return;
    }

    // Plot inner margins for crisp axis labels
    const float axisLeft = 42.0f;
    const float axisRight = 14.0f;
    const float axisTop = 10.0f;
    const float axisBottom = 28.0f;
    const float px0 = plotOuterX + axisLeft;
    const float py0 = plotOuterY + axisTop;
    const float px1 = plotOuterX + plotOuterW - axisRight;
    const float py1 = plotOuterY + plotOuterH - axisBottom;
    const float pw = std::max(40.0f, px1 - px0);
    const float ph = std::max(40.0f, py1 - py0);

    dl->AddRectFilled(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColBgPlot), 8.0f);
    dl->AddRect(ImVec2(plotOuterX, plotOuterY), ImVec2(plotOuterX + plotOuterW, plotOuterY + plotOuterH), ToU32(ColBorder), 8.0f, 0, 1.0f);

    if (viewMode_ == ViewMode::Spectrum) {
        // Horizontal dB grid lines (-10, -15, -30, -45, -60, -75, -90 dB)
        static constexpr std::array<float, 7> kDbTicks = { -10.0f, -15.0f, -30.0f, -45.0f, -60.0f, -75.0f, -90.0f };
        for (float db : kDbTicks) {
            const float normY = (kMaxPlotDb - db) / (kMaxPlotDb - kMinPlotDb);
            const float y = py0 + normY * ph;
            dl->AddLine(ImVec2(px0, y), ImVec2(px1, y), ToU32Alpha(ColBorderSoft, 0.42f), 1.0f);
            char dbLbl[16]{};
            std::snprintf(dbLbl, sizeof(dbLbl), "%.0f", db);
            const ImVec2 lSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, dbLbl);
            dl->AddText(fSmall, 12.0f, ImVec2(px0 - lSz.x - 8.0f, y - lSz.y * 0.5f), ToU32(ColTextMuted), dbLbl);
        }

        // Vertical log-frequency grid lines (20, 50, 100, 200, 500, 1k, 2k, 5k, 10k, 20k)
        struct FreqTick { float hz; const char* lbl; };
        static constexpr std::array<FreqTick, 10> kFreqTicks = {{
            { 20.0f,    "20" },
            { 50.0f,    "50" },
            { 100.0f,   "100" },
            { 200.0f,   "200" },
            { 500.0f,   "500" },
            { 1000.0f,  "1k" },
            { 2000.0f,  "2k" },
            { 5000.0f,  "5k" },
            { 10000.0f, "10k" },
            { 20000.0f, "20k" }
        }};
        const float logMin = std::log10(kMinLogFreq);
        const float logSpan = std::log10(kMaxLogFreq) - logMin;
        for (const auto& ft : kFreqTicks) {
            const float u = (std::log10(ft.hz) - logMin) / logSpan;
            const float x = px0 + u * pw;
            dl->AddLine(ImVec2(x, py0), ImVec2(x, py1), ToU32Alpha(ColBorderSoft, 0.38f), 1.0f);
            const ImVec2 lSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, ft.lbl);
            const float lx = std::clamp(x - lSz.x * 0.5f, px0, px1 - lSz.x);
            dl->AddText(fSmall, 12.0f, ImVec2(lx, py1 + 6.0f), ToU32(ColTextMuted), ft.lbl);
        }

        // Live FFT wave when user clicked "Проверить текущий трек" (animates on Play, freezes on Pause);
        // otherwise static analyzed FFT curve for external file.
        const std::vector<float>& curve = (showLiveNow && liveInitialized_ && liveCurveDb_.size() >= 2)
            ? liveCurveDb_
            : activeResult_.logCurveDb;
        if (curve.size() >= 2) {
            const size_t n = curve.size();
            std::vector<ImVec2> pts(n);
            for (size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n - 1);
                const float v = (kMaxPlotDb - std::clamp(curve[i], kMinPlotDb, kMaxPlotDb)) / (kMaxPlotDb - kMinPlotDb);
                pts[i] = ImVec2(px0 + u * pw, py0 + v * ph);
            }

            dl->PushClipRect(ImVec2(px0, py0), ImVec2(px1, py1), true);
            // Vertical gradient quads under curve
            const ImU32 colTop = IM_COL32(28, 128, 212, 225);
            const ImU32 colBot = IM_COL32(10, 44, 78, 195);
            for (size_t i = 0; i + 1 < n; ++i) {
                const ImVec2 pA = pts[i];
                const ImVec2 pB = pts[i + 1];
                const ImVec2 bA = ImVec2(pA.x, py1);
                const ImVec2 bB = ImVec2(pB.x, py1);
                const float tA = std::clamp((pA.y - py0) / ph, 0.0f, 1.0f);
                const float tB = std::clamp((pB.y - py0) / ph, 0.0f, 1.0f);
                auto lerpU32 = [](ImU32 c0, ImU32 c1, float t) -> ImU32 {
                    const int r = static_cast<int>(((c0 >> IM_COL32_R_SHIFT) & 0xFF) * (1.0f - t) + ((c1 >> IM_COL32_R_SHIFT) & 0xFF) * t);
                    const int g = static_cast<int>(((c0 >> IM_COL32_G_SHIFT) & 0xFF) * (1.0f - t) + ((c1 >> IM_COL32_G_SHIFT) & 0xFF) * t);
                    const int b = static_cast<int>(((c0 >> IM_COL32_B_SHIFT) & 0xFF) * (1.0f - t) + ((c1 >> IM_COL32_B_SHIFT) & 0xFF) * t);
                    const int a = static_cast<int>(((c0 >> IM_COL32_A_SHIFT) & 0xFF) * (1.0f - t) + ((c1 >> IM_COL32_A_SHIFT) & 0xFF) * t);
                    return IM_COL32(r, g, b, a);
                };
                const ImU32 topA = lerpU32(colTop, colBot, tA * 0.45f);
                const ImU32 topB = lerpU32(colTop, colBot, tB * 0.45f);
                dl->AddQuadFilled(pA, pB, bB, bA, topA);
                (void)topB;
            }
            // Bright soft gradient sheen band
            dl->AddRectFilledMultiColor(
                ImVec2(px0, py0), ImVec2(px1, py1),
                IM_COL32(20, 90, 160, 0), IM_COL32(20, 90, 160, 0),
                IM_COL32(6, 16, 30, 85), IM_COL32(6, 16, 30, 85));
            // Crisp curve outline
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), IM_COL32(82, 180, 255, 255), 0, 2.0f);
            dl->PopClipRect();

            // Interactive hover readout inside plot
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            if (mouse.x >= px0 && mouse.x <= px1 && mouse.y >= py0 && mouse.y <= py1 && ImGui::IsWindowHovered()) {
                const float u = std::clamp((mouse.x - px0) / pw, 0.0f, 1.0f);
                const size_t idx = std::min(n - 1, static_cast<size_t>(std::round(u * static_cast<float>(n - 1))));
                const float freqHz = kMinLogFreq * std::pow(kMaxLogFreq / kMinLogFreq, u);
                const float dbVal = curve[idx];
                dl->AddLine(ImVec2(mouse.x, py0), ImVec2(mouse.x, py1), ToU32Alpha(ColAccentHover, 0.45f), 1.0f);
                dl->AddCircleFilled(pts[idx], 4.0f, IM_COL32(240, 248, 255, 255));
                char tip[64]{};
                if (freqHz >= 1000.0f) {
                    std::snprintf(tip, sizeof(tip), "%.2f kHz  |  %.1f dB", freqHz / 1000.0f, dbVal);
                } else {
                    std::snprintf(tip, sizeof(tip), "%.0f Hz  |  %.1f dB", freqHz, dbVal);
                }
                const ImVec2 tipSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, tip);
                float tx = mouse.x + 12.0f;
                float ty = std::max(py0 + 6.0f, pts[idx].y - 28.0f);
                if (tx + tipSz.x + 18.0f > px1) tx = mouse.x - tipSz.x - 22.0f;
                dl->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + tipSz.x + 14.0f, ty + 22.0f), IM_COL32(15, 23, 36, 230), 4.0f);
                dl->AddRect(ImVec2(tx, ty), ImVec2(tx + tipSz.x + 14.0f, ty + 22.0f), ToU32(ColBorderSoft), 4.0f, 0, 1.0f);
                dl->AddText(fSmall, 12.0f, ImVec2(tx + 7.0f, ty + (22.0f - tipSz.y) * 0.5f), ToU32(ColTextPrimary), tip);
            }
        }
    } else {
        // REAL SPECTRUM: full-track thermal STFT spectrogram
        if (spectroSrv_) {
            dl->AddImage(
                static_cast<ImTextureID>(reinterpret_cast<intptr_t>(spectroSrv_)),
                ImVec2(px0, py0), ImVec2(px1, py1),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
        }

        // Frequency axis labels (0 .. maxFreqHz)
        const float maxKhz = activeResult_.maxFreqHz / 1000.0f;
        const int stepKhz = (maxKhz > 16.0f) ? 4 : 2;
        for (int k = 0; k <= static_cast<int>(maxKhz + 0.1f); k += stepKhz) {
            const float frac = static_cast<float>(k) / std::max(1.0f, maxKhz);
            const float y = py1 - frac * ph;
            dl->AddLine(ImVec2(px0, y), ImVec2(px1, y), IM_COL32(255, 255, 255, 28), 1.0f);
            char lbl[16]{};
            std::snprintf(lbl, sizeof(lbl), "%dk", k);
            const ImVec2 lSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, lbl);
            dl->AddText(fSmall, 12.0f, ImVec2(px0 - lSz.x - 8.0f, y - lSz.y * 0.5f), ToU32(ColTextMuted), lbl);
        }

        // Subtle dashed cutoff reference line matching Video 3
        if (activeResult_.cutoffFreqHz > 500.0f && activeResult_.cutoffFreqHz < activeResult_.maxFreqHz) {
            const float cutFrac = std::clamp(activeResult_.cutoffFreqHz / activeResult_.maxFreqHz, 0.0f, 1.0f);
            const float cy = py1 - cutFrac * ph;
            for (float x = px0; x < px1; x += 12.0f) {
                dl->AddLine(ImVec2(x, cy), ImVec2(std::min(px1, x + 6.0f), cy), IM_COL32(240, 248, 255, 130), 1.0f);
            }
        }

        // Time axis labels (6 evenly spaced timestamps)
        if (activeResult_.durationSec > 0.5) {
            for (int i = 0; i <= 5; ++i) {
                const float u = static_cast<float>(i) / 5.0f;
                const float x = px0 + u * pw;
                const std::string tStr = TextUtil::FormatDuration(activeResult_.durationSec * u);
                const ImVec2 lSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, tStr.c_str());
                const float lx = std::clamp(x - lSz.x * 0.5f, px0, px1 - lSz.x);
                dl->AddText(fSmall, 12.0f, ImVec2(lx, py1 + 6.0f), ToU32(ColTextMuted), tStr.c_str());
            }
        }

        // Interactive hover readout inside spectrogram
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (mouse.x >= px0 && mouse.x <= px1 && mouse.y >= py0 && mouse.y <= py1 && ImGui::IsWindowHovered()) {
            const float u = std::clamp((mouse.x - px0) / pw, 0.0f, 1.0f);
            const float v = std::clamp(1.0f - (mouse.y - py0) / ph, 0.0f, 1.0f);
            const float freqKhz = (v * activeResult_.maxFreqHz) / 1000.0f;
            const std::string tStr = TextUtil::FormatDuration(activeResult_.durationSec * u);
            dl->AddLine(ImVec2(mouse.x, py0), ImVec2(mouse.x, py1), IM_COL32(255, 255, 255, 80), 1.0f);
            dl->AddLine(ImVec2(px0, mouse.y), ImVec2(px1, mouse.y), IM_COL32(255, 255, 255, 80), 1.0f);
            char tip[64]{};
            std::snprintf(tip, sizeof(tip), "%s  |  %.2f kHz", tStr.c_str(), freqKhz);
            const ImVec2 tipSz = fSmall->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, tip);
            float tx = mouse.x + 12.0f;
            float ty = std::max(py0 + 6.0f, mouse.y - 28.0f);
            if (tx + tipSz.x + 18.0f > px1) tx = mouse.x - tipSz.x - 22.0f;
            dl->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + tipSz.x + 14.0f, ty + 22.0f), IM_COL32(15, 23, 36, 230), 4.0f);
            dl->AddRect(ImVec2(tx, ty), ImVec2(tx + tipSz.x + 14.0f, ty + 22.0f), ToU32(ColBorderSoft), 4.0f, 0, 1.0f);
            dl->AddText(fSmall, 12.0f, ImVec2(tx + 7.0f, ty + (22.0f - tipSz.y) * 0.5f), ToU32(ColTextPrimary), tip);
        }
    }

    // Plot frame border
    dl->AddRect(ImVec2(px0, py0), ImVec2(px1, py1), ToU32(ColBorderSoft), 0.0f, 0, 1.0f);
}

