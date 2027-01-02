#pragma once
#include "imgui.h"
#include "platform/windows/TitleBarFrame.h"
#include <memory>

namespace DXEngine
{
    class Window;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // TitleBar: the window's title bar, drawn by the editor in place of Windows' (TitleBarFrame has what Windows must know about it). It is
    // ImGui's main menu bar with the logo at the left and the window's buttons at the right; between them is room for whatever the editor puts there:
    //
    //     if (bar.Begin(TitleBar::StateOf(window)))
    //     {
    //         if (ImGui::BeginMenu("File")) { ... }
    //         bar.KeepSoFar();                            // the menus take clicks; the rest of the bar moves the window
    //         ImGui::SetCursorPosX(...); ImGui::Button("Play"); bar.Keep();      // ... and so does a button of ours
    //         bar.End();                                  // no further right than bar.Right()
    //     }
    //     TitleBar::Tell(window, bar.Drawn());            // in every frame, also when it was not drawn
    //
    // Nothing is drawn of what is not there: a window with Windows' own title bar, or one that fills the screen, has no buttons here.
    // ==================================================================
    class TitleBar
    {
    public:
        struct State
        {
            bool buttons = true;                       // the window has this bar for its title bar
            bool maximised = false;
            bool inFront = true;                       // (else its buttons are dim)
            TitleBarFrame::Button hovered = TitleBarFrame::Button::None, pressed = TitleBarFrame::Button::None;
        };
        static State StateOf(Window* window);          // null: a bar without buttons
        static void Tell(Window* window, const TitleBarFrame::Layout& drawn);

        // The logo, from the program's own icon. Without it (no device) the bar begins with the menus.
        void UseLogo(RHI::IGraphicsDevice& device);

        bool Begin(const State& state);                // false: nothing is seen of it, and there is no End
        void Keep();                                   // the last item takes clicks itself, over the whole height of the bar
        void KeepSoFar();                              // so does everything from the logo to where the next item would be
        float Right() const { return m_Right; }        // where the buttons begin (as ImGui::SetCursorPosX counts)
        void End();

        // Begin: none so far in this frame.
        void Hide() { m_Drawn = Nothing(); }
        const TitleBarFrame::Layout& Drawn() const { return m_Drawn; }

        static float Height();                         // in pixels, at the editor's scale

    private:
        static TitleBarFrame::Layout Nothing();
        void DrawButtons();

        State m_State;
        TitleBarFrame::Layout m_Drawn = Nothing();
        float m_Left = 0.0f, m_Right = 0.0f;
        std::shared_ptr<RHI::ITexture> m_Logo;
        uint32_t m_LogoSide = 0;
    };
}
