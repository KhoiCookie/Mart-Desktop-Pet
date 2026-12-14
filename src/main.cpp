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
constexpr UINT ID_TOGGLE = 1001, ID_QUIT = 1002, ID_ADD_MART = 1003, ID_AUDIO = 1004;
constexpr int HOTKEY_QUIT = 1, HOTKEY_ADD_MART = 2, HOTKEY_SLIDE = 3;
constexpr const char* kClass = "MartOverlayWindow";

HWND g_hwnd = nullptr;
HDC g_memDC = nullptr;
HBITMAP g_dib = nullptr, g_oldBmp = nullptr;
uint32_t* g_bits = nullptr;
int g_vx = 0, g_vy = 0, g_w = 0, g_h = 0;

bool g_running = true;
bool g_hitsEnabled = true;
bool g_audioEnabled = true;
bool g_needResize = false;
bool g_fullUpdate = false;  // --full : always push the whole surface (debug fallback)
UINT g_taskbarCreated = 0;
NOTIFYICONDATAA g_nid{};
HICON g_icon = nullptr;

Sprite g_sprite;
Sprite g_mergeSprite;
Sprite g_slideSprite;
Canvas g_canvas;
Sim g_sim;
char g_loopPath[MAX_PATH], g_slidePath[MAX_PATH], g_hitPath[MAX_PATH], g_mergePath[MAX_PATH];
// Audio runs on its own thread (see audioThreadProc). The render loop only flips these flags.
volatile LONG g_audioWanted = 0, g_slideWanted = 0, g_hitFlag = 0, g_mergeFlag = 0;
volatile LONG g_quitAudio = 0, g_loopVolume = 180;
HANDLE g_audioThread = nullptr, g_audioEvent = nullptr;

bool loadSprite(int id, Sprite& sprite) {
    HRSRC r = FindResourceA(nullptr, MAKEINTRESOURCEA(id), reinterpret_cast<LPCSTR>(RT_RCDATA));
    if (!r) return false;
    HGLOBAL h = LoadResource(nullptr, r);
    if (!h) return false;
    const void* p = LockResource(h);
    DWORD n = SizeofResource(nullptr, r);
    return p && parseSprite(static_cast<const uint8_t*>(p), n, sprite);
}

// Writes embedded resource `id` to %TEMP%\\MartDesktopPet\\<name> and returns true on success.
bool extractAsset(int id, const char* name, char* out) {
    HRSRC r = FindResourceA(nullptr, MAKEINTRESOURCEA(id), reinterpret_cast<LPCSTR>(RT_RCDATA));
    if (!r) return false;
    HGLOBAL h = LoadResource(nullptr, r);
    const void* p = h ? LockResource(h) : nullptr;
    DWORD n = SizeofResource(nullptr, r);
    if (!p || !n) return false;

    char dir[MAX_PATH];
    DWORD len = GetTempPathA(MAX_PATH, dir);
    if (!len || len > MAX_PATH - 32) return false;
    std::strcat(dir, "MartDesktopPet");
    CreateDirectoryA(dir, nullptr);
    std::snprintf(out, MAX_PATH, "%s\\%s", dir, name);

    // Skip rewriting if an identical-size copy is already there.
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExA(out, GetFileExInfoStandard, &fa) && fa.nFileSizeHigh == 0 &&
        fa.nFileSizeLow == n) return true;

    HANDLE f = CreateFileA(out, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(f, p, n, &written, nullptr);
    CloseHandle(f);
    return ok && written == n;
}

void assetPath(char* out, const char* name) {
    static const struct { const char* name; int id; } kEmbedded[] = {
        {"MartLoop.mp3", 10}, {"MartKill.mp3", 11},
        {"Mart_Merge.mp3", 12}, {"Mart_Slide_Loop.mp3", 13},
    };
    for (const auto& e : kEmbedded)
        if (std::strcmp(e.name, name) == 0 && extractAsset(e.id, name, out)) return;

    char exeDir[MAX_PATH];
    GetModuleFileNameA(nullptr, exeDir, MAX_PATH);
    char* slash = std::strrchr(exeDir, '\\');
    if (slash) slash[1] = '\0';
    std::snprintf(out, MAX_PATH, "%sassets\\%s", exeDir, name);
    if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return;

    // The distributed executable lives in build/, while source assets live in
    // the project-level assets/ directory. Also support assets beside the exe.
    slash = std::strrchr(exeDir, '\\');
    if (slash && slash > exeDir + 2) *slash = '\0';
    slash = std::strrchr(exeDir, '\\');
    if (slash) slash[1] = '\0';
    std::snprintf(out, MAX_PATH, "%sassets\\%s", exeDir, name);
}

bool openLoop(const char* alias, const char* path) {
    char cmd[2 * MAX_PATH + 80];
    const char* type = std::strstr(path, ".mp3") ? " type mpegvideo" : "";
    std::snprintf(cmd, sizeof(cmd), "open \"%s\"%s alias %s", path, type, alias);
    if (mciSendStringA(cmd, nullptr, 0, nullptr) != 0) return false;
    std::snprintf(cmd, sizeof(cmd), "setaudio %s volume to %d", alias,
                  std::strcmp(alias, "martloop") == 0 ? 180 : 800);
    mciSendStringA(cmd, nullptr, 0, nullptr);
    std::snprintf(cmd, sizeof(cmd), "play %s repeat", alias);
    return mciSendStringA(cmd, nullptr, 0, nullptr) == 0;
}

bool loadAudioPreference() {
    DWORD enabled = 1, bytes = sizeof(enabled);
    DWORD type = 0;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\MartDesktopPet", "AudioEnabled",
                     RRF_RT_REG_DWORD, &type, &enabled, &bytes) != ERROR_SUCCESS) return true;
    return enabled != 0;
}

void saveAudioPreference(bool enabled) {
    HKEY key;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\MartDesktopPet", 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    DWORD value = enabled ? 1u : 0u;
    RegSetValueExA(key, "AudioEnabled", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
}

// Opens a one-shot sound and leaves it paused at the start, ready for "play ... from 0".
bool openOneShot(const char* alias, const char* path) {
    char cmd[2 * MAX_PATH + 80];
    const char* type = std::strstr(path, ".mp3") ? " type mpegvideo" : "";
    std::snprintf(cmd, sizeof(cmd), "open \"%s\"%s alias %s", path, type, alias);
    return mciSendStringA(cmd, nullptr, 0, nullptr) == 0;
}

void closeAllAudio() {
    mciSendStringA("close martloop", nullptr, 0, nullptr);
    mciSendStringA("close martslide", nullptr, 0, nullptr);
    mciSendStringA("close marthit", nullptr, 0, nullptr);
    mciSendStringA("close martmerge", nullptr, 0, nullptr);
}

// Every MCI call lives here. Opening an MP3 through MCI's MPEG decoder is slow, and doing it on
// the render thread (the old playOnce: close + open + play on every hit) froze the overlay for a
// moment whenever Mart touched the cursor. Now the one-shots are opened once up front and a hit
// is just "play from 0" on this thread.
DWORD WINAPI audioThreadProc(LPVOID) {
    bool opened = false, loopOpen = false, hitOpen = false, mergeOpen = false, slideOpen = false;
    LONG curVol = -1;
    while (!g_quitAudio) {
        WaitForSingleObject(g_audioEvent, 25);
        if (g_quitAudio) break;

        const bool wanted = g_audioWanted != 0;
        if (wanted && !opened) {
            loopOpen = openLoop("martloop", g_loopPath);
            hitOpen = openOneShot("marthit", g_hitPath);
            mergeOpen = openOneShot("martmerge", g_mergePath);
            opened = true;
            curVol = -1;
        } else if (!wanted && opened) {
            closeAllAudio();
            opened = loopOpen = hitOpen = mergeOpen = slideOpen = false;
        }
        if (!opened) {  // audio is off: swallow any queued one-shots
            InterlockedExchange(&g_hitFlag, 0);
            InterlockedExchange(&g_mergeFlag, 0);
            continue;
        }

        const bool slideWanted = g_slideWanted != 0;
        if (slideWanted && !slideOpen) {
            slideOpen = openLoop("martslide", g_slidePath);
        } else if (!slideWanted && slideOpen) {
            mciSendStringA("close martslide", nullptr, 0, nullptr);
            slideOpen = false;
        }

        const LONG vol = g_loopVolume;
        if (loopOpen && vol != curVol) {
            char cmd[96];
            std::snprintf(cmd, sizeof(cmd), "setaudio martloop volume to %ld", (long)vol);
            mciSendStringA(cmd, nullptr, 0, nullptr);
            curVol = vol;
        }

        if (InterlockedExchange(&g_hitFlag, 0) && hitOpen)
            mciSendStringA("play marthit from 0", nullptr, 0, nullptr);
        if (InterlockedExchange(&g_mergeFlag, 0) && mergeOpen)
            mciSendStringA("play martmerge from 0", nullptr, 0, nullptr);
    }
    closeAllAudio();
    return 0;
}

void startAudio() {
    g_audioWanted = g_audioEnabled ? 1 : 0;
    g_slideWanted = g_sim.slideMode ? 1 : 0;
    g_audioEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (g_audioEvent) g_audioThread = CreateThread(nullptr, 0, audioThreadProc, nullptr, 0, nullptr);
}

void stopAudio() {
    if (!g_audioThread) return;
    InterlockedExchange(&g_quitAudio, 1);
    SetEvent(g_audioEvent);
    WaitForSingleObject(g_audioThread, 2000);
    CloseHandle(g_audioThread);
    CloseHandle(g_audioEvent);
    g_audioThread = g_audioEvent = nullptr;
}

void updateAudio(bool hit, bool merged, V2 cursor) {
    if (!g_audioEnabled) return;
    float dist = (cursor - g_sim.bodyCenter()).len();
    float reach = g_sim.drawH() * 3.2f;
    float proximity = clampf(1.f - dist / reach, 0.f, 1.f);
    InterlockedExchange(&g_loopVolume, (LONG)(180 + proximity * 620));
    InterlockedExchange(&g_slideWanted, g_sim.slideMode ? 1 : 0);
    if (hit) InterlockedExchange(&g_hitFlag, 1);
    if (merged) InterlockedExchange(&g_mergeFlag, 1);
    if ((hit || merged) && g_audioEvent) SetEvent(g_audioEvent);  // wake the worker now
}

void setAudioEnabled(bool enabled) {
    if (g_audioEnabled == enabled) return;
    g_audioEnabled = enabled;
    saveAudioPreference(enabled);
    InterlockedExchange(&g_slideWanted, g_sim.slideMode ? 1 : 0);
    InterlockedExchange(&g_audioWanted, enabled ? 1 : 0);
    if (g_audioEvent) SetEvent(g_audioEvent);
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
    AppendMenuA(m, MF_STRING | (g_audioEnabled ? MF_CHECKED : 0), ID_AUDIO, "Audio");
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
            else if (wp == HOTKEY_SLIDE) g_sim.slideMode = !g_sim.slideMode;
            return 0;
        case WM_TRAY:
            if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP || lp == WM_CONTEXTMENU) showTrayMenu();
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == ID_TOGGLE) g_hitsEnabled = !g_hitsEnabled;
            else if (LOWORD(wp) == ID_ADD_MART) { POINT p; GetCursorPos(&p); g_sim.addMart(V2((float)p.x, (float)p.y - g_sim.drawH())); }
            else if (LOWORD(wp) == ID_AUDIO) setAudioEnabled(!g_audioEnabled);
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

    if (!loadSprite(1, g_sprite) || !loadSprite(2, g_mergeSprite) || !loadSprite(3, g_slideSprite)) {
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
    RegisterHotKey(g_hwnd, HOTKEY_SLIDE, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'M');
    assetPath(g_loopPath, "MartLoop.mp3");
    assetPath(g_hitPath, "MartKill.mp3");
    assetPath(g_mergePath, "Mart_Merge.mp3");
    assetPath(g_slidePath, "Mart_Slide_Loop.mp3");
    g_audioEnabled = loadAudioPreference();
    g_icon = makeIcon();
    addTrayIcon();

    timeBeginPeriod(1);

    POINT cp;
    GetCursorPos(&cp);
    float scale = clampf((float)GetSystemMetrics(SM_CYSCREEN) / 1080.f, 0.6f, 3.f);
    g_sim.init(scale, monitorRectAt(cp), cp.x, cp.y, (float)g_sprite.w / (float)g_sprite.h);
    startAudio();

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
        updateAudio(out.cursorHit, out.merged, V2((float)p.x, (float)p.y));
        if (out.setCursor) SetCursorPos(out.x, out.y);

        // ---- draw --------------------------------------------------------
        if (firstFrame) g_canvas.forceFullRedraw();
        g_canvas.beginFrame();
        renderScene(g_canvas, g_sim, g_sprite, &g_mergeSprite, &g_slideSprite);
        IRect dirty = g_canvas.endFrame();
        if (firstFrame) {
            dirty = IRect{0, 0, g_w, g_h};
            firstFrame = false;
            present(&dirty);
        } else if (!g_canvas.dirtyRects.empty()) {
            if (g_fullUpdate) present(nullptr);
            else for (const IRect& r : g_canvas.dirtyRects) present(&r);
        }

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
    UnregisterHotKey(g_hwnd, HOTKEY_SLIDE);
    stopAudio();
    DestroyWindow(g_hwnd);
    destroySurface();
    if (g_icon) DestroyIcon(g_icon);
    return 0;
}
