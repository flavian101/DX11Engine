#include "dxpch.h"
#include "SceneFactory.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/Mesh.h"

using namespace DirectX;

namespace DXEngine
{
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

                Entity entity = scene.CreateEntity(i == 0 ? name : node.name, parent);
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
                        target = scene.CreateEntity(entry.name.empty() ? node.name + "_mesh" + std::to_string(k) : entry.name,
                                                    skinned ? root : entities[i]);

                    // no material list: the mesh's own materials (assigned by the importer) are used
                    target.Add<MeshRendererComponent>().mesh = entry.mesh;
                    if (skinned)
                        target.Add<SkinnedMeshComponent>();
                }
            }

            // the lights: the node's own entity when nothing else needs it and the light shines along +Z, as every Light does; else one below it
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
                l.falloff = light.inverseSquare ? LightFalloff::InverseSquare : LightFalloff::Smooth;
            }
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
                animator.runtime = AnimatorRuntime();          // a controller built for the old skeleton is built again
                ++changed;
            }
            return changed;
        }
    }
}
