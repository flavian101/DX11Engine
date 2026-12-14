#include "dxpch.h"
#include "SceneExtraction.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainSplatGpu.h"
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
        // The key ends in submesh and receivesShadows so that everything a DrawItem may merge is ADJACENT after the sort.
        template <class T> bool PtrLess(const T* a, const T* b) { return std::less<const T*>{}(a, b); }

        template <class C>
        bool OpaqueLess(const C& a, const C& b)
        {
            if (a.material->get() != b.material->get()) return PtrLess(a.material->get(), b.material->get());
            if (a.mesh->get() != b.mesh->get())         return PtrLess(a.mesh->get(), b.mesh->get());
            if (a.submesh != b.submesh)                 return a.submesh < b.submesh;
            if (a.receivesShadows != b.receivesShadows) return a.receivesShadows > b.receivesShadows;
            return a.distance < b.distance;
        }

        template <class C>
        bool TransparentLess(const C& a, const C& b)
        {
            return a.distance > b.distance;
        }

        // Two opaque candidates are one instanced draw when nothing but the world matrix differs. Skinned objects never
        // merge: each carries its own pose.
        template <class C>
        bool CanInstance(const C& a, const C& b)
        {
            return !a.bones && !b.bones
                && a.material->get() == b.material->get() && a.mesh->get() == b.mesh->get()
                && a.submesh == b.submesh && a.receivesShadows == b.receivesShadows;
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

        // The mesh a terrain chunk is drawn with from this camera: its coarsest level that stays within 'maxPixels' of the full
        // surface on screen. The distance is to the chunk's box, so the ground near the camera is judged by how near it really is.
        const std::shared_ptr<Mesh>& ChunkLevel(const TerrainChunkMesh& chunk, const XMFLOAT4X4& world, const ExtractionCamera& camera, float maxPixels)
        {
            if (maxPixels <= 0.0f || camera.viewportHeight <= 0.0f || !chunk.lods[0].mesh) return chunk.mesh;

            const DXEngine::BoundingBox& local = chunk.mesh->GetBoundingBox();
            DirectX::BoundingBox box;
            DirectX::BoundingBox::CreateFromPoints(box, XMLoadFloat3(&local.min), XMLoadFloat3(&local.max));
            box.Transform(box, XMLoadFloat4x4(&world));

            const float dx = std::max(std::fabs(camera.position.x - box.Center.x) - box.Extents.x, 0.0f);
            const float dy = std::max(std::fabs(camera.position.y - box.Center.y) - box.Extents.y, 0.0f);
            const float dz = std::max(std::fabs(camera.position.z - box.Center.z) - box.Extents.z, 0.0f);
            const bool perspective = camera.projection._44 == 0.0f;
            const float distance = perspective ? std::max(std::sqrt(dx * dx + dy * dy + dz * dz), 0.1f) : 1.0f;
            // pixels one metre of height covers at that distance
            const float scale = 0.5f * camera.viewportHeight * std::fabs(camera.projection._22) / distance * AxisLength(world._21, world._22, world._23);

            const std::shared_ptr<Mesh>* chosen = &chunk.mesh;
            for (const TerrainLod& lod : chunk.lods)
            {
                if (!lod.mesh || lod.error * scale > maxPixels) break;
                chosen = &lod.mesh;
            }
            return *chosen;
        }

        // The terrain's foliage placed on its ground: worked out once, then only for the tiles that changed. Null when it has none.
        const FoliageCache* PlacedFoliage(TerrainComponent& terrain)
        {
            if (!terrain.foliage || terrain.foliage->Empty() || !terrain.foliageModels || !terrain.heightfield) return nullptr;
            if (!terrain.foliageCache) terrain.foliageCache = std::make_shared<FoliageCache>();
            terrain.foliageCache->Update(*terrain.foliage, *terrain.heightfield);
            return terrain.foliageCache.get();
        }

        // The box around one tile of foliage, in the world: the tile and the heights under it, grown by how far a model reaches.
        DirectX::BoundingBox FoliageBox(const FoliageMap::Key& key, const FoliageCache::Cell& cell, float reach, const XMFLOAT4X4& world)
        {
            const float half = FoliageMap::kTileSize * 0.5f;
            DirectX::BoundingBox box(
                XMFLOAT3(key.second * FoliageMap::kTileSize + half, (cell.minY + cell.maxY) * 0.5f, key.first * FoliageMap::kTileSize + half),
                XMFLOAT3(half + reach, (cell.maxY - cell.minY) * 0.5f + reach, half + reach));
            box.Transform(box, XMLoadFloat4x4(&world));
            return box;
        }

        float DistanceTo(const DirectX::BoundingBox& box, const XMFLOAT3& p)
        {
            const float dx = std::max(std::fabs(p.x - box.Center.x) - box.Extents.x, 0.0f);
            const float dy = std::max(std::fabs(p.y - box.Center.y) - box.Extents.y, 0.0f);
            const float dz = std::max(std::fabs(p.z - box.Center.z) - box.Extents.z, 0.0f);
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }
    }

    BoundingFrustum SceneExtraction::BuildFrustum

(const ExtractionCamera& camera)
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
        m_OpaqueScratch.clear();
        m_TransparentScratch.clear();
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

            const size_t submeshCount = renderer.mesh->GetDrawnSubmeshCount();
            for (size_t si = 0; si < submeshCount; ++si)
            {
                // one material per submesh: the renderer's own entry, else the mesh's
                // (a reference into the component or the mesh: no reference count is touched until a DrawItem is made)
                const std::shared_ptr<Material>& material =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!material) continue;

                // The bucket comes from the MATERIAL's render state (an explicit queue, else blended -> Transparent, else
                // Opaque). SkyboxComponent still decides the PLACEMENT (it follows the camera, is never culled) and
                // forces the background bucket for meshes that have it.
                const RenderQueue queue = material->GetRenderQueue();
                const bool toBackground = isSky || queue == RenderQueue::Background;
                if (!toBackground && queue != RenderQueue::Transparent && queue != RenderQueue::Opaque)
                    continue;                                               // Overlay-queue materials are not part of the 3D scene

                if (toBackground)
                {
                    // no sorting, no merging: emitted right away
                    DrawItem item;
                    item.mesh             = renderer.mesh;
                    item.material         = material;
                    item.submeshIndex     = static_cast<uint32_t>(si);
                    item.firstInstance    = static_cast<uint32_t>(out.instances.size());
                    item.instanceCount    = 1;
                    item.distanceToCamera = distance;
                    item.boneMatrices     = skin.bones;
                    item.receivesShadows  = renderer.receivesShadows;
                    out.instances.push_back(InstanceGPU{ world });
                    out.background.push_back(std::move(item));
                    continue;
                }

                // Candidates point at the shared_ptrs inside the components (stable until the scene changes), so the
                // reference counts are touched once per DRAW further down, not once per object here.
                Candidate c{ &renderer.mesh, &material, skin.bones, world, distance,
                             static_cast<uint32_t>(si), renderer.receivesShadows };
                (queue == RenderQueue::Transparent ? m_TransparentScratch : m_OpaqueScratch).push_back(c);
            }
        }

        // ---- terrain: one candidate per chunk in view. A chunk is its own mesh, so none of them merge; culling them one by one is the point:
        // a terrain 2 km across is 256 chunks and the camera sees a handful.
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            if (!renderer.visible || renderer.mesh) continue;                  // a mesh set on purpose is drawn by the loop above
            // A terrain made of texture layers reads its painted weights from two images of its own: hand them to the material (a pointer
            // compare when nothing changed, so a stroke, an undo or a scene that was just loaded all arrive here the same way)
            if (!renderer.materials.empty() && renderer.materials[0] && renderer.materials[0]->GetShadingModel() == ShadingModel::Terrain)
                TerrainSplatGpu::Bind(terrain, *renderer.materials[0]);
            for (const TerrainChunkMesh& chunk : terrain.chunks)
            {
                if (!chunk.mesh || !chunk.mesh->IsValid()) continue;
                ++stats.objectsSubmitted;

                const DirectX::BoundingSphere sphere = WorldSphere(*chunk.mesh, transform.world);
                if (m_Config.frustumCulling && frustum.Contains(DirectX::BoundingSphere(sphere.Center, sphere.Radius * m_Config.boundsMargin)) == DISJOINT)
                {
                    ++stats.objectsCulled;
                    continue;
                }

                const std::shared_ptr<Material>& material = (!renderer.materials.empty() && renderer.materials[0]) ? renderer.materials[0] : chunk.mesh->GetMaterial(0);
                if (!material) continue;
                const RenderQueue queue = material->GetRenderQueue();
                if (queue != RenderQueue::Transparent && queue != RenderQueue::Opaque) continue;

                const float dx = sphere.Center.x - camera.position.x, dy = sphere.Center.y - camera.position.y, dz = sphere.Center.z - camera.position.z;
                const std::shared_ptr<Mesh>& level = ChunkLevel(chunk, transform.world, camera, m_Config.terrainLodPixels);
                Candidate c{ &level, &material, nullptr, transform.world, std::sqrt(dx * dx + dy * dy + dz * dz), 0u, renderer.receivesShadows };
                (queue == RenderQueue::Transparent ? m_TransparentScratch : m_OpaqueScratch).push_back(c);
            }
        }

        std::sort(m_OpaqueScratch.begin(), m_OpaqueScratch.end(), OpaqueLess<Candidate>);
        std::sort(m_TransparentScratch.begin(), m_TransparentScratch.end(), TransparentLess<Candidate>);

        auto makeItem = [&](const Candidate& c, uint32_t count)
        {
            DrawItem item;
            item.mesh             = *c.mesh;
            item.material         = *c.material;
            item.submeshIndex     = c.submesh;
            item.firstInstance    = static_cast<uint32_t>(out.instances.size());
            item.instanceCount    = count;
            item.distanceToCamera = c.distance;          // sorted near-to-far: the first of a run is its nearest
            item.boneMatrices     = c.bones;
            item.receivesShadows  = c.receivesShadows;
            return item;
        };

        // opaque: one DrawItem per run of identical objects; the run's matrices go into the instance list in order
        for (size_t i = 0, n = m_OpaqueScratch.size(); i < n;)
        {
            size_t j = i + 1;
            while (j < n && CanInstance(m_OpaqueScratch[i], m_OpaqueScratch[j])) ++j;
            out.opaque.push_back(makeItem(m_OpaqueScratch[i], static_cast<uint32_t>(j - i)));
            for (size_t k = i; k < j; ++k) out.instances.push_back(InstanceGPU{ m_OpaqueScratch[k].world });
            i = j;
        }

        // transparent: far-to-near, one object per draw (a merged draw could not stay sorted against its neighbours)
        for (const Candidate& c : m_TransparentScratch)
        {
            out.transparent.push_back(makeItem(c, 1));
            out.instances.push_back(InstanceGPU{ c.world });
        }

        // ---- foliage: thousands of rocks and plants that are not entities. The tiles in view and near enough, and for each kind one
        // instanced draw per part of its model (a pine's trunk and its needles draw the same instances).
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            if (!renderer.visible || renderer.mesh) continue;
            const FoliageCache* placed = PlacedFoliage(terrain);
            if (!placed) continue;
            const XMMATRIX world = XMLoadFloat4x4(&transform.world);
            for (uint32_t kind = 0; kind < kFoliageKinds; ++kind)
            {
                const FoliageRule& rule = terrain.foliageRules[kind];
                const FoliageModel* own = terrain.ownModels[kind].get();
                const std::vector<FoliagePart>& parts = own ? own->parts : terrain.foliageModels->kinds[kind];
                const float reach = (own ? own->radius : terrain.foliageModels->radius[kind]) * rule.maxScale;
                const uint32_t first = static_cast<uint32_t>(out.instances.size());
                float nearest = rule.viewDistance;
                for (const auto& [key, cell] : placed->cells)
                {
                    const std::vector<XMFLOAT4X4>& matrices = cell.matrices[kind];
                    if (matrices.empty()) continue;
                    stats.objectsSubmitted += static_cast<uint32_t>(matrices.size());
                    const DirectX::BoundingBox box = FoliageBox(key, cell, reach, transform.world);
                    const float distance = DistanceTo(box, camera.position);
                    if (distance > rule.viewDistance || (m_Config.frustumCulling && frustum.Contains(box) == DISJOINT))
                    {
                        stats.objectsCulled += static_cast<uint32_t>(matrices.size());
                        continue;
                    }
                    nearest = std::min(nearest, distance);
                    for (const XMFLOAT4X4& local : matrices)
                    {
                        InstanceGPU instance;
                        XMStoreFloat4x4(&instance.world, XMMatrixMultiply(XMLoadFloat4x4(&local), world));
                        out.instances.push_back(instance);
                    }
                }

                const uint32_t count = static_cast<uint32_t>(out.instances.size()) - first;
                if (count == 0) continue;
                for (const FoliagePart& part : parts)
                {
                    uint32_t from = first;
                    if (part.moved)                              // a part off the model's middle: matrices of its own
                    {
                        from = static_cast<uint32_t>(out.instances.size());
                        const XMMATRIX local = XMLoadFloat4x4(&part.local);
                        for (uint32_t i = 0; i < count; ++i)
                        {
                            InstanceGPU instance;
                            XMStoreFloat4x4(&instance.world, XMMatrixMultiply(local, XMLoadFloat4x4(&out.instances[first + i].world)));
                            out.instances.push_back(instance);
                        }
                    }
                    DrawItem item;
                    item.mesh             = part.mesh;
                    item.material         = part.material;
                    item.submeshIndex     = part.submesh;
                    item.firstInstance    = from;
                    item.instanceCount    = count;
                    item.distanceToCamera = nearest;
                    item.receivesShadows  = renderer.receivesShadows;
                    (part.material->GetRenderQueue() == RenderQueue::Transparent ? out.transparent : out.opaque).push_back(std::move(item));
                }
            }
        }
    }

    void SceneExtraction::ExtractShadowCasters(Scene& scene, std::vector<ShadowCaster>& items, std::vector<DirectX::BoundingSphere>& bounds,
                                               const ExtractionCamera* camera) const
    {
        items.clear();
        bounds.clear();
        m_CasterScratch.clear();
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

            const size_t submeshCount = renderer.mesh->GetDrawnSubmeshCount();
            for (size_t si = 0; si < submeshCount; ++si)
            {
                const std::shared_ptr<Material>& material =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!material || material->GetRenderQueue() != RenderQueue::Opaque)
                    continue;                                                // glass, the sky and UI do not cast (yet)

                CasterCandidate c;
                c.caster.mesh         = renderer.mesh.get();
                c.caster.material     = material.get();                      // only its cull mode matters to the shadow pass
                c.caster.submeshIndex = static_cast<uint32_t>(si);
                c.caster.world        = world;
                c.caster.boneMatrices = skin.bones;
                c.sphere              = sphere;
                c.cull                = static_cast<int>(material->GetCullMode());
                c.cutout              = c.caster.CutoutMaterial();
                c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                m_CasterScratch.push_back(c);
            }
        }

        // terrain: every chunk casts (the shadow pass culls against the light's volume with each chunk's own sphere)
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            if (!renderer.visible || !renderer.castsShadows || renderer.mesh) continue;
            for (const TerrainChunkMesh& chunk : terrain.chunks)
            {
                if (!chunk.mesh || !chunk.mesh->IsValid()) continue;
                const std::shared_ptr<Material>& material = (!renderer.materials.empty() && renderer.materials[0]) ? renderer.materials[0] : chunk.mesh->GetMaterial(0);
                if (!material || material->GetRenderQueue() != RenderQueue::Opaque) continue;

                Mesh* level = camera ? ChunkLevel(chunk, transform.world, *camera, m_Config.terrainLodPixels).get() : chunk.mesh.get();
                CasterCandidate c;
                c.caster.mesh         = level;
                c.caster.material     = material.get();
                c.caster.submeshIndex = 0;
                c.caster.world        = transform.world;
                c.caster.boneMatrices = nullptr;
                c.sphere              = WorldSphere(*chunk.mesh, transform.world);
                c.sphere.Radius      *= m_Config.boundsMargin;
                c.cull                = static_cast<int>(material->GetCullMode());
                c.cutout              = c.caster.CutoutMaterial();
                c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                m_CasterScratch.push_back(c);
            }
        }

        // foliage: each instance of a kind that casts is a caster of its own (the planner merges neighbours in this list into instanced
        // draws again, per shadow view), out to the distance it is drawn at
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            if (!renderer.visible || !renderer.castsShadows || renderer.mesh) continue;
            const FoliageCache* placed = PlacedFoliage(terrain);
            if (!placed) continue;
            const XMMATRIX world = XMLoadFloat4x4(&transform.world);
            for (uint32_t kind = 0; kind < kFoliageKinds; ++kind)
            {
                const FoliageRule& rule = terrain.foliageRules[kind];
                if (!rule.castsShadows) continue;
                const FoliageModel* own = terrain.ownModels[kind].get();
                const std::vector<FoliagePart>& parts = own ? own->parts : terrain.foliageModels->kinds[kind];
                const float radius = own ? own->radius : terrain.foliageModels->radius[kind];
                for (const auto& [key, cell] : placed->cells)
                {
                    if (cell.matrices[kind].empty()) continue;
                    if (camera && DistanceTo(FoliageBox(key, cell, radius * rule.maxScale, transform.world), camera->position) > rule.viewDistance) continue;
                    for (const XMFLOAT4X4& local : cell.matrices[kind])
                    {
                        CasterCandidate c;
                        XMStoreFloat4x4(&c.caster.world, XMMatrixMultiply(XMLoadFloat4x4(&local), world));
                        const XMFLOAT4X4& m = c.caster.world;
                        c.sphere = DirectX::BoundingSphere(XMFLOAT3(m._41, m._42, m._43), radius * AxisLength(m._11, m._12, m._13) * m_Config.boundsMargin);
                        const XMFLOAT4X4 foot = c.caster.world;
                        for (const FoliagePart& part : parts)
                        {
                            if (part.moved) XMStoreFloat4x4(&c.caster.world, XMMatrixMultiply(XMLoadFloat4x4(&part.local), XMLoadFloat4x4(&foot)));
                            else            c.caster.world = foot;
                            c.caster.mesh         = part.mesh.get();
                            c.caster.material     = part.material.get();
                            c.caster.submeshIndex = part.submesh;
                            c.caster.boneMatrices = nullptr;
                            c.cull                = static_cast<int>(part.material->GetCullMode());
                            c.cutout              = c.caster.CutoutMaterial();
                            c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                            m_CasterScratch.push_back(c);
                        }
                    }
                }
            }
        }

        // Sort by (mesh, submesh, cull mode, cut-out material): consecutive draws share vertex/index buffers AND pipeline, so the planner
        // can turn neighbours into instanced draws. `order` keeps the result deterministic.
        std::sort(m_CasterScratch.begin(), m_CasterScratch.end(), [](const CasterCandidate& a, const CasterCandidate& b)
        {
            if (a.caster.mesh != b.caster.mesh)                 return PtrLess(a.caster.mesh, b.caster.mesh);
            if (a.caster.submeshIndex != b.caster.submeshIndex) return a.caster.submeshIndex < b.caster.submeshIndex;
            if (a.cull != b.cull)                               return a.cull < b.cull;
            if (a.cutout != b.cutout)                           return PtrLess(a.cutout, b.cutout);   // solid first (null), then one run per cut-out picture
            return a.order < b.order;
        });
        items.reserve(m_CasterScratch.size());
        bounds.reserve(m_CasterScratch.size());
        for (const CasterCandidate& c : m_CasterScratch) { items.push_back(c.caster); bounds.push_back(c.sphere); }
    }
}
