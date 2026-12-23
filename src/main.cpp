#include <windows.h>

#include <algorithm>
#include <d3d11.h>
#include <dwmapi.h>

#include "app.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "proc.h"
#include "settings.h"
#include "ui_kit.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static UINT g_resizeW = 0, g_resizeH = 0;
static bool g_rebuildFonts = false;

static void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
}

static void CleanupRenderTarget() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

static bool CreateDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;  // flip model: frames are paced by the compositor at the display rate
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                               &g_swap, &g_device, &got, &g_context);
    if (FAILED(hr)) {
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;  // older systems without the flip model
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap,
                                           &g_device, &got, &g_context);
    }
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap,
                                           &g_device, &got, &g_context);
    if (FAILED(hr)) return false;
    CreateRenderTarget();
    return true;
}

static void CleanupDevice() {
    CleanupRenderTarget();
    if (g_swap) g_swap->Release();
    if (g_context) g_context->Release();
    if (g_device) g_device->Release();
}

// While a job runs, the PC does not go to sleep by itself, and Windows shows the reason before it shuts down.
static void GuardJob(HWND hwnd) {
    static bool guarded = false;
    bool busy = app::Busy();
    if (busy == guarded) return;
    guarded = busy;
    SetThreadExecutionState(busy ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
    if (busy) ShutdownBlockReasonCreate(hwnd, L"A job is running. Stopping a flash can leave the phone unable to start.");
    else ShutdownBlockReasonDestroy(hwnd);
}

static LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                g_resizeW = LOWORD(lp);
                g_resizeH = HIWORD(lp);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            // The smallest size the layout is made for, at the interface scale, but never larger than the screen.
            auto* mm = (MINMAXINFO*)lp;
            LONG w = (LONG)(600 * ui::g_scale), h = (LONG)(500 * ui::g_scale);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                w = (std::min)(w, (LONG)(mi.rcWork.right - mi.rcWork.left));
                h = (std::min)(h, (LONG)(mi.rcWork.bottom - mi.rcWork.top));
            }
            mm->ptMinTrackSize.x = w;
            mm->ptMinTrackSize.y = h;
            return 0;
        }
        case WM_DPICHANGED: {
            ui::g_dpi = HIWORD(wp) / 96.0f;
            ui::UpdateScale();
            g_rebuildFonts = true;
            RECT* r = (RECT*)lp;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_CLOSE:
            if (!app::RequestClose()) {
                // The question is drawn in the window, which can be minimized or behind others.
                if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
                return 0;
            }
            break;
        case WM_QUERYENDSESSION:
            return !app::Busy();
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HANDLE single = CreateMutexW(nullptr, TRUE, L"LOS-Xiaomi17Ultra-Flasher");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"LOSXiaomi17UltraFlasher", nullptr);
        if (other) SetForegroundWindow(other);
        return 0;
    }
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, WndProc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)), LoadCursorW(nullptr, IDC_ARROW),
                   nullptr, nullptr, L"LOSXiaomi17UltraFlasher", nullptr};
    RegisterClassExW(&wc);
    POINT origin{0, 0};
    HMONITOR mon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    Settings saved = LoadSettings();
    ui::g_userScale = saved.uiScale / 100.0f;
    ui::g_fontScale = saved.fontScale / 100.0f;
    ui::g_dpi = ImGui_ImplWin32_GetDpiScaleForMonitor(mon);
    ui::UpdateScale();
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = (std::min)((int)(1180 * ui::g_scale), (int)(wa.right - wa.left));
    int h = (std::min)((int)(760 * ui::g_scale), (int)(wa.bottom - wa.top));
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"LOS Xiaomi 17 Ultra Flasher", WS_OVERLAPPEDWINDOW,
                              wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2, w, h, nullptr, nullptr,
                              inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));  // DWMWA_USE_IMMERSIVE_DARK_MODE
    COLORREF caption = RGB(0x0a, 0x0b, 0x0d);
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));  // DWMWA_CAPTION_COLOR, Windows 11
    if (!CreateDevice(hwnd)) {
        CleanupDevice();
        MessageBoxW(nullptr, L"Direct3D 11 is not available on this PC.", L"LOS Xiaomi 17 Ultra Flasher", MB_ICONERROR);
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);
    ui::g_dpi = ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    ui::UpdateScale();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ui::LoadFonts();
    ui::ApplyStyle();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    app::Init(hwnd);

    bool done = false;
    while (!done) {
        MSG msg;
        // In front: render every display refresh, paced by Present's vsync. In the background: about 60 frames a second.
        bool front = GetForegroundWindow() == hwnd;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, front ? 0 : 16, QS_ALLINPUT);
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;
        GuardJob(hwnd);
        if (IsIconic(hwnd)) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
            continue;
        }
        if (g_resizeW) {
            CleanupRenderTarget();
            g_swap->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            CreateRenderTarget();
        }
        if (g_rebuildFonts || ui::g_styleDirty) {
            g_rebuildFonts = false;
            ui::g_styleDirty = false;
            ui::ApplyStyle();
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        app::Frame();
        ImGui::Render();
        const float clear[4] = {0x0a / 255.f, 0x0b / 255.f, 0x0d / 255.f, 1};
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_context->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swap->Present(1, 0);
    }
    if (app::Busy()) StopProcesses();
    app::Shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    DestroyWindow(hwnd);
    if (single) CloseHandle(single);
    return 0;
}
