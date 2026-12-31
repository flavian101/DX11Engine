#include "dxpch.h"
#include "Triggers.h"
#include "core/Log.h"
#include "physics/ColliderShapes.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/TransformSystem.h"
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
            int layer = PhysicsLayers::kThings;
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
        m_Unknown.clear();
        ForgetRuntime<TriggerComponent>(scene.Registry());
    }

    void TriggerWatch::Update(Scene& scene, const PhysicsLayers& layers)
    {
        entt::registry& registry = scene.Registry();
        if (registry.view<TriggerComponent>().empty()) { m_Feet.clear(); return; }

        std::vector<Walker> walkers;
        for (auto [id, c, t] : registry.view<CharacterControllerComponent, TransformComponent>().each())
        {
            Walker w{ id, {}, {}, std::max(c.radius, 0.01f), 0.0f, nullptr };
            w.height = std::max(c.height, 0.02f);
            w.reach = w.height + w.radius;
            w.layer = layers.Of(c.layer, PhysicsLayers::kCharacters);
            XMStoreFloat3(&w.feet, TransformSystem::WorldNow(scene, scene.Wrap(id)).r[3]);
            w.feet.y += RuntimeOf<CharacterControllerComponent>(registry, id).stepLag;
            walkers.push_back(std::move(w));
        }
        bool things = false;
        for (auto [id, trigger] : registry.view<TriggerComponent>().each()) things |= trigger.things;
        if (things)
            for (auto [id, body] : registry.view<RigidBodyComponent>().each())
                if (const RigidBodyRuntime& rt = RuntimeOf<RigidBodyComponent>(registry, id); rt.shape && !registry.all_of<CharacterControllerComponent>(id))
                {
                    const float reach = PhysicsShapes::Reach(*rt.shape);
                    walkers.push_back({ id, rt.position, {}, std::max(reach * 0.5f, 0.01f), reach, rt.shape, rt.rotation, 0.0f, rt.layer });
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
            TriggerRuntime& rt = RuntimeOf<TriggerComponent>(registry, id);
            rt.entered.clear();
            rt.left.clear();
            std::vector<entt::entity> inside;
            const ColliderComponent collider = trigger.AsCollider();
            XMFLOAT4X4 world;
            XMStoreFloat4x4(&world, TransformSystem::WorldNow(scene, scene.Wrap(id)));
            // a ball round it: most are far from everybody
            const XMMATRIX w = XMLoadFloat4x4(&world);
            const float sx = XMVectorGetX(XMVector3Length(w.r[0])), sy = XMVectorGetX(XMVector3Length(w.r[1])), sz = XMVectorGetX(XMVector3Length(w.r[2]));
            const float largest = std::max({ sx, sy, sz });
            const float reach = largest * (collider.shape == ColliderShape::Box ? 0.5f * std::hypot(collider.size.x, collider.size.y, collider.size.z)
                                                                                : std::fabs(collider.radius) + std::fabs(collider.height));
            const XMVECTOR middle = XMVector3TransformCoord(XMLoadFloat3(&collider.offset), w);
            const Entity here = scene.Wrap(id);

            // (a layer that is not there has nobody on it)
            const LayerMask wanted = trigger.only.empty() ? LayerMask() : layers.Mask(trigger.only);
            for (const std::string& name : trigger.only)
                if (layers.Find(name) < 0 && m_Unknown.insert(name).second)
                {
                    const NameComponent* called = registry.try_get<NameComponent>(id);
                    Log::Warning("Physics", "The Trigger '" + (called ? called->name : std::string("something")) + "' waits for the layer '" + name + "', which this project does not have: nobody is on it");
                }

            PhysicsShapePtr shape;
            ColliderShapes::Pose pose;
            for (Walker& walker : walkers)
            {
                if (!(walker.height > 0.0f ? trigger.characters : trigger.things) || !wanted.Has(walker.layer)) continue;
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
        return e.IsValid() && !RuntimeOf<TriggerComponent>(std::as_const(scene.Registry()), e.Id()).inside.empty();
    }

    std::vector<Triggers::Waiting> Triggers::WaitingFor(Scene& scene, Entity trigger)
    {
        std::vector<Waiting> all;
        if (!trigger.IsValid()) return all;
        const Uuid own = scene.GetUuid(trigger);
        for (const ComponentType& type : ComponentRegistry::Get().All())
        {
            const auto* having = type.entities ? scene.Registry().storage(type.id) : nullptr;
            if (!having) continue;
            for (const entt::entity e : *having)
            {
                bool waits = false;
                type.entities(scene, e, [&](const EntityLink& link)
                {
                    if (link.to == LinkTo::Trigger && link.inUse) waits |= link.id.IsNull() ? link.orItsOwn && e == trigger.Id() : link.id == own;
                });
                if (waits) all.push_back({ scene.Wrap(e), &type });
            }
        }
        return all;
    }

    void Triggers::Copied(Scene& scene, const std::vector<std::pair<Entity, Entity>>& pairs)
    {
        std::unordered_map<Uuid, Uuid> copyOf;
        for (const auto& [original, copy] : pairs) copyOf.emplace(scene.GetUuid(original), scene.GetUuid(copy));
        for (const ComponentType& type : ComponentRegistry::Get().All())
        {
            if (!type.entities) continue;
            for (const auto& [original, copy] : pairs)
                if (type.has(scene, copy.Id()))
                    type.entities(scene, copy.Id(), [&](const EntityLink& link)
                    {
                        if (const auto it = copyOf.find(link.id); it != copyOf.end()) link.id = it->second;
                    });
        }
    }
}
