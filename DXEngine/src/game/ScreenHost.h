#pragma once
// ============================================================================
// ScreenHost: a GameScreen in a window. It collects the keys and the mouse for it, frees the mouse while there is something to click and gives it back to
// the camera afterwards. Game.exe and the editor's Play each have one:
//
//     host.OnEvent(event)                                               every event (it takes none)
//     const ScreenAsked asked = host.Update(scene, window, dt, dt, live)   once a frame, before the game's systems
//     host.HasTheInput()                                                the player's keys and mouse steer nobody now
//     host.Paused()                                                     the game's time stands still
//     host.Show(scene, view, width, height)                             before the view is drawn
// ============================================================================
#include "ui/GameScreen.h"

namespace DXEngine
{
    class Event;
    class RenderView;
    class Window;

    class ScreenHost
    {
    public:
        void OnEvent(Event& event);
        // 'live' false: on the way to another scene. What is on the screen goes on, and nobody presses anything.
        ScreenAsked Update(Scene& scene, Window& window, float gameTime, float realTime, bool live);
        bool Paused() const { return m_Screen.Paused(); }
        bool WantsPointer() const { return m_Screen.WantsPointer(); }
        bool HasTheInput() const { return m_Screen.Paused() || m_Screen.WantsPointer() || m_LettingGo; }
        // Somebody else freed the mouse (Escape): it is not taken again when the menu closes.
        void ForgetMouse() { m_TakeMouse = false; }
        // The game starts or ends.
        void Reset() { *this = ScreenHost(); }

        static void Show(Scene& scene, RenderView& view, float width, float height);

    private:
        GameScreen m_Screen;
        std::vector<int> m_Keys;
        bool m_Down = false;                             // the left mouse button
        bool m_Tapped = false;                           // ... went down since the last frame, and may be up again
        bool m_TakeMouse = false;                        // it was the camera's before, or was used here: it is the camera's when the last button is gone
        bool m_LettingGo = false;                        // the key that chose a button is still held: not a jump
    };
}
