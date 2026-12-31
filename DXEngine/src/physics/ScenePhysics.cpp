#include "dxpch.h"
#include "ScenePhysics.h"
#include "core/JobSystem.h"
#include "core/Log.h"
#include "resources/mesh/Mesh.h"
#include "physics/RigidBodies.h"
#include "physics/ShapeCache.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        std::shared_ptr<const MeshResource> MeshOf(const Scene& scene, entt::entity id)
        {
            const MeshRendererComponent* r = scene.Registry().try_get<MeshRendererComponent>(id);
            return r && r->mesh ? r->mesh->GetResource() : nullptr;
        }

        bool UnderACharacter(Scene& scene, Entity e)
        {
            for (; e.IsValid(); e = scene.GetParent(e))
                if (e.Has<CharacterControllerComponent>()) return true;
            return false;
        }

        bool Same(const XMFLOAT4X4& a, const XMFLOAT4X4& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

        // the size (and shear) a shape was made with, but for the last digits a turn costs
        bool SameSize(const XMFLOAT4X4& a, const XMFLOAT4X4& b)
        {
            float largest = 0.0f, apart = 0.0f;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) { largest = (std::max)(largest, std::fabs(a.m[r][c])); apart = (std::max)(apart, std::fabs(a.m[r][c] - b.m[r][c])); }
            return apart <= largest * 1e-3f;
        }

        // A body to add: its shape is that of the plan with this number, or made of the tiles of ground or the parts of what falls from it on
        struct Planned
        {
            enum class Kind { Solid, Ground, Falls } kind;
            size_t number, count;
            entt::entity owner;
            ColliderShapes::Pose pose;
            float friction, bounce;
            int layer;
            std::vector<RigidBodies::Part> parts;                // of what falls
        };
        struct Tile { std::shared_ptr<const Heightfield> ground; uint32_t x, z; XMFLOAT4X4 toBody; PhysicsShapePtr shape; std::shared_ptr<const CliffTile> rock; };      // of the ground, or of its cliffs
    }

    bool ScenePhysics::Needed(const Scene& scene)
    {
        const entt::registry& registry = scene.Registry();
        if (!registry.view<const ColliderComponent>().empty() || !registry.view<const CharacterControllerComponent>().empty()) return true;
        for (const auto [id, arm] : registry.view<const SpringArmComponent>().each())
            if (arm.collide) return true;
        return false;
    }

    void ScenePhysics::Begin(Scene& scene)
    {
        End();
        m_Layers = m_Next;
        m_World = std::make_unique<PhysicsWorld>(m_Layers);
        m_World->NoteContacts();
        TransformSystem::Update(scene);
        CliffSystem::Finish(scene);                              // (what is stood on is there from the first moment)
        Update(scene);
    }

    void ScenePhysics::End()
    {
        m_Solids.clear();
        m_Falling.clear();
        m_Grounds.clear();
        m_Walkers.clear();
        m_Scattered.Reset();
        m_Unknown.clear();
        m_Contacts.clear();
        m_World.reset();
    }

    int ScenePhysics::LayerOf(const std::string& id, int usual, const Scene& scene, entt::entity owner)
    {
        const int layer = m_Layers.Of(id, usual);
        if (!id.empty() && m_Layers.Find(id) < 0 && m_Unknown.insert(id).second)
        {
            const NameComponent* name = scene.Registry().try_get<NameComponent>(owner);
            Log::Warning("Physics", "'" + (name ? name->name : std::string("something")) + "' is on the layer '" + id + "', which this project does not have: it counts as "
                                        + m_Layers.All()[static_cast<size_t>(usual)].name);
        }
        return layer;
    }

    std::vector<ScenePhysics::Falling::Part> ScenePhysics::PartsNow(Scene& scene, Entity body) const
    {
        std::vector<Falling::Part> parts;
        for (Entity e : RigidBodies::PartsOf(scene, body))
        {
            Falling::Part part{ e.Id(), e.Get<ColliderComponent>(), MeshOf(scene, e.Id()), {} };
            XMMATRIX from = XMMatrixIdentity();                  // (of the fields, not the world matrices: those differ in their last digits as it moves)
            for (Entity p = e; p.IsValid() && p.Id() != body.Id(); p = scene.GetParent(p))
                if (const TransformComponent* t = p.TryGet<TransformComponent>()) from = XMMatrixMultiply(from, t->Local());
            XMStoreFloat4x4(&part.from, from);
            parts.push_back(std::move(part));
        }
        return parts;
    }

    void ScenePhysics::MoveWhatFalls(Scene& scene, float seconds)
    {
        entt::registry& registry = scene.Registry();
        for (auto& [id, f] : m_Falling)
        {
            XMFLOAT3& push = RuntimeOf<RigidBodyComponent>(registry, id).push;
            if (push.x != 0.0f || push.y != 0.0f || push.z != 0.0f) m_World->Push(f.body, push);
            push = { 0.0f, 0.0f, 0.0f };
        }
        m_World->Step(seconds);
        TakeContacts(scene);

        // where they are now; what hangs on another one after that one
        std::vector<std::pair<int, entt::entity>> order;
        for (auto& [id, f] : m_Falling)
        {
            if (f.body == PhysicsWorld::kNone) continue;
            int depth = 0;
            for (Entity p = scene.GetParent(scene.Wrap(id)); p.IsValid(); p = scene.GetParent(p)) ++depth;
            order.emplace_back(depth, id);
        }
        std::sort(order.begin(), order.end());
        for (const auto& [depth, id] : order)
        {
            Falling& f = m_Falling[id];
            RigidBodyRuntime& runtime = RuntimeOf<RigidBodyComponent>(registry, id);
            const BodyState now = m_World->StateOf(f.body);
            if (now.resting && runtime.resting && f.written && depth == 0) continue;
            runtime.velocity = now.velocity;
            runtime.turning = now.turning;
            runtime.resting = now.resting;
            runtime.position = now.position;
            runtime.rotation = now.rotation;
            RigidBodies::Place(scene, scene.Wrap(id), f.own, now.position, now.rotation);
            const TransformComponent& t = registry.get<TransformComponent>(id);
            f.position = t.position;
            f.rotation = t.rotation;
            f.written = true;
        }
    }

    void ScenePhysics::Update(Scene& scene, float seconds)
    {
        if (!m_World) Begin(scene);
        TransformSystem::Update(scene);                          // (what a Mover just moved: this frame's place, not the last one's)
        m_World->FinishMoves();
        m_Contacts.clear();
        entt::registry& registry = scene.Registry();

        // ---- gone
        std::erase_if(m_Solids, [&](const auto& kept)
        {
            if (registry.valid(kept.first) && registry.all_of<ColliderComponent, TransformComponent>(kept.first)) return false;
            m_World->Remove(kept.second.body);
            return true;
        });
        std::erase_if(m_Grounds, [&](const auto& kept)
        {
            if (registry.valid(kept.first) && registry.all_of<TerrainComponent, TransformComponent>(kept.first)) return false;
            m_World->Remove(kept.second.body);
            return true;
        });
        const bool anyFalls = !registry.view<RigidBodyComponent>().empty();
        std::erase_if(m_Falling, [&](const auto& kept)
        {
            if (registry.valid(kept.first) && RigidBodies::Falls(scene, scene.Wrap(kept.first))) return false;
            m_World->Remove(kept.second.body);
            if (registry.valid(kept.first))
                if (registry.all_of<RigidBodyComponent>(kept.first)) RuntimeOf<RigidBodyComponent>(registry, kept.first).Clear();
            return true;
        });
        std::erase_if(m_Walkers, [&](const auto& kept)
        {
            if (registry.valid(kept.first) && registry.all_of<CharacterControllerComponent>(kept.first)) return false;
            m_World->RemoveCharacter(kept.second.character);
            return true;
        });

        // ---- scattered things, where somebody is
        std::vector<XMFLOAT3> around;
        for (const auto [id, character, t] : registry.view<CharacterControllerComponent, TransformComponent>().each()) around.push_back({ t.world._41, t.world._42, t.world._43 });
        for (const auto [id, arm, t] : registry.view<SpringArmComponent, TransformComponent>().each())
            if (arm.collide) around.push_back({ t.world._41, t.world._42, t.world._43 });
        // and where things fall and roll, one for each few metres
        std::set<std::tuple<int, int, int>> cells;
        for (const auto [id, body, t] : registry.view<RigidBodyComponent, TransformComponent>().each())
        {
            constexpr float kCell = 8.0f;
            const auto cell = [](float v) { return static_cast<int>(std::floor(std::clamp(v, -1e6f, 1e6f) / kCell)); };
            const std::tuple at(cell(t.world._41), cell(t.world._42), cell(t.world._43));
            if (cells.insert(at).second) around.push_back({ (std::get<0>(at) + 0.5f) * kCell, (std::get<1>(at) + 0.5f) * kCell, (std::get<2>(at) + 0.5f) * kCell });
        }
        // (the world is sorted anew each time: it also gives back the room of what went)
        if (m_Scattered.Update(scene, *m_World, around, [&](const std::string& id, entt::entity scatter) { return LayerOf(id, PhysicsLayers::kWorld, scene, scatter); })) m_World->OptimizeAfterAdding();

        std::vector<ColliderShapes::Plan> plans;
        std::vector<Tile> tiles;
        std::vector<Planned> planned;

        // ---- Colliders: new or changed ones are planned, moved ones moved
        for (auto [id, collider, t] : registry.view<ColliderComponent, TransformComponent>().each())
        {
            const auto found = m_Solids.find(id);
            if (anyFalls && (m_Falling.contains(id) || RigidBodies::Over(scene, scene.Wrap(id)).IsValid()))      // a part of something that falls
            {
                if (found != m_Solids.end()) { m_World->Remove(found->second.body); m_Solids.erase(found); }
                continue;
            }
            const std::shared_ptr<const MeshResource> mesh = MeshOf(scene, id);
            ColliderShapes::Pose pose;
            if (found != m_Solids.end())
            {
                Solid& solid = found->second;
                const bool sameMade = solid.collider == collider && solid.mesh == mesh;
                if (sameMade && Same(solid.world, t.world)) continue;
                if (sameMade && ColliderShapes::PoseOf(t.world, pose) && SameSize(solid.toBody, pose.toBody))
                {
                    solid.world = t.world;
                    m_World->MoveTo(solid.body, pose.position, pose.rotation);
                    continue;
                }
                m_World->Remove(solid.body);
                m_Solids.erase(found);
            }
            const Entity e = scene.Wrap(id);
            if (e.Has<TerrainComponent>() || UnderACharacter(scene, e)) continue;
            Solid solid;
            solid.collider = collider; solid.mesh = mesh; solid.world = t.world;
            if (ColliderShapes::PoseOf(t.world, pose))
            {
                solid.toBody = pose.toBody;
                planned.push_back({ Planned::Kind::Solid, plans.size(), 1, id, pose, collider.friction, collider.bounce, LayerOf(collider.layer, PhysicsLayers::kWorld, scene, id), {} });
                plans.push_back(ColliderShapes::PlanFor(scene, e, collider, pose));
            }
            m_Solids.emplace(id, std::move(solid));              // (also one no shape can be made of: it is not tried again every frame)
        }

        // ---- what falls: with all the Colliders under it as one
        for (auto [id, body, t] : registry.view<RigidBodyComponent, TransformComponent>().each())
        {
            const Entity e = scene.Wrap(id);
            const auto found = m_Falling.find(id);
            if (found == m_Falling.end() && !RigidBodies::Falls(scene, e)) continue;             // (the ones it has were looked at above)
            const auto untouched = [&](const Falling& f)
            {
                return !f.written || (std::memcmp(&f.position, &t.position, sizeof t.position) == 0 && std::memcmp(&f.rotation, &t.rotation, sizeof t.rotation) == 0);
            };
            if (found != m_Falling.end() && !scene.FirstChild(e).IsValid())                      // most are one thing with one Collider: a quick look
            {
                const Falling& f = found->second;
                const ColliderComponent* collider = registry.try_get<ColliderComponent>(id);
                const MeshRendererComponent* renderer = registry.try_get<MeshRendererComponent>(id);
                const MeshResource* mesh = renderer && renderer->mesh ? renderer->mesh->GetResource().get() : nullptr;
                if (collider && f.parts.size() == 1 && f.parts[0].owner == id && f.parts[0].collider == *collider && f.parts[0].mesh.get() == mesh
                    && f.settings.SameSettings(body) && std::memcmp(&f.scale, &t.scale, sizeof t.scale) == 0 && untouched(f)) continue;
            }
            Falling now;
            now.parts = PartsNow(scene, e);
            ColliderShapes::Pose pose;
            const bool stands = ColliderShapes::PoseOf(t.world, pose);
            if (found != m_Falling.end())
            {
                Falling& f = found->second;
                const bool same = f.settings.SameSettings(body) && std::memcmp(&f.scale, &t.scale, sizeof t.scale) == 0
                    && std::equal(f.parts.begin(), f.parts.end(), now.parts.begin(), now.parts.end(), [](const Falling::Part& a, const Falling::Part& b)
                                  { return a.owner == b.owner && a.collider == b.collider && a.mesh == b.mesh && Same(a.from, b.from); });
                if (same)
                {
                    if (untouched(f) || !stands) continue;
                    f.own = RigidBodies::RotationOf(scene, e, pose.rotation);        // somebody put it elsewhere
                    m_World->PlaceBody(f.body, pose.position, pose.rotation);
                    continue;
                }
                m_World->Remove(f.body);
                m_Falling.erase(found);
            }
            now.settings = body;
            now.scale = t.scale;
            RigidBodyRuntime& runtime = RuntimeOf<RigidBodyComponent>(registry, id);
            runtime.resting = false;
            runtime.shape = nullptr;
            if (stands)
            {
                now.own = RigidBodies::RotationOf(scene, e, pose.rotation);
                std::vector<Entity> parts;
                for (const Falling::Part& part : now.parts) parts.push_back(scene.Wrap(part.owner));
                const ColliderComponent surface = parts.empty() ? ColliderComponent() : now.parts.front().collider;
                Planned p{ Planned::Kind::Falls, plans.size(), 0, id, pose, surface.friction, surface.bounce, LayerOf(surface.layer, PhysicsLayers::kThings, scene, id), RigidBodies::PlanFor(scene, e, parts, pose) };
                p.count = p.parts.size();
                for (const RigidBodies::Part& part : p.parts) plans.push_back(part.plan);
                planned.push_back(std::move(p));
            }
            m_Falling.emplace(id, std::move(now));
        }

        // ---- terrains, tile by tile
        for (auto [id, terrain, t] : registry.view<TerrainComponent, TransformComponent>().each())
        {
            const auto found = m_Grounds.find(id);
            ColliderShapes::Pose pose;
            const bool stands = terrain.solid && terrain.heightfield && ColliderShapes::PoseOf(t.world, pose);
            const std::shared_ptr<const CliffSkin> cliffs = RuntimeOf<CliffsComponent>(std::as_const(registry), id).skin;
            if (found != m_Grounds.end())
            {
                Ground& ground = found->second;
                const bool sameGround = stands && ground.heights == terrain.heightfield && ground.version == terrain.heightfield->Version() && ground.cliffs == cliffs;
                if (sameGround && Same(ground.world, t.world)) continue;
                if (sameGround && SameSize(ground.toBody, pose.toBody))
                {
                    ground.world = t.world;
                    m_World->MoveTo(ground.body, pose.position, pose.rotation);
                    continue;
                }
                m_World->Remove(ground.body);
                m_Grounds.erase(found);
            }
            if (!stands) continue;
            Ground ground;
            ground.heights = terrain.heightfield; ground.version = terrain.heightfield->Version(); ground.world = t.world; ground.toBody = pose.toBody; ground.cliffs = cliffs;
            const size_t first = tiles.size();
            for (uint32_t z = 0; z * Heightfield::kTile + 1 < terrain.heightfield->Rows(); ++z)
                for (uint32_t x = 0; x * Heightfield::kTile + 1 < terrain.heightfield->Columns(); ++x)
                    tiles.push_back({ terrain.heightfield, x, z, pose.toBody });
            if (cliffs) for (const std::shared_ptr<CliffTile>& piece : cliffs->Tiles()) tiles.push_back({ nullptr, 0, 0, pose.toBody, nullptr, piece });
            planned.push_back({ Planned::Kind::Ground, first, tiles.size() - first, id, pose, 0.8f, 0.0f, PhysicsLayers::kWorld, {} });
            m_Grounds.emplace(id, std::move(ground));
        }
        if (planned.empty()) { MoveWhatFalls(scene, seconds); return; }

        // ---- the slow part side by side, then all the bodies at once
        const auto start = std::chrono::steady_clock::now();
        size_t newShapes = 0;
        const std::vector<PhysicsShapePtr> shapes = ShapeCache::Get().Make(plans, &newShapes);
        JobSystem::Get().ParallelFor(tiles.size(), [&](size_t i)
        {
            Tile& t = tiles[i];
            t.shape = t.rock ? ColliderShapes::CliffPiece(*t.rock, t.toBody) : ColliderShapes::GroundTile(*t.ground, t.x, t.z, t.toBody);
        });
        std::vector<PhysicsWorld::BodyDesc> bodies;
        bodies.reserve(planned.size());
        for (const Planned& p : planned)
        {
            PhysicsWorld::BodyDesc body{ nullptr, p.pose.position, p.pose.rotation, p.friction, p.bounce, static_cast<uint64_t>(entt::to_integral(p.owner)), {}, p.layer };
            if (p.kind == Planned::Kind::Solid) body.shape = shapes[p.number];
            else if (p.kind == Planned::Kind::Falls)
            {
                RigidBodyRuntime& runtime = RuntimeOf<RigidBodyComponent>(registry, p.owner);
                body.shape = runtime.shape = RigidBodies::Together(p.parts, shapes.data() + p.number);
                runtime.position = p.pose.position;
                runtime.rotation = p.pose.rotation;
                runtime.layer = p.layer;
                body.falls = RigidBodies::HowItFalls(registry.get<RigidBodyComponent>(p.owner));
            }
            else
            {
                std::vector<PhysicsShapes::Part> parts;          // (a tile that is all hole has no shape)
                for (size_t i = 0; i < p.count; ++i)
                    if (tiles[p.number + i].shape) parts.push_back({ tiles[p.number + i].shape });
                body.shape = parts.size() == 1 ? parts[0].shape : PhysicsShapes::Together(parts);
            }
            bodies.push_back(std::move(body));
        }
        const std::vector<PhysicsWorld::Body> made = m_World->AddMany(bodies);
        size_t solids = 0, falling = 0;
        for (size_t i = 0; i < planned.size(); ++i)
        {
            const entt::entity owner = planned[i].owner;
            if (planned[i].kind == Planned::Kind::Ground) { m_Grounds[owner].body = made[i]; continue; }
            const bool falls = planned[i].kind == Planned::Kind::Falls;
            (falls ? m_Falling[owner].body : m_Solids[owner].body) = made[i];
            ++(falls ? falling : solids);
            if (made[i] == PhysicsWorld::kNone)
                if (const NameComponent* name = registry.try_get<NameComponent>(owner))
                    Log::Warning("Physics", "'" + name->name + (falls ? "' has a Rigid body but no Collider with a shape, on it or under it: it does not fall"
                                                                      : "' has a Collider but nothing to take its shape from: it is not solid"));
        }
        m_World->OptimizeAfterAdding();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        Log::Info("Physics", std::to_string(solids) + " solid things, " + std::to_string(falling) + " that fall and " + std::to_string(tiles.size()) + " pieces of ground, "
                                 + std::to_string(newShapes) + " new shapes, in " + std::to_string(ms) + " ms");
        MoveWhatFalls(scene, seconds);
    }

    PhysicsWorld::Body ScenePhysics::BodyOf(Entity entity) const
    {
        for (; entity.IsValid(); entity = entity.GetScene()->GetParent(entity))
        {
            const entt::entity id = entity.Id();
            if (const auto w = m_Walkers.find(id); w != m_Walkers.end()) return m_World->BodyOf(w->second.character);
            if (const auto f = m_Falling.find(id); f != m_Falling.end()) return f->second.body;
            if (const auto s = m_Solids.find(id); s != m_Solids.end()) return s->second.body;
            if (const auto g = m_Grounds.find(id); g != m_Grounds.end()) return g->second.body;
        }
        return PhysicsWorld::kNone;
    }

    bool ScenePhysics::Raycast(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what, Entity except) const
    {
        return m_World && m_World->Raycast(origin, direction, maxDistance, hit, what, BodyOf(except));
    }

    bool ScenePhysics::SweepSphere(const XMFLOAT3& origin, float radius, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what, Entity except) const
    {
        return m_World && m_World->SweepSphere(origin, radius, direction, maxDistance, hit, what, BodyOf(except));
    }

    Entity ScenePhysics::EntityOf(Scene& scene, const PhysicsHit& hit)
    {
        const entt::entity id = static_cast<entt::entity>(static_cast<uint32_t>(hit.user));
        return scene.Registry().valid(id) ? scene.Wrap(id) : Entity();
    }

    void ScenePhysics::TakeContacts(Scene& scene)
    {
        const std::vector<BodyContact>& all = m_World->Contacts();
        const auto who = [&](uint64_t user) { return scene.Wrap(static_cast<entt::entity>(static_cast<uint32_t>(user))); };
        for (size_t i = m_Contacts.size(); i < all.size(); ++i) m_Contacts.push_back({ all[i], who(all[i].userA), who(all[i].userB) });
    }

    Entity ScenePhysics::SolidOf(Entity entity) const
    {
        for (; m_World && entity.IsValid(); entity = entity.GetScene()->GetParent(entity))
        {
            const entt::entity id = entity.Id();
            if (m_Walkers.contains(id) || m_Falling.contains(id) || m_Solids.contains(id) || m_Grounds.contains(id) || entity.Has<ScatterComponent>()) return entity;
        }
        return {};
    }

    std::vector<Entity> ScenePhysics::Touching(Entity entity) const
    {
        std::vector<Entity> them;
        if (!m_World) return them;
        for (const PhysicsWorld::Body body : m_World->Touching(BodyOf(entity)))
        {
            const Entity other = entity.GetScene()->Wrap(static_cast<entt::entity>(static_cast<uint32_t>(m_World->UserOf(body))));
            if (std::find(them.begin(), them.end(), other) == them.end()) them.push_back(other);
        }
        return them;
    }

    CharacterState ScenePhysics::MoveCharacter(Entity entity, const CharacterShape& shape, const XMFLOAT3& feet, const CharacterMove& move, float dt)
    {
        if (!m_World) return { feet };
        const entt::entity id = entity.Id();
        Scene* scene = entity.GetScene();
        const CharacterControllerComponent* controller = entity.TryGet<CharacterControllerComponent>();
        const int layer = controller && scene ? LayerOf(controller->layer, PhysicsLayers::kCharacters, *scene, id) : static_cast<int>(PhysicsLayers::kCharacters);
        auto found = m_Walkers.find(id);
        if (found != m_Walkers.end() && !(found->second.shape == shape && found->second.layer == layer))
        {
            m_World->RemoveCharacter(found->second.character);
            m_Walkers.erase(found);
            found = m_Walkers.end();
        }
        if (found == m_Walkers.end())
            found = m_Walkers.emplace(id, Walker{ m_World->AddCharacter(shape, feet, layer, static_cast<uint64_t>(entt::to_integral(id))), shape, layer, feet }).first;
        Walker& w = found->second;
        if (std::fabs(feet.x - w.feet.x) + std::fabs(feet.y - w.feet.y) + std::fabs(feet.z - w.feet.z) > 1e-3f)
            m_World->PlaceCharacter(w.character, feet);
        const CharacterState state = m_World->MoveCharacter(w.character, move, dt);
        w.feet = state.feet;
        if (scene) TakeContacts(*scene);
        return state;
    }
}
