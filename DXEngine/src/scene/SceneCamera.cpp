#include "dxpch.h"
#include "SceneCamera.h"
#include "camera/Camera.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace SceneCamera
    {
        using namespace DirectX;

        namespace
        {
            XMFLOAT3 Normalized(float x, float y, float z, const XMFLOAT3& fallback)
            {
                const float len = std::sqrt(x * x + y * y + z * z);
                return len > 1e-8f ? XMFLOAT3{ x / len, y / len, z / len } : fallback;
            }

            // A lens that cannot make a projection (zero or negative planes, a field of view of 0 or 180) made into one that can.
            void SaneLens(const CameraComponent& lens, float& fovRadians, float& nearPlane, float& farPlane)
            {
                fovRadians = XMConvertToRadians(std::clamp(lens.fieldOfView, 1.0f, 170.0f));
                nearPlane = (std::max)(lens.nearPlane, 0.001f);
                farPlane = (std::max)(lens.farPlane, nearPlane + 0.01f);
            }
        }

        Entity FindPrimary(Scene& scene)
        {
            Entity best;
            uint32_t bestIndex = 0;
            auto view = scene.Registry().view<CameraComponent, TransformComponent>();
            for (const entt::entity id : view)
            {
                if (!view.get<CameraComponent>(id).primary) continue;
                const uint32_t index = static_cast<uint32_t>(entt::to_entity(id));
                if (!best.IsValid() || index < bestIndex) { best = scene.Wrap(id); bestIndex = index; }
            }
            return best;
        }

        XMFLOAT3 RotationLookingAlong(const XMFLOAT3& forward)
        {
            // Camera: forward = (0, 0, -1) turned by pitch about X, then yaw about Y = (-cos p sin y, sin p, -cos p cos y)
            const XMFLOAT3 f = Normalized(forward.x, forward.y, forward.z, { 0.0f, 0.0f, -1.0f });
            const float pitch = std::asin(std::clamp(f.y, -1.0f, 1.0f));
            const float horizontal = std::sqrt(f.x * f.x + f.z * f.z);
            const float yaw = horizontal > 1e-6f ? std::atan2(-f.x, -f.z) : 0.0f;    // straight up or down: any yaw will do
            return { pitch, yaw, 0.0f };
        }

        void Apply(const XMFLOAT4X4& world, const CameraComponent& lens, Camera& camera)
        {
            camera.SetPosition({ world._41, world._42, world._43 });
            camera.SetRotation(RotationLookingAlong({ world._31, world._32, world._33 }));
            float fov = 0.0f, nearPlane = 0.0f, farPlane = 0.0f;
            SaneLens(lens, fov, nearPlane, farPlane);
            camera.SetProjectionParams(fov, camera.GetAspectRatio(), nearPlane, farPlane);
            camera.SetOrthographic(lens.projection == CameraProjection::Orthographic, (std::max)(lens.orthoSize, 0.01f));
        }

        bool Apply(Entity entity, Camera& camera)
        {
            const CameraComponent* lens = entity.TryGet<CameraComponent>();
            const TransformComponent* transform = entity.TryGet<TransformComponent>();
            if (!lens || !transform) return false;
            Apply(transform->world, *lens, camera);
            return true;
        }

        std::array<XMFLOAT3, 8> FrustumCorners(const XMFLOAT4X4& world, const CameraComponent& lens, float aspect, float farLimit)
        {
            float fov = 0.0f, nearPlane = 0.0f, farPlane = 0.0f;
            SaneLens(lens, fov, nearPlane, farPlane);
            farPlane = std::clamp(farLimit, nearPlane + 0.01f, farPlane);
            if (!(aspect > 0.0f) || !std::isfinite(aspect)) aspect = 16.0f / 9.0f;

            // the entity's axes without its scale: a scaled camera entity does not have a stretched view
            const XMFLOAT3 right = Normalized(world._11, world._12, world._13, { 1.0f, 0.0f, 0.0f });
            const XMFLOAT3 up = Normalized(world._21, world._22, world._23, { 0.0f, 1.0f, 0.0f });
            const XMFLOAT3 forward = Normalized(world._31, world._32, world._33, { 0.0f, 0.0f, 1.0f });
            const XMFLOAT3 eye{ world._41, world._42, world._43 };

            std::array<XMFLOAT3, 8> corners{};
            const float tanHalf = std::tan(fov * 0.5f);
            const float distances[2] = { nearPlane, farPlane };
            const float sx[4] = { -1.0f, 1.0f, 1.0f, -1.0f };
            const float sy[4] = { -1.0f, -1.0f, 1.0f, 1.0f };
            for (int plane = 0; plane < 2; ++plane)
            {
                const float d = distances[plane];
                const float halfH = lens.projection == CameraProjection::Orthographic ? (std::max)(lens.orthoSize, 0.01f) * 0.5f : d * tanHalf;
                const float halfW = halfH * aspect;
                for (int i = 0; i < 4; ++i)
                {
                    const float x = sx[i] * halfW, y = sy[i] * halfH;
                    corners[plane * 4 + i] = { eye.x + forward.x * d + right.x * x + up.x * y,
                                               eye.y + forward.y * d + right.y * x + up.y * y,
                                               eye.z + forward.z * d + right.z * x + up.z * y };
                }
            }
            return corners;
        }
    }
}
