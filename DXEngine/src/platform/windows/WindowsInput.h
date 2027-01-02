#pragma once
#include "input/Input.h"

namespace DXEngine
{
    class WindowsInput final : public Input
    {
    public:
        bool IsKeyPressed(int keycode) const override;
        bool IsMouseButtonPressed(int button) const override;
    };
}
