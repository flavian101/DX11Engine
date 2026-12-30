#include "dxpch.h"
#include "Triggers.h"
#include "audio/SoundComponents.h"
#include "game/GameSystems.h"
#include "physics/ColliderShapes.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/SceneDoorComponent.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/AnimationStates.h"
#include "scene/keyframes/KeyframesComponent.h"
#include "ui/ScreenComponents.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kJump = 5.0f;            // metres in one frame: it was put elsewhere, not walked there

        // A character, or something that falls
        struct Walker
        {
            entt::entity id;
            XMFLOAT3 feet, before;               // the body's place, for a thing
            float radius, reach;                 // about how thick it is, and how far it goes from its place at most
            PhysicsShapePtr shape;               // a character's is made when a Trigger is near
            XMFLOAT4 rotation{ 0, 0, 0, 1 };
            float height = 0.0f;                 // 0: a thing
        };

        bool Holds(const std::vector<entt::entity>& list, entt::entity id) { return std::find(list.begin(), list.end(), id) != list.end(); }

        bool PartOf(Scene& scene, Entity e, entt::entity whole)
        {
            for (; e.IsValid(); e = scene.GetParent(e))
                if (e.Id() == whole) return true;
            return false;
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
            Walker w{ id, {}, {}, std::max(c.radius, 0.01f), 0.0f, nullptr };
            w.height = std::max(c.height, 0.02f);
            w.reach = w.height + w.radius;
            XMStoreFloat3(&w.feet, GameSystems::WorldNow(scene, scene.Wrap(id)).r[3]);
            w.feet.y += c.runtime.stepLag;
            walkers.push_back(std::move(w));
        }
        bool things = false;
        for (auto [id, trigger] : registry.view<TriggerComponent>().each()) things |= trigger.things;
        if (things)
            for (auto [id, body] : registry.view<RigidBodyComponent>().each())
                if (const RigidBodyRuntime& rt = body.runtime; rt.shape && !registry.all_of<CharacterControllerComponent>(id))
                {
                    const float reach = PhysicsShapes::Reach(*rt.shape);
                    walkers.push_back({ id, rt.position, {}, std::max(reach * 0.5f, 0.01f), reach, rt.shape, rt.rotation });
                }
        for (Walker& w : walkers)
        {
            const auto known = m_Feet.find(w.id);
            w.before = known == m_Feet.end() ? w.feet : known->second;
            if (XMVectorGetX(XMVector3Length(XMLoadFloat3(&w.feet) - XMLoadFloat3(&w.before))) > kJump) w.before = w.feet;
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
            const Entity here = scene.Wrap(id);

            PhysicsShapePtr shape;
            ColliderShapes::Pose pose;
            for (Walker& walker : walkers)
            {
                if (!(walker.height > 0.0f ? trigger.characters : trigger.things)) continue;
                const XMVECTOR feet = XMLoadFloat3(&walker.feet), before = XMLoadFloat3(&walker.before);
                const float moved = XMVectorGetX(XMVector3Length(feet - before));
                bool now = false, passed = false;
                if (XMVectorGetX(XMVector3Length(middle - feet)) <= reach + walker.reach + moved && !PartOf(scene, here, walker.id))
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
                        return PhysicsShapes::Touch(*shape, pose.position, pose.rotation, *walker.shape, p, walker.rotation);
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
            const auto follow = [&](Uuid& trigger)                 // (any other entity a component names, too)
            {
                if (trigger.IsNull()) return;
                for (const auto& [other, its] : pairs)
                    if (scene.GetUuid(other) == trigger) { trigger = scene.GetUuid(its); break; }
            };
            Entity one = copy;
            if (MoverComponent* m = one.TryGet<MoverComponent>()) follow(m->trigger);
            if (PathFollowerComponent* f = one.TryGet<PathFollowerComponent>()) { follow(f->trigger); follow(f->path); }
            if (KeyframesComponent* k = one.TryGet<KeyframesComponent>()) follow(k->trigger);
            if (SceneDoorComponent* d = one.TryGet<SceneDoorComponent>()) follow(d->trigger);
            if (ParticleEmitterComponent* p = one.TryGet<ParticleEmitterComponent>()) follow(p->trigger);
            if (SoundComponent* s = one.TryGet<SoundComponent>()) follow(s->trigger);
            if (SoundSpaceComponent* s = one.TryGet<SoundSpaceComponent>()) follow(s->trigger);
            if (ScreenRectComponent* r = one.TryGet<ScreenRectComponent>()) follow(r->trigger);
            if (ScreenButtonComponent* b = one.TryGet<ScreenButtonComponent>()) follow(b->menu);
            if (AnimationStatesComponent* a = one.TryGet<AnimationStatesComponent>())
                for (AnimationValue& v : a->values) follow(v.trigger);
            if (AnimationEventsComponent* a = one.TryGet<AnimationEventsComponent>())
                for (AnimationEvent& happens : a->events) follow(happens.target);
        }
    }
}
