// A window without Windows' title bar (platform/windows/TitleBarFrame): what Windows is told about each place of the bar, the picture up to the window's top, also
// maximised and after filling the screen, and what a click on the buttons asks for. The windows are never shown. Without a screen it prints SKIPPED.
#include "events/Event.h"
#include "platform/windows/Window.h"
#include <cstdio>
#include <windows.h>

using namespace DXEngine;
using Button = TitleBarFrame::Button;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static TitleBarFrame::Layout Drawn(int width)
{
    TitleBarFrame::Layout bar;
    bar.height = 36;
    bar.minimise = { width - 138, 0, width - 92, 36 };
    bar.maximise = { width - 92, 0, width - 46, 36 };
    bar.close = { width - 46, 0, width, 36 };
    bar.kept = { { 40, 0, 300, 36 }, { 500, 0, 540, 36 } };
    return bar;
}

static void TestPlaces()
{
    TitleBarFrame::Layout bar = Drawn(1000);
    const auto at = [&](LONG x, LONG y, bool maximised = false) { return TitleBarFrame::At(bar, { x, y }, 1000, 4, maximised); };
    CHECK(at(980, 20) == HTCLOSE && at(930, 20) == HTMAXBUTTON && at(880, 20) == HTMINBUTTON);
    CHECK(at(20, 20) == HTCAPTION && at(400, 20) == HTCAPTION && at(861, 35) == HTCAPTION);
    CHECK(at(40, 20) == HTCLIENT && at(299, 20) == HTCLIENT && at(300, 20) == HTCAPTION && at(520, 20) == HTCLIENT);      // the menus, a button
    CHECK(at(400, 36) == HTCLIENT && at(980, 36) == HTCLIENT);                                                          // under the bar
    CHECK(at(2, 2) == HTTOPLEFT && at(500, 3) == HTTOP && at(998, 0) == HTTOPRIGHT && at(500, 4) != HTTOP);
    CHECK(at(2, 2, true) == HTCAPTION && at(999, 0, true) == HTCLOSE && at(100, 0, true) == HTCLIENT);                  // maximised: the corner of the screen closes
    bar.moves = false;
    CHECK(at(400, 20) == HTCLIENT && at(980, 20) == HTCLOSE);
    bar = {};
    bar.height = 0;                                                                                                     // none there now
    CHECK(at(400, 20) == HTCLIENT && at(0, 5) == HTCLIENT && at(400, 0) == HTTOP);
}

static POINT OnScreen(HWND h, LONG x, LONG y) { POINT p{ x, y }; ClientToScreen(h, &p); return p; }
static LRESULT Send(HWND h, UINT msg, WPARAM w, POINT p) { return SendMessageW(h, msg, w, MAKELPARAM(p.x, p.y)); }

// The command the window was asked for, which is not carried out (it would show the window). 0: none.
static WPARAM Asked(HWND h)
{
    MSG m;
    WPARAM asked = 0;
    while (PeekMessageW(&m, h, 0, 0, PM_REMOVE)) if (m.message == WM_SYSCOMMAND) asked = m.wParam;
    return asked;
}

static RECT Place(HWND h) { RECT r{}; GetWindowRect(h, &r); return r; }
static SIZE Client(HWND h) { RECT r{}; GetClientRect(h, &r); return { r.right, r.bottom }; }

static void TestWindow(HINSTANCE self)
{
    Window window(self, SW_HIDE, L"test", L"DxTitleBarTest", 1000, 640, false, true);
    const HWND h = window.GetHwnd();
    TitleBarFrame* bar = window.GetTitleBar();
    CHECK(bar != nullptr);
    if (!bar) return;
    bar->SetLayout(Drawn(1000));

    CHECK(Client(h).cx == 1000 && Client(h).cy == 640 && window.GetWidth() == 1000 && window.GetHeight() == 640);
    const RECT before = Place(h);
    const auto reachesTheTop = [&] { return OnScreen(h, 0, 0).y == Place(h).top; };
    CHECK(reachesTheTop());
    CHECK((GetWindowLongPtrW(h, GWL_STYLE) & WS_OVERLAPPEDWINDOW) == WS_OVERLAPPEDWINDOW);           // (what Snap and the shadow go by)

    CHECK(Send(h, WM_NCHITTEST, 0, OnScreen(h, 980, 20)) == HTCLOSE && Send(h, WM_NCHITTEST, 0, OnScreen(h, 930, 20)) == HTMAXBUTTON);
    CHECK(Send(h, WM_NCHITTEST, 0, OnScreen(h, 400, 20)) == HTCAPTION && Send(h, WM_NCHITTEST, 0, OnScreen(h, 100, 20)) == HTCLIENT);
    CHECK(Send(h, WM_NCHITTEST, 0, OnScreen(h, 400, 300)) == HTCLIENT && Send(h, WM_NCHITTEST, 0, OnScreen(h, 500, 0)) == HTTOP);
    CHECK(Send(h, WM_NCHITTEST, 0, OnScreen(h, -3, 300)) == HTLEFT && Send(h, WM_NCHITTEST, 0, OnScreen(h, 500, 642)) == HTBOTTOM);      // the edges that are Windows'

    // the buttons: pressed and let go on the same one
    const POINT any = OnScreen(h, 900, 20);
    const auto click = [&](WPARAM down, WPARAM up) { Send(h, WM_NCLBUTTONDOWN, down, any); Send(h, WM_NCLBUTTONUP, up, any); return Asked(h); };
    Asked(h);
    CHECK(click(HTMINBUTTON, HTMINBUTTON) == SC_MINIMIZE && click(HTMAXBUTTON, HTMAXBUTTON) == SC_MAXIMIZE && click(HTCLOSE, HTCLOSE) == SC_CLOSE);
    CHECK(click(HTCLOSE, HTMINBUTTON) == 0);
    Send(h, WM_NCLBUTTONDBLCLK, HTMINBUTTON, any);                                                   // the second of two quick clicks
    CHECK(bar->Pressed() == Button::Minimise);
    SendMessageW(h, WM_LBUTTONUP, 0, MAKELPARAM(400, 300));                                          // let go over the picture
    CHECK(bar->Pressed() == Button::None && Asked(h) == 0);

    Send(h, WM_NCMOUSEMOVE, HTCLOSE, any);
    CHECK(bar->Hovered() == Button::Close);
    Send(h, WM_NCMOUSEMOVE, HTCAPTION, any);
    CHECK(bar->Hovered() == Button::None);
    Send(h, WM_NCMOUSEMOVE, HTMAXBUTTON, any);
    SendMessageW(h, WM_MOUSEMOVE, 0, MAKELPARAM(400, 300));
    CHECK(bar->Hovered() == Button::None);

    // over the whole screen there is no bar; afterwards it is as it was
    window.SetFullScreen(true);
    CHECK(Client(h).cx == Place(h).right - Place(h).left && Client(h).cy == Place(h).bottom - Place(h).top);
    CHECK(Send(h, WM_NCHITTEST, 0, OnScreen(h, 400, 20)) == HTCLIENT);
    window.SetFullScreen(false);
    const RECT after = Place(h);
    CHECK(EqualRect(&before, &after) && Client(h).cx == 1000 && Client(h).cy == 640 && reachesTheTop());

    // maximised, the window's edges lie beyond the screen: the picture begins under the upper one (the style alone: the window is not shown)
    SetWindowLongPtrW(h, GWL_STYLE, GetWindowLongPtrW(h, GWL_STYLE) | WS_MAXIMIZE);
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    CHECK(window.IsMaximised());
    const UINT dpi = GetDpiForWindow(h);
    const LONG edge = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi), down = OnScreen(h, 0, 0).y - Place(h).top;
    CHECK(down >= edge && down <= edge + 2);                                                         // (2: a task bar that hides itself)
    CHECK(click(HTMAXBUTTON, HTMAXBUTTON) == SC_RESTORE);
    CHECK(!IsWindowVisible(h));
}

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    TestPlaces();
    MONITORINFO screen{ sizeof(screen) };
    if (!GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &screen) || screen.rcMonitor.right < 1200 || screen.rcMonitor.bottom < 760)
        std::printf("SKIPPED: no screen, or a small one\n");
    else
    {
        TestWindow(GetModuleHandleW(nullptr));
        Window usual(GetModuleHandleW(nullptr), SW_HIDE, L"test", L"DxTitleBarTest2", 1000, 640);      // with Windows' own, as games have it
        CHECK(usual.GetTitleBar() == nullptr && OnScreen(usual.GetHwnd(), 0, 0).y > Place(usual.GetHwnd()).top + 20);
    }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
