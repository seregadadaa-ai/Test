#include "ArtistPhotoService.h"
#include "AudioEngine.h"
#include "Library.h"
#include "TextureCache.h"
#include "UI.h"

#include <Windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <objbase.h>
#include <shellapi.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <tchar.h>

#include <algorithm>
#include <cwchar>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);

constexpr DWORD kDwmwaTransitionsForceDisabled = 3;
constexpr DWORD kDwmwaCloak = 13;
constexpr DWORD kDwmwaUseImmersiveDarkModeOld = 19;
constexpr DWORD kDwmwaUseImmersiveDarkModeNew = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwaCaptionColor = 35;
constexpr DWORD kDwmwaTextColor = 36;
constexpr COLORREF kDarkBgColorRef = RGB(15, 23, 36); // #0F1724

enum class PendingModeAction {
    None,
    EnterMini,
    ExitMini,
    ResetMini
};

ID3D11Device* g_pd3dDevice = nullptr;
ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
IDXGISwapChain* g_pSwapChain = nullptr;
ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;
UINT g_ResizeWidth = 0;
UINT g_ResizeHeight = 0;
UINT g_SwapChainW = 0;
UINT g_SwapChainH = 0;
HWND g_MainHwnd = nullptr;
MusicPlayerUI* g_UI = nullptr;
AudioEngine* g_Audio = nullptr;
TextureCache* g_Textures = nullptr;
bool g_ImGuiReady = false;
bool g_InRenderFrame = false;
bool g_InModeTransition = false;
bool g_IsFlipSwapChain = false;
bool g_IsSizingOrMoving = false;
HBRUSH g_BgBrush = nullptr;
HMODULE g_DwmModule = nullptr;
DwmSetWindowAttributeFn g_DwmSetWindowAttribute = nullptr;
constexpr UINT_PTR kResizeTimerId = 1001;
constexpr ULONG_PTR kCopyDataOpenAudioMagic = 0x4D504C59ULL; // "MPLY"
constexpr const wchar_t* kWindowClassName = L"MusicPlayerDX11Class";
constexpr const wchar_t* kSingleInstanceMutexName = L"Local\\MusicPlayerDX11_SingleInstanceMutex";
constexpr float kClearColorFull[4] = { 0.059f, 0.090f, 0.141f, 1.00f }; // #0F1724

bool g_IsMiniMode = false;
PendingModeAction g_PendingModeAction = PendingModeAction::None;
constexpr int kMiniDefaultW = 340;
constexpr int kMiniDefaultH = 340;
bool g_MiniAlwaysOnTop = true;
RECT g_SavedMainRect{ 100, 100, 1380, 880 };
bool g_SavedMainMaximized = false;
LONG_PTR g_SavedMainStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
RECT g_SavedMiniRect{ 0, 0, 0, 0 };
bool g_HasSavedMiniRect = false;

void EnsureDwmLoaded() {
    if (g_DwmSetWindowAttribute || g_DwmModule) return;
    g_DwmModule = LoadLibraryW(L"dwmapi.dll");
    if (g_DwmModule) {
        g_DwmSetWindowAttribute = reinterpret_cast<DwmSetWindowAttributeFn>(
            GetProcAddress(g_DwmModule, "DwmSetWindowAttribute"));
    }
}

void ShutdownDwm() {
    g_DwmSetWindowAttribute = nullptr;
    if (g_DwmModule) {
        FreeLibrary(g_DwmModule);
        g_DwmModule = nullptr;
    }
}

void SetDwmTransitionsDisabled(HWND hwnd, bool disabled) {
    if (!hwnd || !g_DwmSetWindowAttribute) return;
    BOOL val = disabled ? TRUE : FALSE;
    g_DwmSetWindowAttribute(hwnd, kDwmwaTransitionsForceDisabled, &val, sizeof(val));
}

void SetDwmCloak(HWND hwnd, bool cloaked) {
    if (!hwnd || !g_DwmSetWindowAttribute) return;
    BOOL val = cloaked ? TRUE : FALSE;
    g_DwmSetWindowAttribute(hwnd, kDwmwaCloak, &val, sizeof(val));
}

void ApplyDarkDwmChrome(HWND hwnd, bool rounded) {
    if (!hwnd) return;
    EnsureDwmLoaded();
    if (!g_DwmSetWindowAttribute) return;

    BOOL dark = TRUE;
    if (FAILED(g_DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkModeNew, &dark, sizeof(dark)))) {
        g_DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkModeOld, &dark, sizeof(dark));
    }
    const DWORD pref = rounded ? 2u /* DWMWCP_ROUND */ : 0u /* DWMWCP_DEFAULT */;
    g_DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &pref, sizeof(pref));

    const COLORREF borderCol = kDarkBgColorRef;
    const COLORREF captionCol = kDarkBgColorRef;
    const COLORREF textCol = RGB(244, 246, 249);
    g_DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &borderCol, sizeof(borderCol));
    g_DwmSetWindowAttribute(hwnd, kDwmwaCaptionColor, &captionCol, sizeof(captionCol));
    g_DwmSetWindowAttribute(hwnd, kDwmwaTextColor, &textCol, sizeof(textCol));
}

RECT GetWorkAreaForWindow(HWND hwnd) {
    RECT wa{};
    HMONITOR hm = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (hm && GetMonitorInfoW(hm, &mi)) {
        wa = mi.rcWork;
    } else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        wa = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }
    return wa;
}

RECT MakeCenteredDefaultMainRect(HWND hwnd) {
    const RECT wa = GetWorkAreaForWindow(hwnd);
    const int waW = std::max(760, static_cast<int>(wa.right - wa.left));
    const int waH = std::max(480, static_cast<int>(wa.bottom - wa.top));
    const int dw = std::min(1280, waW);
    const int dh = std::min(780, waH);
    RECT r{};
    r.left = wa.left + (waW - dw) / 2;
    r.top = wa.top + (waH - dh) / 2;
    r.right = r.left + dw;
    r.bottom = r.top + dh;
    return r;
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    if (SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer))) && pBackBuffer) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
}

void ResizeSwapChainToSize(UINT targetW, UINT targetH) {
    if (!g_pSwapChain || !g_pd3dDeviceContext || targetW == 0 || targetH == 0) return;
    if (targetW == g_SwapChainW && targetH == g_SwapChainH && g_mainRenderTargetView) return;
    g_pd3dDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
    CleanupRenderTarget();
    if (SUCCEEDED(g_pSwapChain->ResizeBuffers(0, targetW, targetH, DXGI_FORMAT_UNKNOWN, 0))) {
        g_SwapChainW = targetW;
        g_SwapChainH = targetH;
    }
    CreateRenderTarget();
}

void ResizeSwapChainToClient(HWND hwnd) {
    if (!hwnd) return;
    RECT crc{};
    if (GetClientRect(hwnd, &crc) && crc.right > crc.left && crc.bottom > crc.top) {
        g_ResizeWidth = 0;
        g_ResizeHeight = 0;
        ResizeSwapChainToSize(static_cast<UINT>(crc.right - crc.left), static_cast<UINT>(crc.bottom - crc.top));
    }
}

void RenderSingleFrame(bool presentImmediate = false) {
    if (g_InRenderFrame || !g_ImGuiReady || !g_UI || !g_pSwapChain || !g_pd3dDeviceContext) {
        return;
    }
    if (g_MainHwnd && IsIconic(g_MainHwnd)) {
        return;
    }
    g_InRenderFrame = true;

    if (g_ResizeWidth != 0 && g_ResizeHeight != 0) {
        const UINT targetW = g_ResizeWidth;
        const UINT targetH = g_ResizeHeight;
        g_ResizeWidth = 0;
        g_ResizeHeight = 0;
        ResizeSwapChainToSize(targetW, targetH);
    }

    if (!g_mainRenderTargetView) {
        CreateRenderTarget();
        if (!g_mainRenderTargetView) {
            g_InRenderFrame = false;
            return;
        }
    }

    if (g_Textures) {
        g_Textures->PumpUploads(6);
    }

    if (g_Audio && g_Audio->ConsumeTrackEnded()) {
        g_UI->OnTrackEnded();
    }

    // Single source of truth: always keep UI mini-player mode strictly synchronized with Win32 state
    g_UI->SetMiniModeActive(g_IsMiniMode);

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    g_UI->Render();

    ImGui::Render();
    if (g_mainRenderTargetView) {
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, kClearColorFull);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_pSwapChain->Present(presentImmediate ? 0 : 1, 0);
    }

    g_InRenderFrame = false;
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 0;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = 0;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel{};
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    HRESULT res = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags,
        featureLevelArray, 2, D3D11_SDK_VERSION,
        &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (SUCCEEDED(res)) {
        g_IsFlipSwapChain = true;
    } else {
        g_IsFlipSwapChain = false;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags,
            featureLevelArray, 2, D3D11_SDK_VERSION,
            &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
        if (res == DXGI_ERROR_UNSUPPORTED) {
            res = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags,
                featureLevelArray, 2, D3D11_SDK_VERSION,
                &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
        }
    }
    if (FAILED(res)) return false;

    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

void QueueEnterMiniPlayer() {
    if (!g_IsMiniMode) {
        g_PendingModeAction = PendingModeAction::EnterMini;
    }
}

void QueueExitMiniPlayer() {
    if (g_IsMiniMode) {
        g_PendingModeAction = PendingModeAction::ExitMini;
    }
}

void EnterMiniPlayerMode(HWND hwnd) {
    if (!hwnd || g_IsMiniMode || g_InRenderFrame || g_InModeTransition) return;
    g_InModeTransition = true;

    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (GetWindowPlacement(hwnd, &wp)) {
        g_SavedMainMaximized = (IsZoomed(hwnd) != FALSE) || (wp.showCmd == SW_SHOWMAXIMIZED);
        g_SavedMainRect = wp.rcNormalPosition;
    } else {
        GetWindowRect(hwnd, &g_SavedMainRect);
        g_SavedMainMaximized = (IsZoomed(hwnd) != FALSE);
    }

    if ((g_SavedMainRect.right - g_SavedMainRect.left) < 760 ||
        (g_SavedMainRect.bottom - g_SavedMainRect.top) < 480) {
        g_SavedMainRect = MakeCenteredDefaultMainRect(hwnd);
    }

    LONG_PTR rawStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
    rawStyle &= ~(WS_MAXIMIZE | WS_MINIMIZE);
    rawStyle |= WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    g_SavedMainStyle = rawStyle;

    int mw = kMiniDefaultW;
    int mh = kMiniDefaultH;
    const RECT workArea = GetWorkAreaForWindow(hwnd);
    const int workW = std::max(260, static_cast<int>(workArea.right - workArea.left));
    const int workH = std::max(260, static_cast<int>(workArea.bottom - workArea.top));
    int mx = workArea.left + (workW - mw) / 2;
    int my = workArea.top + (workH - mh) / 2;

    if (g_HasSavedMiniRect) {
        const int savedW = g_SavedMiniRect.right - g_SavedMiniRect.left;
        const int savedH = g_SavedMiniRect.bottom - g_SavedMiniRect.top;
        if (savedW >= 260 && savedH >= 260 && savedW < workW - 40 && savedH < workH - 40) {
            mw = savedW;
            mh = savedH;
            mx = std::clamp(static_cast<int>(g_SavedMiniRect.left),
                static_cast<int>(workArea.left),
                static_cast<int>(workArea.right - mw));
            my = std::clamp(static_cast<int>(g_SavedMiniRect.top),
                static_cast<int>(workArea.top),
                static_cast<int>(workArea.bottom - mh));
        }
    }
    mw = std::min(mw, workW);
    mh = std::min(mh, workH);

    // Suppress DWM transitions and cloak window so zero white frame or intermediate resize flashes on screen
    EnsureDwmLoaded();
    SetDwmTransitionsDisabled(hwnd, true);
    SetDwmCloak(hwnd, true);
    SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);

    if (g_SavedMainMaximized) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    g_IsMiniMode = true;
    if (g_UI) {
        g_UI->SetMiniModeActive(true);
    }

    const LONG_PTR miniStyle = WS_POPUP | WS_THICKFRAME | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    SetWindowLongPtrW(hwnd, GWL_STYLE, miniStyle);
    ApplyDarkDwmChrome(hwnd, true);
    SetWindowPos(
        hwnd,
        g_MiniAlwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
        mx, my, mw, mh,
        SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOREDRAW);

    RECT actual{};
    if (GetWindowRect(hwnd, &actual)) {
        g_SavedMiniRect = actual;
        g_HasSavedMiniRect = true;
    }

    // Resize DXGI swapchain synchronously and present the completed mini-player frame BEFORE uncloaking
    ResizeSwapChainToClient(hwnd);
    SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
    RenderSingleFrame(true);
    SetDwmCloak(hwnd, false);
    SetDwmTransitionsDisabled(hwnd, false);

    g_InModeTransition = false;
}

void ExitMiniPlayerMode(HWND hwnd) {
    if (!hwnd || !g_IsMiniMode || g_InRenderFrame || g_InModeTransition) return;
    g_InModeTransition = true;

    RECT curMini{};
    if (GetWindowRect(hwnd, &curMini)) {
        const int cw = curMini.right - curMini.left;
        const int ch = curMini.bottom - curMini.top;
        const RECT wa = GetWorkAreaForWindow(hwnd);
        if (cw >= 260 && ch >= 260 &&
            cw < (wa.right - wa.left - 40) &&
            ch < (wa.bottom - wa.top - 40)) {
            g_SavedMiniRect = curMini;
            g_HasSavedMiniRect = true;
        }
    }

    if ((g_SavedMainRect.right - g_SavedMainRect.left) < 760 ||
        (g_SavedMainRect.bottom - g_SavedMainRect.top) < 480) {
        g_SavedMainRect = MakeCenteredDefaultMainRect(hwnd);
    }

    // Suppress DWM transitions and cloak during full-window style/placement restoration
    EnsureDwmLoaded();
    SetDwmTransitionsDisabled(hwnd, true);
    SetDwmCloak(hwnd, true);
    SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);

    g_IsMiniMode = false;
    if (g_UI) {
        g_UI->SetMiniModeActive(false);
    }

    const LONG_PTR restoreStyle =
        (g_SavedMainStyle & ~(WS_MAXIMIZE | WS_MINIMIZE)) |
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    SetWindowLongPtrW(hwnd, GWL_STYLE, restoreStyle);
    ApplyDarkDwmChrome(hwnd, true);

    const int normW = std::max(760, static_cast<int>(g_SavedMainRect.right - g_SavedMainRect.left));
    const int normH = std::max(480, static_cast<int>(g_SavedMainRect.bottom - g_SavedMainRect.top));
    SetWindowPos(
        hwnd,
        HWND_NOTOPMOST,
        g_SavedMainRect.left,
        g_SavedMainRect.top,
        normW,
        normH,
        SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOREDRAW);

    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    wp.flags = 0;
    wp.showCmd = g_SavedMainMaximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    wp.rcNormalPosition = g_SavedMainRect;
    wp.rcNormalPosition.right = wp.rcNormalPosition.left + normW;
    wp.rcNormalPosition.bottom = wp.rcNormalPosition.top + normH;
    SetWindowPlacement(hwnd, &wp);

    if (g_SavedMainMaximized && !IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_SHOWMAXIMIZED);
    } else if (!g_SavedMainMaximized && IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_SHOWNORMAL);
    }

    // Resize DXGI swapchain synchronously and present the completed full-player frame BEFORE uncloaking
    ResizeSwapChainToClient(hwnd);
    SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
    RenderSingleFrame(true);
    SetDwmCloak(hwnd, false);
    SetDwmTransitionsDisabled(hwnd, false);
    SetForegroundWindow(hwnd);

    g_InModeTransition = false;
}

void ProcessPendingModeAction(HWND hwnd) {
    if (!hwnd || g_PendingModeAction == PendingModeAction::None || g_InRenderFrame || g_InModeTransition) {
        return;
    }
    const PendingModeAction action = g_PendingModeAction;
    g_PendingModeAction = PendingModeAction::None;
    if (action == PendingModeAction::EnterMini) {
        EnterMiniPlayerMode(hwnd);
    } else if (action == PendingModeAction::ExitMini) {
        ExitMiniPlayerMode(hwnd);
    } else if (action == PendingModeAction::ResetMini) {
        if (!g_IsMiniMode) return;
        RECT curWr{};
        if (GetWindowRect(hwnd, &curWr)) {
            const int curW = curWr.right - curWr.left;
            const int curH = curWr.bottom - curWr.top;
            if (curW == kMiniDefaultW && curH == kMiniDefaultH) {
                g_SavedMiniRect = curWr;
                g_HasSavedMiniRect = true;
                return;
            }
        }
        g_InModeTransition = true;
        SetWindowPos(
            hwnd,
            nullptr,
            0, 0, kMiniDefaultW, kMiniDefaultH,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        GetWindowRect(hwnd, &g_SavedMiniRect);
        g_HasSavedMiniRect = true;

        RECT crc{};
        if (GetClientRect(hwnd, &crc) && crc.right > crc.left && crc.bottom > crc.top) {
            const UINT cw = static_cast<UINT>(crc.right - crc.left);
            const UINT ch = static_cast<UINT>(crc.bottom - crc.top);
            g_ResizeWidth = 0;
            g_ResizeHeight = 0;
            ResizeSwapChainToSize(cw, ch);
            if (g_ImGuiReady) {
                ImGui::GetIO().DisplaySize = ImVec2(static_cast<float>(cw), static_cast<float>(ch));
            }
        } else {
            ResizeSwapChainToClient(hwnd);
        }
        RenderSingleFrame(true);
        g_InModeTransition = false;
    }
}

void ToggleMiniAlwaysOnTop(HWND hwnd) {
    g_MiniAlwaysOnTop = !g_MiniAlwaysOnTop;
    if (hwnd && g_IsMiniMode) {
        SetWindowPos(
            hwnd,
            g_MiniAlwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
            0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void MinimizeMiniPlayer(HWND hwnd) {
    if (!hwnd) return;
    ShowWindow(hwnd, SW_MINIMIZE);
}

void ResetMiniPlayerSize(HWND hwnd) {
    if (!hwnd || !g_IsMiniMode) return;
    g_PendingModeAction = PendingModeAction::ResetMini;
}

void EnablePerMonitorDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using SetDpiContextFn = BOOL(WINAPI*)(HANDLE);
        auto setCtx = reinterpret_cast<SetDpiContextFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setCtx) {
            if (setCtx(reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-4)))) {
                return;
            }
            if (setCtx(reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-3)))) {
                return;
            }
        }
    }
    SetProcessDPIAware();
}

std::wstring ParseStartupAudioArg() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return {};

    std::wstring chosen;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i] || argv[i][0] == L'\0') continue;
        std::wstring candidate(argv[i]);
        const DWORD attrs = GetFileAttributesW(candidate.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            chosen = std::move(candidate);
            break;
        }
    }
    LocalFree(argv);
    return chosen;
}

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) {
        return true;
    }

    switch (msg) {
    case WM_ERASEBKGND: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        if (hdc && g_BgBrush) {
            RECT rc{};
            GetClientRect(hWnd, &rc);
            FillRect(hdc, &rc, g_BgBrush);
        }
        return 1;
    }
    case WM_PAINT: {
        ValidateRect(hWnd, nullptr);
        if (g_ImGuiReady && !g_InRenderFrame && !g_InModeTransition && !IsIconic(hWnd)) {
            RenderSingleFrame();
        }
        return 0;
    }
    case WM_SHOWWINDOW:
        if (wParam == TRUE && g_ImGuiReady && !g_InRenderFrame && !g_InModeTransition && !IsIconic(hWnd)) {
            RECT crc{};
            if (GetClientRect(hWnd, &crc) && crc.right > crc.left && crc.bottom > crc.top) {
                g_ResizeWidth = static_cast<UINT>(crc.right - crc.left);
                g_ResizeHeight = static_cast<UINT>(crc.bottom - crc.top);
            }
            RenderSingleFrame();
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE && g_ImGuiReady && !g_InRenderFrame && !g_InModeTransition && !IsIconic(hWnd)) {
            RenderSingleFrame();
        }
        break;
    case WM_ENTERSIZEMOVE:
        g_IsSizingOrMoving = true;
        SetTimer(hWnd, kResizeTimerId, 16, nullptr);
        return 0;
    case WM_MOVE:
        if (g_IsMiniMode && !g_InModeTransition) {
            RECT wr{};
            if (GetWindowRect(hWnd, &wr)) {
                const RECT wa = GetWorkAreaForWindow(hWnd);
                const int cw = wr.right - wr.left;
                const int ch = wr.bottom - wr.top;
                if (cw >= 260 && ch >= 260 && cw < (wa.right - wa.left - 40) && ch < (wa.bottom - wa.top - 40)) {
                    g_SavedMiniRect = wr;
                    g_HasSavedMiniRect = true;
                }
            }
        }
        return 0;
    case WM_EXITSIZEMOVE:
        g_IsSizingOrMoving = false;
        KillTimer(hWnd, kResizeTimerId);
        if (g_IsMiniMode && !g_InModeTransition) {
            RECT wr{};
            if (GetWindowRect(hWnd, &wr)) {
                const RECT wa = GetWorkAreaForWindow(hWnd);
                const int cw = wr.right - wr.left;
                const int ch = wr.bottom - wr.top;
                if (cw >= 260 && ch >= 260 && cw < (wa.right - wa.left - 40) && ch < (wa.bottom - wa.top - 40)) {
                    g_SavedMiniRect = wr;
                    g_HasSavedMiniRect = true;
                }
            }
        }
        if (!g_InModeTransition) {
            RenderSingleFrame();
        }
        return 0;
    case WM_TIMER:
        if (wParam == kResizeTimerId) {
            if (!g_InModeTransition && (!g_IsMiniMode || g_ResizeWidth != 0 || g_ResizeHeight != 0)) {
                RenderSingleFrame();
            }
            return 0;
        }
        break;
    case WM_SIZE: {
        if (wParam == SIZE_MINIMIZED) return 0;
        // Prevent Windows from ever stretching the mini-player UI fullscreen on maximize/snap
        if (g_IsMiniMode && !g_InModeTransition && wParam == SIZE_MAXIMIZED) {
            g_PendingModeAction = PendingModeAction::ExitMini;
            return 0;
        }
        const UINT newW = LOWORD(lParam);
        const UINT newH = HIWORD(lParam);
        if (newW > 0 && newH > 0) {
            g_ResizeWidth = newW;
            g_ResizeHeight = newH;
            if (g_ImGuiReady && !g_InRenderFrame && !g_InModeTransition && !IsIconic(hWnd)) {
                RenderSingleFrame();
            }
        }
        return 0;
    }
    case WM_SYSCOMMAND: {
        const WPARAM cmd = (wParam & 0xFFF0);
        if (cmd == SC_KEYMENU) return 0;
        if (cmd == SC_MINIMIZE) {
            if (!g_IsMiniMode) {
                QueueEnterMiniPlayer();
            } else {
                ShowWindow(hWnd, SW_MINIMIZE);
            }
            return 0;
        }
        if (cmd == SC_MAXIMIZE && g_IsMiniMode) {
            QueueExitMiniPlayer();
            return 0;
        }
        if (cmd == SC_RESTORE && g_IsMiniMode && !IsIconic(hWnd)) {
            QueueExitMiniPlayer();
            return 0;
        }
        break;
    }
    case WM_COPYDATA: {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (cds && cds->dwData == kCopyDataOpenAudioMagic && cds->lpData && cds->cbData >= sizeof(wchar_t)) {
            const size_t wcharCount = cds->cbData / sizeof(wchar_t);
            const auto* raw = static_cast<const wchar_t*>(cds->lpData);
            std::wstring path(raw, wcsnlen(raw, wcharCount));
            if (IsIconic(hWnd)) {
                ShowWindow(hWnd, SW_RESTORE);
            }
            SetForegroundWindow(hWnd);
            if (g_UI && !path.empty()) {
                g_UI->OpenStartupFile(path);
            }
            return TRUE;
        }
        break;
    }
    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        POINT dropPt{};
        DragQueryPoint(hDrop, &dropPt);
        const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> paths;
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0) continue;
            std::wstring buf(len + 1, L'\0');
            if (DragQueryFileW(hDrop, i, buf.data(), len + 1) > 0) {
                buf.resize(len);
                paths.push_back(std::move(buf));
            }
        }
        DragFinish(hDrop);
        if (g_UI && !paths.empty()) {
            g_UI->HandleDroppedPaths(paths, dropPt);
        }
        return 0;
    }
    case WM_NCCALCSIZE: {
        if (g_IsMiniMode && wParam == TRUE) {
            return 0;
        }
        break;
    }
    case WM_NCLBUTTONDBLCLK: {
        if (g_IsMiniMode && wParam == HTCAPTION) {
            ResetMiniPlayerSize(hWnd);
            return 0;
        }
        break;
    }
    case WM_LBUTTONDBLCLK: {
        if (g_IsMiniMode) {
            RECT crc{};
            GetClientRect(hWnd, &crc);
            const int clientW = crc.right - crc.left;
            const int clientH = crc.bottom - crc.top;
            const int cx = GET_X_LPARAM(lParam);
            const int cy = GET_Y_LPARAM(lParam);
            constexpr int kBottomZoneH = 72;
            const bool inTopBtns = (cx >= clientW - 104 && cy <= 36);
            const bool inBottom = (cy >= clientH - kBottomZoneH);
            const bool inRepeatModal = (g_UI && g_UI->IsRepeatModalOpen());
            const bool inQueueBody = (g_UI && g_UI->IsMiniQueueOpen() && [&]() {
                const RECT qr = g_UI->GetMiniQueueRect();
                return cx >= qr.left && cx <= qr.right && cy >= qr.top && cy <= qr.bottom &&
                       !(cy <= qr.top + 34 && cx < qr.right - 36);
            }());
            if (!inTopBtns && !inBottom && !inQueueBody && !inRepeatModal) {
                ResetMiniPlayerSize(hWnd);
                return 0;
            }
        }
        break;
    }
    case WM_NCHITTEST: {
        if (g_IsMiniMode) {
            RECT wr{};
            GetWindowRect(hWnd, &wr);
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);
            constexpr int kBorder = 8;
            const bool left = (x >= wr.left && x < wr.left + kBorder);
            const bool right = (x <= wr.right && x > wr.right - kBorder);
            const bool top = (y >= wr.top && y < wr.top + kBorder);
            const bool bottom = (y <= wr.bottom && y > wr.bottom - kBorder);
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;

            POINT pt{ x, y };
            ScreenToClient(hWnd, &pt);
            RECT crc{};
            GetClientRect(hWnd, &crc);
            const int clientW = crc.right - crc.left;
            const int clientH = crc.bottom - crc.top;

            if (g_UI && g_UI->IsRepeatModalOpen()) {
                return HTCLIENT;
            }

            if (pt.x >= clientW - 104 && pt.y <= 36) {
                return HTCLIENT;
            }

            if (g_UI && g_UI->IsMiniVolumeOpen()) {
                const RECT vr = g_UI->GetMiniVolumeRect();
                if (pt.x >= vr.left && pt.x <= vr.right && pt.y >= vr.top && pt.y <= vr.bottom) {
                    return HTCLIENT;
                }
            }

            if (g_UI && g_UI->IsMiniQueueOpen()) {
                const RECT qr = g_UI->GetMiniQueueRect();
                if (pt.x >= qr.left && pt.x <= qr.right && pt.y >= qr.top && pt.y <= qr.bottom) {
                    if (pt.y <= qr.top + 34 && pt.x < qr.right - 36) {
                        return HTCAPTION;
                    }
                    return HTCLIENT;
                }
            }

            constexpr int kBottomZoneH = 72;
            if (pt.y >= clientH - kBottomZoneH) {
                return HTCLIENT;
            }

            return HTCAPTION;
        }
        break;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        if (g_IsMiniMode) {
            mmi->ptMinTrackSize.x = 260;
            mmi->ptMinTrackSize.y = 260;
        } else {
            mmi->ptMinTrackSize.x = 760;
            mmi->ptMinTrackSize.y = 480;
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    EnablePerMonitorDpiAwareness();

    const std::wstring startupFile = ParseStartupAudioArg();

    HANDLE hSingleMutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
    if (hSingleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existingHwnd = nullptr;
        for (int attempt = 0; attempt < 20 && !existingHwnd; ++attempt) {
            existingHwnd = FindWindowW(kWindowClassName, nullptr);
            if (!existingHwnd) Sleep(50);
        }
        if (existingHwnd) {
            if (IsIconic(existingHwnd)) {
                ShowWindow(existingHwnd, SW_RESTORE);
            }
            SetForegroundWindow(existingHwnd);
            if (!startupFile.empty()) {
                COPYDATASTRUCT cds{};
                cds.dwData = kCopyDataOpenAudioMagic;
                cds.cbData = static_cast<DWORD>((startupFile.size() + 1) * sizeof(wchar_t));
                cds.lpData = const_cast<wchar_t*>(startupFile.c_str());
                DWORD_PTR res = 0;
                SendMessageTimeoutW(
                    existingHwnd,
                    WM_COPYDATA,
                    reinterpret_cast<WPARAM>(nullptr),
                    reinterpret_cast<LPARAM>(&cds),
                    SMTO_ABORTIFHUNG,
                    3000,
                    &res);
            }
        }
        CloseHandle(hSingleMutex);
        return 0;
    }

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    g_BgBrush = CreateSolidBrush(kDarkBgColorRef);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = g_BgBrush;
    wc.lpszClassName = kWindowClassName;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowW(
        wc.lpszClassName,
        L"MusicPlayer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        CW_USEDEFAULT, CW_USEDEFAULT, 1280, 780,
        nullptr, nullptr, wc.hInstance, nullptr);

    if (!hwnd) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        if (SUCCEEDED(comHr)) CoUninitialize();
        if (hSingleMutex) CloseHandle(hSingleMutex);
        return 1;
    }

    g_MainHwnd = hwnd;
    ApplyDarkDwmChrome(hwnd, true);
    DragAcceptFiles(hwnd, TRUE);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        ShutdownDwm();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        if (SUCCEEDED(comHr)) CoUninitialize();
        if (hSingleMutex) CloseHandle(hSingleMutex);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    AudioEngine audio;
    audio.Init();
    g_Audio = &audio;

    Library library;
    library.LoadIndex();
    library.LoadStats();
    // Normal restart loads tracks instantly from library.json with NO scan.
    // Only if a folder is already saved in library.json yet 0 tracks were loaded (empty/damaged cache),
    // recover tracks in the background and persist them immediately so future restarts are instant.
    library.StartAutoRestoreIfEmpty();

    TextureCache textures;
    textures.Init(g_pd3dDevice);
    g_Textures = &textures;

    ArtistPhotoService artistPhotos;
    artistPhotos.Init();

    MusicPlayerUI ui(audio, library, textures, artistPhotos);
    g_UI = &ui;
    ui.Init(hwnd);
    g_ImGuiReady = true;
    ui.SetWindowCallbacks(
        []() {
            if (g_MainHwnd) {
                if (!g_IsMiniMode) QueueEnterMiniPlayer();
                else ShowWindow(g_MainHwnd, SW_MINIMIZE);
            }
        },
        []() { if (g_MainHwnd) PostMessageW(g_MainHwnd, WM_CLOSE, 0, 0); });
    ui.SetMiniPlayerCallbacks(
        []() { QueueEnterMiniPlayer(); },
        []() { QueueExitMiniPlayer(); },
        []() { if (g_MainHwnd) MinimizeMiniPlayer(g_MainHwnd); },
        []() { if (g_MainHwnd) ToggleMiniAlwaysOnTop(g_MainHwnd); },
        []() { return g_MiniAlwaysOnTop; },
        []() { if (g_MainHwnd) ResetMiniPlayerSize(g_MainHwnd); });

    if (!startupFile.empty()) {
        ui.OpenStartupFile(startupFile);
    }

    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) {
                done = true;
            }
        }
        if (done) break;

        ProcessPendingModeAction(hwnd);
        RenderSingleFrame();
        ProcessPendingModeAction(hwnd);
    }

    g_ImGuiReady = false;
    g_UI = nullptr;
    g_Textures = nullptr;
    g_Audio = nullptr;
    ui.Shutdown();
    artistPhotos.Shutdown();
    library.CancelScan();
    library.FlushPendingSaves();
    if (library.ConsumePendingMainThreadSave() || library.HasTracks()) {
        library.SaveIndex();
    }
    audio.Shutdown();
    textures.Shutdown();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    ShutdownDwm();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (g_BgBrush) {
        DeleteObject(g_BgBrush);
        g_BgBrush = nullptr;
    }
    if (SUCCEEDED(comHr)) CoUninitialize();
    if (hSingleMutex) CloseHandle(hSingleMutex);
    return 0;
}
