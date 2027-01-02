#pragma once

namespace DXEngine
{
    // Which keys and mouse buttons are down at this moment. A Window has one (Window::GetInput); whoever asks is handed it, and null means that there
    // is no window: nothing is held. What happened in between comes as events.
    class Input
    {
    public:
        virtual ~Input() = default;
        virtual bool IsKeyPressed(int keycode) const = 0;                // a VK_ code
        virtual bool IsMouseButtonPressed(int button) const = 0;         // VK_LBUTTON, VK_RBUTTON, VK_MBUTTON
    };
}
