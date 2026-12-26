#include "dxpch.h"
#include "GameInput.h"
#include "events/MouseEvent.h"
#include "input/Input.h"

namespace DXEngine
{
    void GameInput::OnEvent(Event& event)
    {
        if (!m_Enabled) return;
        if (event.GetEventType() == EventType::MouseScrolled) { m_Zoom += static_cast<MouseScrolledEvent&>(event).GetYOffset(); return; }
        if (event.GetEventType() != EventType::MouseMoved) return;
        auto& moved = static_cast<MouseMovedEvent&>(event);
        if (!moved.GetIsCaptured()) return;                 // a free cursor is pointing at something, not turning the view
        m_LookX += moved.GetX();
        m_LookY += moved.GetY();
    }

    PlayerInput GameInput::Read()
    {
        PlayerInput in;
        if (!m_Enabled) return in;
        in.lookX = m_LookX;
        in.lookY = m_LookY;
        in.zoom = m_Zoom;
        Clear();
        if (!Input::HasInstance()) return in;

        const auto down = [](int key) { return Input::IsKeyPressed(key); };
        if (down('W') || down(VK_UP))    in.moveZ += 1.0f;
        if (down('S') || down(VK_DOWN))  in.moveZ -= 1.0f;
        if (down('D') || down(VK_RIGHT)) in.moveX += 1.0f;
        if (down('A') || down(VK_LEFT))  in.moveX -= 1.0f;
        in.run = down(VK_SHIFT);
        in.jump = down(VK_SPACE);
        in.crouch = down('C') || down(VK_LCONTROL);
        return in;
    }
}
