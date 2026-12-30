#include "dxpch.h"
#include "SceneEditing.h"
#include "scene/terrain/GroundPainting.h"
#include "scene/terrain/GroundShaping.h"
#include "scene/terrain/Heightfield.h"
#include "scene/water/TerrainWater.h"
#include "assets/AssetNames.h"
#include "scene/ComponentRegistry.h"
#include "scene/LinkedCopies.h"
#include "scene/prefab/Prefab.h"
#include "physics/Triggers.h"
#include "physics/ColliderShapes.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneDoorComponent.h"
#include "scene/scatter/ScatterSurfaces.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/SceneFactory.h"
#include "scene/ScenePicking.h"
#include "renderer/Systems/ReflectionProbeSystem.h"
#include "scene/Ray.h"
#include "scene/terrain/TerrainEditing.h"
#include "TransformEditing.h"
#include "scene/TransformSystem.h"
#include "resources/mesh/Mesh.h"
#include "particles/ParticleDemoEffects.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageLoader.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include <filesystem>
#include <optional>
#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>
#include <random>

namespace DXEngine
{
    namespace SceneEditing
    {
        namespace
        {
            bool SubtreeAllows(Scene& scene, Entity e)
            {
                if (e.Has<SkyboxComponent>())
                    return false;                                 // there is one sky: a copy would be a second one
                for (Entity child : scene.GetChildren(e))
                    if (!SubtreeAllows(scene, child))
                        return false;
                return true;
            }

            // What the rivers and paths of a subtree did to the ground is put back before they go.
            void HealGround(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device)
            {
                GroundPainting::Heal(scene, e, device);
                GroundShaping::Heal(scene, e, device);
                if (e.Has<RiverComponent>()) TerrainWater::Heal(scene, e, device);
                for (Entity child : scene.GetChildren(e)) HealGround(scene, child, device);
            }

            // Copies 'source' under 'parent' (invalid = a root) and recurses into its children. Every registered component is copied
            // the way its ComponentType says (a fresh runtime, an own material override, a camera that is not primary, ...); the
            // ones marked NotDuplicated (the editor's marks) stay with the original.
            Entity CloneSubtree(Scene& scene, Entity source, Entity parent, const std::string& name, std::vector<std::pair<Entity, Entity>>& pairs)
            {
                const std::vector<Entity> children = scene.GetChildren(source);
                Entity copy = scene.CreateEntity(name, parent);
                ComponentRegistry::Get().CopyComponents(scene, source.Id(), scene, copy.Id());
                pairs.push_back({ source, copy });

                for (Entity child : children)
                    CloneSubtree(scene, child, copy, child.Get<NameComponent>().name, pairs);
                return copy;
            }
        }

        std::string CopyName(const std::string& name) { return name + " (Copy)"; }

        bool CanDuplicate(Scene& scene, Entity entity)
        {
            return entity.IsValid() && entity.GetScene() == &scene && SubtreeAllows(scene, entity);
        }

        namespace
        {
            // 'all' gets each original and its copy
            Entity DuplicateOne(Scene& scene, Entity entity, std::vector<std::pair<Entity, Entity>>& all)
            {
                if (!CanDuplicate(scene, entity)) return Entity();
                std::vector<std::pair<Entity, Entity>> pairs;
                Entity copy = CloneSubtree(scene, entity, scene.GetParent(entity), CopyName(entity.Get<NameComponent>().name), pairs);
                ScatterSurfaces::Copied(scene, pairs);
                Prefabs::Detach(scene, copy);          // (a copy of one part of a prefab's copy is a thing of its own)
                // right after the original among its siblings (it was made last)
                const Entity next = scene.GetParent(entity).IsValid() ? scene.NextSibling(entity) : scene.NextRoot(entity);
                if (next != copy) scene.MoveSibling(copy, next);
                all.insert(all.end(), pairs.begin(), pairs.end());
                return copy;
            }
        }

        Entity Duplicate(Scene& scene, Entity entity)
        {
            std::vector<std::pair<Entity, Entity>> pairs;
            const Entity copy = DuplicateOne(scene, entity, pairs);
            Triggers::Copied(scene, pairs);
            return copy;
        }

        bool Reparent(Scene& scene, Entity child, Entity newParent)
        {
            if (!child.IsValid() || child.GetScene() != &scene) return false;
            if (newParent.IsValid() && newParent.GetScene() != &scene) return false;
            if (!Prefabs::CanMove(scene, child, newParent)) return false;

            // world matrices must be current: they are what is preserved
            TransformSystem::Update(scene);

            using namespace DirectX;
            const XMMATRIX world = child.Get<TransformComponent>().World();
            const XMMATRIX parentWorld = newParent.IsValid() ? newParent.Get<TransformComponent>().World() : XMMatrixIdentity();

            if (!scene.SetParent(child, newParent))      // refuses a cycle
                return false;

            // If the parent cannot be inverted (zero scale) the local transform stays as it was: still reparented, but it moves.
            TransformComponent local = child.Get<TransformComponent>();
            if (TransformEditing::ComputeLocalFromWorld(world, parentWorld, local))
                child.Get<TransformComponent>() = local;
            return true;
        }

        std::vector<Entity> AllEntities(Scene& scene)
        {
            std::vector<Entity> all;
            all.reserve(scene.EntityCount());
            for (auto [id, name] : scene.Registry().view<NameComponent>().each())
            {
                Entity e = scene.Wrap(id);
                if (!e.Has<SkyboxComponent>()) all.push_back(e);
            }
            return all;
        }

        std::vector<Entity> Roots(Scene& scene, const std::vector<Entity>& entities)
        {
            std::vector<Entity> valid;
            for (const Entity& e : entities)
                if (e.IsValid() && e.GetScene() == &scene && std::find(valid.begin(), valid.end(), e) == valid.end())
                    valid.push_back(e);

            std::vector<Entity> roots;
            for (const Entity& e : valid)
            {
                bool underAnother = false;
                for (Entity p = scene.GetParent(e); p.IsValid() && !underAnother; p = scene.GetParent(p))
                    underAnother = std::find(valid.begin(), valid.end(), p) != valid.end();
                if (!underAnother) roots.push_back(e);
            }
            return roots;
        }

        size_t DestroyEntities(Scene& scene, const std::vector<Entity>& entities, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            const std::vector<Entity> roots = Roots(scene, entities);
            for (Entity e : roots) HealGround(scene, e, device);
            std::vector<Entity> going = roots;
            for (size_t i = 0; i < going.size(); ++i)
                for (Entity child : scene.GetChildren(going[i])) going.push_back(child);
            ScatterSurfaces::Forget(scene, going);
            for (Entity e : roots) scene.DestroyEntity(e);           // its descendants go with it
            return roots.size();
        }

        bool CanDuplicateAny(Scene& scene, const std::vector<Entity>& entities)
        {
            for (const Entity& e : Roots(scene, entities))
                if (CanDuplicate(scene, e)) return true;
            return false;
        }

        std::vector<Entity> DuplicateEntities(Scene& scene, const std::vector<Entity>& entities)
        {
            std::vector<Entity> copies;
            std::vector<std::pair<Entity, Entity>> pairs;               // of all of them: a door may wait for a Trigger that is copied beside it
            for (Entity e : Roots(scene, entities))
            {
                Entity copy = DuplicateOne(scene, e, pairs);
                if (copy.IsValid()) copies.push_back(copy);
            }
            Triggers::Copied(scene, pairs);
            return copies;
        }

        namespace
        {
            // the original and its copy, walked together: their children were made in the same order
            void LinkSubtrees(Scene& scene, Entity original, Entity copy)
            {
                LinkedCopies::Link(scene, original, copy);
                const std::vector<Entity> from = scene.GetChildren(original), to = scene.GetChildren(copy);
                for (size_t i = 0; i < from.size() && i < to.size(); ++i) LinkSubtrees(scene, from[i], to[i]);
            }

            void Subtree(Scene& scene, Entity e, std::vector<Entity>& out)
            {
                out.push_back(e);
                for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) Subtree(scene, c, out);
            }
        }

        bool CanDuplicateLinked(Scene& scene, Entity entity)
        {
            return CanDuplicate(scene, entity) && LinkedCopies::CanLink(scene, entity);
        }

        bool CanDuplicateLinkedAny(Scene& scene, const std::vector<Entity>& entities)
        {
            for (Entity e : Roots(scene, entities))
                if (CanDuplicateLinked(scene, e)) return true;
            return false;
        }

        namespace
        {
            Entity DuplicateOneLinked(Scene& scene, Entity entity, std::vector<std::pair<Entity, Entity>>& pairs)
            {
                if (!CanDuplicateLinked(scene, entity)) return Entity();
                Entity copy = DuplicateOne(scene, entity, pairs);
                if (copy.IsValid()) LinkSubtrees(scene, entity, copy);
                return copy;
            }
        }

        Entity DuplicateLinked(Scene& scene, Entity entity)
        {
            std::vector<std::pair<Entity, Entity>> pairs;
            const Entity copy = DuplicateOneLinked(scene, entity, pairs);
            Triggers::Copied(scene, pairs);
            return copy;
        }

        std::vector<Entity> DuplicateLinkedEntities(Scene& scene, const std::vector<Entity>& entities)
        {
            std::vector<Entity> copies;
            std::vector<std::pair<Entity, Entity>> pairs;
            for (Entity e : Roots(scene, entities))
            {
                Entity copy = DuplicateOneLinked(scene, e, pairs);
                if (copy.IsValid()) copies.push_back(copy);
            }
            Triggers::Copied(scene, pairs);
            return copies;
        }

        size_t UnlinkEntities(Scene& scene, const std::vector<Entity>& entities)
        {
            std::vector<Entity> all;
            for (Entity e : Roots(scene, entities)) Subtree(scene, e, all);
            size_t unlinked = 0;
            for (Entity e : all)
                if (LinkedCopies::Unlink(scene, e)) ++unlinked;
            return unlinked;
        }

        std::vector<Entity> LinkedEntities(Scene& scene, const std::vector<Entity>& entities)
        {
            std::vector<Entity> out;
            for (Entity e : entities)
            {
                if (!e.IsValid() || e.GetScene() != &scene) continue;
                const std::vector<Entity> members = LinkedCopies::Members(scene, LinkedCopies::GroupOf(e));
                for (Entity m : members.empty() ? std::vector<Entity>{ e } : members)
                    if (std::find(out.begin(), out.end(), m) == out.end()) out.push_back(m);
            }
            return out;
        }

        bool AnyLinked(Scene& scene, const std::vector<Entity>& entities)
        {
            std::vector<Entity> all;
            for (Entity e : Roots(scene, entities)) Subtree(scene, e, all);
            for (Entity e : all)
                if (e.Has<LinkComponent>()) return true;
            return false;
        }

        size_t ReparentEntities(Scene& scene, const std::vector<Entity>& entities, Entity newParent)
        {
            size_t moved = 0;
            for (Entity e : Roots(scene, entities))
                if (e != newParent && Reparent(scene, e, newParent)) ++moved;      // (a cycle is refused by Reparent)
            return moved;
        }

        size_t MoveEntities(Scene& scene, const std::vector<Entity>& entities, Entity parent, Entity before)
        {
            if (parent.IsValid() && parent.GetScene() != &scene) return 0;
            std::vector<Entity> moving;
            for (Entity e : Roots(scene, entities))
            {
                bool cycle = false;                                     // the new parent is the entity or below it
                for (Entity p = parent; p.IsValid() && !cycle; p = scene.GetParent(p)) cycle = p == e;
                if (!cycle) moving.push_back(e);
            }
            if (moving.empty()) return 0;

            // in the order of the tree (depth first), so a group dropped somewhere keeps its order
            std::unordered_map<entt::entity, size_t> order;
            std::vector<Entity> walk = scene.GetRoots();
            std::reverse(walk.begin(), walk.end());
            while (!walk.empty())
            {
                const Entity e = walk.back();
                walk.pop_back();
                order.emplace(e.Id(), order.size());
                std::vector<Entity> children = scene.GetChildren(e);
                walk.insert(walk.end(), children.rbegin(), children.rend());
            }
            std::sort(moving.begin(), moving.end(), [&](const Entity& a, const Entity& b) { return order[a.Id()] < order[b.Id()]; });

            // 'before' must be a child of 'parent' that stays where it is: one that moves is skipped for the sibling after it
            const auto contains = [&](const Entity& e) { return std::find(moving.begin(), moving.end(), e) != moving.end(); };
            if (before.IsValid() && scene.GetParent(before) != parent) before = Entity();
            while (before.IsValid() && contains(before))
                before = parent.IsValid() ? scene.NextSibling(before) : scene.NextRoot(before);

            size_t moved = 0;
            for (Entity e : moving)
            {
                if (scene.GetParent(e) != parent && !Reparent(scene, e, parent)) continue;
                if (scene.MoveSibling(e, before)) ++moved;
            }
            return moved;
        }

        bool ApplyWorldDelta(Scene& scene, const std::vector<Entity>& entities, const DirectX::XMFLOAT4X4& before, const DirectX::XMFLOAT4X4& after)
        {
            using namespace DirectX;
            const XMMATRIX oldWorld = XMLoadFloat4x4(&before);
            XMVECTOR det;
            const XMMATRIX inverse = XMMatrixInverse(&det, oldWorld);
            if (std::fabs(XMVectorGetX(det)) < 1e-12f) return false;

            // row vectors: new = old * delta, so a point moves by delta = old^-1 * new, whatever entity it belongs to
            const XMMATRIX delta = XMMatrixMultiply(inverse, XMLoadFloat4x4(&after));
            for (Entity e : Roots(scene, entities))
            {
                if (!e.Has<TransformComponent>()) continue;
                XMFLOAT4X4 world;
                XMStoreFloat4x4(&world, XMMatrixMultiply(e.Get<TransformComponent>().World(), delta));
                ApplyWorldMatrix(scene, e, world);
            }
            return true;
        }

        bool ApplyWorldMatrix(Scene& scene, Entity entity, const DirectX::XMFLOAT4X4& world)
        {
            if (!entity.IsValid() || entity.GetScene() != &scene) return false;

            using namespace DirectX;
            Entity parent = scene.GetParent(entity);
            const XMMATRIX parentWorld = parent.IsValid() ? parent.Get<TransformComponent>().World() : XMMatrixIdentity();

            TransformComponent& t = entity.Get<TransformComponent>();
            if (!TransformEditing::ComputeLocalFromWorld(XMLoadFloat4x4(&world), parentWorld, t))
                return false;
            t.world = world;       // right until the next TransformSystem::Update, so the gizmo does not lag a frame
            return true;
        }

        Entity CreateEmpty(Scene& scene, const std::string& name, Entity parent)
        {
            return parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
        }

        const char* PrimitiveName(Primitive primitive)
        {
            return primitive == Primitive::Cube ? "Cube" : primitive == Primitive::Sphere ? "Sphere" : "Plane";
        }

        bool AddMeshRenderer(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Entity entity, Primitive primitive)
        {
            if (!entity.IsValid() || entity.GetScene() != &scene || entity.Has<MeshRendererComponent>())
                return false;

            const char* name = PrimitiveName(primitive);
            std::shared_ptr<Mesh> mesh = primitive == Primitive::Cube   ? Mesh::CreateCube(device, 1.0f)
                                       : primitive == Primitive::Sphere ? Mesh::CreateSphere(device, 0.5f, 32)
                                                                        : Mesh::CreatePlane(device, 10.0f, 10.0f);
            auto material = MaterialFactory::CreateLitMaterial(std::string(name) + " Material");
            material->SetDiffuseColor({ 0.80f, 0.80f, 0.82f, 1.0f });
            material->SetRoughness(0.6f);

            auto& renderer = entity.Add<MeshRendererComponent>();
            renderer.mesh = std::move(mesh);
            renderer.materials = { std::move(material) };
            return true;
        }

        bool AddMeshRenderer(Scene& scene, Entity entity, const std::shared_ptr<Mesh>& mesh)
        {
            if (!mesh || !entity.IsValid() || entity.GetScene() != &scene || entity.Has<MeshRendererComponent>())
                return false;
            entity.Add<MeshRendererComponent>().mesh = mesh;       // no material list: the mesh's own materials are used
            return true;
        }

        Entity InstantiateModel(Scene& scene, const std::shared_ptr<ModelAsset>& asset, const std::string& name,
                                const DirectX::XMFLOAT3& position)
        {
            Entity root = SceneFactory::Instantiate(scene, asset, name);
            if (root.IsValid())
                root.Get<TransformComponent>().position = position;
            return root;
        }

        Entity CreatePrimitive(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Primitive primitive, Entity parent)
        {
            Entity e = CreateEmpty(scene, PrimitiveName(primitive), parent);
            AddMeshRenderer(scene, device, e, primitive);
            return e;
        }

        Entity CreateTerrain(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Entity parent,
                             const TerrainSettings& settings, const std::string& name)
        {
            // texture layers from the start: layer 0 (grass) everywhere, and the paint tool has something to paint with before any image is chosen
            auto ground = MaterialFactory::CreateTerrainMaterial("Terrain");

            Entity e = SceneFactory::CreateTerrain(scene, device, name, settings, ground);
            if (!e.IsValid()) return Entity();                       // cannot happen for noise: nothing was created
            e.Get<MeshRendererComponent>().castsShadows = false;
            e.Get<TerrainComponent>().variation = kNewVariation;
            if (parent.IsValid()) scene.SetParent(e, parent);
            return e;
        }

        void CreateDefaultScene(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            SceneEnvironment environment;
            environment.sky = SceneEnvironment::Sky::Procedural;
            Environment::SetTimeOfDay(environment, environment.timeOfDay);
            scene.SetEnvironment(environment);
            SceneFactory::CreateSky(scene, device, {});                  // the dome that draws the sky
            Environment::EnsureCelestialLights(scene);
            Environment::DriveCelestialLights(scene);                    // now, so that the first frame does not change the scene

            TerrainSettings hills;
            hills.amplitude = 6.0f;
            Entity ground = CreateTerrain(scene, device, Entity(), hills, "Terrain");
            if (!ground.IsValid() || !device) return;
            // the ground is layer 1: the engine's own grass (EngineRoot: every project has it), through the layers like any terrain's images
            if (!TerrainEditing::UseLayers(scene, ground, device) && ground.Get<TerrainComponent>().layers.empty()) return;
            TerrainLayer& grass = ground.Get<TerrainComponent>().layers.front();
            const auto texture = [&](TextureSlot slot, const char* name)
            {
                const std::string path = AssetNames::FromStoredPath(name, std::filesystem::current_path().generic_string());
                return std::filesystem::exists(path) ? ImageLoader::LoadForSlot(*device, path, slot) : nullptr;
            };
            grass.albedo = texture(TerrainAlbedoSlot(0), "engine:content/terrain/grass.jpg");
            grass.normal = texture(TerrainNormalSlot(0), "engine:content/terrain/grass_normal.jpg");
            TerrainEditing::SyncLayers(scene, ground, device);
        }

        Entity CreateOcean(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            float level = 0.0f;
            bool any = false;
            for (auto [id, transform, terrain] : scene.Registry().view<TransformComponent, TerrainComponent>().each())
            {
                if (!terrain.heightfield) continue;
                level = any ? std::min(level, transform.position.y) : transform.position.y;
                any = true;
            }
            return TerrainWater::CreateSea(scene, level - 0.5f, 4000.0f, device);
        }

        Entity CreateWater(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Entity parent)
        {
            // with ground to lie on, a sea fitted to it, half a metre under the lowest terrain's zero; else a flat sheet
            if (!parent.IsValid())
            {
                bool any = false;
                float level = 0.0f;
                for (auto [id, transform, terrain] : scene.Registry().view<TransformComponent, TerrainComponent>().each())
                {
                    if (!terrain.heightfield) continue;
                    level = any ? std::min(level, transform.position.y) : transform.position.y;
                    any = true;
                }
                if (any) return TerrainWater::CreateSea(scene, level - 0.5f, 0.0f, device);
            }
            const float width = 100.0f, depth = 100.0f;
            const DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };

            Entity e = CreateEmpty(scene, "Water", parent);
            auto& renderer = e.Add<MeshRendererComponent>();
            renderer.mesh = Mesh::CreatePlane(device, width, depth);
            renderer.materials = { MaterialFactory::CreateWaterMaterial("Water") };
            renderer.castsShadows = false;
            e.Get<TransformComponent>().position = position;
            return e;
        }

        Entity AddStressLights(Scene& scene, int count, float extent, unsigned seed)
        {
            Entity group = scene.CreateEntity("Stress Test Lights");
            std::mt19937 rng(seed);
            std::uniform_real_distribution<float> spread(-0.5f * extent, 0.5f * extent), height(1.0f, 9.0f),
                                                  range(8.0f, 16.0f), channel(0.2f, 1.0f);
            for (int i = 0; i < count; ++i)
            {
                Entity e = scene.CreateEntity("Stress Light " + std::to_string(i + 1), group);
                e.Get<TransformComponent>().position = { spread(rng), height(rng), spread(rng) };
                LightComponent light;
                light.type = LightType::Point;
                light.color = { channel(rng), channel(rng), channel(rng) };
                light.intensity = 60.0f;
                light.range = range(rng);
                e.Add<LightComponent>(light);
            }
            return group;
        }

        Entity AimDirectionalLightAtSun(Scene& scene, const DirectX::XMFLOAT3& towardSun)
        {
            if (towardSun.x * towardSun.x + towardSun.y * towardSun.y + towardSun.z * towardSun.z < 1e-8f) return Entity();
            const auto& ids = scene.Registry().storage<IdComponent>();                 // creation order: "the first" is the oldest
            const std::vector<entt::entity> order(ids.data(), ids.data() + ids.size());
            for (entt::entity id : order)
            {
                Entity e = scene.Wrap(id);
                const LightComponent* light = e.TryGet<LightComponent>();
                TransformComponent* transform = e.TryGet<TransformComponent>();
                if (!light || light->type != LightType::Directional || !transform) continue;
                transform->SetForward({ -towardSun.x, -towardSun.y, -towardSun.z });
                return e;
            }
            return Entity();
        }

        const char* EmitterPresetName(EmitterPreset preset)
        {
            switch (preset)
            {
            case EmitterPreset::Campfire: return "Campfire";
            case EmitterPreset::Smoke:    return "Smoke";
            case EmitterPreset::Embers:   return "Embers";
            case EmitterPreset::Mist:     return "Mist";
            case EmitterPreset::Rain:     return "Rain";
            case EmitterPreset::Dust:     return "Dust";
            default:                      return "Empty emitter";
            }
        }

        ParticleEmitterComponent MakeEmitter(EmitterPreset preset)
        {
            ParticleEmitterComponent emitter;
            if (preset == EmitterPreset::Campfire)   emitter.settings = Particles::CampfireEffect();
            else if (preset == EmitterPreset::Smoke) emitter.settings = Particles::SmokeEffect();
            else if (preset == EmitterPreset::Embers) emitter.settings = Particles::EmbersEffect();
            else if (preset == EmitterPreset::Mist)   emitter.settings = Particles::MistEffect();
            else if (preset == EmitterPreset::Rain)   emitter.settings = Particles::RainEffect();
            else if (preset == EmitterPreset::Dust) emitter.settings = Particles::DustEffect();
            return emitter;
        }

        Entity CreateParticleEmitter(Scene& scene, EmitterPreset preset, Entity parent)
        {
            Entity e = CreateEmpty(scene, preset == EmitterPreset::Empty ? "Particle Emitter" : EmitterPresetName(preset), parent);
            e.Add<ParticleEmitterComponent>(MakeEmitter(preset));
            return e;
        }

        Entity CreateScatter(Scene& scene, const std::vector<Entity>& on, Entity parent)
        {
            ScatterComponent s;
            for (Entity e : on)
                if (e.IsValid() && ScatterSystem::HasSurface(scene, e)) s.surfaces.push_back(scene.GetUuid(e));
            if (s.surfaces.empty())
                for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each()) { s.surfaces.push_back(scene.GetUuid(scene.Wrap(id))); break; }
            s.AddItem(ScatterComponent::ItemOf("rock"));
            Entity e = CreateEmpty(scene, "Scatter", parent);
            e.Add<ScatterComponent>(std::move(s));
            return e;
        }

        float PathPointHeight(Entity path, int point)
        {
            const std::vector<PathPoint>& points = path.Get<PathComponent>().points;
            if (point < 0 || point >= static_cast<int>(points.size())) return 0.0f;
            return DirectX::XMVectorGetY(DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&points[point].at), path.Get<TransformComponent>().World()));
        }

        void SetPathHeight(Entity path, int point, float height)
        {
            std::vector<PathPoint>& points = path.Get<PathComponent>().points;
            if (point < 0 || point >= static_cast<int>(points.size()) || !std::isfinite(height)) return;
            const DirectX::XMMATRIX world = path.Get<TransformComponent>().World();
            DirectX::XMVECTOR determinant;
            const DirectX::XMMATRIX inverse = DirectX::XMMatrixInverse(&determinant, world);
            if (std::fabs(DirectX::XMVectorGetX(determinant)) < 1e-12f) return;
            const DirectX::XMVECTOR at = DirectX::XMVectorSetY(DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&points[point].at), world), height);
            DirectX::XMStoreFloat3(&points[point].at, DirectX::XMVector3TransformCoord(at, inverse));
        }

        int RoadLayer(Scene& scene)
        {
            static constexpr const char* kNames[] = { "road", "path", "gravel", "dirt", "mud", "soil", "earth", "sand", "stone" };
            for (const char* wanted : kNames)
                for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
                    for (size_t i = 0; i < terrain.layers.size(); ++i)
                    {
                        std::string name = terrain.layers[i].name;
                        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        if (name.find(wanted) != std::string::npos) return static_cast<int>(i);
                    }
            return 1;
        }

        Entity CreatePath(Scene& scene, PathKind kind, Entity parent)
        {
            Entity e = CreateEmpty(scene, kind == PathKind::Road ? "Road" : kind == PathKind::Terrace ? "Terrace" : "Path", parent);
            PathComponent path;
            path.closed = kind == PathKind::Terrace;
            path.width = kind == PathKind::Road ? 5.0f : kind == PathKind::Terrace ? 0.0f : 2.0f;
            e.Add<PathComponent>(std::move(path));
            if (kind == PathKind::Line) return e;
            GroundShapeComponent shape;
            shape.area = kind == PathKind::Terrace;
            e.Add<GroundShapeComponent>(std::move(shape));
            if (kind != PathKind::Road) return e;
            GroundPaintComponent paint;
            paint.layer = RoadLayer(scene);
            e.Add<GroundPaintComponent>(std::move(paint));
            return e;
        }

        Entity CreateTrigger(Scene& scene, Entity parent)
        {
            Entity e = CreateEmpty(scene, "Trigger", parent);
            e.Add<TriggerComponent>();
            return e;
        }

        Entity CreateSceneDoor(Scene& scene, Entity parent)
        {
            Entity e = CreateEmpty(scene, "Scene Door", parent);
            TriggerComponent trigger;
            trigger.offset = { 0.0f, 1.25f, 0.0f };
            trigger.size = { 2.0f, 2.5f, 1.0f };
            e.Add<TriggerComponent>(std::move(trigger));
            e.Add<SceneDoorComponent>();
            return e;
        }

        Entity CreateReflectionProbe(Scene& scene, Entity parent)
        {
            Entity e = CreateEmpty(scene, "Reflection Probe", parent);
            e.Add<ReflectionProbeComponent>();
            return e;
        }

        int FitReflectionProbe(Scene& scene, Entity probe)
        {
            using namespace DirectX;
            ReflectionProbeComponent* p = probe.IsValid() ? probe.TryGet<ReflectionProbeComponent>() : nullptr;
            if (!p || !probe.Has<TransformComponent>()) return 0;
            TransformSystem::Update(scene);
            const XMMATRIX world = XMLoadFloat4x4(&probe.Get<TransformComponent>().world);
            const XMVECTOR from = world.r[3];
            XMVECTOR axes[3];
            float scale[3];
            for (int i = 0; i < 3; ++i)
            {
                scale[i] = XMVectorGetX(XMVector3Length(world.r[i]));
                if (!(scale[i] > 1e-6f)) return 0;
                axes[i] = XMVectorScale(world.r[i], 1.0f / scale[i]);
            }
            std::unordered_set<uint32_t> moving;
            for (const uint32_t id : ReflectionProbeSystem::WhatMoves(scene)) moving.insert(id);
            const auto stands = [&](entt::entity e) { return !moving.contains(static_cast<uint32_t>(e)); };

            constexpr int kRays = 7;                                    // a side: 7 x 7 rays, up to half as far aside as ahead
            constexpr float kSame = 0.05f, kFarthest = 500.0f;          // metres
            int found = 0;
            float low[3], high[3];                                      // of the box, in the entity's space
            for (int i = 0; i < 3; ++i)
            {
                low[i] = (&p->offset.x)[i] - (&p->size.x)[i] * 0.5f;
                high[i] = (&p->offset.x)[i] + (&p->size.x)[i] * 0.5f;
            }
            for (int side = 0; side < 6; ++side)
            {
                const int axis = side / 2;
                const XMVECTOR ahead = XMVectorScale(axes[axis], side % 2 == 0 ? 1.0f : -1.0f), u = axes[(axis + 1) % 3], v = axes[(axis + 2) % 3];
                std::vector<float> ends;                                // how far ahead (not along the ray): the same for all that end on one wall
                for (int y = 0; y < kRays; ++y)
                    for (int x = 0; x < kRays; ++x)
                    {
                        const float a = static_cast<float>(x) / (kRays - 1) - 0.5f, b = static_cast<float>(y) / (kRays - 1) - 0.5f;
                        const XMVECTOR direction = XMVector3Normalize(ahead + XMVectorScale(u, a) + XMVectorScale(v, b));
                        const PickResult hit = ScenePicking::Raycast(scene, Ray(from, direction), PickFilter::Visible, stands, true);
                        if (!hit) continue;
                        const float d = XMVectorGetX(XMVector3Dot(XMLoadFloat3(&hit.point) - from, ahead));
                        if (d > 0.01f && d < kFarthest) ends.push_back(d);
                    }
                std::sort(ends.begin(), ends.end());
                size_t most = 0;
                float at = 0.0f;
                for (size_t i = 0; i < ends.size(); ++i)
                {
                    size_t n = i;
                    while (n < ends.size() && ends[n] - ends[i] <= kSame) ++n;
                    if (n - i >= most) { most = n - i; at = ends[n - 1]; }       // (as many: the farther one)
                }
                if (most < 3) continue;                                 // open sky, or nothing that is a wall
                ++found;
                if (side % 2 == 0) high[axis] = at / scale[axis];
                else               low[axis] = -at / scale[axis];
            }
            for (int i = 0; i < 3; ++i)
            {
                if (low[i] > high[i]) std::swap(low[i], high[i]);       // (the box was somewhere else, and only one side found something)
                (&p->offset.x)[i] = (low[i] + high[i]) * 0.5f;
                (&p->size.x)[i] = high[i] - low[i];
            }
            return found;
        }

        Entity CreateTriggerFor(Scene& scene, Entity mover)
        {
            if (!mover.IsValid() || mover.GetScene() != &scene) return Entity();
            constexpr float kNear = 1.5f;                               // metres
            TransformSystem::Update(scene);
            const TransformComponent t = mover.Get<TransformComponent>();
            ColliderComponent round;                                    // the object, in its own space
            round.shape = ColliderShape::Box;
            if (!ColliderShapes::Fit(scene, mover, round)) { round.offset = { 0.0f, 0.0f, 0.0f }; round.size = { 0.0f, 0.0f, 0.0f }; }

            Entity e = CreateEmpty(scene, mover.Get<NameComponent>().name + " Trigger", scene.GetParent(mover));
            TransformComponent& at = e.Get<TransformComponent>();
            at.position = t.position;
            at.rotation = t.rotation;
            at.MarkDirty();
            TriggerComponent trigger;
            trigger.offset = { round.offset.x * t.scale.x, round.offset.y * t.scale.y, round.offset.z * t.scale.z };
            trigger.size = { std::fabs(round.size.x * t.scale.x) + 2.0f * kNear, std::max(std::fabs(round.size.y * t.scale.y), 2.0f), std::fabs(round.size.z * t.scale.z) + 2.0f * kNear };
            e.Add<TriggerComponent>(std::move(trigger));
            return e;
        }

        Entity CreateLight(Scene& scene, LightType type, Entity parent)
        {
            const char* name = type == LightType::Directional ? "Directional Light"
                             : type == LightType::Spot        ? "Spot Light"
                                                              : "Point Light";
            Entity e = CreateEmpty(scene, name, parent);

            LightComponent light;
            light.type = type;
            // A sun that reads 1.0 on a white surface facing it (intensity pi, see Environment::kSunReferenceIntensity): at the old default of 1
            // a new sun lit a white surface with 0.32, less than the sky around it, and every scene started out flat.
            if (type == LightType::Directional) light.intensity = 3.14159265f;
            e.Add<LightComponent>(light);

            TransformComponent& t = e.Get<TransformComponent>();
            if (type == LightType::Directional)
                t.SetEulerDegrees(50.0f, -30.0f, 0.0f);            // shines down and a little sideways, like a sun
            else
                t.position = { 0.0f, 3.0f, 0.0f };
            if (type == LightType::Spot)
                t.SetEulerDegrees(90.0f, 0.0f, 0.0f);              // +Z is the light direction: pitch 90 points it straight down
            return e;
        }
    }
}
