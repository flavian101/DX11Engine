#pragma once
#include "input/PlayerInput.h"
#include <memory>

namespace DXEngine
{
    class Camera;

    // ==================================================================
    // FlyCameraController: a free camera for a game, flown with the player's input (W A S D, the mouse, Space up, C / Left Ctrl down,
    // Shift faster). Game.exe uses it when a scene has no camera of its own. It reads a PlayerInput, so it does not care where the input
    // came from (the keyboard and mouse through GameInput, or a test), and it only writes the Camera (a plain view).
    // (The editor's camera is EditorCamera: orbit, pan, frame and views on top of flying.)
    // ==================================================================
    class FlyCameraController
    {
    public:
        FlyCameraController();

        const std::shared_ptr<Camera>& GetCamera() const { return m_Camera; }

        void Update(const PlayerInput& input, float dt);

        void  SetMoveSpeed(float speed) { m_MoveSpeed = speed; }
        float GetMoveSpeed() const { return m_MoveSpeed; }
        float lookSensitivity = 0.002f;     // radians per pixel
        float runMultiplier = 3.0f;

    private:
        std::shared_ptr<Camera> m_Camera;
        float m_MoveSpeed = 8.0f;
    };
}
