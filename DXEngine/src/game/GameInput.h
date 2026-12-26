#pragma once
#include "game/PlayerInput.h"

namespace DXEngine
{
    class Event;

    // ==================================================================
    // GameInput: the keyboard and the mouse as a PlayerInput. The host hands it every event (OnEvent) and gives the gameplay
    // systems Read as their input source:
    //
    //     GameInput input;
    //     GameSystems::RegisterBuiltIn(game, [&input] { return input.Read(); });
    //     void OnEvent(Event& e) { input.OnEvent(e); ... }
    //
    //   W A S D / arrows  move          Shift  run          Space  jump          C / Left Ctrl  crouch
    //   mouse             look, while the cursor is captured (the window sends movement as deltas then)
    //   mouse wheel       nearer and farther (a spring arm that may zoom)
    //
    // Read collects the mouse movement and the wheel since the last Read. Keys are read from Input, so nothing is pressed before a window exists.
    // ==================================================================
    class GameInput
    {
    public:
        void OnEvent(Event& event);
        PlayerInput Read();

        // Off: Read gives nothing and mouse movement is dropped (the editor while it is not playing).
        void SetEnabled(bool enabled) { m_Enabled = enabled; if (!enabled) Clear(); }
        bool IsEnabled() const { return m_Enabled; }
        void Clear() { m_LookX = m_LookY = m_Zoom = 0.0f; }

    private:
        bool  m_Enabled = true;
        float m_LookX = 0.0f;
        float m_LookY = 0.0f;
        float m_Zoom = 0.0f;
    };
}
