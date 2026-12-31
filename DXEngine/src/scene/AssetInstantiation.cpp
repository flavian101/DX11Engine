#include "dxpch.h"
#include "SceneFactory.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/model/ModelAsset.h"
#include "scene/ColliderComponent.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"

using namespace DirectX;

namespace DXEngine
{
    namespace
    {
        // What a part of an object is called in the scene: by its material, which is what makes it a part of its own. A file's own name for it is
        // the object's with a number, or, when meshes were merged, all of their names in a row.
        std::string PartName(const ModelAsset& asset, const ModelNode& node, size_t k)
        {
            const auto material = [&](size_t i) -> std::string
            {
                if (node.meshes[i] >= asset.meshes.size() || !asset.meshes[node.meshes[i]].mesh) return {};
                const std::shared_ptr<Material> m = asset.meshes[node.meshes[i]].mesh->GetMaterial(0);
                return m ? m->GetName() : std::string();
            };
            const std::string own = material(k);
            bool alone = !own.empty();
            for (size_t i = 0; i < node.meshes.size() && alone; ++i) alone = i == k || material(i) != own;
            if (alone) return own;
            const std::string& name = asset.meshes[node.meshes[k]].name;
            if (name.empty()) return node.name + "_mesh" + std::to_string(k);
            return name.size() <= 64 ? name : name.substr(0, 61) + "...";
        }

        // A model with many things of a kind that are not to be seen (lamps, fires, collision shapes) has them in a folder of their own, not in the
        // way of what is. A few, or nothing else beside them: they stay where they are.
        void PutInFolders(Scene& scene, Entity root)
        {
            constexpr size_t kMany = 4;
            struct Folder { const char* name; std::vector<Entity> things; } folders[] = { { "Lights", {} }, { "Effects", {} }, { "Collision", {} } };
            // assimp keeps what must not be merged (lamps, collision shapes) in a "ROOT" beside the rest: an object the file does not have
            for (Entity e = scene.FirstChild(root); e; e = scene.NextSibling(e))
            {
                const TransformComponent& t = e.Get<TransformComponent>();
                if (e.Get<NameComponent>().name != "ROOT" || e.Has<MeshRendererComponent>() || e.Has<LightComponent>() || e.Has<ParticleEmitterComponent>() || e.Has<ColliderComponent>() ||
                    t.position.x != 0.0f || t.position.y != 0.0f || t.position.z != 0.0f || t.rotation.w != 1.0f || t.scale.x != 1.0f || t.scale.y != 1.0f || t.scale.z != 1.0f) continue;
                while (Entity child = scene.FirstChild(e)) scene.SetParent(child, root);
                scene.DestroyEntity(e);
                break;
            }
            size_t all = 0;
            for (Entity e = scene.FirstChild(root); e; e = scene.NextSibling(e))
            {
                ++all;
                const MeshRendererComponent* mesh = e.TryGet<MeshRendererComponent>();
                bool seen = mesh && mesh->visible, below = false;
                for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c))
                {
                    const MeshRendererComponent* m = c.TryGet<MeshRendererComponent>();
                    seen = seen || (m && m->visible);
                    below = below || !m || scene.FirstChild(c);
                }
                if (seen || below) continue;
                if (e.Has<ColliderComponent>())            folders[2].things.push_back(e);
                else if (scene.FirstChild(e))              continue;
                else if (e.Has<LightComponent>())          folders[0].things.push_back(e);
                else if (e.Has<ParticleEmitterComponent>()) folders[1].things.push_back(e);
            }
            for (const Folder& folder : folders)
            {
                if (folder.things.size() < kMany || folder.things.size() == all) continue;
                const Entity into = scene.CreateEntity(folder.name, root);
                for (const Entity& e : folder.things) scene.SetParent(e, into);
            }
        }
    }

    namespace SceneFactory
    {
        Entity Instantiate(Scene& scene, const std::shared_ptr<ModelAsset>& asset, const std::string& name)
        {
            if (!asset || asset->nodes.empty()) return Entity();

            // one entity per node, in the asset's order (a parent always comes before its children)
            std::vector<Entity> entities(asset->nodes.size());
            for (size_t i = 0; i < asset->nodes.size(); ++i)
            {
                const ModelNode& node = asset->nodes[i];
                const bool hasParent = i > 0 && node.parent >= 0 && static_cast<size_t>(node.parent) < i;
                Entity parent = hasParent ? entities[node.parent] : (i > 0 ? entities[0] : Entity());   // a broken parent: under the root

                const bool merged = node.name.rfind("$MergedNode", 0) == 0;      // (assimp's name for what it put together)
                Entity entity = scene.CreateEntity(i == 0 ? name : merged ? "Merged parts" : node.name, parent);
                auto& t = entity.Get<TransformComponent>();
                t.position = node.position;
                t.rotation = node.rotation;
                t.scale    = node.scale;
                entities[i] = entity;
            }
            Entity root = entities[0];

            // the skeleton's animation: one Animator on the root, shared skeleton and clips, its own playback state
            if (asset->IsSkinned())
            {
                auto& animator = root.Add<AnimatorComponent>();
                animator.skeleton = asset->skeleton;
                animator.clips    = asset->clips;
                animator.clip     = asset->clips.empty() ? -1 : 0;
                animator.playing  = !asset->clips.empty();
            }

            // the meshes: a mesh on a node uses the node's entity when it is the only one there; several meshes on one
            // node (or a skinned mesh, whose vertices already are in model space) get an entity of their own
            for (size_t i = 0; i < asset->nodes.size(); ++i)
            {
                const ModelNode& node = asset->nodes[i];
                for (size_t k = 0; k < node.meshes.size(); ++k)
                {
                    if (node.meshes[k] >= asset->meshes.size()) continue;
                    const ModelMesh& entry = asset->meshes[node.meshes[k]];
                    if (!entry.mesh) continue;

                    const bool skinned = asset->IsSkinned() && entry.skinned;
                    Entity target;
                    if (!skinned && node.meshes.size() == 1)
                        target = entities[i];
                    else
                        target = scene.CreateEntity(skinned && !entry.name.empty() ? entry.name : PartName(*asset, node, k), skinned ? root : entities[i]);

                    // no material list: the mesh's own materials (assigned by the importer) are used
                    auto& renderer = target.Add<MeshRendererComponent>();
                    renderer.mesh = entry.mesh;
                    if (!node.seen) renderer.visible = renderer.castsShadows = false;
                    if (skinned)
                        target.Add<SkinnedMeshComponent>();
                }
            }

            // what is bumped into: the Collider reads the meshes of its entity, seen or not
            for (size_t i = 0; i < asset->nodes.size(); ++i)
            {
                const ModelNode& node = asset->nodes[i];
                if (node.solid == ModelSolid::No) continue;
                auto& collider = entities[i].Add<ColliderComponent>();
                collider.shape = node.solid == ModelSolid::Wrap ? ColliderShape::Hull : ColliderShape::Triangles;
                if (!node.seen) collider.tolerance = 0.0f;      // (made for it: there is nothing to simplify)
            }

            // fire and smoke. Scene files name pictures from the project's folder, which is where a program runs
            for (const ModelEffect& effect : asset->effects)
            {
                if (effect.node >= entities.size()) continue;
                Entity target = entities[effect.node];
                if (target.Has<ParticleEmitterComponent>() || target.Has<MeshRendererComponent>())
                    target = scene.CreateEntity(effect.name.empty() ? "Effect" : effect.name, target);
                auto& emitter = target.Add<ParticleEmitterComponent>();
                emitter.settings = effect.settings;
                std::string& picture = emitter.settings.render.texture;
                std::error_code ec;
                if (!picture.empty())
                    if (const std::string stored = AssetNames::ToStoredPath(picture, FileOps::Utf8(std::filesystem::current_path(ec))); !AssetNames::IsEngineName(stored)) picture = stored;
            }

            // the lights: the node's own entity when nothing else needs it and the light shines along +Z, as every Light does; else one below it
            const ModelLight* sun = nullptr;                // the strongest: without a shadow it would shine into every room
            for (const ModelLight& light : asset->lights)
                if (light.kind == ModelLight::Kind::Directional && (!sun || light.intensity > sun->intensity)) sun = &light;
            for (const ModelLight& light : asset->lights)
            {
                if (light.node >= entities.size()) continue;
                Entity target = entities[light.node];
                const XMVECTOR direction = XMLoadFloat3(&light.direction);
                const float ahead = XMVectorGetZ(direction);
                const bool straight = light.kind == ModelLight::Kind::Point || ahead > 0.99999f;
                const bool centred = light.position.x == 0.0f && light.position.y == 0.0f && light.position.z == 0.0f;
                if (!straight || !centred || target.Has<LightComponent>() || target.Has<MeshRendererComponent>())
                {
                    target = scene.CreateEntity(light.name.empty() ? "Light" : light.name, target);
                    auto& t = target.Get<TransformComponent>();
                    t.position = light.position;
                    if (!straight)                              // the shortest turn from +Z to it (half way round: about X)
                        XMStoreFloat4(&t.rotation, ahead < -0.99999f ? XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f)
                            : XMQuaternionNormalize(XMVectorAdd(XMVector3Cross(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), direction), XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f + ahead))));
                }
                auto& l = target.Add<LightComponent>();
                l.type = light.kind == ModelLight::Kind::Directional ? LightType::Directional : light.kind == ModelLight::Kind::Spot ? LightType::Spot : LightType::Point;
                l.color = light.color;
                l.intensity = light.intensity;
                l.range = light.range;
                l.innerConeDegrees = light.innerConeDegrees;
                l.outerConeDegrees = light.outerConeDegrees;
                l.castsShadows = &light == sun;
                l.falloff = light.inverseSquare ? LightFalloff::InverseSquare : LightFalloff::Smooth;
            }
            PutInFolders(scene, root);
            return root;
        }
    }
}

namespace DXEngine
{
    namespace SceneFactory
    {
        size_t UpdateInstances(Scene& scene, const ModelAsset& from, const ModelAsset& to)
        {
            if (&from == &to) return 0;
            auto meshFor = [&](const std::shared_ptr<Mesh>& mesh) -> std::shared_ptr<Mesh> {
                for (size_t i = 0; i < from.meshes.size() && i < to.meshes.size(); ++i)
                    if (from.meshes[i].mesh == mesh) return to.meshes[i].mesh;
                return nullptr;
            };
            auto materialFor = [&](const std::shared_ptr<Material>& material) -> std::shared_ptr<Material> {
                for (size_t i = 0; i < from.materials.size() && i < to.materials.size(); ++i)
                    if (from.materials[i] == material) return to.materials[i];
                return nullptr;
            };

            size_t changed = 0;
            for (auto [id, renderer] : scene.Registry().view<MeshRendererComponent>().each())
            {
                bool any = false;
                if (std::shared_ptr<Mesh> replacement = meshFor(renderer.mesh)) { renderer.mesh = std::move(replacement); any = true; }
                for (std::shared_ptr<Material>& material : renderer.materials)
                    if (std::shared_ptr<Material> replacement = materialFor(material)) { material = std::move(replacement); any = true; }
                if (any) ++changed;
            }
            for (auto [id, animator] : scene.Registry().view<AnimatorComponent>().each())
            {
                if (!from.skeleton || animator.skeleton != from.skeleton) continue;
                animator.skeleton = to.skeleton;
                if (animator.clips == from.clips) animator.clips = to.clips;
                if (animator.clip >= static_cast<int>(animator.clips.size())) animator.clip = animator.clips.empty() ? -1 : 0;
                RuntimeOf<AnimatorComponent>(scene.Registry(), id) = {};       // a controller built for the old skeleton is built again
                ++changed;
            }
            return changed;
        }
    }
}
