#include "dxpch.h"
#include "TitleBarFrame.h"
#include <algorithm>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#ifdef _MSC_VER
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")     // SHAppBarMessage
#endif

namespace DXEngine
{
    namespace
    {
        // (without one it fills the screen, or is none that a user moves)
        bool HasBar(HWND window) { return (GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) == WS_CAPTION; }

        // how wide the edge is that changes the size; a maximised window lies that much beyond the screen
        int Edge(HWND window)
        {
            const UINT dpi = GetDpiForWindow(window);
            return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        }

        // A task bar that hides itself comes back when the mouse touches its edge of the screen: a maximised window leaves it a line there.
        void LeaveTaskBar(HWND window, RECT& picture)
        {
            APPBARDATA bar{ sizeof(bar) };
            if (!(SHAppBarMessage(ABM_GETSTATE, &bar) & ABS_AUTOHIDE)) return;
            MONITORINFO screen{ sizeof(screen) };
            if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &screen)) return;
            const auto at = [&](UINT edge)
            {
                APPBARDATA ask{ sizeof(ask) };
                ask.uEdge = edge;
                ask.rc = screen.rcMonitor;
                return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &ask) != 0;
            };
            constexpr LONG kLine = 2;
            if (at(ABE_TOP)) picture.top += kLine;
            if (at(ABE_BOTTOM)) picture.bottom -= kLine;
            if (at(ABE_LEFT)) picture.left += kLine;
            if (at(ABE_RIGHT)) picture.right -= kLine;
        }

        TitleBarFrame::Button ButtonOf(WPARAM place)
        {
            switch (place)
            {
            case HTMINBUTTON: return TitleBarFrame::Button::Minimise;
            case HTMAXBUTTON: return TitleBarFrame::Button::Maximise;
            case HTCLOSE:     return TitleBarFrame::Button::Close;
            default:          return TitleBarFrame::Button::None;
            }
        }
    }

    LRESULT TitleBarFrame::At(const Layout& layout, POINT place, int width, int edge, bool maximised)
    {
        if (!maximised && place.y < edge) return place.x < edge ? HTTOPLEFT : place.x >= width - edge ? HTTOPRIGHT : HTTOP;
        if (place.y >= layout.height) return HTCLIENT;
        if (PtInRect(&layout.close, place)) return HTCLOSE;
        if (PtInRect(&layout.maximise, place)) return HTMAXBUTTON;
        if (PtInRect(&layout.minimise, place)) return HTMINBUTTON;
        for (const RECT& r : layout.kept) if (PtInRect(&r, place)) return HTCLIENT;
        return layout.moves ? HTCAPTION : HTCLIENT;
    }

    std::optional<LRESULT> TitleBarFrame::Handle(HWND window, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_NCCALCSIZE:                              // how much of the window is the picture: all but the edges at the sides and below
        {
            if (!HasBar(window) || IsIconic(window)) break;
            RECT& picture = *reinterpret_cast<RECT*>(lParam);         // (the first thing there, whatever wParam is)
            const LONG top = picture.top;
            const LRESULT result = DefWindowProcW(window, msg, wParam, lParam);
            picture.top = top;
            if (IsZoomed(window))
            {
                picture.top += Edge(window);
                LeaveTaskBar(window, picture);
            }
            return result;
        }
        case WM_NCHITTEST:
        {
            if (!HasBar(window)) break;
            const LRESULT outside = DefWindowProcW(window, msg, wParam, lParam);
            if (outside != HTCLIENT) return outside;     // the edges that are still Windows'
            POINT place{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(window, &place);
            RECT picture{};
            GetClientRect(window, &picture);
            return At(m_Layout, place, picture.right, (std::max)(Edge(window) / 2, 3), IsZoomed(window) != 0);      // (half: the menus lie under it)
        }
        case WM_NCMOUSEMOVE:
            m_Hovered = ButtonOf(wParam);
            if (GetKeyState(VK_LBUTTON) >= 0) m_Pressed = Button::None;       // (let go where nobody said so)
            break;
        case WM_MOUSEMOVE:
        case WM_NCMOUSELEAVE:
            m_Hovered = Button::None;
            break;
        case WM_LBUTTONUP:
            m_Pressed = Button::None;
            break;
        case WM_NCLBUTTONDOWN:                           // Windows would draw its own buttons here, as they looked long ago
        case WM_NCLBUTTONDBLCLK:
            if (const Button button = ButtonOf(wParam); button != Button::None) { m_Pressed = button; return 0; }
            break;
        case WM_NCLBUTTONUP:
        {
            const Button button = ButtonOf(wParam), pressed = std::exchange(m_Pressed, Button::None);
            if (button == Button::None) break;
            if (button == pressed) Press(window, button);
            return 0;
        }
        case WM_NCRBUTTONUP:
            if (wParam != HTCAPTION) break;
            ShowMenu(window, { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
            return 0;
        }
        return {};
    }

    void TitleBarFrame::Press(HWND window, Button button)
    {
        m_Hovered = Button::None;                        // (the window goes from under the mouse, and nothing says so)
        const WPARAM command = button == Button::Minimise ? SC_MINIMIZE : button == Button::Close ? SC_CLOSE : IsZoomed(window) ? SC_RESTORE : SC_MAXIMIZE;
        PostMessageW(window, WM_SYSCOMMAND, command, 0);
    }

    void TitleBarFrame::ShowMenu(HWND window, POINT at)
    {
        const HMENU menu = GetSystemMenu(window, FALSE);
        if (!menu) return;
        const bool maximised = IsZoomed(window) != 0;
        const auto allow = [&](UINT command, bool can) { EnableMenuItem(menu, command, MF_BYCOMMAND | (can ? MF_ENABLED : MF_GRAYED)); };
        allow(SC_RESTORE, maximised);
        allow(SC_MOVE, !maximised);
        allow(SC_SIZE, !maximised);
        allow(SC_MAXIMIZE, !maximised);
        SetMenuDefaultItem(menu, SC_CLOSE, FALSE);
        if (const int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, window, nullptr))
            PostMessageW(window, WM_SYSCOMMAND, static_cast<WPARAM>(command), 0);
    }

    void TitleBarFrame::MakeEdgeDark(HWND window)
    {
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));      // (an older Windows says no, and its edge is light)
    }
}
