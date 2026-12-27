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
        if (cmd == SC_MINIMIZE) {
            ShowWindow(hWnd, SW_MINIMIZE);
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
        mmi->ptMinTrackSize.x = 760;
        mmi->ptMinTrackSize.y = 480;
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
        []() { if (g_MainHwnd) ShowWindow(g_MainHwnd, SW_MINIMIZE); },
        []() { if (g_MainHwnd) PostMessageW(g_MainHwnd, WM_CLOSE, 0, 0); });

    // Double-click / CLI file launch: immediately add, play, and scan parent folder in background.
    const std::wstring startupFile = ParseStartupAudioArg();
    if (!startupFile.empty()) {
        ui.OpenStartupFile(startupFile);
    }

    constexpr float clearColorFull[4] = { 0.051f, 0.071f, 0.094f, 1.00f }; // #0D1218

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
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColorFull);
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

