#include "dxpch.h"
#include "DropToRest.h"
#include "physics/RigidBodies.h"
#include "physics/ScatterPhysics.h"
#include "physics/ShapeCache.h"
#include "resources/mesh/Mesh.h"
#include "scene/EditorFlags.h"
#include "scene/TransformSystem.h"
#include "scene/rock/RockComponent.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <unordered_set>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kAround = 20.0f;             // metres to the side: how far things may roll
        constexpr float kFrame = 1.0f / 60.0f;
        constexpr int kThickens = 6;                 // seconds: what still rolls then is slowed more and more, or a round stone goes on down a hill for ever
        constexpr double kPatience = 5000.0;         // milliseconds: a huge pile is left as it is by then

        struct Box
        {
            XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
            void Add(const XMFLOAT3& p) { XMStoreFloat3(&lo, XMVectorMin(XMLoadFloat3(&lo), XMLoadFloat3(&p))); XMStoreFloat3(&hi, XMVectorMax(XMLoadFloat3(&hi), XMLoadFloat3(&p))); }
            bool Any() const { return lo.x <= hi.x; }
        };

        void AddMesh(Box& box, Entity e)
        {
            const BoundingBox b = e.Get<MeshRendererComponent>().mesh->GetResource()->GetBoundingBox();
            const XMMATRIX world = e.Get<TransformComponent>().World();
            for (int i = 0; i < 8; ++i)
            {
                XMFLOAT3 p{ i & 1 ? b.min.x : b.max.x, i & 2 ? b.min.y : b.max.y, i & 4 ? b.min.z : b.max.z };
                XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&p), world));
                box.Add(p);
            }
        }

        struct Dropped
        {
            Entity entity;
            ColliderShapes::Pose pose;
            std::vector<RigidBodies::Part> parts;
            size_t firstPlan = 0;
            float friction = 0.7f, bounce = 0.0f;
            int layer = PhysicsLayers::kThings;
            PhysicsWorld::Falls falls;
            float height = 0.0f;
            PhysicsWorld::Body body = PhysicsWorld::kNone;
            XMFLOAT4 own{ 0, 0, 0, 1 };
        };

        class Dropper
        {
        public:
            Dropper(Scene& scene, const std::vector<Entity>& objects, const PhysicsLayers& layers) : m_Scene(scene), m_Layers(layers), m_World(layers)
            {
                TransformSystem::Update(scene);
                std::unordered_set<entt::entity> chosen;
                for (const Entity& e : objects) if (e.IsValid()) chosen.insert(e.Id());
                for (const entt::entity id : chosen)
                {
                    const Entity e = scene.Wrap(id);
                    bool under = false;
                    for (Entity p = scene.GetParent(e); p.IsValid() && !under; p = scene.GetParent(p)) under = chosen.contains(p.Id());
                    if (!under) Take(e);
                }
                // (the same order whatever the set's was: things settle the same way every time)
                std::sort(m_Things.begin(), m_Things.end(), [](const Dropped& a, const Dropped& b) { return a.entity.Id() < b.entity.Id(); });
            }

            DropResult Run(float seconds)
            {
                DropResult result;
                result.cannot = m_Cannot;
                if (m_Things.empty()) return result;
                AddWorld();
                AddThings();
                Free();

                const auto start = std::chrono::steady_clock::now();
                for (int i = 1; i <= static_cast<int>(seconds / kFrame) && m_World.AnyMoving(); ++i)
                {
                    m_World.FinishMoves();
                    m_World.Step(kFrame);
                    result.seconds = i * kFrame;
                    if (i >= kThickens * 60 && i % 60 == 0)
                        for (Dropped& d : m_Things) if (d.body != PhysicsWorld::kNone) m_World.SetDamping(d.body, d.falls.damping, d.falls.turnDamping *= 1.6f);
                    if (i % 20) continue;
                    for (Dropped& d : m_Things) if (Lost(d)) { m_World.Remove(d.body); d.body = PhysicsWorld::kNone; ++result.lost; }
                    if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > kPatience) break;
                }

                for (Dropped& d : m_Things)
                {
                    if (d.body == PhysicsWorld::kNone) continue;
                    if (Lost(d)) { ++result.lost; continue; }
                    const BodyState s = m_World.StateOf(d.body);
                    const float moved = XMVectorGetX(XMVector3Length(XMLoadFloat3(&s.position) - XMLoadFloat3(&d.pose.position)));
                    const float turned = 1.0f - std::fabs(XMVectorGetX(XMQuaternionDot(XMLoadFloat4(&s.rotation), XMLoadFloat4(&d.pose.rotation))));
                    if (moved < 1e-3f && turned < 1e-6f) continue;                // lay there already
                    RigidBodies::Place(m_Scene, d.entity, d.own, s.position, s.rotation);
                    ++result.moved;
                }
                TransformSystem::Update(m_Scene);
                return result;
            }

        private:
            void Gather(Entity e, std::vector<Entity>& colliders, Box& box)
            {
                m_Falling.insert(e.Id());
                if (e.Has<ColliderComponent>() && e.Has<TransformComponent>()) colliders.push_back(e);
                if (ColliderShapes::HasSolidMesh(e) && e.Has<TransformComponent>()) AddMesh(box, e);
                for (Entity c = m_Scene.FirstChild(e); c.IsValid(); c = m_Scene.NextSibling(c)) Gather(c, colliders, box);
            }

            bool AnyIn(Entity e, bool (*is)(Entity)) const
            {
                if (is(e)) return true;
                for (Entity c = m_Scene.FirstChild(e); c.IsValid(); c = m_Scene.NextSibling(c)) if (AnyIn(c, is)) return true;
                return false;
            }

            void Take(Entity e)
            {
                Dropped d;
                d.entity = e;
                const bool other = AnyIn(e, [](Entity x) { return x.Has<TerrainComponent>() || x.Has<CharacterControllerComponent>() || x.Has<WaterComponent>() || x.Has<RiverComponent>()
                                                                || x.Has<LakeComponent>() || x.Has<SeaComponent>() || x.Has<SkyboxComponent>(); });
                if (other || !e.Has<TransformComponent>() || !ColliderShapes::PoseOf(e.Get<TransformComponent>().world, d.pose)) { ++m_Cannot; return; }
                std::vector<Entity> colliders;
                Box box;
                Gather(e, colliders, box);
                const auto wrapped = [](RigidBodies::Part& part)
                {
                    if (part.plan.collider.shape == ColliderShape::Triangles) part.plan.collider.shape = ColliderShape::Pieces;
                };
                if (!colliders.empty())
                {
                    d.friction = colliders.front().Get<ColliderComponent>().friction;
                    d.bounce = colliders.front().Get<ColliderComponent>().bounce;
                    d.layer = m_Layers.Of(colliders.front().Get<ColliderComponent>().layer, PhysicsLayers::kThings);
                    d.parts = RigidBodies::PlanFor(m_Scene, e, colliders, d.pose);
                    for (RigidBodies::Part& part : d.parts) wrapped(part);
                }
                else if (box.Any())
                {
                    RigidBodies::Part part{ ColliderShapes::PlanFor(m_Scene, e, ColliderComponent{ .shape = e.Has<RockComponent>() ? ColliderShape::Hull : ColliderShape::Pieces }, d.pose), { 0, 0, 0 }, { 0, 0, 0, 1 } };
                    if (!part.plan.pieces.empty()) d.parts.push_back(std::move(part));
                }
                if (d.parts.empty()) { ++m_Cannot; return; }
                if (const RigidBodyComponent* body = e.TryGet<RigidBodyComponent>()) d.falls = RigidBodies::HowItFalls(*body);
                d.falls.gravity = 1.0f;                                           // it is asked to fall
                d.falls.damping = std::max(d.falls.damping, 0.2f);                // and to come to rest: a round stone rolls on for long
                d.falls.turnDamping = std::max(d.falls.turnDamping, 2.0f);
                if (!box.Any()) box.Add(d.pose.position);
                d.height = std::max(box.hi.y - box.lo.y, 0.05f);
                m_Area.Add(box.lo);
                m_Area.Add(box.hi);
                d.own = RigidBodies::RotationOf(m_Scene, e, d.pose.rotation);
                m_Things.push_back(std::move(d));
            }

            bool Near(const Box& b) const
            {
                return b.Any() && b.lo.x <= m_Area.hi.x + kAround && b.hi.x >= m_Area.lo.x - kAround && b.lo.z <= m_Area.hi.z + kAround && b.hi.z >= m_Area.lo.z - kAround
                    && b.lo.y <= m_Area.hi.y + 2.0f;
            }

            void AddStill(Entity e, bool covered)
            {
                if (m_Falling.contains(e.Id()) || e.Has<CharacterControllerComponent>() || EditorFlags::HiddenHere(e)) return;
                const TransformComponent* t = e.TryGet<TransformComponent>();
                ColliderShapes::Pose pose;
                if (t && ColliderShapes::PoseOf(t->world, pose))
                {
                    const ColliderComponent* c = e.TryGet<ColliderComponent>();
                    if (c && !e.Has<TerrainComponent>())
                    {
                        covered = true;                                           // it and what hangs on it, but for what has its own
                        m_Still.push_back(pose);
                        m_Plans.push_back(ColliderShapes::PlanFor(m_Scene, e, *c, pose));
                        Box box;
                        for (const ColliderShapes::Piece& piece : m_Plans.back().pieces)
                        {
                            const BoundingBox b = piece.mesh->GetBoundingBox();
                            const XMMATRIX to = XMLoadFloat4x4(&piece.to) * XMMatrixRotationQuaternion(XMLoadFloat4(&pose.rotation)) * XMMatrixTranslationFromVector(XMLoadFloat3(&pose.position));
                            for (int i = 0; i < 8; ++i)
                            {
                                XMFLOAT3 p{ i & 1 ? b.min.x : b.max.x, i & 2 ? b.min.y : b.max.y, i & 4 ? b.min.z : b.max.z };
                                XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&p), to));
                                box.Add(p);
                            }
                        }
                        if (box.Any() && !Near(box)) { m_Still.pop_back(); m_Plans.pop_back(); }
                    }
                    else if (!covered && ColliderShapes::HasSolidMesh(e))
                    {
                        Box box;
                        AddMesh(box, e);
                        if (Near(box))
                        {
                            m_Still.push_back(pose);
                            m_Plans.push_back({ ColliderComponent{ .shape = ColliderShape::Triangles }, pose.toBody, { { e.Get<MeshRendererComponent>().mesh->GetResource(), pose.toBody } } });
                        }
                    }
                    else if (const TerrainComponent* terrain = e.TryGet<TerrainComponent>(); terrain && terrain->heightfield)
                        {
                        AddGround(*terrain->heightfield, RuntimeOf<CliffsComponent>(std::as_const(m_Scene.Registry()), e.Id()).skin.get(), pose);
                    }
                }
                for (Entity c = m_Scene.FirstChild(e); c.IsValid(); c = m_Scene.NextSibling(c)) AddStill(c, covered);
            }

            void AddGround(const Heightfield& ground, const CliffSkin* cliffs, const ColliderShapes::Pose& pose)
            {
                std::vector<PhysicsShapes::Part> tiles;
                const XMMATRIX world = XMLoadFloat4x4(&pose.toBody) * XMMatrixRotationQuaternion(XMLoadFloat4(&pose.rotation)) * XMMatrixTranslationFromVector(XMLoadFloat3(&pose.position));
                for (uint32_t z = 0; z * Heightfield::kTile + 1 < ground.Rows(); ++z)
                    for (uint32_t x = 0; x * Heightfield::kTile + 1 < ground.Columns(); ++x)
                    {
                        Box box;                                                  // (its heights are not looked at)
                        for (int i = 0; i < 4; ++i)
                        {
                            const float gx = std::min((x + (i & 1)) * Heightfield::kTile, ground.Columns() - 1) * ground.Spacing() - ground.Width() * 0.5f;
                            const float gz = std::min((z + (i >> 1)) * Heightfield::kTile, ground.Rows() - 1) * ground.Spacing() - ground.Depth() * 0.5f;
                            XMFLOAT3 p;
                            XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(gx, 0, gz, 1), world));
                            p.y = m_Area.lo.y;
                            box.Add(p);
                        }
                        if (Near(box)) if (PhysicsShapePtr tile = ColliderShapes::GroundTile(ground, x, z, pose.toBody)) tiles.push_back({ tile });
                    }
                if (cliffs)
                    for (const std::shared_ptr<CliffTile>& piece : cliffs->Tiles())
                    {
                        Box box;
                        XMFLOAT3 corners[8];
                        piece->box.GetCorners(corners);
                        for (const XMFLOAT3& corner : corners)
                        {
                            XMFLOAT3 p;
                            XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&corner), world));
                            box.Add(p);
                        }
                        if (Near(box)) if (PhysicsShapePtr rock = ColliderShapes::CliffPiece(*piece, pose.toBody)) tiles.push_back({ rock });
                    }
                if (!tiles.empty()) m_World.Add({ .shape = PhysicsShapes::Together(tiles), .position = pose.position, .rotation = pose.rotation, .friction = 0.8f });
            }

            void AddWorld()
            {
                for (const entt::entity id : m_Scene.Registry().view<entt::entity>())
                    if (const Entity e = m_Scene.Wrap(id); !m_Scene.GetParent(e).IsValid()) AddStill(e, false);
                const std::vector<PhysicsShapePtr> shapes = ShapeCache::Get().Make(m_Plans);
                std::vector<PhysicsWorld::BodyDesc> bodies;
                for (size_t i = 0; i < shapes.size(); ++i)
                    bodies.push_back({ .shape = shapes[i], .position = m_Still[i].position, .rotation = m_Still[i].rotation, .friction = m_Plans[i].collider.friction,
                                       .layer = m_Layers.Of(m_Plans[i].collider.layer, PhysicsLayers::kWorld) });
                m_World.AddMany(bodies);
                std::vector<XMFLOAT3> around;
                for (const Dropped& d : m_Things) around.push_back(d.pose.position);
                m_Scattered.Update(m_Scene, m_World, around, [this](const std::string& id, entt::entity) { return m_Layers.Of(id, PhysicsLayers::kWorld); });
            }

            void AddThings()
            {
                std::vector<ColliderShapes::Plan> plans;
                for (Dropped& d : m_Things)
                {
                    d.firstPlan = plans.size();
                    for (const RigidBodies::Part& part : d.parts) plans.push_back(part.plan);
                }
                const std::vector<PhysicsShapePtr> shapes = ShapeCache::Get().Make(plans);
                for (Dropped& d : m_Things)
                    d.body = m_World.Add({ RigidBodies::Together(d.parts, shapes.data() + d.firstPlan), d.pose.position, d.pose.rotation, d.friction, d.bounce, 0, d.falls, d.layer });
                std::erase_if(m_Things, [&](const Dropped& d) { if (d.body == PhysicsWorld::kNone) ++m_Cannot; return d.body == PhysicsWorld::kNone; });
                m_World.OptimizeAfterAdding();
            }

            // What is sunk in the ground is lifted out of it first
            void Free()
            {
                for (Dropped& d : m_Things)
                {
                    XMFLOAT3 at = d.pose.position;
                    int tries = 0;
                    while (m_World.Overlaps(d.body, true) && ++tries <= 40) { at.y += d.height * 0.05f; m_World.PlaceBody(d.body, at, d.pose.rotation); }
                    if (tries > 40) m_World.PlaceBody(d.body, d.pose.position, d.pose.rotation);          // deep inside something: let it be pushed out
                }
            }

            bool Lost(const Dropped& d) const
            {
                if (d.body == PhysicsWorld::kNone) return false;
                const BodyState s = m_World.StateOf(d.body);
                PhysicsHit hit;
                return !s.resting && s.position.y < m_Area.lo.y - 1.0f && !m_World.Raycast({ s.position.x, s.position.y + d.height, s.position.z }, { 0, -1, 0 }, 10000.0f, hit, {}, d.body);
            }

            Scene& m_Scene;
            const PhysicsLayers m_Layers;
            PhysicsWorld m_World;
            ScatterPhysics m_Scattered;
            std::vector<Dropped> m_Things;
            std::unordered_set<entt::entity> m_Falling;      // they and all under them
            Box m_Area;                                      // round all of them
            std::vector<ColliderShapes::Pose> m_Still;
            std::vector<ColliderShapes::Plan> m_Plans;       // of the same
            size_t m_Cannot = 0;
        };
    }

    DropResult DropToRest(Scene& scene, const std::vector<Entity>& objects, float seconds, const PhysicsLayers& layers) { return Dropper(scene, objects, layers).Run(seconds); }
}
