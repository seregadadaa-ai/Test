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
bool g_IsMiniMode = false;
bool g_HasPendingMiniChange = false;
bool g_PendingMiniEnable = false;
bool g_PendingResetMiniSize = false;
RECT g_SavedMainRect{ 100, 100, 1380, 880 };
bool g_SavedMaximized = false;
constexpr int kMiniDefaultW = 340;
constexpr int kMiniDefaultH = 470;
constexpr int kMiniResizeBorder = 6;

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

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 0;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel{};
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    HRESULT res = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags,
        featureLevelArray, 2, D3D11_SDK_VERSION,
        &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED) {
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags,
            featureLevelArray, 2, D3D11_SDK_VERSION,
            &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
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

void SetWindowCornerRounding(HWND hwnd, bool rounded) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        constexpr DWORD DWMWA_WINDOW_CORNER_PREFERENCE = 33;
        const int preference = rounded ? 2 /* DWMWCP_ROUND */ : 0 /* DWMWCP_DEFAULT */;
        fn(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &preference, sizeof(preference));
    }
    FreeLibrary(dwm);
}

void ResizeSwapChainImmediate(HWND hwnd, UINT width, UINT height) {
    if (!g_pSwapChain || !g_pd3dDevice || !g_pd3dDeviceContext || width == 0 || height == 0) {
        return;
    }
    if (width == g_SwapChainW && height == g_SwapChainH && g_mainRenderTargetView) {
        return;
    }
    g_pd3dDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
    CleanupRenderTarget();
    if (SUCCEEDED(g_pSwapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) {
        g_SwapChainW = width;
        g_SwapChainH = height;
        CreateRenderTarget();
        g_ResizeWidth = 0;
        g_ResizeHeight = 0;
    } else {
        g_ResizeWidth = width;
        g_ResizeHeight = height;
    }
    (void)hwnd;
}

void SyncSwapChainSizeFromClient(HWND hwnd) {
    if (!hwnd) return;
    RECT crc{};
    if (GetClientRect(hwnd, &crc)) {
        const UINT cw = static_cast<UINT>(crc.right - crc.left);
        const UINT ch = static_cast<UINT>(crc.bottom - crc.top);
        if (cw > 0 && ch > 0) {
            ResizeSwapChainImmediate(hwnd, cw, ch);
        }
    }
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

void ApplyMiniModeWindow(HWND hwnd, bool enableMini) {
    if (!hwnd || g_IsMiniMode == enableMini) return;

    if (enableMini) {
        g_SavedMaximized = (IsZoomed(hwnd) != FALSE);
        if (g_SavedMaximized) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            if (GetWindowPlacement(hwnd, &wp)) {
                g_SavedMainRect = wp.rcNormalPosition;
            } else {
                GetWindowRect(hwnd, &g_SavedMainRect);
            }
            ShowWindow(hwnd, SW_RESTORE);
        } else {
            GetWindowRect(hwnd, &g_SavedMainRect);
        }

        const int cx = (g_SavedMainRect.left + g_SavedMainRect.right) / 2;
        const int cy = (g_SavedMainRect.top + g_SavedMainRect.bottom) / 2;

        g_IsMiniMode = true;
        SetWindowLongW(hwnd, GWL_STYLE, WS_POPUP | WS_MINIMIZEBOX | WS_VISIBLE);
        SetWindowCornerRounding(hwnd, true);
        SetWindowPos(
            hwnd,
            HWND_TOP,
            cx - kMiniDefaultW / 2,
            cy - kMiniDefaultH / 2,
            kMiniDefaultW,
            kMiniDefaultH,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SyncSwapChainSizeFromClient(hwnd);
    } else {
        g_IsMiniMode = false;
        SetWindowLongW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowCornerRounding(hwnd, false);
        const int w = g_SavedMainRect.right - g_SavedMainRect.left;
        const int h = g_SavedMainRect.bottom - g_SavedMainRect.top;
        SetWindowPos(
            hwnd,
            HWND_TOP,
            g_SavedMainRect.left,
            g_SavedMainRect.top,
            w > 760 ? w : 1280,
            h > 480 ? h : 780,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        if (g_SavedMaximized) {
            ShowWindow(hwnd, SW_MAXIMIZE);
        }
        SyncSwapChainSizeFromClient(hwnd);
    }
}

void ResetMiniWindowSize(HWND hwnd) {
    if (!hwnd || !g_IsMiniMode) return;
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    SetWindowPos(
        hwnd,
        nullptr,
        cx - kMiniDefaultW / 2,
        cy - kMiniDefaultH / 2,
        kMiniDefaultW,
        kMiniDefaultH,
        SWP_NOZORDER | SWP_FRAMECHANGED);
    SyncSwapChainSizeFromClient(hwnd);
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
    // 8-way resize borders FIRST in mini-player mode so edges & corners always resize smoothly.
    if (msg == WM_NCHITTEST && g_IsMiniMode) {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        RECT rc{};
        GetWindowRect(hWnd, &rc);

        const bool left   = (pt.x >= rc.left && pt.x < rc.left + kMiniResizeBorder);
        const bool right  = (pt.x <= rc.right && pt.x > rc.right - kMiniResizeBorder);
        const bool top    = (pt.y >= rc.top && pt.y < rc.top + kMiniResizeBorder);
        const bool bottom = (pt.y <= rc.bottom && pt.y > rc.bottom - kMiniResizeBorder);

        if (top && left)     return HTTOPLEFT;
        if (top && right)    return HTTOPRIGHT;
        if (bottom && left)  return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left)            return HTLEFT;
        if (right)           return HTRIGHT;
        if (top)             return HTTOP;
        if (bottom)          return HTBOTTOM;
        return HTCLIENT;
    }

    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) {
        return true;
    }

    switch (msg) {
    case WM_SIZE: {
        if (wParam == SIZE_MINIMIZED) return 0;
        RECT crc{};
        if (GetClientRect(hWnd, &crc)) {
            const UINT cw = static_cast<UINT>(crc.right - crc.left);
            const UINT ch = static_cast<UINT>(crc.bottom - crc.top);
            if (cw > 0 && ch > 0) {
                ResizeSwapChainImmediate(hWnd, cw, ch);
                return 0;
            }
        }
        g_ResizeWidth = LOWORD(lParam);
        g_ResizeHeight = HIWORD(lParam);
        return 0;
    }
    case WM_SYSCOMMAND: {
        const WPARAM cmd = (wParam & 0xFFF0);
        if (cmd == SC_KEYMENU) return 0;
        // Intercept titlebar minimize "—" button to switch into the floating mini-player instead of hiding to taskbar.
        if (cmd == SC_MINIMIZE && !g_IsMiniMode && g_UI) {
            g_UI->EnterMiniMode();
            return 0;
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
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        if (g_IsMiniMode) {
            mmi->ptMinTrackSize.x = 280;
            mmi->ptMinTrackSize.y = 390;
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
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    HBRUSH darkBrush = CreateSolidBrush(RGB(15, 20, 26));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = darkBrush;
    wc.lpszClassName = L"MusicPlayerDX11Class";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowW(
        wc.lpszClassName,
        L"MusicPlayer",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1280, 780,
        nullptr, nullptr, wc.hInstance, nullptr);

    if (!hwnd) {
        if (darkBrush) DeleteObject(darkBrush);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        if (SUCCEEDED(comHr)) CoUninitialize();
        return 1;
    }

    g_MainHwnd = hwnd;
    EnableDarkTitleBar(hwnd);
    DragAcceptFiles(hwnd, TRUE);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        DestroyWindow(hwnd);
        if (darkBrush) DeleteObject(darkBrush);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        if (SUCCEEDED(comHr)) CoUninitialize();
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

    Library library;
    library.LoadIndex();
    library.LoadStats();

    TextureCache textures;
    textures.Init(g_pd3dDevice);

    ArtistPhotoService artistPhotos;
    artistPhotos.Init();

    MusicPlayerUI ui(audio, library, textures, artistPhotos);
    g_UI = &ui;
    ui.Init(hwnd);
    ui.SetWindowCallbacks(
        [](bool enableMini) {
            g_HasPendingMiniChange = true;
            g_PendingMiniEnable = enableMini;
        },
        []() {
            g_PendingResetMiniSize = true;
        },
        []() { if (g_MainHwnd) ShowWindow(g_MainHwnd, SW_MINIMIZE); },
        []() { if (g_MainHwnd) PostMessageW(g_MainHwnd, WM_CLOSE, 0, 0); });

    // Double-click / CLI file launch: immediately add, play, and scan parent folder in background.
    const std::wstring startupFile = ParseStartupAudioArg();
    if (!startupFile.empty()) {
        ui.OpenStartupFile(startupFile);
    }

    constexpr float clearColorFull[4] = { 0.051f, 0.071f, 0.094f, 1.00f }; // #0D1218
    constexpr float clearColorMini[4] = { 0.075f, 0.102f, 0.133f, 1.00f }; // #131A22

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

        // Apply mini-player Win32 style & size transitions cleanly BETWEEN frames (never mid-ImGui frame)
        if (g_HasPendingMiniChange) {
            g_HasPendingMiniChange = false;
            ApplyMiniModeWindow(hwnd, g_PendingMiniEnable);
        }
        if (g_PendingResetMiniSize) {
            g_PendingResetMiniSize = false;
            ResetMiniWindowSize(hwnd);
        }

        // In mini-player mode, verify GetClientRect every frame so borderless resizing NEVER leaves black bars
        if (g_IsMiniMode) {
            RECT crc{};
            if (GetClientRect(hwnd, &crc)) {
                const UINT cw = static_cast<UINT>(crc.right - crc.left);
                const UINT ch = static_cast<UINT>(crc.bottom - crc.top);
                if (cw > 0 && ch > 0 && (cw != g_SwapChainW || ch != g_SwapChainH)) {
                    g_ResizeWidth = cw;
                    g_ResizeHeight = ch;
                }
            }
        }

        if (g_ResizeWidth != 0 && g_ResizeHeight != 0) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_SwapChainW = g_ResizeWidth;
            g_SwapChainH = g_ResizeHeight;
            g_ResizeWidth = 0;
            g_ResizeHeight = 0;
            CreateRenderTarget();
        }

        textures.PumpUploads(6);

        if (audio.ConsumeTrackEnded()) {
            ui.OnTrackEnded();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ui.Render();

        ImGui::Render();
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, g_IsMiniMode ? clearColorMini : clearColorFull);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        g_pSwapChain->Present(1, 0);
    }

    g_UI = nullptr;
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
    if (darkBrush) DeleteObject(darkBrush);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (SUCCEEDED(comHr)) CoUninitialize();
    return 0;
}

