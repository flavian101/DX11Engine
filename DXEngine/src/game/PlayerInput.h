#pragma once
#include <functional>

namespace DXEngine
{
    // What the player asks for in one frame, independent of where it came from (keyboard and mouse: GameInput; a test: a script).
    struct PlayerInput
    {
        float moveX = 0.0f;          // -1 left .. 1 right
        float moveZ = 0.0f;          // -1 back .. 1 forward
        bool  run = false;
        bool  jump = false;          // held: a character on the ground leaves it
        bool  crouch = false;        // held (C / Left Ctrl): a fly camera goes down
        float lookX = 0.0f;          // mouse movement this frame, in pixels: right positive
        float lookY = 0.0f;          // down positive
        float zoom = 0.0f;           // notches of the mouse wheel this frame: towards what is looked at positive
    };

    // Asked once per frame by the systems that need input. Empty = nobody plays (no movement, no look).
    using PlayerInputSource = std::function<PlayerInput()>;
}
