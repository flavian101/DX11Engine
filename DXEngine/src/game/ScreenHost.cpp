#include "dxpch.h"
#include "ScreenHost.h"
#include "events/KeyEvent.h"
#include "events/MouseEvent.h"
#include "input/Input.h"
#include "platform/windows/Window.h"
#include "renderer/Core/RenderView.h"
#include "ui/ScreenDrawList.h"

namespace DXEngine
{
    void ScreenHost::OnEvent(Event& event)
    {
        switch (event.GetEventType())
        {
        case EventType::KeyPressed:
            if (auto& key = static_cast<KeyPressedEvent&>(event); key.GetRepeatCount() == 0) m_Keys.push_back(key.GetKeyCode());
            break;
        case EventType::MouseButtonPressed:
            if (static_cast<MouseButtonPressedEvent&>(event).GetMouseButton() == VK_LBUTTON) m_Down = m_Tapped = true;
            break;
        case EventType::MouseButtonReleased:
            if (static_cast<MouseButtonReleasedEvent&>(event).GetMouseButton() == VK_LBUTTON) m_Down = false;
            break;
        default: break;
        }
    }

    ScreenAsked ScreenHost::Update(Scene& scene, Window& window, float gameTime, float realTime, bool live)
    {
        ScreenInput input;
        if (m_Down && !(GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000)) m_Down = false;      // (let go outside the window)
        input.down = m_Down || m_Tapped;
        POINT at{};
        if (live)
        {
            input.keys.swap(m_Keys);
            if (!window.IsCursorCaptured() && GetCursorPos(&at) && ScreenToClient(window.GetHwnd(), &at))
            {
                input.pointer = true;
                input.x = static_cast<float>(at.x);
                input.y = static_cast<float>(at.y);
            }
        }
        const bool used = m_Tapped && live;
        m_Tapped = false;
        m_Keys.clear();

        const bool wanted = m_Screen.WantsPointer();
        const ScreenAsked asked = m_Screen.Update(scene, input, gameTime, realTime, static_cast<float>(window.GetWidth()), static_cast<float>(window.GetHeight()));
        const auto held = [] { return Input::HasInstance() && Input::IsKeyPressed(VK_SPACE); };
        if (m_Screen.WantsPointer())
        {
            if (window.IsCursorCaptured()) { window.ReleaseCursor(); m_TakeMouse = true; }
            else if (used) m_TakeMouse = true;
            m_LettingGo = false;
        }
        else
        {
            if (wanted && m_TakeMouse && !window.IsCursorCaptured() && GetForegroundWindow() == window.GetHwnd()) window.CaptureCursor();
            m_TakeMouse = false;
            m_LettingGo = (wanted || m_LettingGo) && held();
        }
        return asked;
    }

    void ScreenHost::Show(Scene& scene, RenderView& view, float width, float height)
    {
        auto list = std::make_shared<ScreenDrawList>(ScreenDrawing::Build(scene, width, height, {}));
        view.SetScreen(list->Empty() ? nullptr : std::move(list));
    }
}
