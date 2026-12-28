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
bool g_IsFlipSwapChain = false;
bool g_IsSizingOrMoving = false;
HBRUSH g_BgBrush = nullptr;
constexpr UINT_PTR kResizeTimerId = 1001;
constexpr ULONG_PTR kCopyDataOpenAudioMagic = 0x4D504C59ULL; // "MPLY"
constexpr const wchar_t* kWindowClassName = L"MusicPlayerDX11Class";
constexpr const wchar_t* kSingleInstanceMutexName = L"Local\\MusicPlayerDX11_SingleInstanceMutex";
constexpr float kClearColorFull[4] = { 0.059f, 0.090f, 0.141f, 1.00f }; // #0F1724
bool g_IsMiniMode = false;
constexpr int kMiniDefaultW = 340;
constexpr int kMiniDefaultH = 340;
bool g_MiniAlwaysOnTop = true;
RECT g_SavedMainRect{ 100, 100, 1380, 880 };
bool g_SavedMainMaximized = false;
LONG_PTR g_SavedMainStyle = WS_OVERLAPPEDWINDOW;
RECT g_SavedMiniRect{ 0, 0, 0, 0 };
bool g_HasSavedMiniRect = false;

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

void RenderSingleFrame() {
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
        if (targetW != g_SwapChainW || targetH != g_SwapChainH || !g_mainRenderTargetView) {
            g_pd3dDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
            CleanupRenderTarget();
            if (SUCCEEDED(g_pSwapChain->ResizeBuffers(0, targetW, targetH, DXGI_FORMAT_UNKNOWN, 0))) {
                g_SwapChainW = targetW;
                g_SwapChainH = targetH;
            }
            CreateRenderTarget();
        }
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

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    g_UI->Render();

    ImGui::Render();
    if (g_mainRenderTargetView) {
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, kClearColorFull);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_pSwapChain->Present(1, 0);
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

void EnableDarkTitleBar(HWND hwnd) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        BOOL dark = TRUE;
        constexpr DWORD DWMWA_USE_IMMERSIVE_DARK_MODE_NEW = 20;
        constexpr DWORD DWMWA_USE_IMMERSIVE_DARK_MODE_OLD = 19;
        if (FAILED(fn(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_NEW, &dark, sizeof(dark)))) {
            fn(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &dark, sizeof(dark));
        }
    }
    FreeLibrary(dwm);
}

void SetWindowRoundedCorners(HWND hwnd, bool rounded) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        constexpr DWORD DWMWA_WINDOW_CORNER_PREFERENCE = 33;
        const DWORD pref = rounded ? 2u /* DWMWCP_ROUND */ : 0u /* DWMWCP_DEFAULT */;
        fn(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
    }
    FreeLibrary(dwm);
}

void EnterMiniPlayerMode(HWND hwnd) {
    if (!hwnd || g_IsMiniMode) return;

    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (GetWindowPlacement(hwnd, &wp)) {
        g_SavedMainMaximized = (IsZoomed(hwnd) != FALSE) || (wp.showCmd == SW_SHOWMAXIMIZED);
        g_SavedMainRect = wp.rcNormalPosition;
    } else {
        GetWindowRect(hwnd, &g_SavedMainRect);
        g_SavedMainMaximized = (IsZoomed(hwnd) != FALSE);
    }

    // Validate saved normal rect so returning from mini-player never restores to a tiny size
    if ((g_SavedMainRect.right - g_SavedMainRect.left) < 760 ||
        (g_SavedMainRect.bottom - g_SavedMainRect.top) < 480) {
        RECT wa{};
        HMONITOR hm = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (hm && GetMonitorInfoW(hm, &mi)) {
            wa = mi.rcWork;
        } else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
            wa = RECT{ 0, 0, 1280, 780 };
        }
        const int dw = std::min(1280, static_cast<int>(wa.right - wa.left));
        const int dh = std::min(780, static_cast<int>(wa.bottom - wa.top));
        g_SavedMainRect.left = wa.left + ((wa.right - wa.left) - dw) / 2;
        g_SavedMainRect.top = wa.top + ((wa.bottom - wa.top) - dh) / 2;
        g_SavedMainRect.right = g_SavedMainRect.left + dw;
        g_SavedMainRect.bottom = g_SavedMainRect.top + dh;
    }

    // Strip WS_MAXIMIZE/WS_MINIMIZE so ExitMiniPlayerMode can reliably re-maximize via ShowWindow
    LONG_PTR rawStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
    rawStyle &= ~(WS_MAXIMIZE | WS_MINIMIZE);
    if ((rawStyle & WS_OVERLAPPEDWINDOW) != WS_OVERLAPPEDWINDOW) {
        rawStyle |= WS_OVERLAPPEDWINDOW;
    }
    g_SavedMainStyle = rawStyle;

    if (g_SavedMainMaximized) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    // Borderless frame with native WS_THICKFRAME so mouse edge/corner resizing stays buttery smooth
    LONG_PTR miniStyle = (WS_POPUP | WS_THICKFRAME | WS_VISIBLE);
    SetWindowLongPtrW(hwnd, GWL_STYLE, miniStyle);

    int mw = kMiniDefaultW;
    int mh = kMiniDefaultH;
    if (g_HasSavedMiniRect) {
        const int savedW = g_SavedMiniRect.right - g_SavedMiniRect.left;
        const int savedH = g_SavedMiniRect.bottom - g_SavedMiniRect.top;
        if (savedW >= 260 && savedH >= 260) {
            mw = savedW;
            mh = savedH;
        }
    }

    RECT workArea{};
    HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        workArea = mi.rcWork;
    } else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
        workArea = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }

    const int workW = std::max(mw, static_cast<int>(workArea.right - workArea.left));
    const int workH = std::max(mh, static_cast<int>(workArea.bottom - workArea.top));
    mw = std::min(mw, workW);
    mh = std::min(mh, workH);
    const int mx = workArea.left + (workW - mw) / 2;
    const int my = workArea.top + (workH - mh) / 2;

    g_IsMiniMode = true;
    if (g_UI) {
        g_UI->SetMiniModeActive(true);
    }
    SetWindowRoundedCorners(hwnd, true);
    SetWindowPos(
        hwnd,
        g_MiniAlwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
        mx, my, mw, mh,
        SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    RECT actual{};
    if (GetWindowRect(hwnd, &actual)) {
        g_SavedMiniRect = actual;
        g_HasSavedMiniRect = true;
    }
    RECT crc{};
    if (GetClientRect(hwnd, &crc) && crc.right > crc.left && crc.bottom > crc.top) {
        g_ResizeWidth = static_cast<UINT>(crc.right - crc.left);
        g_ResizeHeight = static_cast<UINT>(crc.bottom - crc.top);
    }
    RenderSingleFrame();
}

void ExitMiniPlayerMode(HWND hwnd) {
    if (!hwnd || !g_IsMiniMode) return;

    GetWindowRect(hwnd, &g_SavedMiniRect);
    g_HasSavedMiniRect = true;

    g_IsMiniMode = false;
    if (g_UI) {
        g_UI->SetMiniModeActive(false);
    }

    // Restore clean non-maximized overlapped style first so Win32 never treats the mini rect as maximized
    LONG_PTR restoreStyle = (g_SavedMainStyle & ~(WS_MAXIMIZE | WS_MINIMIZE)) | WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    SetWindowLongPtrW(hwnd, GWL_STYLE, restoreStyle);
    SetWindowRoundedCorners(hwnd, true);

    const int w = std::max(760, static_cast<int>(g_SavedMainRect.right - g_SavedMainRect.left));
    const int h = std::max(480, static_cast<int>(g_SavedMainRect.bottom - g_SavedMainRect.top));
    SetWindowPos(
        hwnd,
        HWND_NOTOPMOST,
        g_SavedMainRect.left,
        g_SavedMainRect.top,
        w, h,
        SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);

    if (g_SavedMainMaximized) {
        ShowWindow(hwnd, SW_SHOWMAXIMIZED);
        // Safety fallback if window manager ignored SW_SHOWMAXIMIZED right after style swap
        RECT curWr{};
        if (!IsZoomed(hwnd) && GetWindowRect(hwnd, &curWr) && (curWr.right - curWr.left) < 760) {
            HMONITOR hm = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (hm && GetMonitorInfoW(hm, &mi)) {
                const RECT& wa = mi.rcWork;
                SetWindowPos(hwnd, HWND_NOTOPMOST, wa.left, wa.top,
                    wa.right - wa.left, wa.bottom - wa.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            }
        }
    } else {
        ShowWindow(hwnd, SW_SHOWNORMAL);
    }

    SetForegroundWindow(hwnd);
    UpdateWindow(hwnd);

    RECT crc{};
    if (GetClientRect(hwnd, &crc) && crc.right > crc.left && crc.bottom > crc.top) {
        g_ResizeWidth = static_cast<UINT>(crc.right - crc.left);
        g_ResizeHeight = static_cast<UINT>(crc.bottom - crc.top);
    }
    RenderSingleFrame();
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
    SetWindowPos(
        hwnd,
        g_MiniAlwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, kMiniDefaultW, kMiniDefaultH,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    GetWindowRect(hwnd, &g_SavedMiniRect);
    g_HasSavedMiniRect = true;
}

void EnablePerMonitorDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using SetDpiContextFn = BOOL(WINAPI*)(HANDLE);
        auto setCtx = reinterpret_cast<SetDpiContextFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setCtx) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (DPI_AWARENESS_CONTEXT)-4
            if (setCtx(reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-4)))) {
                return;
            }
            // Fallback to PER_MONITOR_AWARE (-3)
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
        if (g_ImGuiReady && !g_InRenderFrame && !IsIconic(hWnd)) {
            RenderSingleFrame();
        }
        return 0;
    }
    case WM_SHOWWINDOW:
        if (wParam == TRUE && g_ImGuiReady && !g_InRenderFrame && !IsIconic(hWnd)) {
            RECT crc{};
            if (GetClientRect(hWnd, &crc) && crc.right > crc.left && crc.bottom > crc.top) {
                g_ResizeWidth = static_cast<UINT>(crc.right - crc.left);
                g_ResizeHeight = static_cast<UINT>(crc.bottom - crc.top);
            }
            RenderSingleFrame();
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE && g_ImGuiReady && !g_InRenderFrame && !IsIconic(hWnd)) {
            RenderSingleFrame();
        }
        break;
    case WM_ENTERSIZEMOVE:
        g_IsSizingOrMoving = true;
        SetTimer(hWnd, kResizeTimerId, 16, nullptr);
        return 0;
    case WM_MOVE:
        if (g_IsMiniMode) {
            RECT wr{};
            if (GetWindowRect(hWnd, &wr)) {
                g_SavedMiniRect = wr;
                g_HasSavedMiniRect = true;
            }
        }
        return 0;
    case WM_EXITSIZEMOVE:
        g_IsSizingOrMoving = false;
        KillTimer(hWnd, kResizeTimerId);
        if (g_IsMiniMode) {
            RECT wr{};
            if (GetWindowRect(hWnd, &wr)) {
                g_SavedMiniRect = wr;
                g_HasSavedMiniRect = true;
            }
        }
        RenderSingleFrame();
        return 0;
    case WM_TIMER:
        if (wParam == kResizeTimerId) {
            if (!g_IsMiniMode || g_ResizeWidth != 0 || g_ResizeHeight != 0) {
                RenderSingleFrame();
            }
            return 0;
        }
        break;
    case WM_SIZE: {
        if (wParam == SIZE_MINIMIZED) return 0;
        const UINT newW = LOWORD(lParam);
        const UINT newH = HIWORD(lParam);
        if (newW > 0 && newH > 0) {
            g_ResizeWidth = newW;
            g_ResizeHeight = newH;
            if (g_ImGuiReady && !g_InRenderFrame && !IsIconic(hWnd)) {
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
                EnterMiniPlayerMode(hWnd);
            } else {
                ShowWindow(hWnd, SW_MINIMIZE);
            }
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
        // In borderless mini-player mode, remove the OS non-client top caption strip so cover fills 100% edge-to-edge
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

            // If RepeatCount modal is open over mini-player, keep entire window client area interactive
            if (g_UI && g_UI->IsRepeatModalOpen()) {
                return HTCLIENT;
            }

            // Interactive top-right corner buttons (3 buttons: "-" minimize, "□" restore full player, "×" close app)
            if (pt.x >= clientW - 104 && pt.y <= 36) {
                return HTCLIENT;
            }

            // Floating volume slider overlay stays interactive
            if (g_UI && g_UI->IsMiniVolumeOpen()) {
                const RECT vr = g_UI->GetMiniVolumeRect();
                if (pt.x >= vr.left && pt.x <= vr.right && pt.y >= vr.top && pt.y <= vr.bottom) {
                    return HTCLIENT;
                }
            }

            // Queue overlay: top header (left of X) drags window, scroll area and X stay interactive
            if (g_UI && g_UI->IsMiniQueueOpen()) {
                const RECT qr = g_UI->GetMiniQueueRect();
                if (pt.x >= qr.left && pt.x <= qr.right && pt.y >= qr.top && pt.y <= qr.bottom) {
                    if (pt.y <= qr.top + 34 && pt.x < qr.right - 36) {
                        return HTCAPTION;
                    }
                    return HTCLIENT;
                }
            }

            // Bottom progress bar and playback controls remain clickable
            constexpr int kBottomZoneH = 72;
            if (pt.y >= clientH - kBottomZoneH) {
                return HTCLIENT;
            }

            // Everything else (entire cover and background) drags window natively via Windows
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

    // Single-Instance guard: if already running, forward Unicode path via WM_COPYDATA and activate existing window.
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

    g_BgBrush = CreateSolidBrush(RGB(15, 23, 36)); // #0F1724 solid opaque background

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
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1280, 780,
        nullptr, nullptr, wc.hInstance, nullptr);

    if (!hwnd) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        if (SUCCEEDED(comHr)) CoUninitialize();
        if (hSingleMutex) CloseHandle(hSingleMutex);
        return 1;
    }

    g_MainHwnd = hwnd;
    EnableDarkTitleBar(hwnd);
    DragAcceptFiles(hwnd, TRUE);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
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
        []() { if (g_MainHwnd) { if (!g_IsMiniMode) EnterMiniPlayerMode(g_MainHwnd); else ShowWindow(g_MainHwnd, SW_MINIMIZE); } },
        []() { if (g_MainHwnd) PostMessageW(g_MainHwnd, WM_CLOSE, 0, 0); });
    ui.SetMiniPlayerCallbacks(
        []() { if (g_MainHwnd) EnterMiniPlayerMode(g_MainHwnd); },
        []() { if (g_MainHwnd) ExitMiniPlayerMode(g_MainHwnd); },
        []() { if (g_MainHwnd) MinimizeMiniPlayer(g_MainHwnd); },
        []() { if (g_MainHwnd) ToggleMiniAlwaysOnTop(g_MainHwnd); },
        []() { return g_MiniAlwaysOnTop; },
        []() { if (g_MainHwnd) ResetMiniPlayerSize(g_MainHwnd); });

    // Double-click / CLI file launch: immediately add, play, and scan parent folder in background.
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

        RenderSingleFrame();
    }

    g_ImGuiReady = false;
    g_UI = nullptr;
    g_Textures = nullptr;
    g_Audio = nullptr;
    ui.Shutdown();
    artistPhotos.Shutdown();
    library.CancelScan();
    audio.Shutdown();
    textures.Shutdown();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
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
