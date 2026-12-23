#include "dxpch.h"
#include "CollisionView.h"
#include "EditorSelection.h"
#include "physics/ColliderShapes.h"
#include "physics/ShapeCache.h"
#include "scene/Components.h"
#include "scene/EditorFlags.h"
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

        // Upright in the space of 'pose', 'height' from end to end
        void PutCapsule(std::vector<DrawnLines>& lines, const XMFLOAT3& centre, float radius, float height, CXMMATRIX pose, const XMFLOAT4& colour)
        {
            const float half = std::max(height * 0.5f - radius, 0.0f);
            const auto at = [&](float up) { return XMMatrixTranslation(centre.x, centre.y + up, centre.z) * pose; };
            Put(lines, Dome(), XMMatrixScaling(radius, radius, radius) * at(half), colour);
            Put(lines, Dome(), XMMatrixScaling(radius, -radius, radius) * at(-half), colour);
            if (half > 0.0f) Put(lines, Sides(), XMMatrixScaling(radius, half, radius) * at(0.0f), colour);
        }

        // It or something it hangs on moves by itself; 'character': it is (part of) one, which is its capsule and nothing else
        bool Moves(Scene& scene, Entity e, bool& character)
        {
            bool moves = character = false;
            for (; e.IsValid(); e = scene.GetParent(e))
            {
                if (e.Has<CharacterControllerComponent>()) character = true;
                if (e.Has<MoverComponent>() || e.Has<RotatorComponent>()) moves = true;
            }
            return moves;
        }
    }

    std::vector<DrawnLines> CollisionView::Collect(Scene& scene, const EditorSelection& selection, bool all, bool playing)
    {
        std::vector<DrawnLines> lines;
        const XMFLOAT4 still{ 0.35f, 0.95f, 0.45f, 0.9f }, moving{ 0.40f, 0.70f, 1.0f, 0.95f };
        std::unordered_set<uint32_t> hidden;
        if (!playing)
            for (const uint32_t id : EditorFlags::HiddenEntities(scene)) hidden.insert(id);

        const auto show = [&](Entity e)
        {
            if (hidden.contains(static_cast<uint32_t>(e.Id()))) return;
            const TransformComponent& t = e.Get<TransformComponent>();
            if (const CharacterControllerComponent* c = e.TryGet<CharacterControllerComponent>())
            {
                // on its feet, and in metres whatever the entity's size
                const XMFLOAT3 feet{ t.world._41, t.world._42 + c->runtime.stepLag, t.world._43 };
                PutCapsule(lines, { 0, c->height * 0.5f, 0 }, c->radius, c->height, XMMatrixTranslation(feet.x, feet.y, feet.z), moving);
                return;
            }
            const ColliderComponent* collider = e.TryGet<ColliderComponent>();
            ColliderShapes::Pose pose;
            bool character = false;
            if (!collider || e.Has<TerrainComponent>() || !ColliderShapes::PoseOf(t.world, pose)) return;
            const XMFLOAT4& colour = Moves(scene, e, character) ? moving : still;
            if (character) return;
            const XMMATRIX stands = XMMatrixRotationQuaternion(XMLoadFloat4(&pose.rotation)) * XMMatrixTranslation(pose.position.x, pose.position.y, pose.position.z);
            const ColliderShapes::Sized s = ColliderShapes::SizedOf(*collider, pose.toBody);
            switch (collider->shape)
            {
            case ColliderShape::Box:
                Put(lines, Cube(), XMMatrixScaling(s.halfSize.x, s.halfSize.y, s.halfSize.z) * XMMatrixTranslation(s.centre.x, s.centre.y, s.centre.z) * stands, colour);
                break;
            case ColliderShape::Sphere:  PutCapsule(lines, s.centre, s.radius, 0.0f, stands, colour); break;
            case ColliderShape::Capsule: PutCapsule(lines, s.centre, s.radius, s.height, stands, colour); break;
            default:
                if (const ShapeCache::Lines made = ShapeCache::Get().LinesOf(ColliderShapes::PlanFor(scene, e, *collider, pose)); made && !made->empty())
                    Put(lines, made, stands, colour);
            }
        };

        if (!all)
        {
            for (const Entity& e : selection.All())
                if (e.Has<TransformComponent>()) show(e);
            return lines;
        }
        entt::registry& registry = scene.Registry();
        for (const entt::entity id : registry.view<ColliderComponent, TransformComponent>()) show(scene.Wrap(id));
        for (const entt::entity id : registry.view<CharacterControllerComponent, TransformComponent>(entt::exclude<ColliderComponent>)) show(scene.Wrap(id));
        return lines;
    }
}
