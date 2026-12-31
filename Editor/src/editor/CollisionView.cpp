#include "dxpch.h"
#include "CollisionView.h"
#include "EditorSelection.h"
#include "physics/ColliderShapes.h"
#include "physics/ScatterSolids.h"
#include "physics/RigidBodyComponent.h"
#include "physics/ShapeCache.h"
#include "physics/TriggerComponent.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Components.h"
#include "scene/EditorFlags.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/LooseStones.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/Scene.h"
#include <cmath>
#include <unordered_set>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        using Points = std::shared_ptr<const std::vector<XMFLOAT3>>;

        // Boxes, spheres and capsules are three sets of lines, stretched to size: a cube from -1 to 1, the upper half of a ball of radius 1,
        // and the four sides of a capsule from -1 to 1.
        const Points& Cube()
        {
            static const Points points = []
            {
                std::vector<XMFLOAT3> p;
                for (const float a : { -1.0f, 1.0f })
                    for (const float b : { -1.0f, 1.0f })
                        for (const float c : { -1.0f, 1.0f }) { p.push_back({ c, a, b }); }
                const size_t along = p.size();
                for (size_t i = 0; i < along; ++i) p.push_back({ p[i].y, p[i].x, p[i].z });
                for (size_t i = 0; i < along; ++i) p.push_back({ p[i].y, p[i].z, p[i].x });
                return std::make_shared<const std::vector<XMFLOAT3>>(std::move(p));
            }();
            return points;
        }

        const Points& Dome()
        {
            static const Points points = []
            {
                std::vector<XMFLOAT3> p;
                constexpr int kSteps = 32;
                for (int i = 0; i < kSteps; ++i)
                {
                    const float a = XM_2PI * i / kSteps, b = XM_2PI * (i + 1) / kSteps;
                    p.push_back({ std::cos(a), 0, std::sin(a) }); p.push_back({ std::cos(b), 0, std::sin(b) });
                    if (i >= kSteps / 2) continue;
                    p.push_back({ std::cos(a), std::sin(a), 0 }); p.push_back({ std::cos(b), std::sin(b), 0 });
                    p.push_back({ 0, std::sin(a), std::cos(a) }); p.push_back({ 0, std::sin(b), std::cos(b) });
                }
                return std::make_shared<const std::vector<XMFLOAT3>>(std::move(p));
            }();
            return points;
        }

        const Points& Sides()
        {
            static const Points points = std::make_shared<const std::vector<XMFLOAT3>>(std::vector<XMFLOAT3>{
                { -1, -1, 0 }, { -1, 1, 0 }, { 1, -1, 0 }, { 1, 1, 0 }, { 0, -1, -1 }, { 0, 1, -1 }, { 0, -1, 1 }, { 0, 1, 1 } });
            return points;
        }

        void Put(std::vector<DrawnLines>& lines, const Points& points, FXMMATRIX world, const XMFLOAT4& colour)
        {
            DrawnLines l{ points, {}, colour };
            XMStoreFloat4x4(&l.world, world);
            lines.push_back(std::move(l));
        }

        // In the space of 'pose', 'height' from end to end, along its y unless 'axis' says otherwise (0 = x, 2 = z)
        void PutCapsule(std::vector<DrawnLines>& lines, const XMFLOAT3& centre, float radius, float height, CXMMATRIX pose, const XMFLOAT4& colour, int axis = 1)
        {
            const float half = std::max(height * 0.5f - radius, 0.0f);
            const XMMATRIX turn = axis == 0 ? XMMatrixRotationZ(-XM_PIDIV2) : axis == 2 ? XMMatrixRotationX(XM_PIDIV2) : XMMatrixIdentity();
            const auto at = [&](float up) { return XMMatrixTranslation(0, up, 0) * turn * XMMatrixTranslation(centre.x, centre.y, centre.z) * pose; };
            Put(lines, Dome(), XMMatrixScaling(radius, radius, radius) * at(half), colour);
            Put(lines, Dome(), XMMatrixScaling(radius, -radius, radius) * at(-half), colour);
            if (half > 0.0f) Put(lines, Sides(), XMMatrixScaling(radius, half, radius) * at(0.0f), colour);
        }

        XMMATRIX StandsAt(const ColliderShapes::Pose& pose)
        {
            return XMMatrixRotationQuaternion(XMLoadFloat4(&pose.rotation)) * XMMatrixTranslation(pose.position.x, pose.position.y, pose.position.z);
        }

        // A box, a sphere or a capsule; false for any other shape
        bool PutSized(std::vector<DrawnLines>& lines, const ColliderComponent& collider, const ColliderShapes::Pose& pose, const XMFLOAT4& colour)
        {
            const XMMATRIX stands = StandsAt(pose);
            const ColliderShapes::Sized s = ColliderShapes::SizedOf(collider, pose.toBody);
            switch (collider.shape)
            {
            case ColliderShape::Box:
                Put(lines, Cube(), XMMatrixScaling(s.halfSize.x, s.halfSize.y, s.halfSize.z) * XMMatrixTranslation(s.centre.x, s.centre.y, s.centre.z) * stands, colour);
                return true;
            case ColliderShape::Sphere:  PutCapsule(lines, s.centre, s.radius, 0.0f, stands, colour); return true;
            case ColliderShape::Capsule: PutCapsule(lines, s.centre, s.radius, s.height, stands, colour, s.axis); return true;
            default: return false;
            }
        }

        // It or something it hangs on moves by itself; 'character': it is (part of) one, which is its capsule and nothing else
        bool Moves(Scene& scene, Entity e, bool& character)
        {
            bool moves = character = false;
            for (; e.IsValid(); e = scene.GetParent(e))
            {
                if (e.Has<CharacterControllerComponent>()) character = true;
                if (e.Has<MoverComponent>() || e.Has<RotatorComponent>() || e.Has<PathFollowerComponent>() || e.Has<RigidBodyComponent>()) moves = true;
            }
            return moves;
        }

        // The solid things of a Scatter within reach of 'eye'; 'room' is how many more may be shown.
        void PutScattered(std::vector<DrawnLines>& lines, Scene& scene, const ScatterComponent& scatter, const ScatterRuntime& now, const std::unordered_set<uint32_t>& hidden, const XMFLOAT3& eye,
                          const XMFLOAT4& still, const XMFLOAT4& moving, size_t& room)
        {
            const FoliageModels* shapes = now.shapes.get();
            for (const ScatterRuntime::Draw& draw : now.draws)
            {
                if (draw.item >= scatter.items.size() || scatter.items[draw.item].solid == ScatterItem::Solid::No || hidden.contains(draw.surface)) continue;
                const ScatterItem& item = scatter.items[draw.item];
                bool character = false;
                const XMFLOAT4& colour = Moves(scene, scene.Wrap(static_cast<entt::entity>(draw.surface)), character) ? moving : still;
                if (character) continue;
                const XMMATRIX rigid = XMLoadFloat4x4(&draw.world);
                XMFLOAT3 at;                                     // the eye, in the space the things are in
                XMStoreFloat3(&at, XMVector3Transform(XMLoadFloat3(&eye), XMMatrixInverse(nullptr, rigid)));
                const BoundingSphere reach(at, CollisionView::kScatteredWithin);
                for (size_t v = 0; v < item.variants.size(); ++v)
                {
                    const ScatterSolids::Shape shape = ScatterSolids::ShapeOf(item, v, shapes);
                    if (shape.solid == ScatterItem::Solid::No) continue;
                    ShapeCache::Lines made;
                    if (shape.solid != ScatterItem::Solid::Trunk && (!(made = ShapeCache::Get().LinesOf(shape.plan)) || made->empty())) continue;
                    for (const ScatterPatch::Tiles* list : draw.patch->All())
                        for (const std::shared_ptr<const ScatterTile>& tile : *list)
                        {
                            if (!tile || v >= tile->matrices.size() || !reach.Intersects(tile->box)) continue;
                            for (const XMFLOAT4X4& m : tile->matrices[v])
                            {
                                const XMVECTOR off = XMVectorSet(m._41, m._42, m._43, 0.0f) - XMLoadFloat3(&at);
                                if (XMVectorGetX(XMVector3LengthSq(off)) > CollisionView::kScatteredWithin * CollisionView::kScatteredWithin) continue;
                                if (room == 0) return;
                                --room;
                                const XMMATRIX world = XMLoadFloat4x4(&m) * rigid;
                                if (made) { Put(lines, made, world, colour); continue; }
                                XMFLOAT4X4 stands;
                                ColliderShapes::Pose pose;
                                XMStoreFloat4x4(&stands, world);
                                if (!ColliderShapes::PoseOf(stands, pose)) continue;
                                const ScatterSolids::Post post = ScatterSolids::PostOf(shape.trunk, { pose.toBody._11, pose.toBody._22, pose.toBody._33 });
                                PutCapsule(lines, post.centre, post.radius, post.height, StandsAt(pose), colour);
                            }
                        }
                }
            }
        }
    }

    std::vector<DrawnLines> CollisionView::Collect(Scene& scene, const EditorSelection& selection, bool all, bool playing, const XMFLOAT3* eye)
    {
        std::vector<DrawnLines> lines;
        const XMFLOAT4 still{ 0.35f, 0.95f, 0.45f, 0.9f }, moving{ 0.40f, 0.70f, 1.0f, 0.95f }, heavy{ 1.0f, 0.32f, 0.26f, 0.95f };
        std::unordered_set<uint32_t> hidden;
        if (!playing)
            for (const uint32_t id : EditorFlags::HiddenEntities(scene)) hidden.insert(id);

        const auto showTrigger = [&](Entity e)
        {
            const TriggerComponent* trigger = e.IsValid() && e.Has<TransformComponent>() ? e.TryGet<TriggerComponent>() : nullptr;
            ColliderShapes::Pose pose;
            if (!trigger || hidden.contains(static_cast<uint32_t>(e.Id())) || !ColliderShapes::PoseOf(e.Get<TransformComponent>().world, pose)) return;
            PutSized(lines, trigger->AsCollider(), pose, e.Runtime<TriggerComponent>().inside.empty() ? XMFLOAT4{ 1.0f, 0.86f, 0.25f, 0.95f } : XMFLOAT4{ 1.0f, 0.50f, 0.15f, 1.0f });
        };
        const auto showProbe = [&](Entity e)                                     // only of what is selected: it is solid for nobody
        {
            const ReflectionProbeComponent* probe = e.IsValid() && e.Has<TransformComponent>() ? e.TryGet<ReflectionProbeComponent>() : nullptr;
            ColliderShapes::Pose pose;
            if (!probe || hidden.contains(static_cast<uint32_t>(e.Id())) || !ColliderShapes::PoseOf(e.Get<TransformComponent>().world, pose)) return;
            PutSized(lines, probe->AsCollider(), pose, { 0.45f, 0.88f, 0.90f, 0.95f });
        };
        const auto show = [&](Entity e)
        {
            if (hidden.contains(static_cast<uint32_t>(e.Id()))) return;
            const TransformComponent& t = e.Get<TransformComponent>();
            if (const CharacterControllerComponent* c = e.TryGet<CharacterControllerComponent>())
            {
                // on its feet, and in metres whatever the entity's size
                const XMFLOAT3 feet{ t.world._41, t.world._42 + e.Runtime<CharacterControllerComponent>().stepLag, t.world._43 };
                PutCapsule(lines, { 0, c->height * 0.5f, 0 }, c->radius, c->height, XMMatrixTranslation(feet.x, feet.y, feet.z), moving);
                return;
            }
            const ColliderComponent* collider = e.TryGet<ColliderComponent>();
            ColliderShapes::Pose pose;
            bool character = false;
            if (!collider || e.Has<TerrainComponent>() || !ColliderShapes::PoseOf(t.world, pose)) return;
            const XMFLOAT4& colour = Moves(scene, e, character) ? moving : still;
            if (character) return;
            if (PutSized(lines, *collider, pose, colour)) return;
            const ColliderShapes::Plan plan = ColliderShapes::PlanFor(scene, e, *collider, pose);
            if (const ShapeCache::Lines made = ShapeCache::Get().LinesOf(plan); made && !made->empty())
            {
                const std::shared_ptr<const ShapeCache::Known> known = ShapeCache::Get().CostOf(plan);
                Put(lines, made, StandsAt(pose), known && known->cost.Heavy() ? heavy : colour);
            }
        };

        size_t room = kMostScattered;
        const auto scattered = [&](Entity e)
        {
            if (const ScatterComponent* scatter = eye ? e.TryGet<ScatterComponent>() : nullptr; scatter && !hidden.contains(static_cast<uint32_t>(e.Id())))
                PutScattered(lines, scene, *scatter, e.Runtime<ScatterComponent>(), hidden, *eye, still, moving, room);
            if (const PlacedStones* stones = eye ? LooseStones::Of(scene.Registry(), e.Id()) : nullptr; stones && !hidden.contains(static_cast<uint32_t>(e.Id())))
                PutScattered(lines, scene, stones->scatter, stones->now, hidden, *eye, still, moving, room);
        };
        if (!all)
        {
            for (const Entity& e : selection.All())
            {
                if (e.Has<TransformComponent>()) show(e);
                showTrigger(e);
                showProbe(e);
                if (const MoverComponent* mover = e.TryGet<MoverComponent>(); mover && mover->trigger)
                    if (Entity trigger = scene.FindByUuid(mover->trigger); trigger.IsValid() && !selection.Is(trigger)) showTrigger(trigger);
                if (const ParticleEmitterComponent* p = e.TryGet<ParticleEmitterComponent>(); p && p->trigger)
                    if (Entity trigger = scene.FindByUuid(p->trigger); trigger.IsValid() && !selection.Is(trigger)) showTrigger(trigger);
                scattered(e);
            }
            return lines;
        }
        for (const Entity& e : selection.All()) showProbe(e);
        entt::registry& registry = scene.Registry();
        for (const entt::entity id : registry.view<ColliderComponent, TransformComponent>()) show(scene.Wrap(id));
        for (const entt::entity id : registry.view<CharacterControllerComponent, TransformComponent>(entt::exclude<ColliderComponent>)) show(scene.Wrap(id));
        for (const entt::entity id : registry.view<TriggerComponent, TransformComponent>()) showTrigger(scene.Wrap(id));
        for (const entt::entity id : registry.view<ScatterComponent>()) scattered(scene.Wrap(id));
        for (const entt::entity id : registry.view<WaterComponent>()) scattered(scene.Wrap(id));
        return lines;
    }
}
