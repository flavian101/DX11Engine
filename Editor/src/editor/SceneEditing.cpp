#include "dxpch.h"
#include "SceneEditing.h"
#include "scene/terrain/Heightfield.h"
#include "scene/water/TerrainWater.h"
#include "scene/SceneFactory.h"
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
#include <unordered_map>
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

            // What the rivers of a subtree dug is put back before they go.
            void HealRivers(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device)
            {
                if (e.Has<RiverComponent>()) TerrainWater::Heal(scene, e, device);
                for (Entity child : scene.GetChildren(e)) HealRivers(scene, child, device);
            }

            // Copies 'source' under 'parent' (invalid = a root) and recurses into its children.
            Entity CloneSubtree(Scene& scene, Entity source, Entity parent, const std::string& name)
            {
                // Copy the values FIRST: creating an entity can grow the component pools, which would leave references
                // into them dangling.
                const TransformComponent transform = source.Get<TransformComponent>();
                const bool hasRenderer = source.Has<MeshRendererComponent>();
                MeshRendererComponent renderer = hasRenderer ? source.Get<MeshRendererComponent>() : MeshRendererComponent{};
                // A material override belongs to ONE object (Material::GetParent): the copy gets an override of its own, or recolouring
                // the copy would recolour the original too. Materials that are not overrides stay shared, as they always were.
                for (std::shared_ptr<Material>& material : renderer.materials)
                    if (material && material->IsOverride()) material = MaterialFactory::CreateOverride(material);
                const bool hasLight = source.Has<LightComponent>();
                const LightComponent light = hasLight ? source.Get<LightComponent>() : LightComponent{};
                const bool hasAnimator = source.Has<AnimatorComponent>();
                const AnimatorComponent animator = hasAnimator ? source.Get<AnimatorComponent>() : AnimatorComponent{};   // the copy gets its own playback (see AnimatorRuntime)
                const bool hasParticles = source.Has<ParticleEmitterComponent>();
                const ParticleEmitterComponent particles = hasParticles ? source.Get<ParticleEmitterComponent>() : ParticleEmitterComponent{};   // the copy runs its own simulation (see ParticleEmitterRuntime)
                const bool isSkinned = source.Has<SkinnedMeshComponent>();
                // A terrain copies by sharing what was built from it: the ground and the mesh are never edited in place (SetTerrain
                // swaps in new ones), and the copy's renderer still draws the same mesh as its terrain, so it is saved as a terrain too.
                const bool hasTerrain = source.Has<TerrainComponent>();
                const TerrainComponent terrain = hasTerrain ? source.Get<TerrainComponent>() : TerrainComponent{};
                const bool hasFoliage = hasTerrain && source.Has<FoliageComponent>();
                const FoliageComponent foliage = hasFoliage ? source.Get<FoliageComponent>() : FoliageComponent{};   // shares the cache until FoliageSystem gives it its own
                const bool hasWater = source.Has<WaterComponent>();
                const WaterComponent water = hasWater ? source.Get<WaterComponent>() : WaterComponent{};
                RiverComponent river = source.Has<RiverComponent>() ? source.Get<RiverComponent>() : RiverComponent{};
                river.bed.reset();                    // the original dug it; the copy digs its own where it is moved to
                const bool hasRiver = source.Has<RiverComponent>(), hasLake = source.Has<LakeComponent>(), hasSea = source.Has<SeaComponent>();
                const SeaComponent sea = hasSea ? source.Get<SeaComponent>() : SeaComponent{};
                const LakeComponent lake = hasLake ? source.Get<LakeComponent>() : LakeComponent{};
                if (hasWater) { renderer.mesh = nullptr; renderer.materials.clear(); }      // built for the copy (WaterBodies)
                // Gameplay: the values are copied and the copy starts its own run (a fresh runtime). A copied camera is not primary:
                // two primaries would leave which one the game looks through to creation order.
                const CameraComponent* cameraSource = source.TryGet<CameraComponent>();
                std::optional<CameraComponent> camera; if (cameraSource) { camera = *cameraSource; camera->primary = false; }
                std::optional<SpringArmComponent> arm; if (const auto* a = source.TryGet<SpringArmComponent>()) { arm = *a; arm->runtime = {}; }
                std::optional<CharacterControllerComponent> character; if (const auto* c = source.TryGet<CharacterControllerComponent>()) { character = *c; character->runtime = {}; }
                std::optional<RotatorComponent> rotator; if (const auto* r = source.TryGet<RotatorComponent>()) rotator = *r;
                std::optional<MoverComponent> mover; if (const auto* m = source.TryGet<MoverComponent>()) { mover = *m; mover->runtime = {}; }
                const std::vector<Entity> children = scene.GetChildren(source);

                Entity copy = scene.CreateEntity(name, parent);
                copy.Get<TransformComponent>() = transform;       // local TRS and the current world matrix
                if (hasRenderer) copy.Add<MeshRendererComponent>(renderer);
                if (hasLight)    copy.Add<LightComponent>(light);
                if (hasAnimator) copy.Add<AnimatorComponent>(animator);
                if (hasParticles) copy.Add<ParticleEmitterComponent>(particles);
                if (isSkinned)   copy.Add<SkinnedMeshComponent>();
                if (hasTerrain)  copy.Add<TerrainComponent>(terrain);
                if (hasFoliage)  copy.Add<FoliageComponent>(foliage);
                if (hasWater)    copy.Add<WaterComponent>(water);
                if (hasRiver)    copy.Add<RiverComponent>(river);
                if (hasLake)     copy.Add<LakeComponent>(lake);
                if (hasSea)      copy.Add<SeaComponent>(sea);
                if (camera)      copy.Add<CameraComponent>(*camera);
                if (arm)         copy.Add<SpringArmComponent>(*arm);
                if (character)   copy.Add<CharacterControllerComponent>(*character);
                if (rotator)     copy.Add<RotatorComponent>(*rotator);
                if (mover)       copy.Add<MoverComponent>(*mover);

                for (Entity child : children)
                    CloneSubtree(scene, child, copy, child.Get<NameComponent>().name);
                return copy;
            }
        }

        std::string CopyName(const std::string& name) { return name + " (Copy)"; }

        bool CanDuplicate(Scene& scene, Entity entity)
        {
            return entity.IsValid() && entity.GetScene() == &scene && SubtreeAllows(scene, entity);
        }

        Entity Duplicate(Scene& scene, Entity entity)
        {
            if (!CanDuplicate(scene, entity)) return Entity();
            Entity copy = CloneSubtree(scene, entity, scene.GetParent(entity), CopyName(entity.Get<NameComponent>().name));
            // right after the original among its siblings (it was made last)
            const Entity next = scene.GetParent(entity).IsValid() ? scene.NextSibling(entity) : scene.NextRoot(entity);
            if (next != copy) scene.MoveSibling(copy, next);
            return copy;
        }

        bool Reparent(Scene& scene, Entity child, Entity newParent)
        {
            if (!child.IsValid() || child.GetScene() != &scene) return false;
            if (newParent.IsValid() && newParent.GetScene() != &scene) return false;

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
            for (Entity e : roots) HealRivers(scene, e, device);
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
            for (Entity e : Roots(scene, entities))
            {
                Entity copy = Duplicate(scene, e);
                if (copy.IsValid()) copies.push_back(copy);
            }
            return copies;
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
            const std::shared_ptr<Material> material = ground.Get<MeshRendererComponent>().materials[0];
            const auto texture = [&](TextureSlot slot, const char* path)
            {
                if (std::filesystem::exists(path))                       // (relative to the project folder, as scene files name it)
                    material->SetTexture(slot, ImageLoader::LoadForSlot(*device, path, slot));
            };
            texture(TerrainAlbedoSlot(0), "assets/textures/grass.jpg");
            texture(TerrainNormalSlot(0), "assets/textures/grassNormal.jpg");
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
            default:                      return "Empty emitter";
            }
        }

        ParticleEmitterComponent MakeEmitter(EmitterPreset preset)
        {
            ParticleEmitterComponent emitter;
            if (preset == EmitterPreset::Campfire)   emitter.settings = Particles::CampfireEffect();
            else if (preset == EmitterPreset::Smoke) emitter.settings = Particles::SmokeEffect();
            return emitter;
        }

        Entity CreateParticleEmitter(Scene& scene, EmitterPreset preset, Entity parent)
        {
            Entity e = CreateEmpty(scene, preset == EmitterPreset::Empty ? "Particle Emitter" : EmitterPresetName(preset), parent);
            e.Add<ParticleEmitterComponent>(MakeEmitter(preset));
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
