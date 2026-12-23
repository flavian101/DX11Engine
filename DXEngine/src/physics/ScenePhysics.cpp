#include "dxpch.h"
#include "ScenePhysics.h"
#include "core/JobSystem.h"
#include "core/Log.h"
#include "resources/mesh/Mesh.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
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

        // One shape to make, and the bodies that will have it
        struct Work
        {
            ColliderShapes::Plan plan;
            std::shared_ptr<const Heightfield> ground;       // a tile of this instead
            uint32_t tileX = 0, tileZ = 0;
            PhysicsShapePtr shape;
        };
        struct Planned { size_t work; entt::entity owner; bool ground; ColliderShapes::Pose pose; float friction, bounce; };
    }

    void ScenePhysics::Begin(Scene& scene)
    {
        End();
        m_World = std::make_unique<PhysicsWorld>();
        Update(scene);
    }

    void ScenePhysics::End()
    {
        m_Solids.clear();
        m_Grounds.clear();
        m_Walkers.clear();
        m_World.reset();
    }

    void ScenePhysics::Remove(const std::vector<PhysicsWorld::Body>& bodies)
    {
        for (const PhysicsWorld::Body body : bodies) m_World->Remove(body);
    }

    void ScenePhysics::Update(Scene& scene)
    {
        if (!m_World) { Begin(scene); return; }
        TransformSystem::Update(scene);                          // (what a Mover just moved: this frame's place, not the last one's)
        m_World->FinishMoves();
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
            Remove(kept.second.bodies);
            return true;
        });
        std::erase_if(m_Walkers, [&](const auto& kept)
        {
            if (registry.valid(kept.first) && registry.all_of<CharacterControllerComponent>(kept.first)) return false;
            m_World->RemoveCharacter(kept.second.character);
            return true;
        });

        std::vector<Work> work;
        std::unordered_map<std::string, size_t> known;           // Plan::Key -> its place in 'work'
        std::vector<Planned> planned;

        // ---- Colliders: new or changed ones are planned, moved ones moved
        for (auto [id, collider, t] : registry.view<ColliderComponent, TransformComponent>().each())
        {
            const auto found = m_Solids.find(id);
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
                ColliderShapes::Plan plan = ColliderShapes::PlanFor(scene, e, collider, pose);
                const auto [place, fresh] = known.try_emplace(plan.Key(), work.size());
                if (fresh) work.push_back({ std::move(plan) });
                planned.push_back({ place->second, id, false, pose, collider.friction, collider.bounce });
            }
            m_Solids.emplace(id, std::move(solid));              // (also one no shape can be made of: it is not tried again every frame)
        }

        // ---- terrains, tile by tile
        for (auto [id, terrain, t] : registry.view<TerrainComponent, TransformComponent>().each())
        {
            const auto found = m_Grounds.find(id);
            ColliderShapes::Pose pose;
            const bool stands = terrain.heightfield && ColliderShapes::PoseOf(t.world, pose);
            if (found != m_Grounds.end())
            {
                Ground& ground = found->second;
                const bool sameGround = stands && ground.heights == terrain.heightfield && ground.version == terrain.heightfield->Version();
                if (sameGround && Same(ground.world, t.world)) continue;
                if (sameGround && SameSize(ground.toBody, pose.toBody))
                {
                    ground.world = t.world;
                    for (const PhysicsWorld::Body body : ground.bodies) m_World->MoveTo(body, pose.position, pose.rotation);
                    continue;
                }
                Remove(ground.bodies);
                m_Grounds.erase(found);
            }
            if (!stands) continue;
            Ground ground;
            ground.heights = terrain.heightfield; ground.version = terrain.heightfield->Version(); ground.world = t.world; ground.toBody = pose.toBody;
            for (uint32_t z = 0; z * Heightfield::kTile + 1 < terrain.heightfield->Rows(); ++z)
                for (uint32_t x = 0; x * Heightfield::kTile + 1 < terrain.heightfield->Columns(); ++x)
                {
                    Work tile;
                    tile.plan.toBody = pose.toBody;
                    tile.ground = terrain.heightfield; tile.tileX = x; tile.tileZ = z;
                    planned.push_back({ work.size(), id, true, pose, 0.8f, 0.0f });
                    work.push_back(std::move(tile));
                }
            m_Grounds.emplace(id, std::move(ground));
        }
        if (planned.empty()) return;

        // ---- the slow part side by side, then all the bodies at once
        const auto start = std::chrono::steady_clock::now();
        JobSystem::Get().ParallelFor(work.size(), [&](size_t i)
        {
            Work& w = work[i];
            w.shape = w.ground ? ColliderShapes::GroundTile(*w.ground, w.tileX, w.tileZ, w.plan.toBody) : ColliderShapes::Make(w.plan);
        });
        std::vector<PhysicsWorld::BodyDesc> bodies;
        bodies.reserve(planned.size());
        for (const Planned& p : planned)
            bodies.push_back({ work[p.work].shape, p.pose.position, p.pose.rotation, p.friction, p.bounce, static_cast<uint64_t>(entt::to_integral(p.owner)) });
        const std::vector<PhysicsWorld::Body> made = m_World->AddMany(bodies);
        size_t solids = 0;
        for (size_t i = 0; i < planned.size(); ++i)
        {
            if (planned[i].ground) { m_Grounds[planned[i].owner].bodies.push_back(made[i]); continue; }
            m_Solids[planned[i].owner].body = made[i];
            ++solids;
            if (made[i] == PhysicsWorld::kNone)
                if (const NameComponent* name = registry.try_get<NameComponent>(planned[i].owner))
                    Log::Warning("Physics", "'" + name->name + "' has a Collider but nothing to take its shape from: it is not solid");
        }
        m_World->OptimizeAfterAdding();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        Log::Info("Physics", std::to_string(solids) + " solid things and " + std::to_string(planned.size() - solids) + " pieces of ground, "
                                 + std::to_string(work.size()) + " shapes, in " + std::to_string(ms) + " ms");
    }

    bool ScenePhysics::Raycast(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit) const
    {
        return m_World && m_World->Raycast(origin, direction, maxDistance, hit);
    }

    bool ScenePhysics::SweepSphere(const XMFLOAT3& origin, float radius, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit) const
    {
        return m_World && m_World->SweepSphere(origin, radius, direction, maxDistance, hit);
    }

    Entity ScenePhysics::EntityOf(Scene& scene, const PhysicsHit& hit)
    {
        const entt::entity id = static_cast<entt::entity>(static_cast<uint32_t>(hit.user));
        return scene.Registry().valid(id) ? scene.Wrap(id) : Entity();
    }

    CharacterState ScenePhysics::MoveCharacter(Entity entity, const CharacterShape& shape, const XMFLOAT3& feet, const CharacterMove& move, float dt)
    {
        if (!m_World) return { feet };
        const entt::entity id = entity.Id();
        auto found = m_Walkers.find(id);
        if (found != m_Walkers.end() && !(found->second.shape == shape))
        {
            m_World->RemoveCharacter(found->second.character);
            m_Walkers.erase(found);
            found = m_Walkers.end();
        }
        if (found == m_Walkers.end())
            found = m_Walkers.emplace(id, Walker{ m_World->AddCharacter(shape, feet), shape, feet }).first;
        Walker& w = found->second;
        if (std::fabs(feet.x - w.feet.x) + std::fabs(feet.y - w.feet.y) + std::fabs(feet.z - w.feet.z) > 1e-3f)
            m_World->PlaceCharacter(w.character, feet);
        const CharacterState state = m_World->MoveCharacter(w.character, move, dt);
        w.feet = state.feet;
        return state;
    }
}
