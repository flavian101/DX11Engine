// The program's window (platform/windows/Window): the picture is as large as asked for, over the whole screen and back to where it was, Alt + Enter.
// The windows are never shown. On a machine without a screen it prints SKIPPED.
#include "events/Event.h"
#include "platform/windows/Window.h"
#include <cstdio>
#include <windows.h>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static SIZE Client(HWND h) { RECT r{}; GetClientRect(h, &r); return { r.right, r.bottom }; }
static RECT Place(HWND h) { RECT r{}; GetWindowRect(h, &r); return r; }
static void AltEnter(HWND h, bool held = false)
{
    SendMessageW(h, WM_SYSKEYDOWN, VK_RETURN, (1 << 29) | (held ? (1 << 30) : 0) | 1);
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
}

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);              // as the game
    MONITORINFO screen{ sizeof(screen) };
    if (!GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &screen)) { std::printf("SKIPPED: no screen\n"); return 0; }
    const LONG w = screen.rcMonitor.right - screen.rcMonitor.left, h = screen.rcMonitor.bottom - screen.rcMonitor.top;
    if (w < 1200 || h < 760) { std::printf("SKIPPED: a small screen (%ld x %ld)\n", w, h); return 0; }
    const HINSTANCE self = GetModuleHandleW(nullptr);
    {
        Window window(self, SW_HIDE, L"test", L"DxWindowTest", 1000, 640);
        const HWND hwnd = window.GetHwnd();
        CHECK(Client(hwnd).cx == 1000 && Client(hwnd).cy == 640 && window.GetWidth() == 1000 && window.GetHeight() == 640 && !window.IsFullScreen());
        const RECT before = Place(hwnd);
        window.SetFullScreen(true);
        CHECK(window.IsFullScreen() && Client(hwnd).cx == w && Client(hwnd).cy == h && window.GetWidth() == w && window.GetHeight() == h);
        window.SetFullScreen(true);                                                        // already: nothing
        window.SetFullScreen(false);
        const RECT after = Place(hwnd);
        CHECK(!window.IsFullScreen() && EqualRect(&before, &after) && window.GetWidth() == 1000 && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION);
        AltEnter(hwnd);
        CHECK(window.IsFullScreen());
        AltEnter(hwnd, true);                                                              // (the key is still held: not back and forth)
        CHECK(window.IsFullScreen());
        AltEnter(hwnd);
        CHECK(!window.IsFullScreen() && Client(hwnd).cx == 1000);
        CHECK(!IsWindowVisible(hwnd));
    }
    {   // larger than the screen: as large as there is room for; and the whole screen from the start
        Window window(self, SW_HIDE, L"test", L"DxWindowTest2", 9000, 9000);
        const RECT place = Place(window.GetHwnd());
        CHECK(place.right - place.left <= w && place.bottom - place.top <= h);
        Window full(self, SW_HIDE, L"test", L"DxWindowTest3", 1000, 640, true);
        CHECK(full.IsFullScreen() && full.GetWidth() == w && full.GetHeight() == h);
        full.SetFullScreen(false);
        CHECK(full.GetWidth() == 1000 && full.GetHeight() == 640);
    }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
