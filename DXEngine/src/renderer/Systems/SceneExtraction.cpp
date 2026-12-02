#include "dxpch.h"
#include "SceneExtraction.h"
#include "scene/AnimationSystem.h"
#include "scene/Scene.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        // Sort policies (same as the old RenderBatcher): ONE place to change the batching strategy.
        bool OpaqueLess(const DrawItem& a, const DrawItem& b)
        {
            if (a.material != b.material)
                return std::less<const Material*>{}(a.material.get(), b.material.get());
            if (a.mesh != b.mesh)
                return std::less<const Mesh*>{}(a.mesh.get(), b.mesh.get());
            return a.distanceToCamera < b.distanceToCamera;
        }

        bool TransparentLess(const DrawItem& a, const DrawItem& b)
        {
            return a.distanceToCamera > b.distanceToCamera;
        }

        float AxisLength(float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); }

        // The mesh's local bounding sphere moved by a world matrix; the radius grows with the largest axis scale.
        DirectX::BoundingSphere WorldSphere(const Mesh& mesh, const XMFLOAT4X4& world)
        {
            const BoundingSphere& local = mesh.GetBoundingSphere();
            XMFLOAT3 center;
            XMStoreFloat3(&center, XMVector3Transform(XMVectorSet(local.center.x, local.center.y, local.center.z, 1.0f), XMLoadFloat4x4(&world)));
            const float maxScale = std::max({ AxisLength(world._11, world._12, world._13),
                                              AxisLength(world._21, world._22, world._23),
                                              AxisLength(world._31, world._32, world._33) });
            return DirectX::BoundingSphere(center, local.radius * maxScale);
        }

        // How a skinned mesh is drawn: with the bones of the Animator above it, IN THAT ANIMATOR'S SPACE. The bone matrices
        // map the mesh into the skeleton's root space and carry no scene transform, so the draw's world matrix is the
        // Animator entity's (the mesh entity's own transform is not part of the pose). Moving, rotating or scaling the
        // character means moving its Animator entity, which is the entity the editor selects. Nothing above it, or no pose
        // published yet: the mesh is drawn unskinned, with its own world matrix.
        struct SkinBinding
        {
            const std::vector<XMFLOAT4X4>* bones = nullptr;
            const XMFLOAT4X4* space = nullptr;                 // the Animator entity's world matrix; null = use the mesh's own
        };

        SkinBinding FindSkin(Scene& scene, entt::registry& reg, entt::entity entity)
        {
            SkinBinding skin;
            if (!reg.all_of<SkinnedMeshComponent>(entity)) return skin;

            const entt::entity owner = AnimationSystem::FindAnimatorEntity(scene, entity);
            if (owner == entt::null) return skin;
            const AnimatorComponent* animator = reg.try_get<AnimatorComponent>(owner);
            const TransformComponent* ownerTransform = reg.try_get<TransformComponent>(owner);
            if (!animator || animator->boneMatrices.empty() || !ownerTransform) return skin;

            skin.bones = &animator->boneMatrices;
            skin.space = &ownerTransform->world;
            return skin;
        }
    }

    BoundingFrustum SceneExtraction::BuildFrustum(const ExtractionCamera& camera)
    {
        BoundingFrustum frustum;
        BoundingFrustum::CreateFromMatrix(frustum, XMLoadFloat4x4(&camera.projection));
        // CreateFromMatrix gives a VIEW-space frustum; move it to world space.
        frustum.Transform(frustum, XMMatrixInverse(nullptr, XMLoadFloat4x4(&camera.view)));
        return frustum;
    }

    void SceneExtraction::Extract(Scene& scene, const ExtractionCamera& camera, BatchQueue& out, RenderStatistics& stats) const
    {
        out.Clear();                               // keeps capacity: no per-frame allocation after warm-up
        entt::registry& reg = scene.Registry();
        const BoundingFrustum frustum = BuildFrustum(camera);

        for (auto [entity, transform, renderer] : reg.view<TransformComponent, MeshRendererComponent>().each())
        {
            if (!renderer.visible || !renderer.mesh || !renderer.mesh->IsValid())
                continue;

            ++stats.objectsSubmitted;

            const bool isSky = reg.all_of<SkyboxComponent>(entity);
            const SkinBinding skin = FindSkin(scene, reg, entity);
            XMFLOAT4X4 world = skin.space ? *skin.space : transform.world;      // the culling sphere and the draw use the same matrix
            if (isSky)
            {
                // the sky follows the camera, so it is always "around" the viewer
                world._41 = camera.position.x; world._42 = camera.position.y; world._43 = camera.position.z;
            }

            // ---- world bounding sphere: local sphere moved by the world matrix, radius by the largest axis scale
            const BoundingSphere& local = renderer.mesh->GetBoundingSphere();
            XMFLOAT3 center;
            XMStoreFloat3(&center, XMVector3Transform(XMVectorSet(local.center.x, local.center.y, local.center.z, 1.0f), XMLoadFloat4x4(&world)));
            const float maxScale = std::max({ AxisLength(world._11, world._12, world._13),
                                              AxisLength(world._21, world._22, world._23),
                                              AxisLength(world._31, world._32, world._33) });
            const float radius = local.radius * maxScale;

            if (!isSky && m_Config.frustumCulling)
            {
                DirectX::BoundingSphere sphere(center, radius * m_Config.boundsMargin);
                if (frustum.Contains(sphere) == DISJOINT)
                {
                    ++stats.objectsCulled;
                    continue;
                }
            }

            const float dx = center.x - camera.position.x, dy = center.y - camera.position.y, dz = center.z - camera.position.z;
            const float distance = isSky ? 0.0f : std::sqrt(dx * dx + dy * dy + dz * dz);

            const size_t submeshCount = std::max<size_t>(1, renderer.mesh->GetSubmeshCount());
            for (size_t si = 0; si < submeshCount; ++si)
            {
                // one material per submesh: the renderer's own entry, else the mesh's
                std::shared_ptr<Material> material =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!material) continue;

                DrawItem item;
                item.mesh             = renderer.mesh;
                item.material         = material;
                item.submeshIndex     = static_cast<uint32_t>(si);
                item.world            = world;
                item.distanceToCamera = distance;
                item.boneMatrices     = skin.bones;
                item.receivesShadows  = renderer.receivesShadows;

                // The bucket comes from the MATERIAL's render state (an explicit queue, else blended -> Transparent, else
                // Opaque). SkyboxComponent still decides the PLACEMENT (it follows the camera, is never culled) and
                // forces the background bucket for meshes that have it.
                const RenderQueue queue = material->GetRenderQueue();
                if (isSky || queue == RenderQueue::Background)  out.background.push_back(std::move(item));
                else if (queue == RenderQueue::Transparent)     out.transparent.push_back(std::move(item));
                else if (queue == RenderQueue::Opaque)          out.opaque.push_back(std::move(item));
                // Overlay-queue materials are not part of the 3D scene
            }
        }

        std::sort(out.opaque.begin(), out.opaque.end(), OpaqueLess);
        std::sort(out.transparent.begin(), out.transparent.end(), TransparentLess);
    }

    void SceneExtraction::ExtractShadowCasters(Scene& scene, std::vector<DrawItem>& items, std::vector<DirectX::BoundingSphere>& bounds) const
    {
        items.clear();
        bounds.clear();
        entt::registry& reg = scene.Registry();

        for (auto [entity, transform, renderer] : reg.view<TransformComponent, MeshRendererComponent>().each())
        {
            if (!renderer.visible || !renderer.castsShadows || !renderer.mesh || !renderer.mesh->IsValid())
                continue;
            if (reg.all_of<SkyboxComponent>(entity))
                continue;                                                    // the sky is not geometry in the world

            // a skinned mesh casts with the bones of the Animator above it, in that Animator's space (see FindSkin)
            const SkinBinding skin = FindSkin(scene, reg, entity);
            const XMFLOAT4X4& world = skin.space ? *skin.space : transform.world;

            DirectX::BoundingSphere sphere = WorldSphere(*renderer.mesh, world);
            sphere.Radius *= m_Config.boundsMargin;

            const size_t submeshCount = std::max<size_t>(1, renderer.mesh->GetSubmeshCount());
            for (size_t si = 0; si < submeshCount; ++si)
            {
                std::shared_ptr<Material> material =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!material || material->GetRenderQueue() != RenderQueue::Opaque)
                    continue;                                                // glass, the sky and UI do not cast (yet)

                DrawItem item;
                item.mesh         = renderer.mesh;
                item.material     = material;                                // only its cull mode matters to the shadow pass
                item.submeshIndex = static_cast<uint32_t>(si);
                item.world        = world;
                item.boneMatrices = skin.bones;
                items.push_back(std::move(item));
                bounds.push_back(sphere);
            }
        }

        // sort by mesh (keeping items and bounds together) so consecutive draws share vertex/index buffers
        std::vector<uint32_t> order(items.size());
        for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b)
        {
            if (items[a].mesh != items[b].mesh) return std::less<const Mesh*>{}(items[a].mesh.get(), items[b].mesh.get());
            return a < b;
        });
        std::vector<DrawItem> sortedItems; sortedItems.reserve(items.size());
        std::vector<DirectX::BoundingSphere> sortedBounds; sortedBounds.reserve(items.size());
        for (uint32_t i : order) { sortedItems.push_back(std::move(items[i])); sortedBounds.push_back(bounds[i]); }
        items.swap(sortedItems);
        bounds.swap(sortedBounds);
    }
}
