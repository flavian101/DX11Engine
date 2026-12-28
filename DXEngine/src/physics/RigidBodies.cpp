#include "dxpch.h"
#include "RigidBodies.h"
#include "scene/Components.h"
#include "scene/scatter/ScatterComponent.h"
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        // the world matrix of what is above it, from the fields as they are now
        XMMATRIX Above(Scene& scene, Entity e)
        {
            XMMATRIX world = XMMatrixIdentity();
            for (Entity p = scene.GetParent(e); p.IsValid(); p = scene.GetParent(p))
                if (const TransformComponent* t = p.TryGet<TransformComponent>()) world = XMMatrixMultiply(world, t->Local());
            return world;
        }

        XMVECTOR TurnOf(const XMMATRIX& m)
        {
            XMVECTOR scale, turn, position;
            return XMMatrixDecompose(&scale, &turn, &position, m) ? XMQuaternionNormalize(turn) : XMQuaternionIdentity();
        }

        void Gather(Scene& scene, Entity e, std::vector<Entity>& parts)
        {
            if (e.Has<ColliderComponent>() && e.Has<TransformComponent>()) parts.push_back(e);
            for (Entity child = scene.FirstChild(e); child.IsValid(); child = scene.NextSibling(child))
                if (!child.Has<CharacterControllerComponent>() && !RigidBodies::Falls(scene, child)) Gather(scene, child, parts);
        }
    }

    bool RigidBodies::Falls(Scene& scene, Entity e)
    {
        if (!e.Has<RigidBodyComponent>() || !e.Has<TransformComponent>() || e.Has<MoverComponent>() || e.Has<RotatorComponent>() || e.Has<PathFollowerComponent>() || e.Has<TerrainComponent>()
            || e.Has<ScatterComponent>()) return false;                    // (what it scatters stands on other things: there is nothing here to fall)
        for (Entity p = e; p.IsValid(); p = scene.GetParent(p))
            if (p.Has<CharacterControllerComponent>()) return false;
        return true;
    }

    Entity RigidBodies::Over(Scene& scene, Entity e)
    {
        for (; e.IsValid(); e = scene.GetParent(e))
            if (Falls(scene, e)) return e;
        return Entity();
    }

    std::vector<Entity> RigidBodies::PartsOf(Scene& scene, Entity body)
    {
        std::vector<Entity> parts;
        Gather(scene, body, parts);
        return parts;
    }

    std::vector<RigidBodies::Part> RigidBodies::PlanFor(Scene& scene, Entity, const std::vector<Entity>& entities, const ColliderShapes::Pose& pose)
    {
        std::vector<Part> parts;
        const XMVECTOR at = XMLoadFloat3(&pose.position), back = XMQuaternionConjugate(XMLoadFloat4(&pose.rotation));
        for (Entity e : entities)
        {
            ColliderShapes::Pose own;
            if (!ColliderShapes::PoseOf(e.Get<TransformComponent>().world, own)) continue;
            Part part{ ColliderShapes::PlanFor(scene, e, e.Get<ColliderComponent>(), own), {}, {} };
            XMStoreFloat3(&part.position, XMVector3Rotate(XMLoadFloat3(&own.position) - at, back));
            XMStoreFloat4(&part.rotation, XMQuaternionMultiply(XMLoadFloat4(&own.rotation), back));
            parts.push_back(std::move(part));
        }
        return parts;
    }

    PhysicsShapePtr RigidBodies::Together(const std::vector<Part>& parts, const PhysicsShapePtr* shapes)
    {
        std::vector<PhysicsShapes::Part> all;
        for (size_t i = 0; i < parts.size(); ++i)
            if (shapes[i]) all.push_back({ shapes[i], parts[i].position, parts[i].rotation });
        if (all.empty()) return nullptr;
        const auto here = [](const PhysicsShapes::Part& p) { return std::fabs(p.position.x) + std::fabs(p.position.y) + std::fabs(p.position.z) < 1e-5f && std::fabs(p.rotation.w) > 0.9999999f; };
        return all.size() == 1 && here(all[0]) ? all[0].shape : PhysicsShapes::Together(all);
    }

    PhysicsWorld::Falls RigidBodies::HowItFalls(const RigidBodyComponent& b)
    {
        return { b.mass, b.gravity, b.damping, b.turnDamping, { b.lockX, b.lockY, b.lockZ }, { b.lockTurnX, b.lockTurnY, b.lockTurnZ }, b.fast };
    }

    XMFLOAT4 RigidBodies::RotationOf(Scene& scene, Entity entity, const XMFLOAT4& body)
    {
        // (XMQuaternionMultiply(a, b): a, then b)
        const XMVECTOR world = XMQuaternionMultiply(XMLoadFloat4(&entity.Get<TransformComponent>().rotation), TurnOf(Above(scene, entity)));
        XMFLOAT4 own;
        XMStoreFloat4(&own, XMQuaternionNormalize(XMQuaternionMultiply(world, XMQuaternionConjugate(XMLoadFloat4(&body)))));
        return own;
    }

    void RigidBodies::Place(Scene& scene, Entity entity, const XMFLOAT4& own, const XMFLOAT3& position, const XMFLOAT4& rotation)
    {
        TransformComponent& t = entity.Get<TransformComponent>();
        const XMMATRIX above = Above(scene, entity);
        XMVECTOR determinant;
        const XMMATRIX back = XMMatrixInverse(&determinant, above);
        if (std::fabs(XMVectorGetX(determinant)) < 1e-15f) return;                 // what it hangs on has no size
        XMStoreFloat3(&t.position, XMVector3TransformCoord(XMLoadFloat3(&position), back));
        const XMVECTOR world = XMQuaternionMultiply(XMLoadFloat4(&own), XMLoadFloat4(&rotation));
        XMStoreFloat4(&t.rotation, XMQuaternionNormalize(XMQuaternionMultiply(world, XMQuaternionConjugate(TurnOf(above)))));
    }
}
