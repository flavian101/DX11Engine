#include "dxpch.h"
#include "Triggers.h"
#include "game/GameSystems.h"
#include "physics/ColliderShapes.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kJump = 5.0f;            // metres in one frame: it was put elsewhere, not walked there

        struct Walker
        {
            entt::entity id;
            XMFLOAT3 feet, before;
            float radius, height;
            PhysicsShapePtr shape;               // made when a Trigger is near
        };

        bool Holds(const std::vector<entt::entity>& list, entt::entity id) { return std::find(list.begin(), list.end(), id) != list.end(); }

        // the one it is part of, if any
        entt::entity CharacterOver(Scene& scene, Entity e)
        {
            for (; e.IsValid(); e = scene.GetParent(e))
                if (e.Has<CharacterControllerComponent>()) return e.Id();
            return entt::null;
        }
    }

    void TriggerWatch::Reset(Scene& scene)
    {
        m_Feet.clear();
        for (auto [id, trigger] : scene.Registry().view<TriggerComponent>().each()) trigger.runtime = {};
    }

    void TriggerWatch::Update(Scene& scene)
    {
        entt::registry& registry = scene.Registry();
        if (registry.view<TriggerComponent>().empty()) { m_Feet.clear(); return; }

        std::vector<Walker> walkers;
        for (auto [id, c, t] : registry.view<CharacterControllerComponent, TransformComponent>().each())
        {
            Walker w{ id, {}, {}, std::max(c.radius, 0.01f), std::max(c.height, 0.02f), nullptr };
            XMStoreFloat3(&w.feet, GameSystems::WorldNow(scene, scene.Wrap(id)).r[3]);
            w.feet.y += c.runtime.stepLag;
            const auto known = m_Feet.find(id);
            w.before = known == m_Feet.end() ? w.feet : known->second;
            if (XMVectorGetX(XMVector3Length(XMLoadFloat3(&w.feet) - XMLoadFloat3(&w.before))) > kJump) w.before = w.feet;
            walkers.push_back(std::move(w));
        }
        m_Feet.clear();
        for (const Walker& w : walkers) m_Feet.emplace(w.id, w.feet);

        for (auto [id, trigger, t] : registry.view<TriggerComponent, TransformComponent>().each())
        {
            TriggerRuntime& rt = trigger.runtime;
            rt.entered.clear();
            rt.left.clear();
            std::vector<entt::entity> inside;
            const ColliderComponent collider = trigger.AsCollider();
            XMFLOAT4X4 world;
            XMStoreFloat4x4(&world, GameSystems::WorldNow(scene, scene.Wrap(id)));
            // a ball round it: most are far from everybody
            const XMMATRIX w = XMLoadFloat4x4(&world);
            const float sx = XMVectorGetX(XMVector3Length(w.r[0])), sy = XMVectorGetX(XMVector3Length(w.r[1])), sz = XMVectorGetX(XMVector3Length(w.r[2]));
            const float largest = std::max({ sx, sy, sz });
            const float reach = largest * (collider.shape == ColliderShape::Box ? 0.5f * std::hypot(collider.size.x, collider.size.y, collider.size.z)
                                                                                : std::fabs(collider.radius) + std::fabs(collider.height));
            const XMVECTOR middle = XMVector3TransformCoord(XMLoadFloat3(&collider.offset), w);
            const entt::entity own = CharacterOver(scene, scene.Wrap(id));

            PhysicsShapePtr shape;
            ColliderShapes::Pose pose;
            for (Walker& walker : walkers)
            {
                if (walker.id == own) continue;
                const XMVECTOR feet = XMLoadFloat3(&walker.feet), before = XMLoadFloat3(&walker.before);
                const float moved = XMVectorGetX(XMVector3Length(feet - before));
                bool now = false, passed = false;
                if (XMVectorGetX(XMVector3Length(middle - feet)) <= reach + walker.height + walker.radius + moved)
                {
                    if (!shape)
                    {
                        if (!ColliderShapes::PoseOf(world, pose)) break;                     // it has no size
                        shape = ColliderShapes::Make({ collider, pose.toBody, {} }, {});
                        if (!shape) break;
                    }
                    if (!walker.shape) walker.shape = PhysicsShapes::Capsule(walker.radius, walker.height, { 0.0f, walker.height * 0.5f, 0.0f });
                    const auto touches = [&](FXMVECTOR at)
                    {
                        XMFLOAT3 p;
                        XMStoreFloat3(&p, at);
                        return PhysicsShapes::Touch(*shape, pose.position, pose.rotation, *walker.shape, p, { 0, 0, 0, 1 });
                    };
                    now = touches(feet);
                    // the way it came, no further apart than it is wide
                    const int steps = static_cast<int>(std::ceil(moved / walker.radius));
                    if (!now && !Holds(rt.inside, walker.id))
                        for (int i = 1; i < steps && !passed; ++i) passed = touches(XMVectorLerp(before, feet, static_cast<float>(i) / static_cast<float>(steps)));
                }
                if (now) inside.push_back(walker.id);
                const bool was = Holds(rt.inside, walker.id);
                if ((now && !was) || passed) rt.entered.push_back(walker.id);
                if (passed) rt.left.push_back(walker.id);
            }
            for (const entt::entity was : rt.inside)
                if (!Holds(inside, was)) rt.left.push_back(was);                              // walked out, or is no more
            rt.inside = std::move(inside);
        }
    }

    bool Triggers::Occupied(Scene& scene, Uuid trigger)
    {
        if (trigger.IsNull()) return false;
        Entity e = scene.FindByUuid(trigger);
        const TriggerComponent* t = e.IsValid() ? e.TryGet<TriggerComponent>() : nullptr;
        return t && !t->runtime.inside.empty();
    }

    void Triggers::Copied(Scene& scene, const std::vector<std::pair<Entity, Entity>>& pairs)
    {
        for (const auto& [original, copy] : pairs)
        {
            Entity mover = copy;
            MoverComponent* m = mover.TryGet<MoverComponent>();
            if (!m || m->trigger.IsNull()) continue;
            for (const auto& [other, its] : pairs)
                if (scene.GetUuid(other) == m->trigger) { m->trigger = scene.GetUuid(its); break; }
        }
    }
}
