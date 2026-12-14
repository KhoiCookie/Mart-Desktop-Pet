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
#include <objbase.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "mart_audio.h"
#include "mart_gfx.h"

using namespace mart;

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT ID_TOGGLE = 1001, ID_QUIT = 1002, ID_ADD_MART = 1003, ID_AUDIO = 1004, ID_SLIDE = 1005;
constexpr UINT ID_AUDIO_DEFAULT = 2000, ID_AUDIO_DEV0 = 2001, ID_AUDIO_DEV_MAX = 2200;  // device submenu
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
// Audio runs on its own thread (see audioThreadProc). The render loop only flips these flags.
volatile LONG g_audioWanted = 0, g_slideWanted = 0, g_hitFlag = 0, g_mergeFlag = 0;
volatile LONG g_quitAudio = 0, g_loopVolume = 180;
HANDLE g_audioThread = nullptr, g_audioEvent = nullptr;
volatile LONG g_deviceGen = 0;             // bumped whenever the user picks another output device
std::wstring g_audioDeviceId;              // "" = system default; guarded by g_audioLock
CRITICAL_SECTION g_audioLock;
AudioBank g_bank;                          // PCM for all sounds, straight out of the exe's resources
std::vector<AudioDevice> g_menuDevices;    // devices shown in the tray menu the last time it opened

bool loadSprite(int id, Sprite& sprite) {
    HRSRC r = FindResourceA(nullptr, MAKEINTRESOURCEA(id), reinterpret_cast<LPCSTR>(RT_RCDATA));
    if (!r) return false;
    HGLOBAL h = LoadResource(nullptr, r);
    if (!h) return false;
    const void* p = LockResource(h);
    DWORD n = SizeofResource(nullptr, r);
    return p && parseSprite(static_cast<const uint8_t*>(p), n, sprite);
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

// ---- Audio log ----------------------------------------------------------------------
// %TEMP%\MartDesktopPet\audio.log: what the audio setup did and where it failed. Only written on
// events (open / close / errors), never per frame, and capped so it can't grow.
FILE* g_audioLog = nullptr;
ULONGLONG g_audioLogT0 = 0;
int g_audioLogLines = 0;

void audioLogOpen() {
    wchar_t dir[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, dir);
    if (!n || n > MAX_PATH - 40) return;
    wcscat(dir, L"MartDesktopPet");
    CreateDirectoryW(dir, nullptr);
    wcscat(dir, L"\\audio.log");
    g_audioLog = _wfopen(dir, L"w");
    g_audioLogT0 = GetTickCount64();
}

void audioLog(const char* fmt, ...) {
    if (!g_audioLog || g_audioLogLines >= 300) return;
    ++g_audioLogLines;
    fprintf(g_audioLog, "[%7.2fs] ", (double)(GetTickCount64() - g_audioLogT0) / 1000.0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_audioLog, fmt, ap);
    va_end(ap);
    fputc('\n', g_audioLog);
    fflush(g_audioLog);
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring loadAudioDevicePreference() {
    wchar_t buf[512] = {};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\MartDesktopPet", L"AudioDevice", RRF_RT_REG_SZ, nullptr,
                     buf, &bytes) != ERROR_SUCCESS) return L"";
    return buf;
}

void saveAudioDevicePreference(const std::wstring& id) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\MartDesktopPet", 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(key, L"AudioDevice", 0, REG_SZ, reinterpret_cast<const BYTE*>(id.c_str()),
                   (DWORD)((id.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

std::wstring currentAudioDevice() {
    EnterCriticalSection(&g_audioLock);
    std::wstring id = g_audioDeviceId;
    LeaveCriticalSection(&g_audioLock);
    return id;
}

// id == "" means "follow the system default device".
void setAudioDevice(const std::wstring& id) {
    EnterCriticalSection(&g_audioLock);
    g_audioDeviceId = id;
    LeaveCriticalSection(&g_audioLock);
    InterlockedIncrement(&g_deviceGen);
    saveAudioDevicePreference(id);
    if (g_audioEvent) SetEvent(g_audioEvent);
}

// All audio work lives on this thread: the render loop only flips the flags above. It mixes the
// embedded PCM itself and plays it through WASAPI on whichever output device the user picked.
DWORD WINAPI audioThreadProc(LPVOID) {
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    audioLog("audio thread started (CoInitializeEx = 0x%08lX)", (unsigned long)comHr);
    Mixer mixer;
    mixer.setBank(g_bank);
    AudioOutput wasapi;
    WaveOutput wave;  // safety net, only used if WASAPI can't be opened
    LONG seenGen = -1;
    // 64-bit tick counts: the old 32-bit GetTickCount() compare went negative after ~25 days of
    // uptime and the device was then never opened. 0 means "due right away".
    ULONGLONG retryAt = 0, followAt = 0;
    std::string lastFailure;

    auto anyOpen = [&] { return wasapi.isOpen() || wave.isOpen(); };
    auto closeAll = [&] { wasapi.close(); wave.close(); };
    auto openWasapi = [&](const std::wstring& id) {
        if (wasapi.open(id)) {
            audioLog("WASAPI open OK: device %s, buffer %u frames", id.empty() ? "<system default>" : narrow(id).c_str(),
                     (unsigned)wasapi.bufferFrames());
            return true;
        }
        char msg[160];
        std::snprintf(msg, sizeof(msg), "%s failed: 0x%08lX", wasapi.lastStage(), (unsigned long)wasapi.lastHr());
        if (lastFailure != msg) { lastFailure = msg; audioLog("WASAPI open (%s) %s", id.empty() ? "default" : "selected device", msg); }
        return false;
    };

    while (!g_quitAudio) {
        const bool wanted = g_audioWanted != 0;
        WaitForSingleObject(g_audioEvent, (wanted && anyOpen()) ? 8 : 100);
        if (g_quitAudio) break;

        if (!wanted) {  // audio off: release the device entirely
            if (anyOpen()) { closeAll(); mixer.reset(); audioLog("audio switched off: output released"); }
            InterlockedExchange(&g_hitFlag, 0);
            InterlockedExchange(&g_mergeFlag, 0);
            continue;
        }

        const ULONGLONG now = GetTickCount64();
        const LONG gen = g_deviceGen;
        if (anyOpen() && gen != seenGen) { closeAll(); audioLog("output device changed by the user"); }

        if (!wasapi.isOpen() && now >= retryAt) {
            const std::wstring id = currentAudioDevice();
            // a saved device that is unplugged / disabled falls back to the system default
            bool ok = openWasapi(id);
            if (!ok && !id.empty()) ok = openWasapi(L"");
            seenGen = gen;
            if (ok) {
                wave.close();
                followAt = now + 1500;
            } else {
                if (!wave.isOpen()) {
                    if (wave.open()) audioLog("fallback: waveOut (default device) is playing instead");
                    else audioLog("fallback: waveOut also failed (MMRESULT %u): no sound output available", (unsigned)wave.lastMm());
                }
                retryAt = now + 5000;  // keep trying to get WASAPI back
            }
        }
        if (!anyOpen()) {
            InterlockedExchange(&g_hitFlag, 0);
            InterlockedExchange(&g_mergeFlag, 0);
            continue;
        }

        // "System default" keeps following the default device if Windows switches it (headphones plugged in...)
        if (wasapi.isOpen() && now >= followAt) {
            followAt = now + 1500;
            if (currentAudioDevice().empty()) {
                const std::wstring def = defaultAudioDeviceId();
                if (!def.empty() && def != wasapi.deviceId()) {
                    audioLog("system default device changed: following it");
                    wasapi.close();
                    continue;
                }
            }
        }

        mixer.setLoopGain((float)g_loopVolume / 1000.f);
        mixer.setSlide(g_slideWanted != 0);
        if (InterlockedExchange(&g_hitFlag, 0)) mixer.trigger(Mixer::Hit);
        if (InterlockedExchange(&g_mergeFlag, 0)) mixer.trigger(Mixer::Merge);
        const bool ok = wasapi.isOpen() ? wasapi.pump(mixer) : wave.pump(mixer);
        if (!ok) {  // device vanished / format changed: reopen shortly
            if (wasapi.isOpen()) audioLog("WASAPI stream lost (%s: 0x%08lX), reopening", wasapi.lastStage(), (unsigned long)wasapi.lastHr());
            else audioLog("waveOut stream lost (MMRESULT %u), reopening", (unsigned)wave.lastMm());
            closeAll();
            retryAt = now + 300;
        }
    }
    closeAll();
    CoUninitialize();
    return 0;
}

void startAudio() {
    InitializeCriticalSection(&g_audioLock);
    audioLogOpen();
    g_audioDeviceId = loadAudioDevicePreference();
    if (HRSRC r = FindResourceA(nullptr, MAKEINTRESOURCEA(20), reinterpret_cast<LPCSTR>(RT_RCDATA))) {
        HGLOBAL h = LoadResource(nullptr, r);
        const void* p = h ? LockResource(h) : nullptr;
        if (p) g_bank = parseAudioBank(static_cast<const uint8_t*>(p), SizeofResource(nullptr, r));
    }
    audioLog("Mart audio: bank %s (loop %zu, hit %zu, merge %zu, slide %zu frames), audio %s, saved device \"%s\"",
             g_bank.ok ? "OK" : "FAILED TO LOAD", g_bank.clip[0].frames, g_bank.clip[1].frames,
             g_bank.clip[2].frames, g_bank.clip[3].frames, g_audioEnabled ? "on" : "off",
             narrow(g_audioDeviceId).c_str());
    g_audioWanted = g_audioEnabled ? 1 : 0;
    g_slideWanted = g_sim.slideMode ? 1 : 0;
    g_audioEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (g_bank.ok && g_audioEvent) g_audioThread = CreateThread(nullptr, 0, audioThreadProc, nullptr, 0, nullptr);
}

void stopAudio() {
    if (g_audioThread) {
        InterlockedExchange(&g_quitAudio, 1);
        SetEvent(g_audioEvent);
        WaitForSingleObject(g_audioThread, 2000);
        CloseHandle(g_audioThread);
        g_audioThread = nullptr;
    }
    if (g_audioEvent) { CloseHandle(g_audioEvent); g_audioEvent = nullptr; }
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

std::wstring menuLabel(std::wstring name) {  // '&' would be read as an accelerator marker
    for (size_t i = 0; i < name.size(); ++i)
        if (name[i] == L'&') name.insert(i++, 1, L'&');
    return name;
}

void showTrayMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING | (g_hitsEnabled ? MF_CHECKED : 0), ID_TOGGLE, "Mart hits the cursor");
    AppendMenuA(m, MF_STRING | (g_sim.slideMode ? MF_CHECKED : 0), ID_SLIDE, "Mart Slide  (Ctrl+Alt+Shift+M)");
    AppendMenuA(m, MF_STRING, ID_ADD_MART, "Open another Mart  (Ctrl+Alt+M)");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING | (g_audioEnabled ? MF_CHECKED : 0), ID_AUDIO, "Audio");

    // Audio output device dropdown: "System default" + every active playback device
    HMENU dm = CreatePopupMenu();
    g_menuDevices = listAudioDevices();
    if (g_menuDevices.size() > ID_AUDIO_DEV_MAX - ID_AUDIO_DEV0) g_menuDevices.resize(ID_AUDIO_DEV_MAX - ID_AUDIO_DEV0);
    const std::wstring selected = currentAudioDevice();
    bool selectedExists = false;
    for (const AudioDevice& d : g_menuDevices) selectedExists |= (d.id == selected);
    AppendMenuW(dm, MF_STRING | ((selected.empty() || !selectedExists) ? MF_CHECKED : 0), ID_AUDIO_DEFAULT,
                L"System default");
    if (!g_menuDevices.empty()) AppendMenuW(dm, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < g_menuDevices.size(); ++i)
        AppendMenuW(dm, MF_STRING | (g_menuDevices[i].id == selected ? MF_CHECKED : 0),
                    (UINT_PTR)(ID_AUDIO_DEV0 + i), menuLabel(g_menuDevices[i].name).c_str());
    AppendMenuW(m, MF_STRING | MF_POPUP | (g_audioEnabled ? 0 : MF_GRAYED), (UINT_PTR)dm, L"Audio output device");

    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, ID_QUIT, "Quit Mart  (Ctrl+Alt+Q)");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
    PostMessage(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);  // also destroys the device submenu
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
            else if (LOWORD(wp) == ID_SLIDE) g_sim.slideMode = !g_sim.slideMode;
            else if (LOWORD(wp) == ID_AUDIO_DEFAULT) setAudioDevice(L"");
            else if (LOWORD(wp) >= ID_AUDIO_DEV0 && LOWORD(wp) < ID_AUDIO_DEV_MAX) {
                size_t i = LOWORD(wp) - ID_AUDIO_DEV0;
                if (i < g_menuDevices.size()) setAudioDevice(g_menuDevices[i].id);
            }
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
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // device list for the tray menu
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
    CoUninitialize();
    DestroyWindow(g_hwnd);
    destroySurface();
    if (g_icon) DestroyIcon(g_icon);
    return 0;
}
