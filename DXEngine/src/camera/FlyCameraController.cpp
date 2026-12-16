#include "dxpch.h"
#include "camera/FlyCameraController.h"
#include "camera/Camera.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    FlyCameraController::FlyCameraController()
        : m_Camera(std::make_shared<Camera>())
    {
        m_Camera->SetProjectionParams(DirectX::XM_PIDIV4, 16.0f / 9.0f, 0.1f, 1000.0f);
    }

    void FlyCameraController::Update(const PlayerInput& input, float dt)
    {
        using namespace DirectX;
        Camera& camera = *m_Camera;

        // look: right turns right, down looks down; never straight up or down
        XMFLOAT3 rotation = camera.GetRotationFloat3();
        rotation.y += input.lookX * lookSensitivity;
        rotation.x = std::clamp(rotation.x - input.lookY * lookSensitivity, -1.5f, 1.5f);
        camera.SetRotation(rotation);

        // move: along the view, the picture's right, and straight up / down
        const XMFLOAT3 f = camera.GetForwardVector(), r = camera.GetScreenRight();
        const float up = (input.jump ? 1.0f : 0.0f) - (input.crouch ? 1.0f : 0.0f);
        XMFLOAT3 d{ f.x * input.moveZ + r.x * input.moveX, f.y * input.moveZ + r.y * input.moveX + up, f.z * input.moveZ + r.z * input.moveX };
        const float length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (length < 1e-5f || dt <= 0.0f) return;
        const float step = m_MoveSpeed * (input.run ? runMultiplier : 1.0f) * dt / std::max(length, 1.0f);
        XMFLOAT3 p = camera.GetPositionFloat3();
        camera.SetPosition({ p.x + d.x * step, p.y + d.y * step, p.z + d.z * step });
    }
}
