#include "dxpch.h"
#include "SceneExtraction.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainGpu.h"
#include "scene/terrain/TerrainSplatGpu.h"
#include "scene/AnimationSystem.h"
#include "scene/Scene.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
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
            if (a.lod != b.lod)                         return a.lod < b.lod;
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
                && a.submesh == b.submesh && a.lod == b.lod && a.receivesShadows == b.receivesShadows;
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

        // ---- the GPU terrain
        // A quadtree node as an instance: the terrain's world matrix, with the node in the column the matrix does not use (row i's w):
        // (column0, row0, level). TerrainPatch.vs.hlsl reads them back and puts (0, 0, 0, 1) in their place.
        XMFLOAT4X4 NodeInstance(const XMFLOAT4X4& world, const TerrainQuadtree::Node& node)
        {
            XMFLOAT4X4 m = world;
            m._14 = static_cast<float>(node.column0);
            m._24 = static_cast<float>(node.row0);
            m._34 = static_cast<float>(node.level);
            m._44 = 1.0f;
            return m;
        }

        // The terrain's ground on the GPU, ready to draw (null when it is not: no images yet, an empty tree).
        const TerrainGpuGround* GpuGround(const TerrainComponent& terrain)
        {
            const TerrainGpuGround* g = terrain.gpu.get();
            return g && g->heights && g->patch && g->patch->IsValid() && !g->tree.Empty() && terrain.heightfield
                       && g->source == terrain.heightfield.get() ? g : nullptr;
        }

        // The quadtree settings for 'ground' (the finest range in patches -> metres) and the constants of its draw for a camera at 'eyeWorld'.
        // 'toLocal' takes world space into the terrain's own.
        TerrainQuadtree::Settings PatchSettings(const TerrainGpuGround& g, const ExtractionConfig& config)
        {
            TerrainQuadtree::Settings s;
            s.firstRange = std::max(config.gpuTerrainRange, 0.0f) * static_cast<float>(TerrainQuadtree::kPatchCells) * g.uploaded->Spacing();
            return g.tree.Sanitize(s);
        }

        TerrainPatchDraw MakePatchDraw(const TerrainGpuGround& g, const TerrainComponent& terrain, const TerrainQuadtree::Settings& s, const XMFLOAT3& eye)
        {
            TerrainPatchDraw d;
            d.heights = g.heights.get();
            d.holes = g.holes.get();
            d.constants.eye = eye;
            d.constants.firstRange = s.firstRange;
            d.constants.spacing = g.uploaded->Spacing();
            d.constants.morphFraction = s.morphFraction;
            d.constants.levels = static_cast<float>(g.tree.Levels());
            d.constants.uvRepeat = terrain.settings.uvRepeat;
            return d;
        }

        XMFLOAT3 ToTerrainSpace(const XMFLOAT4X4& world, const XMFLOAT3& p)
        {
            const XMMATRIX inverse = XMMatrixInverse(nullptr, XMLoadFloat4x4(&world));
            XMFLOAT3 local;
            XMStoreFloat3(&local, XMVector3TransformCoord(XMLoadFloat3(&p), inverse));
            return local;
        }

        DirectX::BoundingSphere WorldSphereOf(const DirectX::BoundingBox& local, const XMFLOAT4X4& world)
        {
            DirectX::BoundingBox box;
            local.Transform(box, XMLoadFloat4x4(&world));
            DirectX::BoundingSphere sphere;
            DirectX::BoundingSphere::CreateFromBoundingBox(sphere, box);
            return sphere;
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

        // The terrain's foliage placed on its ground, as FoliageSystem::Update (WorldSystems) left it this frame. Null when it has none.
        // (Read only: the renderer never builds what it draws.)
        const FoliageCache* PlacedFoliage(const TerrainComponent& terrain, const FoliageComponent& foliage)
        {
            if (!terrain.foliage || terrain.foliage->Empty() || !foliage.runtime.shapes) return nullptr;
            return foliage.runtime.cache.get();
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

        // Where levels of detail are judged from: the camera, or the place they were frozen at.
        const XMFLOAT3& LodEye(const ExtractionConfig& config, const ExtractionCamera& camera)
        {
            return config.lodFrozen ? config.lodFrozenAt : camera.position;
        }

        // The distance a level is chosen by: to the nearest point of the object's sphere (from inside it: 0, full detail).
        float LodDistance(const ExtractionConfig& config, const ExtractionCamera& camera, const XMFLOAT3& center, float radius)
        {
            const XMFLOAT3& eye = LodEye(config, camera);
            const float dx = center.x - eye.x, dy = center.y - eye.y, dz = center.z - eye.z;
            return std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - radius, 0.0f);
        }

        // The material an object at 'lod' is drawn with: its own, or its level's colour in the debug view.
        const std::shared_ptr<Material>& LodColour(const ExtractionConfig& config, uint32_t lod, const std::shared_ptr<Material>& own)
        {
            if (config.lodColours.empty()) return own;
            const std::shared_ptr<Material>& colour = config.lodColours[std::min<size_t>(lod, config.lodColours.size() - 1)];
            return colour ? colour : own;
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

    float SceneExtraction::PixelsPerMetre(const ExtractionCamera& camera, float distance)
    {
        if (camera.viewportHeight <= 0.0f) return 0.0f;
        const bool perspective = camera.projection._44 == 0.0f;
        const float half = 0.5f * camera.viewportHeight * std::fabs(camera.projection._22);
        return perspective ? half / std::max(distance, 0.01f) : half;
    }

    uint32_t SceneExtraction::SelectLod(const MeshResource& mesh, float worldScale, float distance, const ExtractionCamera& camera,
                                        const ExtractionConfig& config, int bias)
    {
        const int last = static_cast<int>(mesh.GetLodCount()) - 1;
        if (last <= 0) return 0;
        if (config.forcedLod >= 0) return static_cast<uint32_t>(std::min(config.forcedLod, last));

        int level = 0;
        const float pixels = PixelsPerMetre(camera, distance) * worldScale;      // what one unit of the mesh covers there
        if (config.meshLodPixels > 0.0f && pixels > 0.0f)
        {
            for (int l = 1; l <= last; ++l)
            {
                if (mesh.GetLodError(static_cast<uint32_t>(l)) * pixels > config.meshLodPixels) break;
                level = l;
            }
        }
        return static_cast<uint32_t>(std::clamp(level + config.lodBias + bias, 0, last));
    }

    void SceneExtraction::Extract(Scene& scene, const ExtractionCamera& camera, BatchQueue& out, RenderStatistics& stats) const
    {
        out.Clear();                               // keeps capacity: no per-frame allocation after warm-up
        m_PatchDraws.clear();
        m_OpaqueScratch.clear();
        m_TransparentScratch.clear();
        entt::registry& reg = scene.Registry();
        const BoundingFrustum frustum = BuildFrustum(camera);

        for (auto [entity, transform, renderer] : reg.view<TransformComponent, MeshRendererComponent>().each())
        {
            if (!renderer.visible || !renderer.mesh || !renderer.mesh->IsValid() || IsHidden(entity))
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

            // ---- too small on screen to matter: not drawn (its shadow still is)
            if (!isSky && m_Config.minScreenSize > 0.0f && camera.viewportHeight > 0.0f
                && 2.0f * radius * PixelsPerMetre(camera, distance) < m_Config.minScreenSize * camera.viewportHeight)
            {
                ++stats.objectsTooSmall;
                ++stats.objectsCulled;
                continue;
            }

            // ---- level of detail, judged at the nearest point of the bounding sphere
            uint32_t lod = 0;
            if (!isSky && renderer.mesh->GetResource())
            {
                lod = SelectLod(*renderer.mesh->GetResource(), maxScale, LodDistance(m_Config, camera, center, radius), camera, m_Config, renderer.lodBias);
                if (lod > 0) ++stats.objectsCoarser;
            }

            // ---- highlighted (an editor's selection): its meshes once more, exactly as they are drawn (the same level, matrix and bones,
            // so the outline pass's depth test lands on the same depths). Never the sky: it is around everything. Never water either: a
            // sea fills the view to the horizon, and the tint over a see-through surface only greys it (its gizmo shows it is selected).
            HighlightStyle highlight = HighlightStyle::None;
            if (m_Highlights && !isSky && !reg.all_of<WaterComponent>(entity))
                if (const auto found = m_Highlights->find(static_cast<uint32_t>(entity)); found != m_Highlights->end())
                    highlight = found->second;

            const size_t submeshCount = renderer.mesh->GetDrawnSubmeshCount();
            for (size_t si = 0; si < submeshCount; ++si)
            {
                if (highlight != HighlightStyle::None)
                {
                    const std::shared_ptr<Material>& own =
                        (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si] : renderer.mesh->GetMaterial(si);
                    if (own)
                    {
                        DrawItem item;
                        item.mesh          = renderer.mesh;
                        item.material      = own;
                        item.submeshIndex  = static_cast<uint32_t>(si);
                        item.lod           = lod;
                        item.firstInstance = static_cast<uint32_t>(out.instances.size());
                        item.instanceCount = 1;
                        item.boneMatrices  = skin.bones;
                        item.highlight     = highlight;
                        out.instances.push_back(InstanceGPU{ world });
                        out.highlighted.push_back(std::move(item));
                    }
                }

                // one material per submesh: the renderer's own entry, else the mesh's
                // (a reference into the component or the mesh: no reference count is touched until a DrawItem is made)
                const std::shared_ptr<Material>& own =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!own) continue;
                // the debug view "colour by level of detail" swaps the material (the bucket stays the object's own)
                const std::shared_ptr<Material>& material = isSky ? own : LodColour(m_Config, lod, own);

                // The bucket comes from the MATERIAL's render state (an explicit queue, else blended -> Transparent, else
                // Opaque). SkyboxComponent still decides the PLACEMENT (it follows the camera, is never culled) and
                // forces the background bucket for meshes that have it.
                const RenderQueue queue = own->GetRenderQueue();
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
                    item.lod              = lod;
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
                             static_cast<uint32_t>(si), lod, renderer.receivesShadows };
                (queue == RenderQueue::Transparent ? m_TransparentScratch : m_OpaqueScratch).push_back(c);
            }
        }

        // ---- terrain: one candidate per chunk in view. A chunk is its own mesh, so none of them merge; culling them one by one is the point:
        // a terrain 2 km across is 256 chunks and the camera sees a handful.
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            if (!renderer.visible || renderer.mesh || IsHidden(entity)) continue;                  // a mesh set on purpose is drawn by the loop above
            // A terrain made of texture layers reads its painted weights from two images of its own: hand them to the material (a pointer
            // compare when nothing changed, so a stroke, an undo or a scene that was just loaded all arrive here the same way)
            if (!renderer.materials.empty() && renderer.materials[0] && renderer.materials[0]->GetShadingModel() == ShadingModel::Terrain)
                TerrainSplatGpu::Bind(terrain, *renderer.materials[0]);

            // the GPU terrain: one instanced draw of the patch, a quadtree node per instance, nearest first
            if (const TerrainGpuGround* g = m_Config.gpuTerrain ? GpuGround(terrain) : nullptr)
            {
                const std::shared_ptr<Material>* material = !renderer.materials.empty() && renderer.materials[0] ? &renderer.materials[0]
                                                          : (!terrain.chunks.empty() && terrain.chunks[0].mesh ? &terrain.chunks[0].mesh->GetMaterial(0) : nullptr);
                if (!material || !*material) continue;
                const RenderQueue queue = (*material)->GetRenderQueue();
                if (queue != RenderQueue::Transparent && queue != RenderQueue::Opaque) continue;
                ++stats.objectsSubmitted;

                const XMFLOAT3 eyeWorld = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera.position;
                const XMFLOAT3 eye = ToTerrainSpace(transform.world, eyeWorld);
                const TerrainQuadtree::Settings settings = PatchSettings(*g, m_Config);
                BoundingFrustum local;
                if (m_Config.frustumCulling)
                    frustum.Transform(local, XMMatrixInverse(nullptr, XMLoadFloat4x4(&transform.world)));
                g->tree.Select(eye, settings, m_Config.frustumCulling ? &local : nullptr, m_NodeScratch);
                if (m_NodeScratch.empty()) { ++stats.objectsCulled; continue; }
                const auto nearer = [&](const TerrainQuadtree::Node& n)
                {
                    const float dx = n.box.Center.x - eye.x, dy = n.box.Center.y - eye.y, dz = n.box.Center.z - eye.z;
                    return dx * dx + dy * dy + dz * dz;
                };
                std::sort(m_NodeScratch.begin(), m_NodeScratch.end(), [&](const auto& a, const auto& b) { return nearer(a) < nearer(b); });

                m_PatchDraws.push_back(MakePatchDraw(*g, terrain, settings, eye));
                DrawItem item;
                item.mesh = g->patch;
                item.material = *material;
                item.firstInstance = static_cast<uint32_t>(out.instances.size());
                item.instanceCount = static_cast<uint32_t>(m_NodeScratch.size());
                item.receivesShadows = renderer.receivesShadows;
                item.noDepthPrepass = g->holes != nullptr;          // the pre-pass has no pixel shader to cut the holes with
                item.terrainPatch = &m_PatchDraws.back();
                for (const TerrainQuadtree::Node& node : m_NodeScratch) out.instances.push_back(InstanceGPU{ NodeInstance(transform.world, node) });
                (queue == RenderQueue::Transparent ? out.transparent : out.opaque).push_back(std::move(item));
                stats.terrainPatches += static_cast<uint32_t>(m_NodeScratch.size());
                continue;
            }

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
                Candidate c{ &level, &material, nullptr, transform.world, std::sqrt(dx * dx + dy * dy + dz * dz), 0u, 0u, renderer.receivesShadows };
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
            item.lod              = c.lod;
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

        // highlighted: the weakest style first, so where two overlap the stronger one is written last and wins
        std::stable_sort(out.highlighted.begin(), out.highlighted.end(),
                         [](const DrawItem& a, const DrawItem& b) { return a.highlight < b.highlight; });

        // ---- foliage: thousands of rocks and plants that are not entities. The tiles in view and near enough, and for each type one
        // instanced draw per part of its model (a pine's trunk and its needles draw the same instances) and per level of detail: the tiles
        // go near to far, so the tiles of one level are one run of instances (a level never comes back further away).
        for (auto [entity, transform, renderer, terrain, foliage] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent, FoliageComponent>().each())
        {
            if (!renderer.visible || renderer.mesh || IsHidden(entity)) continue;
            const FoliageCache* placed = PlacedFoliage(terrain, foliage);
            if (!placed) continue;
            const XMMATRIX world = XMLoadFloat4x4(&transform.world);
            const float entityScale = std::max({ AxisLength(transform.world._11, transform.world._12, transform.world._13),
                                                 AxisLength(transform.world._21, transform.world._22, transform.world._23),
                                                 AxisLength(transform.world._31, transform.world._32, transform.world._33) });
            for (uint32_t type = 0; type < foliage.types.size(); ++type)
            {
                const FoliageRule& rule = foliage.types[type].rule;
                const FoliageModel* model = foliage.ModelOf(type);
                if (!model) continue;
                const std::vector<FoliagePart>& parts = model->parts;
                const float reach = model->radius * rule.maxScale;

                m_TileScratch.clear();
                for (const auto& [key, cell] : placed->cells)
                {
                    if (type >= cell.matrices.size()) continue;
                    const std::vector<XMFLOAT4X4>& matrices = cell.matrices[type];
                    if (matrices.empty()) continue;
                    stats.objectsSubmitted += static_cast<uint32_t>(matrices.size());
                    const DirectX::BoundingBox box = FoliageBox(key, cell, reach, transform.world);
                    const float distance = DistanceTo(box, camera.position);
                    if (distance > rule.viewDistance || (m_Config.frustumCulling && frustum.Contains(box) == DISJOINT))
                    {
                        stats.objectsCulled += static_cast<uint32_t>(matrices.size());
                        continue;
                    }
                    const float lodDistance = m_Config.lodFrozen ? DistanceTo(box, m_Config.lodFrozenAt) : distance;
                    m_TileScratch.push_back({ &matrices, lodDistance, 0 });
                }
                if (m_TileScratch.empty()) continue;
                std::sort(m_TileScratch.begin(), m_TileScratch.end(), [](const FoliageTile& a, const FoliageTile& b) { return a.distance < b.distance; });

                const uint32_t first = static_cast<uint32_t>(out.instances.size());
                for (FoliageTile& tile : m_TileScratch)
                {
                    tile.start = static_cast<uint32_t>(out.instances.size()) - first;
                    for (const XMFLOAT4X4& local : *tile.matrices)
                    {
                        InstanceGPU instance;
                        XMStoreFloat4x4(&instance.world, XMMatrixMultiply(XMLoadFloat4x4(&local), world));
                        out.instances.push_back(instance);
                    }
                }
                const uint32_t count = static_cast<uint32_t>(out.instances.size()) - first;
                const float nearest = m_TileScratch.front().distance;

                for (const FoliagePart& part : parts)
                {
                    const std::shared_ptr<Material>& material = foliage.MaterialOf(type, part);    // the type's own, else the model's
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

                    // the level of each tile (judged at the largest size the type grows to), then one draw per run of equal levels
                    m_TileLods.clear();
                    for (const FoliageTile& tile : m_TileScratch)
                        m_TileLods.push_back(part.mesh && part.mesh->GetResource()
                            ? SelectLod(*part.mesh->GetResource(), entityScale * rule.maxScale, tile.distance, camera, m_Config) : 0u);

                    for (size_t t = 0, n = m_TileScratch.size(); t < n;)
                    {
                        size_t u = t + 1;
                        while (u < n && m_TileLods[u] == m_TileLods[t]) ++u;
                        const uint32_t start = m_TileScratch[t].start;
                        const uint32_t end = u < n ? m_TileScratch[u].start : count;
                        if (m_TileLods[t] > 0) stats.objectsCoarser += end - start;

                        DrawItem item;
                        item.mesh             = part.mesh;
                        item.material         = LodColour(m_Config, m_TileLods[t], material);
                        item.submeshIndex     = part.submesh;
                        item.lod              = m_TileLods[t];
                        item.firstInstance    = from + start;
                        item.instanceCount    = end - start;
                        item.distanceToCamera = t == 0 ? nearest : m_TileScratch[t].distance;
                        item.receivesShadows  = renderer.receivesShadows;
                        item.noDepthPrepass   = !m_Config.foliageDepthPrepass;
                        (material->GetRenderQueue() == RenderQueue::Transparent ? out.transparent : out.opaque).push_back(std::move(item));
                        t = u;
                    }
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
            if (!renderer.visible || !renderer.castsShadows || !renderer.mesh || !renderer.mesh->IsValid() || IsHidden(entity))
                continue;
            if (reg.all_of<SkyboxComponent>(entity))
                continue;                                                    // the sky is not geometry in the world

            // a skinned mesh casts with the bones of the Animator above it, in that Animator's space (see FindSkin)
            const SkinBinding skin = FindSkin(scene, reg, entity);
            const XMFLOAT4X4& world = skin.space ? *skin.space : transform.world;

            DirectX::BoundingSphere sphere = WorldSphere(*renderer.mesh, world);
            // a shadow is drawn one level coarser than its object: it is seen blurred and from further (the light's view). Without a
            // camera, from level 0.
            uint32_t lod = 0;
            if (camera && renderer.mesh->GetResource())
            {
                const MeshResource& resource = *renderer.mesh->GetResource();
                const float scale = std::max({ AxisLength(world._11, world._12, world._13), AxisLength(world._21, world._22, world._23),
                                               AxisLength(world._31, world._32, world._33) });
                lod = std::min(SelectLod(resource, scale, LodDistance(m_Config, *camera, sphere.Center, sphere.Radius), *camera, m_Config, renderer.lodBias) + 1,
                               resource.GetLodCount() - 1);
            }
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
                c.caster.lod          = lod;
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
            if (!renderer.visible || !renderer.castsShadows || renderer.mesh || IsHidden(entity)) continue;

            // the GPU terrain: one caster per quadtree node, the same nodes and slides as it is drawn with from 'camera' (only not cut to
            // its frustum: ground behind the camera shadows what is in front). The planner merges a terrain's nodes into one draw per view.
            if (const TerrainGpuGround* g = m_Config.gpuTerrain && camera ? GpuGround(terrain) : nullptr)
            {
                const std::shared_ptr<Material>* material = !renderer.materials.empty() && renderer.materials[0] ? &renderer.materials[0]
                                                          : (!terrain.chunks.empty() && terrain.chunks[0].mesh ? &terrain.chunks[0].mesh->GetMaterial(0) : nullptr);
                if (!material || !*material || (*material)->GetRenderQueue() != RenderQueue::Opaque) continue;
                const XMFLOAT3 eyeWorld = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera->position;
                const XMFLOAT3 eye = ToTerrainSpace(transform.world, eyeWorld);
                const TerrainQuadtree::Settings settings = PatchSettings(*g, m_Config);
                g->tree.Select(eye, settings, nullptr, m_NodeScratch);
                m_PatchDraws.push_back(MakePatchDraw(*g, terrain, settings, eye));
                for (const TerrainQuadtree::Node& node : m_NodeScratch)
                {
                    CasterCandidate c;
                    c.caster.mesh         = g->patch.get();
                    c.caster.material     = material->get();
                    c.caster.submeshIndex = 0;
                    c.caster.world        = NodeInstance(transform.world, node);
                    c.caster.boneMatrices = nullptr;
                    c.caster.terrainPatch = &m_PatchDraws.back();
                    c.sphere              = WorldSphereOf(node.box, transform.world);
                    c.sphere.Radius      *= m_Config.boundsMargin;
                    c.cull                = static_cast<int>((*material)->GetCullMode());
                    c.cutout              = nullptr;                 // the patch casts solid (TerrainPatch.vs.hlsl, depth only)
                    c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                    m_CasterScratch.push_back(c);
                }
                continue;
            }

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

        // foliage: one GROUP caster per tile, type and part (ShadowCaster::instances): the planner culls the tile as a whole against each
        // shadow view and writes its matrices only for the views it reaches. (One caster per plant cost a sort and a test per view of
        // every plant: tens of milliseconds for a ground full of them.) Out to the distance the type is drawn at.
        for (auto [entity, transform, renderer, terrain, foliage] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent, FoliageComponent>().each())
        {
            if (!renderer.visible || !renderer.castsShadows || renderer.mesh || IsHidden(entity)) continue;
            const FoliageCache* placed = PlacedFoliage(terrain, foliage);
            if (!placed) continue;
            const float entityScale = std::max({ AxisLength(transform.world._11, transform.world._12, transform.world._13),
                                                 AxisLength(transform.world._21, transform.world._22, transform.world._23),
                                                 AxisLength(transform.world._31, transform.world._32, transform.world._33) });
            for (uint32_t type = 0; type < foliage.types.size(); ++type)
            {
                const FoliageRule& rule = foliage.types[type].rule;
                const FoliageModel* model = foliage.ModelOf(type);
                if (!model) continue;
                if (!rule.castsShadows) continue;
                const std::vector<FoliagePart>& parts = model->parts;
                const float radius = model->radius;
                for (const auto& [key, cell] : placed->cells)
                {
                    if (type >= cell.matrices.size() || cell.matrices[type].empty()) continue;
                    const DirectX::BoundingBox box = FoliageBox(key, cell, radius * rule.maxScale, transform.world);
                    if (camera && DistanceTo(box, camera->position) > rule.viewDistance) continue;
                    DirectX::BoundingSphere sphere;
                    DirectX::BoundingSphere::CreateFromBoundingBox(sphere, box);
                    // each part's level in this tile: one coarser than the tile is drawn with (see Extract)
                    m_TileLods.assign(parts.size(), 0u);
                    if (camera)
                    {
                        const float lodDistance = DistanceTo(box, LodEye(m_Config, *camera));
                        for (size_t p = 0; p < parts.size(); ++p)
                            if (parts[p].mesh && parts[p].mesh->GetResource())
                            {
                                const MeshResource& resource = *parts[p].mesh->GetResource();
                                m_TileLods[p] = std::min(SelectLod(resource, entityScale * rule.maxScale, lodDistance, *camera, m_Config) + 1, resource.GetLodCount() - 1);
                            }
                    }
                    for (size_t p = 0; p < parts.size(); ++p)
                    {
                        const FoliagePart& part = parts[p];
                        CasterCandidate c;
                        c.caster.mesh         = part.mesh.get();
                        c.caster.material     = foliage.MaterialOf(type, part).get();
                        c.caster.submeshIndex = part.submesh;
                        c.caster.lod          = m_TileLods[p];
                        c.caster.world        = transform.world;
                        c.caster.boneMatrices = nullptr;
                        c.caster.instances    = &cell.matrices[type];
                        c.caster.partLocal    = part.local;
                        c.caster.partMoved    = part.moved;
                        // around the instance's own position: the plant's foot, or for a moved part the part (then anywhere within twice the radius)
                        c.caster.instanceRadius = radius * rule.maxScale * entityScale * m_Config.boundsMargin * (part.moved ? 2.0f : 1.0f);
                        c.sphere              = sphere;
                        c.cull                = static_cast<int>(c.caster.material->GetCullMode());
                        c.cutout              = c.caster.CutoutMaterial();
                        c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                        m_CasterScratch.push_back(c);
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
            if (a.caster.lod != b.caster.lod)                   return a.caster.lod < b.caster.lod;
            if (a.cull != b.cull)                               return a.cull < b.cull;
            if (a.cutout != b.cutout)                           return PtrLess(a.cutout, b.cutout);   // solid first (null), then one run per cut-out picture
            if (a.caster.terrainPatch != b.caster.terrainPatch) return PtrLess(a.caster.terrainPatch, b.caster.terrainPatch);
            return a.order < b.order;
        });
        items.reserve(m_CasterScratch.size());
        bounds.reserve(m_CasterScratch.size());
        for (const CasterCandidate& c : m_CasterScratch) { items.push_back(c.caster); bounds.push_back(c.sphere); }
    }
}
