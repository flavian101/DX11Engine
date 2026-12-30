#include "dxpch.h"
#include "SpringArm.h"
#include "TransformSystem.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    Entity SpringArm::CameraOf(Scene& scene, Entity arm)
    {
        for (Entity child = scene.FirstChild(arm); child.IsValid(); child = scene.NextSibling(child))
            if (child.Has<CameraComponent>() && child.Has<TransformComponent>()) return child;
        return Entity();
    }

    float SpringArm::Reach(const SpringArmComponent& a)
    {
        const float l = (std::max)(a.length, 0.0f);
        return std::sqrt(a.offset.x * a.offset.x + a.offset.y * a.offset.y + l * l);
    }

    XMFLOAT3 SpringArm::PlaceAt(Scene& scene, Entity arm, Entity camera, const XMFLOAT3& origin, const SpringArmComponent& a, float distance)
    {
        const XMMATRIX armWorld = TransformSystem::WorldNow(scene, arm);
        XMVECTOR scale, turn, position;
        XMFLOAT3 at = origin;
        if (!XMMatrixDecompose(&scale, &turn, &position, armWorld)) return at;
        const XMVECTOR reach = XMVectorSet(a.offset.x, a.offset.y, -(std::max)(a.length, 0.0f), 0.0f);
        const float full = XMVectorGetX(XMVector3Length(reach));
        const float f = full > 1e-5f ? std::clamp(distance / full, 0.0f, 1.0f) : 0.0f;
        XMStoreFloat3(&at, XMVectorAdd(XMLoadFloat3(&origin), XMVectorScale(XMVector3Rotate(reach, turn), f)));

        XMVECTOR det;
        const XMMATRIX toArm = XMMatrixInverse(&det, armWorld);
        if (std::fabs(XMVectorGetX(det)) < 1e-12f) return at;           // a zero scale: the camera cannot be placed under it
        TransformComponent& ct = camera.Get<TransformComponent>();
        XMStoreFloat3(&ct.position, XMVector3TransformCoord(XMLoadFloat3(&at), toArm));
        ct.rotation = { 0.0f, 0.0f, 0.0f, 1.0f };
        return at;
    }

    bool SpringArm::PlaceCamera(Scene& scene, Entity arm)
    {
        const SpringArmComponent* a = arm.TryGet<SpringArmComponent>();
        Entity camera = CameraOf(scene, arm);
        if (!a || !camera.IsValid() || !arm.Has<TransformComponent>()) return false;
        XMFLOAT3 origin;
        XMStoreFloat3(&origin, TransformSystem::WorldNow(scene, arm).r[3]);
        PlaceAt(scene, arm, camera, origin, *a, Reach(*a));
        return true;
    }
}
