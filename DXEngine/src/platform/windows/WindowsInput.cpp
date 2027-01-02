#include "dxpch.h"
#include "WindowsInput.h"

namespace DXEngine
{
    bool WindowsInput::IsKeyPressed(int keycode) const { return (GetAsyncKeyState(keycode) & 0x8000) != 0; }
    bool WindowsInput::IsMouseButtonPressed(int button) const { return (GetAsyncKeyState(button) & 0x8000) != 0; }
}
