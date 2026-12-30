#include "dxpch.h"
#include "GameInput.h"
#include "events/KeyEvent.h"
#include "events/MouseEvent.h"
#include "input/Input.h"
#include "input/InputActions.h"

namespace DXEngine
{
    void GameInput::OnEvent(Event& event)
    {
        if (!m_Enabled) return;
        const auto key = [](int code) { return static_cast<size_t>(code) & 0xFF; };
        switch (event.GetEventType())
        {
        case EventType::MouseScrolled: m_Zoom += static_cast<MouseScrolledEvent&>(event).GetYOffset(); break;
        case EventType::MouseMoved:
            if (auto& moved = static_cast<MouseMovedEvent&>(event); moved.GetIsCaptured())      // a free cursor is pointing at something, not turning the view
            {
                m_LookX += moved.GetX();
                m_LookY += moved.GetY();
            }
            break;
        case EventType::KeyPressed:
            if (auto& k = static_cast<KeyPressedEvent&>(event); k.GetRepeatCount() == 0 && !event.Handled) m_Pressed.set(key(k.GetKeyCode()));
            break;
        case EventType::MouseButtonPressed:
            if (event.Handled) break;
            m_Mouse.set(key(static_cast<MouseButtonPressedEvent&>(event).GetMouseButton()));
            m_Pressed.set(key(static_cast<MouseButtonPressedEvent&>(event).GetMouseButton()));
            break;
        case EventType::MouseButtonReleased: m_Mouse.reset(key(static_cast<MouseButtonReleasedEvent&>(event).GetMouseButton())); break;
        default: break;
        }
    }

    PlayerInput GameInput::Read()
    {
        PlayerInput in;
        if (!m_Enabled) return in;
        in.lookX = m_LookX;
        in.lookY = m_LookY;
        in.zoom = m_Zoom;
        in.pressed = m_Pressed;
        m_LookX = m_LookY = m_Zoom = 0.0f;
        m_Pressed.reset();

        if (Input::HasInstance())
        {
            // (let go outside the window: nobody told)
            if (!Input::IsMouseButtonPressed(VK_LBUTTON) && !Input::IsMouseButtonPressed(VK_RBUTTON) && !Input::IsMouseButtonPressed(VK_MBUTTON)) m_Mouse.reset();
            int count = 0;
            const InputKeys::Key* keys = InputKeys::All(count);
            for (int i = 0; i < count; ++i)
                if (!InputKeys::IsMouse(keys[i].code) && Input::IsKeyPressed(keys[i].code)) in.down.set(static_cast<size_t>(keys[i].code));
        }
        in.down |= m_Mouse;
        InputActions::Walk(nullptr, in);
        return in;
    }
}
