#pragma once
#include "input/PlayerInput.h"

namespace DXEngine
{
    class Event;
    class Input;

    // ==================================================================
    // GameInput: the keyboard and the mouse as a PlayerInput. The host hands it every event (OnEvent) and gives the gameplay
    // systems Read as their input source:
    //
    //     GameInput input;
    //     GameSystems::RegisterBuiltIn(game, [&input, &window] { return input.Read(&window.GetInput()); });
    //     void OnEvent(Event& e) { input.OnEvent(e); ... }
    //
    //   W A S D / arrows  move          Shift  run          Space  jump          C / Ctrl  crouch      (the standard ones of InputActions)
    //   mouse             look, while the cursor is captured (the window sends movement as deltas then)
    //   mouse wheel       nearer and farther (a spring arm that may zoom)
    //
    // Read collects the mouse movement, the wheel and what was pressed since the last Read. Which keys are held is asked of 'held', the
    // window's Input; without one nothing is. A click the host took for itself (Event::Handled: the one that gives the mouse to the game) is not the game's.
    // ==================================================================
    class GameInput
    {
    public:
        void OnEvent(Event& event);
        PlayerInput Read(const Input* held = nullptr);

        // Off: Read gives nothing and mouse movement is dropped (the editor while it is not playing).
        void SetEnabled(bool enabled) { m_Enabled = enabled; if (!enabled) Clear(); }
        bool IsEnabled() const { return m_Enabled; }
        void Clear() { m_LookX = m_LookY = m_Zoom = 0.0f; m_Pressed.reset(); m_Mouse.reset(); }

    private:
        bool  m_Enabled = true;
        float m_LookX = 0.0f;
        float m_LookY = 0.0f;
        float m_Zoom = 0.0f;
        KeySet m_Pressed;            // since the last Read
        KeySet m_Mouse;              // its buttons that went down in the game and are not up yet
    };
}
