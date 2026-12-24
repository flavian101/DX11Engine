#include "dxpch.h"
#include "CameraDirector.h"
#include "camera/Camera.h"
#include "scene/SceneCamera.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    Entity CameraDirector::Pick(Scene& scene)
    {
        Entity best;
        int bestPriority = 0;
        uint32_t bestIndex = 0;
        auto view = scene.Registry().view<CameraComponent, TransformComponent>();
        for (const entt::entity id : view)
        {
            const int priority = view.get<CameraComponent>(id).EffectivePriority();
            const uint32_t index = static_cast<uint32_t>(entt::to_entity(id));
            if (!best.IsValid() || priority > bestPriority || (priority == bestPriority && index < bestIndex))
            {
                best = scene.Wrap(id);
                bestPriority = priority;
                bestIndex = index;
            }
        }
        return best;
    }

    void CameraDirector::Reset()
    {
        m_Current = Entity();
        m_HasView = false;
        m_Blend = m_BlendSeconds = 0.0f;
    }

    CameraDirector::View CameraDirector::Read(const Camera& camera)
    {
        View v;
        v.position = camera.GetPositionFloat3();
        const DirectX::XMFLOAT3 r = camera.GetRotationFloat3();
        v.pitch = r.x;
        v.yaw = r.y;
        v.fov = camera.GetFieldOfView();
        v.orthographic = camera.IsOrthographic();
        v.orthoHeight = camera.GetOrthographicHeight();
        return v;
    }

    void CameraDirector::Write(const View& v, Camera& camera)
    {
        camera.SetPosition(v.position);
        camera.SetRotation({ v.pitch, v.yaw, 0.0f });
        camera.SetProjectionParams(v.fov, camera.GetAspectRatio(), camera.GetNearPlane(), camera.GetFarPlane());
        camera.SetOrthographic(v.orthographic, v.orthoHeight);
    }

    bool CameraDirector::Update(Scene& scene, float dt, Camera& camera)
    {
        Entity pick = Pick(scene);
        if (!pick.IsValid())
        {
            Reset();
            return false;
        }

        if (!(pick == m_Current))
        {
            const float seconds = (std::max)(pick.Get<CameraComponent>().blendSeconds, 0.0f);
            const bool blend = m_HasView && seconds > 1e-4f;
            m_From = m_Last;
            m_Blend = 0.0f;
            m_BlendSeconds = blend ? seconds : 0.0f;
            if (!blend) camera.Cut();
            m_Current = pick;
        }

        SceneCamera::Apply(pick, camera);                   // where the camera is: the end of the blend
        if (m_BlendSeconds > 0.0f)
        {
            m_Blend += (std::max)(dt, 0.0f);
            const float t = std::clamp(m_Blend / m_BlendSeconds, 0.0f, 1.0f);
            if (t >= 1.0f)
                m_BlendSeconds = 0.0f;                      // arrived
            else
            {
                const float s = t * t * (3.0f - 2.0f * t);  // smoothstep: it eases out of the old view and into the new one
                const View to = Read(camera);
                View v;
                v.position = { m_From.position.x + (to.position.x - m_From.position.x) * s,
                               m_From.position.y + (to.position.y - m_From.position.y) * s,
                               m_From.position.z + (to.position.z - m_From.position.z) * s };
                v.pitch = m_From.pitch + (to.pitch - m_From.pitch) * s;
                v.yaw = m_From.yaw + std::remainder(to.yaw - m_From.yaw, DirectX::XM_2PI) * s;   // the short way round
                v.fov = m_From.fov + (to.fov - m_From.fov) * s;
                const bool second = s >= 0.5f;              // perspective <-> orthographic cannot blend: it switches half way
                v.orthographic = second ? to.orthographic : m_From.orthographic;
                v.orthoHeight = m_From.orthographic && to.orthographic ? m_From.orthoHeight + (to.orthoHeight - m_From.orthoHeight) * s
                                                                       : (second ? to.orthoHeight : m_From.orthoHeight);
                Write(v, camera);
            }
        }
        m_Last = Read(camera);
        m_HasView = true;
        return true;
    }
}
