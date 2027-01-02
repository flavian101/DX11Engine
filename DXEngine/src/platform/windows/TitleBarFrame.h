#pragma once
// ============================================================================
// TitleBarFrame: a window without Windows' title bar, so that the program can draw its own there and put other things into it.
//
// The window keeps everything else Windows gives one: its shadow, moving it by the bar, Snap (also the layouts that show over the maximise button), a double
// click to maximise, the menu on a right click, edges to drag. For that Windows has to know what is where: whoever draws the bar says so every time (SetLayout).
// What is neither a button nor kept moves the window. While the window fills the screen (Window::SetFullScreen) there is no bar.
//
// Window::GetTitleBar() has it, in a window that was made with one. The editor draws it with editor/TitleBar.h.
// ============================================================================
#include <windows.h>
#include <optional>
#include <vector>

namespace DXEngine
{
    class TitleBarFrame
    {
    public:
        enum class Button { None, Minimise, Maximise, Close };

        // What was drawn, in pixels of the window's picture.
        struct Layout
        {
            int height = 32;                            // of the bar; 0: there is none now (the buttons do not count either)
            RECT minimise{}, maximise{}, close{};
            std::vector<RECT> kept;                     // takes clicks itself: menus, buttons of the program's own
            bool moves = true;                          // the rest moves the window (false: the click is the program's, to close an open menu for one)
        };
        void SetLayout(Layout layout) { m_Layout = std::move(layout); }
        const Layout& GetLayout() const { return m_Layout; }

        // For drawing the buttons: the mouse is over this one / it was pressed on this one and is still held.
        Button Hovered() const { return m_Hovered; }
        Button Pressed() const { return m_Pressed; }

        // What Windows is told about a place in the picture (HTCAPTION, HTCLOSE ...). 'edge': how much of the top is there to change the height by.
        static LRESULT At(const Layout& layout, POINT place, int width, int edge, bool maximised);

        // A message of the window: the answer, or nothing when it is not about the title bar.
        std::optional<LRESULT> Handle(HWND window, UINT msg, WPARAM wParam, LPARAM lParam);

        // Its thin edge is dark, as the bar is.
        static void MakeEdgeDark(HWND window);

    private:
        void Press(HWND window, Button button);
        static void ShowMenu(HWND window, POINT at);

        Layout m_Layout;
        Button m_Hovered = Button::None, m_Pressed = Button::None;
    };
}
