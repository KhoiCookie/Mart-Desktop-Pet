// Mart desktop pet - Win32 host.
//
// A borderless, transparent, always-on-top, click-through layered window covers
// the whole virtual desktop. The simulation (mart_sim.h) decides what happens,
// the software renderer (mart_gfx.h) draws it into a DIB, and
// UpdateLayeredWindowIndirect pushes only the changed rectangle to the screen.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <shellapi.h>
#include <mmsystem.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "mart_gfx.h"

using namespace mart;

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT ID_TOGGLE = 1001, ID_QUIT = 1002, ID_ADD_MART = 1003;
constexpr int HOTKEY_QUIT = 1, HOTKEY_ADD_MART = 2;
constexpr const char* kClass = "MartOverlayWindow";

HWND g_hwnd = nullptr;
HDC g_memDC = nullptr;
HBITMAP g_dib = nullptr, g_oldBmp = nullptr;
uint32_t* g_bits = nullptr;
int g_vx = 0, g_vy = 0, g_w = 0, g_h = 0;

bool g_running = true;
bool g_hitsEnabled = true;
bool g_needResize = false;
bool g_fullUpdate = false;  // --full : always push the whole surface (debug fallback)
UINT g_taskbarCreated = 0;
NOTIFYICONDATAA g_nid{};
HICON g_icon = nullptr;

Sprite g_sprite;
Sprite g_mergeSprite;
Canvas g_canvas;
Sim g_sim;

// ---------------------------------------------------------------------------
bool loadSprite(int id, Sprite& sprite) {
    HRSRC r = FindResourceA(nullptr, MAKEINTRESOURCEA(id), reinterpret_cast<LPCSTR>(RT_RCDATA));
    if (!r) return false;
    HGLOBAL h = LoadResource(nullptr, r);
    if (!h) return false;
    const void* p = LockResource(h);
    DWORD n = SizeofResource(nullptr, r);
    return p && parseSprite(static_cast<const uint8_t*>(p), n, sprite);
}

void destroySurface() {
    if (g_memDC) {
        if (g_oldBmp) SelectObject(g_memDC, g_oldBmp);
        DeleteDC(g_memDC);
        g_memDC = nullptr;
    }
    if (g_dib) { DeleteObject(g_dib); g_dib = nullptr; }
    g_bits = nullptr;
    g_oldBmp = nullptr;
}

bool createSurface() {
    destroySurface();
    g_vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    g_vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    g_w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    g_h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (g_w <= 0 || g_h <= 0) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = g_w;
    bmi.bmiHeader.biHeight = -g_h;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(nullptr);
    g_memDC = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    void* bits = nullptr;
    g_dib = CreateDIBSection(g_memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!g_dib || !bits) return false;
    g_oldBmp = static_cast<HBITMAP>(SelectObject(g_memDC, g_dib));
    g_bits = static_cast<uint32_t*>(bits);
    std::memset(g_bits, 0, (size_t)g_w * g_h * 4);

    g_canvas = Canvas{};
    g_canvas.px = g_bits;
    g_canvas.w = g_w;
    g_canvas.h = g_h;
    g_canvas.ox = (float)g_vx;
    g_canvas.oy = (float)g_vy;
    return true;
}

void present(const IRect* dirty) {
    POINT dst{g_vx, g_vy}, src{0, 0};
    SIZE sz{g_w, g_h};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UPDATELAYEREDWINDOWINFO u{};
    u.cbSize = sizeof(u);
    u.hdcDst = nullptr;
    u.pptDst = &dst;
    u.psize = &sz;
    u.hdcSrc = g_memDC;
    u.pptSrc = &src;
    u.crKey = 0;
    u.pblend = &bf;
    u.dwFlags = ULW_ALPHA;
    RECT rc{};
    if (dirty && !g_fullUpdate) {
        rc = {dirty->l, dirty->t, dirty->r, dirty->b};
        u.prcDirty = &rc;
    }
    UpdateLayeredWindowIndirect(g_hwnd, &u);
}

Rect monitorRectAt(POINT p) {
    HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfo(m, &mi);
    return Rect{(float)mi.rcMonitor.left, (float)mi.rcMonitor.top, (float)mi.rcMonitor.right, (float)mi.rcMonitor.bottom};
}

// Tray icon built from Mart's first frame.
HICON makeIcon() {
    const int N = 32;
    std::vector<uint32_t> buf((size_t)N * N, 0);
    Canvas c;
    c.px = buf.data(); c.w = N; c.h = N;
    float dw = (float)N, dh = N * (float)g_sprite.h / g_sprite.w;
    c.sprite(g_sprite, 0, N * 0.5f, N * 0.5f, dw, dh, 0.f, 1.f);

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = N;
    bi.bV5Height = -N;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000; bi.bV5GreenMask = 0x0000FF00; bi.bV5BlueMask = 0x000000FF; bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!color || !bits) return LoadIcon(nullptr, IDI_APPLICATION);
    uint32_t* d = static_cast<uint32_t*>(bits);
    for (int i = 0; i < N * N; ++i) {  // icons want straight (un-premultiplied) alpha
        uint32_t p = buf[i], a = p >> 24;
        if (!a) { d[i] = 0; continue; }
        uint32_t r = std::min(255u, ((p >> 16) & 255) * 255 / a);
        uint32_t g = std::min(255u, ((p >> 8) & 255) * 255 / a);
        uint32_t b = std::min(255u, (p & 255) * 255 / a);
        d[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    HBITMAP mask = CreateBitmap(N, N, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return icon ? icon : LoadIcon(nullptr, IDI_APPLICATION);
}

void addTrayIcon() {
    std::memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_icon;
    std::strcpy(g_nid.szTip, "Mart (right-click for menu, Ctrl+Alt+Q to quit)");
    Shell_NotifyIconA(NIM_ADD, &g_nid);
}

void showTrayMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING | (g_hitsEnabled ? MF_CHECKED : 0), ID_TOGGLE, "Mart hits the cursor");
    AppendMenuA(m, MF_STRING, ID_ADD_MART, "Open another Mart  (Ctrl+Alt+M)");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, ID_QUIT, "Quit Mart  (Ctrl+Alt+Q)");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
    PostMessage(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated && g_taskbarCreated) { addTrayIcon(); return 0; }  // explorer restarted
    switch (msg) {
        case WM_HOTKEY:
            if (wp == HOTKEY_QUIT) g_running = false;
            else if (wp == HOTKEY_ADD_MART) { POINT p; GetCursorPos(&p); g_sim.addMart(V2((float)p.x, (float)p.y - g_sim.drawH())); }
            return 0;
        case WM_TRAY:
            if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP || lp == WM_CONTEXTMENU) showTrayMenu();
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == ID_TOGGLE) g_hitsEnabled = !g_hitsEnabled;
            else if (LOWORD(wp) == ID_ADD_MART) { POINT p; GetCursorPos(&p); g_sim.addMart(V2((float)p.x, (float)p.y - g_sim.drawH())); }
            else if (LOWORD(wp) == ID_QUIT) g_running = false;
            return 0;
        case WM_DISPLAYCHANGE:
            g_needResize = true;
            return 0;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProc(h, msg, wp, lp);
}

void makeDpiAware() {
    // The embedded manifest already asks for per-monitor-v2; this is the fallback.
    HMODULE u = GetModuleHandleA("user32.dll");
    using Fn = BOOL(WINAPI*)(HANDLE);
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(u, "SetProcessDpiAwarenessContext")));
    if (fn && fn(reinterpret_cast<HANDLE>(-4))) return;
    SetProcessDPIAware();
}

double nowSeconds() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

}  // namespace

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR cmdLine, int) {
    makeDpiAware();
    if (cmdLine && std::strstr(cmdLine, "--full")) g_fullUpdate = true;

    if (!loadSprite(1, g_sprite) || !loadSprite(2, g_mergeSprite)) {
        MessageBoxA(nullptr, "Could not load Mart's sprite frames from the executable.", "Mart", MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kClass;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExA(&wc);

    g_hwnd = CreateWindowExA(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             kClass, "Mart", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd || !createSurface()) {
        MessageBoxA(nullptr, "Could not create the overlay window.", "Mart", MB_ICONERROR);
        return 1;
    }
    SetWindowPos(g_hwnd, HWND_TOPMOST, g_vx, g_vy, g_w, g_h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    present(nullptr);

    g_taskbarCreated = RegisterWindowMessageA("TaskbarCreated");
    RegisterHotKey(g_hwnd, HOTKEY_QUIT, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'Q');
    RegisterHotKey(g_hwnd, HOTKEY_ADD_MART, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'M');
    g_icon = makeIcon();
    addTrayIcon();

    timeBeginPeriod(1);

    POINT cp;
    GetCursorPos(&cp);
    float scale = clampf((float)GetSystemMetrics(SM_CYSCREEN) / 1080.f, 0.6f, 3.f);
    g_sim.init(scale, monitorRectAt(cp), cp.x, cp.y, (float)g_sprite.w / (float)g_sprite.h);

    double prev = nowSeconds(), lastTopmost = prev;
    bool firstFrame = true;

    while (g_running) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) g_running = false;
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!g_running) break;

        if (g_needResize) {
            g_needResize = false;
            if (createSurface()) {
                SetWindowPos(g_hwnd, HWND_TOPMOST, g_vx, g_vy, g_w, g_h, SWP_NOACTIVATE);
                firstFrame = true;
            }
        }

        double t0 = nowSeconds();
        float dt = (float)(t0 - prev);
        prev = t0;

        // ---- input -------------------------------------------------------
        POINT p;
        GetCursorPos(&p);
        Input in;
        in.cx = p.x;
        in.cy = p.y;
        in.buttonDown = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
                          GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_XBUTTON1) |
                          GetAsyncKeyState(VK_XBUTTON2)) & 0x8000) != 0;
        in.hitsEnabled = g_hitsEnabled;
        in.monitor = monitorRectAt(p);

        // ---- simulate ----------------------------------------------------
        Output out;
        g_sim.update(dt, in, out);
        if (out.setCursor) SetCursorPos(out.x, out.y);

        // ---- draw --------------------------------------------------------
        if (firstFrame) g_canvas.forceFullRedraw();
        g_canvas.beginFrame();
        renderScene(g_canvas, g_sim, g_sprite, &g_mergeSprite);
        IRect dirty = g_canvas.endFrame();
        if (firstFrame) { dirty = IRect{0, 0, g_w, g_h}; firstFrame = false; }
        if (!dirty.empty()) present(&dirty);

        // Keep above the taskbar and other topmost windows.
        if (t0 - lastTopmost > 1.5) {
            SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            lastTopmost = t0;
        }

        // ---- pace: 120 fps while anything is flying, 60 otherwise ----------
        double target = g_sim.busy() ? 1.0 / 120.0 : 1.0 / 60.0;
        for (;;) {
            double rem = target - (nowSeconds() - t0);
            if (rem <= 0) break;
            if (rem > 0.0016) Sleep(1);
            else Sleep(0);
        }
    }

    timeEndPeriod(1);
    Shell_NotifyIconA(NIM_DELETE, &g_nid);
    UnregisterHotKey(g_hwnd, HOTKEY_QUIT);
    UnregisterHotKey(g_hwnd, HOTKEY_ADD_MART);
    DestroyWindow(g_hwnd);
    destroySurface();
    if (g_icon) DestroyIcon(g_icon);
    return 0;
}
