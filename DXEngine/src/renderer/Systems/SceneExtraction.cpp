#include "dxpch.h"
#include "SceneExtraction.h"
#include "MotionHistory.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/LooseStones.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainGpu.h"
#include "scene/terrain/TerrainLayerArrays.h"
#include "scene/terrain/TerrainSplatGpu.h"
#include "scene/water/WaterBed.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include "scene/AnimationSystem.h"
#include "scene/Scene.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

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

        // How far the furthest corner of a box is.
        float FurthestFrom(const DirectX::BoundingBox& box, const XMFLOAT3& p)
        {
            return AxisLength(std::fabs(box.Center.x - p.x) + box.Extents.x, std::fabs(box.Center.y - p.y) + box.Extents.y, std::fabs(box.Center.z - p.z) + box.Extents.z);
        }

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
        const TerrainGpuGround* GpuGround(const TerrainComponent& terrain, const TerrainRuntime& now)
        {
            const TerrainGpuGround* g = now.gpu.get();
            return g && g->heights && g->patch && g->patch->IsValid() && !g->tree.Empty() && terrain.heightfield
                       && g->source == terrain.heightfield.get() ? g : nullptr;
        }

        // The quadtree settings for 'ground' (the finest range in patches -> metres) and the constants of its draw for a camera at 'eyeWorld'.
        // 'toLocal' takes world space into the terrain's own.
        // Does the terrain draw texture layers (the Terrain shading model)? Only then do they displace it.
        bool DrawsLayers(const TerrainComponent& terrain, const Material& material)
        {
            return !terrain.layers.empty() && material.GetShadingModel() == ShadingModel::Terrain;
        }

        // The detail is in patches of the quadtree's grid (finer than the samples when the layers displace: the levels that are finer
        // reach the first ranges, and the level of the samples reaches as far as it did without them).
        TerrainQuadtree::Settings PatchSettings(const TerrainGpuGround& g, const TerrainComponent& terrain, bool layered, const ExtractionConfig& config)
        {
            TerrainQuadtree::Settings s;
            s.firstRange = std::max(config.terrainDetail, 0.0f) * static_cast<float>(TerrainQuadtree::kPatchCells) * g.tree.Spacing();
            s.displacement = layered ? TerrainGpu::MaxDisplacement(terrain) : 0.0f;
            return g.tree.Sanitize(s);
        }

        TerrainPatchDraw MakePatchDraw(const TerrainGpuGround& g, const TerrainComponent& terrain, const TerrainRuntime& now, bool layered, const TerrainQuadtree::Settings& s,
                                       const XMFLOAT3& eye)
        {
            TerrainPatchDraw d;
            d.heights = g.heights.get();
            d.holes = g.holes.get();
            TerrainPatchConstants& c = d.constants;
            c.eye = eye;
            c.firstRange = s.firstRange;
            c.spacing = g.tree.Spacing();
            c.morphFraction = s.morphFraction;
            c.levels = static_cast<float>(g.tree.Levels());
            c.uvRepeat = terrain.settings.uvRepeat;
            c.perSample = static_cast<float>(1u << g.tree.Fine());

            if (!layered) return d;
            const TerrainLayerArraySet* arrays = now.layerArrays.get();
            if (arrays && !arrays->color) arrays = nullptr;
            const std::array<TerrainLayerArrays::SliceRange, 4> ranges = TerrainLayerArrays::Ranges(terrain);
            const auto bits = [&](uint32_t mask, const TerrainLayerArrays::SliceRange& r) { return static_cast<float>((mask >> r.first) & ((1u << r.count) - 1u)); };

            // the other biomes (TerrainBlend): what both stages need to draw and displace them, and the mix that says where
            const uint32_t sets = static_cast<uint32_t>(std::min<size_t>(terrain.blends.size(), TerrainBlend::kMaxSets));
            if (sets > 0 && now.mixTexture)
            {
                d.mix = now.mixTexture.get();
                c.blend = { static_cast<float>(sets), 1.0f, 0.0f, 0.0f };
                for (uint32_t b = 0; b < sets; ++b)
                {
                    const std::vector<TerrainLayer>& layers = terrain.blends[b].layers;
                    const TerrainLayerArrays::SliceRange& r = ranges[b + 1];
                    if (arrays && r.count > 0)
                        c.setInfo[b] = { bits(arrays->colorMask, r), bits(arrays->surfaceMask, r), bits(arrays->heightMask, r), static_cast<float>(r.first) };
                    (&c.setLayers.x)[b] = arrays ? static_cast<float>(r.count) : 0.0f;
                    for (uint32_t i = 0; i < TerrainLayers::kMaxLayers; ++i)
                    {
                        const TerrainLayer l = i < layers.size() ? layers[i] : TerrainLayers::MakeDefault(i);
                        (&c.setTile[2 * b + i / 4].x)[i % 4] = std::max(l.tile, TerrainLayers::kMinTile);
                        const float displace = l.heightMap ? std::clamp(l.displacement, 0.0f, TerrainLayers::kMaxDisplacement) : 0.0f;
                        (&c.setDisplace[2 * b + i / 4].x)[i % 4] = displace;
                        if (displace > 0.0f) c.blend.z = 1.0f;
                        c.setColor[8 * b + i] = { l.color.x, l.color.y, l.color.z, l.roughness };
                    }
                }
            }

            // the layers' displacement: their amounts and sizes, the paint and the layer array the vertex shader reads them from
            if (s.displacement <= 0.0f) return d;
            for (size_t i = 0; i < terrain.layers.size() && i < TerrainLayers::kMaxLayers; ++i)
            {
                const TerrainLayer& l = terrain.layers[i];
                (i < 4 ? (&c.displaceA.x)[i] : (&c.displaceB.x)[i - 4]) = l.heightMap ? l.displacement : 0.0f;
                (i < 4 ? (&c.tileA.x)[i] : (&c.tileB.x)[i - 4]) = l.tile;
            }
            c.heightBlend = terrain.heightBlend;
            if (arrays)
            {
                d.layers = arrays->color.get();
                c.heightMask = bits(arrays->heightMask, ranges[0]);
                c.layerSlices = static_cast<float>(ranges[0].count);          // the own layers' (the other biomes' are in setInfo)
                c.layerTexels = static_cast<float>(arrays->size);
            }
            d.splat0 = now.splatTextures[0].get();
            d.splat1 = d.splat0 ? now.splatTextures[1].get() : nullptr;
            c.splats = d.splat1 ? 2.0f : (d.splat0 ? 1.0f : 0.0f);
            return d;
        }

        // The rock of the terrain's cliffs, when there is any to draw.
        const CliffSkin* CliffsOf(const entt::registry& reg, entt::entity entity, TerrainPatchDraw& draw)
        {
            const CliffSkin* skin = RuntimeOf<CliffsComponent>(reg, entity).skin.get();
            if (!skin) return nullptr;
            const CliffSettings& s = skin->From().Inputs().settings;
            draw.constants.cliffRock = static_cast<float>(s.rockLayer);
            draw.constants.cliffLedge = static_cast<float>(s.ledgeLayer);
            return skin;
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
            const AnimatorRuntime& animator = RuntimeOf<AnimatorComponent>(std::as_const(reg), owner);
            const TransformComponent* ownerTransform = reg.try_get<TransformComponent>(owner);
            if (animator.boneMatrices.empty() || !ownerTransform) return skin;

            skin.bones = &animator.boneMatrices;
            skin.space = &ownerTransform->world;
            return skin;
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

    ViewVolume SceneExtraction::BuildFrustum(const ExtractionCamera& camera)
    {
        return ViewVolume::Of(camera.projection).Moved(XMMatrixInverse(nullptr, XMLoadFloat4x4(&camera.view)));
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

    uint32_t SceneExtraction::CoarsestLod(const Mesh& mesh, uint32_t from, float allowed)
    {
        const auto& resource = mesh.GetResource();
        if (!resource) return from;
        while (from + 1 < resource->GetLodCount() && resource->GetLodError(from + 1) <= allowed) ++from;
        return from;
    }

    void SceneExtraction::Extract(Scene& scene, const ExtractionCamera& camera, BatchQueue& out, RenderStatistics& stats) const
    {
        out.Clear();                               // keeps capacity: no per-frame allocation after warm-up
        m_PatchDraws.clear();
        m_WaveDraws.clear();
        m_ColouredImpostors.clear();
        m_OpaqueScratch.clear();
        m_TransparentScratch.clear();
        m_ScatteredSeeThrough.clear();
        entt::registry& reg = scene.Registry();
        const ViewVolume frustum = BuildFrustum(camera);

        // ---- who may be in view: the rest of the scene is not looked at. (It is counted as if it had been: 'submitted' is what the view would show of it
        // without culling)
        const SceneIndex& index = SceneIndex::UpToDate(scene);
        if (m_Config.frustumCulling) index.Find(frustum.Sides(), m_Config.boundsMargin, m_FoundScratch);
        else index.All(m_FoundScratch);
        index.List(m_FoundScratch, m_EntityScratch);
        uint32_t shown = index.Shown(), looked = 0;
        if (m_Hidden)
            for (const uint32_t id : *m_Hidden)
            {
                const entt::entity entity = static_cast<entt::entity>(id);
                if (!reg.valid(entity) || !reg.all_of<TransformComponent, MeshRendererComponent>(entity)) continue;
                const MeshRendererComponent& renderer = reg.get<MeshRendererComponent>(entity);
                if (renderer.visible && renderer.mesh && renderer.mesh->IsValid()) --shown;
            }

        for (const entt::entity entity : m_EntityScratch)
        {
            const auto [transform, renderer] = reg.get<TransformComponent, MeshRendererComponent>(entity);
            if (!renderer.visible || !renderer.mesh || !renderer.mesh->IsValid() || IsHidden(entity))
                continue;

            ++looked;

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

            MotionHistory::Previous previous;
            const bool moved = m_Motion && !isSky && m_Motion->Note(static_cast<uint32_t>(entity), world, skin.bones, previous);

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
                        if (!skin.bones)                                     // (bones may move it out of its box)
                        {
                            const auto& box = renderer.mesh->GetBoundingBox();
                            DirectX::BoundingBox::CreateFromPoints(item.bounds, XMLoadFloat3(&box.min), XMLoadFloat3(&box.max));
                            item.bounds.Transform(item.bounds, XMLoadFloat4x4(&world));
                        }
                        out.instances.push_back(InstanceGPU{ world });
                        out.highlighted.push_back(std::move(item));
                    }
                }

                // one material per submesh: the renderer's own entry, else the mesh's
                // (a reference into the component or the mesh: no reference count is touched until a DrawItem is made)
                const std::shared_ptr<Material>& own =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!own || own->IsGone()) continue;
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

                if (moved && queue == RenderQueue::Opaque)
                {
                    DrawItem item;
                    item.mesh          = renderer.mesh;
                    item.material      = own;
                    item.submeshIndex  = static_cast<uint32_t>(si);
                    item.lod           = lod;
                    item.firstInstance = static_cast<uint32_t>(out.instances.size());
                    item.boneMatrices  = skin.bones;
                    item.previousBones = previous.bones;
                    out.instances.push_back(InstanceGPU{ world });
                    out.instances.push_back(InstanceGPU{ previous.world });
                    out.moved.push_back(std::move(item));
                }

                // Candidates point at the shared_ptrs inside the components (stable until the scene changes), so the
                // reference counts are touched once per DRAW further down, not once per object here.
                Candidate c{ &renderer.mesh, &material, skin.bones, world, distance,
                             static_cast<uint32_t>(si), lod, renderer.receivesShadows };
                if (queue != RenderQueue::Transparent) { m_OpaqueScratch.push_back(c); continue; }
                SeeThroughCandidate through;
                static_cast<Candidate&>(through) = c;
                const auto& box = renderer.mesh->GetBoundingBox();
                DirectX::BoundingBox::CreateFromPoints(through.place.box, XMLoadFloat3(&box.min), XMLoadFloat3(&box.max));
                through.place.box.Transform(through.place.box, XMLoadFloat4x4(&world));
                through.place.glass = material->IsGlass();
                through.place.water = material->GetShadingModel() == ShadingModel::Water;
                through.place.fall = material->GetShadingModel() == ShadingModel::Waterfall;
                if (through.place.water)
                    through.ripples = RuntimeOf<WaterRipplesComponent>(std::as_const(reg), entity).draw.get();
                if (through.place.water)
                    if (const WaterWavesRuntime& waves = RuntimeOf<WaterWavesComponent>(std::as_const(reg), entity); waves.draw && waves.draw->image && waves.bed)
                    {
                        through.waves = &reg.get<WaterWavesComponent>(entity);
                        through.wavesNow = &waves;
                        // (the eye in a trough, or under a crest, is on the side of the water it is on there)
                        const WaterBed& bed = *waves.bed;
                        through.place.box.Center.y += waves.waves.HeightAt(waves.now, camera.position.x, camera.position.z,
                                                                                    [&](float x, float z) { return bed.DepthAt(x, z); });
                    }
                m_TransparentScratch.push_back(through);
            }
        }

        stats.objectsSubmitted += shown;
        stats.objectsCulled += shown - looked;

        // ---- terrain: ONE instanced draw of the patch per terrain, a quadtree node per instance (nearest first), raised by the height image
        // in TerrainPatch.vs.hlsl. A terrain whose ground is not on the GPU yet (no device: WorldSystems makes it) draws nothing.
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            const TerrainRuntime& now = RuntimeOf<TerrainComponent>(std::as_const(reg), entity);
            if (!renderer.visible || renderer.mesh || IsHidden(entity)) continue;                  // a mesh set on purpose is drawn by the loop above
            // A terrain made of texture layers reads its painted weights from two images of its own: hand them to the material (a pointer
            // compare when nothing changed, so a stroke, an undo or a scene that was just loaded all arrive here the same way)
            if (!renderer.materials.empty() && renderer.materials[0] && renderer.materials[0]->GetShadingModel() == ShadingModel::Terrain)
                TerrainSplatGpu::Bind(now, *renderer.materials[0]);

            if (const TerrainGpuGround* g = GpuGround(terrain, now))
            {
                const std::shared_ptr<Material>* material = !renderer.materials.empty() && renderer.materials[0] ? &renderer.materials[0] : nullptr;
                if (!material) continue;
                const RenderQueue queue = (*material)->GetRenderQueue();
                if (queue != RenderQueue::Transparent && queue != RenderQueue::Opaque) continue;
                ++stats.objectsSubmitted;

                const XMFLOAT3 eyeWorld = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera.position;
                const XMFLOAT3 eye = ToTerrainSpace(transform.world, eyeWorld);
                const bool layered = DrawsLayers(terrain, **material);
                const TerrainQuadtree::Settings settings = PatchSettings(*g, terrain, layered, m_Config);
                ViewVolume local;
                if (m_Config.frustumCulling) local = frustum.Moved(XMMatrixInverse(nullptr, XMLoadFloat4x4(&transform.world)));
                g->tree.Select(eye, settings, m_Config.frustumCulling ? &local : nullptr, m_NodeScratch);
                m_PatchDraws.push_back(MakePatchDraw(*g, terrain, now, layered, settings, eye));

                // the rock on its steep ground: ordinary meshes, a draw a piece
                if (const CliffSkin* cliffs = CliffsOf(reg, entity, m_PatchDraws.back()))
                {
                    const float scale = std::max({ AxisLength(transform.world._11, transform.world._12, transform.world._13), AxisLength(transform.world._21, transform.world._22, transform.world._23),
                                                   AxisLength(transform.world._31, transform.world._32, transform.world._33) });
                    for (const std::shared_ptr<CliffTile>& tile : cliffs->Tiles())
                    {
                        if (!tile->mesh || !tile->mesh->IsValid()) continue;
                        ++stats.objectsSubmitted;
                        DirectX::BoundingBox box;
                        tile->box.Transform(box, XMLoadFloat4x4(&transform.world));
                        if (m_Config.frustumCulling && frustum.Contains(box) == DISJOINT) { ++stats.objectsCulled; continue; }
                        DrawItem rock;
                        rock.mesh = tile->mesh;
                        rock.lod = SelectLod(*tile->resource, scale, DistanceTo(box, LodEye(m_Config, camera)), camera, m_Config);
                        rock.material = LodColour(m_Config, rock.lod, *material);
                        rock.firstInstance = static_cast<uint32_t>(out.instances.size());
                        rock.distanceToCamera = DistanceTo(box, camera.position);
                        rock.receivesShadows = renderer.receivesShadows;
                        rock.terrainPatch = &m_PatchDraws.back();
                        if (rock.lod > 0) ++stats.objectsCoarser;
                        out.instances.push_back(InstanceGPU{ transform.world });
                        (queue == RenderQueue::Transparent ? out.transparent : out.opaque).push_back(std::move(rock));
                    }
                }
                if (m_NodeScratch.empty()) { ++stats.objectsCulled; continue; }
                const auto nearer = [&](const TerrainQuadtree::Node& n)
                {
                    const float dx = n.box.Center.x - eye.x, dy = n.box.Center.y - eye.y, dz = n.box.Center.z - eye.z;
                    return dx * dx + dy * dy + dz * dz;
                };
                std::sort(m_NodeScratch.begin(), m_NodeScratch.end(), [&](const auto& a, const auto& b) { return nearer(a) < nearer(b); });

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
            }
        }

        std::sort(m_OpaqueScratch.begin(), m_OpaqueScratch.end(), OpaqueLess<Candidate>);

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
            item.ripples          = c.ripples;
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

        // ---- scatters: thousands of rocks and plants that are not entities. The tiles in view and near enough, and for each model
        // one instanced draw per part of it (a pine's trunk and its needles draw the same instances) and per level of detail: the tiles
        // go near to far, so the tiles of one level are one run of instances (a level never comes back further away).
        m_MarkedScratch.clear();
        if (m_HighlightedThings)
            for (const HighlightedThing& h : *m_HighlightedThings)
                if (const entt::entity e = static_cast<entt::entity>(h.scatter); reg.valid(e))
                    if (const ScatterComponent* scatter = reg.try_get<ScatterComponent>(e))
                        if (const ScatterEditing::Drawn d = ScatterEditing::DrawnAs(*scatter, RuntimeOf<ScatterComponent>(std::as_const(reg), e), h.thing); d.tile)
                            m_MarkedScratch.push_back({ &d.tile->matrices[d.variant], d.index, h.style });
        ForEachScattered(scene, [&](const Scattered& s)
        {
            const XMMATRIX world = XMLoadFloat4x4(&s.world);
            m_TileScratch.clear();
            for (const ScatteredTile& t : m_ScatteredScratch)
            {
                stats.objectsSubmitted += static_cast<uint32_t>(t.matrices->size());
                const float distance = DistanceTo(t.box, camera.position);
                if (distance > s.viewDistance || (m_Config.frustumCulling && frustum.Contains(t.box) == DISJOINT))
                {
                    stats.objectsCulled += static_cast<uint32_t>(t.matrices->size());
                    continue;
                }
                const float lodDistance = m_Config.lodFrozen ? DistanceTo(t.box, m_Config.lodFrozenAt) : distance;
                m_TileScratch.push_back({ t.matrices, lodDistance, 0, &t.box });
            }
            if (m_TileScratch.empty()) return;
            std::sort(m_TileScratch.begin(), m_TileScratch.end(), [](const FoliageTile& a, const FoliageTile& b) { return a.distance < b.distance; });

            // Far enough away one is drawn as a picture of itself. That is decided for each by itself: a tile is 32 m, and all of it changing at
            // once would be seen. On the way from one to the other it is drawn as both, each with some of the pixels.
            const Handover handover = HandoverOf(s, camera);
            m_FarScratch.clear();
            m_BetweenScratch.clear();
            float nearestFar = std::numeric_limits<float>::max();

            const uint32_t first = static_cast<uint32_t>(out.instances.size());
            for (FoliageTile& tile : m_TileScratch)
            {
                tile.start = static_cast<uint32_t>(out.instances.size()) - first;
                const bool allMeshes = !handover.impostor || FurthestFrom(*tile.box, handover.eye) <= handover.from;
                if (!allMeshes) nearestFar = std::min(nearestFar, std::max(tile.distance, handover.from));
                for (const XMFLOAT4X4& local : *tile.matrices)
                {
                    InstanceGPU instance;
                    XMStoreFloat4x4(&instance.world, XMMatrixMultiply(XMLoadFloat4x4(&local), world));
                    if (!allMeshes)
                    {
                        const XMFLOAT4X4& w = instance.world;
                        const float distance = AxisLength(w._41 - handover.eye.x, w._42 - handover.eye.y, w._43 - handover.eye.z);
                        if (distance > handover.from)
                        {
                            instance.world._14 = std::min((distance - handover.from) / (handover.to - handover.from), 1.0f);
                            m_FarScratch.push_back(instance);
                            if (instance.world._14 < 1.0f) m_BetweenScratch.push_back(instance);
                            continue;
                        }
                    }
                    out.instances.push_back(instance);
                }
            }
            const uint32_t count = static_cast<uint32_t>(out.instances.size()) - first;
            const float nearest = m_TileScratch.front().distance;

            for (const FoliagePart& part : s.model->parts)
            {
                const std::shared_ptr<Material>& material = s.MaterialOf(part);    // the type's own, else the model's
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
                    m_TileLods.push_back(part.mesh && part.mesh->GetResource() ? SelectLod(*part.mesh->GetResource(), s.largest, tile.distance, camera, m_Config) : 0u);

                for (size_t t = 0, n = m_TileScratch.size(); t < n;)
                {
                    size_t u = t + 1;
                    while (u < n && m_TileLods[u] == m_TileLods[t]) ++u;
                    const uint32_t start = m_TileScratch[t].start;
                    const uint32_t end = u < n ? m_TileScratch[u].start : count;
                    if (start == end) { t = u; continue; }       // (all of them are pictures)
                    if (m_TileLods[t] > 0) stats.objectsCoarser += end - start;

                    DrawItem item;
                    item.mesh             = part.mesh;
                    item.material         = LodColour(m_Config, m_TileLods[t], material);
                    item.submeshIndex     = part.submesh;
                    item.lod              = m_TileLods[t];
                    item.firstInstance    = from + start;
                    item.instanceCount    = end - start;
                    item.distanceToCamera = t == 0 ? nearest : m_TileScratch[t].distance;
                    item.receivesShadows  = s.receivesShadows;
                    item.noDepthPrepass   = !m_Config.foliageDepthPrepass;
                    if (material->GetRenderQueue() != RenderQueue::Transparent) out.opaque.push_back(std::move(item));
                    else
                        for (size_t k = t; k < u; ++k)       // tile by tile, sorted with the other see-through things below
                        {
                            DrawItem piece = item;
                            piece.firstInstance    = from + m_TileScratch[k].start;
                            piece.instanceCount    = (k + 1 < n ? m_TileScratch[k + 1].start : count) - m_TileScratch[k].start;
                            piece.distanceToCamera = m_TileScratch[k].distance;
                            SeeThroughCandidate through{};
                            through.place.box   = *m_TileScratch[k].box;
                            through.place.glass = material->IsGlass();
                            through.scattered   = static_cast<int>(m_ScatteredSeeThrough.size());
                            m_TransparentScratch.push_back(through);
                            m_ScatteredSeeThrough.push_back(std::move(piece));
                        }
                    t = u;
                }

                // a highlighted one once more by itself: the same level and the same matrix
                for (const MarkedInstance& m : m_MarkedScratch)
                    for (size_t k = 0; k < m_TileScratch.size(); ++k)
                        if (m.matrices == m_TileScratch[k].matrices)
                        {
                            DrawItem marked;
                            marked.mesh          = part.mesh;
                            marked.material      = material;
                            marked.submeshIndex  = part.submesh;
                            marked.lod           = m_TileLods[k];
                            marked.firstInstance = static_cast<uint32_t>(out.instances.size());
                            marked.instanceCount = 1;
                            marked.highlight     = m.style;
                            out.highlighted.push_back(std::move(marked));
                            InstanceGPU instance;
                            XMMATRIX place = XMMatrixMultiply(XMLoadFloat4x4(&(*m.matrices)[m.index]), world);
                            if (part.moved) place = XMMatrixMultiply(XMLoadFloat4x4(&part.local), place);
                            XMStoreFloat4x4(&instance.world, place);
                            out.instances.push_back(instance);
                        }

                // the ones between mesh and picture
                if (!m_BetweenScratch.empty())
                {
                    DrawItem item;
                    item.lod              = part.mesh && part.mesh->GetResource() ? SelectLod(*part.mesh->GetResource(), s.largest, handover.from, camera, m_Config) : 0u;
                    item.mesh             = part.mesh;
                    item.material         = LodColour(m_Config, item.lod, material);
                    item.submeshIndex     = part.submesh;
                    item.firstInstance    = static_cast<uint32_t>(out.instances.size());
                    item.instanceCount    = static_cast<uint32_t>(m_BetweenScratch.size());
                    item.distanceToCamera = handover.from;
                    item.receivesShadows  = s.receivesShadows;
                    item.noDepthPrepass   = true;                   // (it has holes)
                    item.givesWay         = true;
                    if (item.lod > 0) stats.objectsCoarser += item.instanceCount;
                    for (InstanceGPU instance : m_BetweenScratch)
                    {
                        if (part.moved)
                        {
                            const float gone = std::exchange(instance.world._14, 0.0f);
                            XMStoreFloat4x4(&instance.world, XMMatrixMultiply(XMLoadFloat4x4(&part.local), XMLoadFloat4x4(&instance.world)));
                            instance.world._14 = gone;
                        }
                        out.instances.push_back(instance);
                    }
                    out.opaque.push_back(std::move(item));
                }
            }

            if (!m_FarScratch.empty())
            {
                DrawItem item;
                item.mesh             = handover.impostor->card;
                item.material         = handover.impostor->material;
                item.impostor         = &handover.impostor->draw;
                if (!m_Config.lodColours.empty())
                {
                    m_ColouredImpostors.push_back(handover.impostor->draw);
                    m_ColouredImpostors.back().constants.tint = { 0.1f, 0.5f, 1.0f, 1.0f };
                    item.impostor = &m_ColouredImpostors.back();
                }
                item.firstInstance    = static_cast<uint32_t>(out.instances.size());
                item.instanceCount    = static_cast<uint32_t>(m_FarScratch.size());
                item.distanceToCamera = nearestFar;
                item.receivesShadows  = s.receivesShadows;
                item.noDepthPrepass   = true;
                stats.impostorsDrawn += item.instanceCount;
                out.instances.insert(out.instances.end(), m_FarScratch.begin(), m_FarScratch.end());
                out.opaque.push_back(std::move(item));
            }
        });

        // transparent: far-to-near, one object (or one tile of a scatter) per draw: a merged draw could not stay sorted against its neighbours
        m_PlaceScratch.clear();
        for (SeeThroughCandidate& c : m_TransparentScratch) m_PlaceScratch.push_back(&c.place);
        SeeThrough::Rank(m_PlaceScratch, camera.position);
        std::stable_sort(m_TransparentScratch.begin(), m_TransparentScratch.end(),
                         [](const SeeThroughCandidate& a, const SeeThroughCandidate& b) { return SeeThrough::Before(a.place, b.place); });
        for (const SeeThroughCandidate& c : m_TransparentScratch)
        {
            if (c.scattered >= 0) out.transparent.push_back(std::move(m_ScatteredSeeThrough[c.scattered]));
            else if (c.waves)
            {
                // the nodes of its grid in view, as a terrain's
                const WaterWavesRuntime& rt = *c.wavesNow;
                const XMFLOAT3 eye = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera.position;
                rt.draw->grid.Select(*rt.bed, eye, rt.waves.Highest(), rt.waves.Furthest(), m_Config.frustumCulling ? &frustum : nullptr, m_WaveNodeScratch);
                if (m_WaveNodeScratch.empty()) continue;
                m_WaveDraws.push_back(WavesGpu::DrawFor(*c.waves, rt, eye));
                DrawItem item = makeItem(c, static_cast<uint32_t>(m_WaveNodeScratch.size()));
                item.mesh = rt.draw->PatchFor(camera.view._13, camera.view._33);
                item.submeshIndex = 0;
                item.lod = 0;
                item.waves = &m_WaveDraws.back();
                for (const WaveGrid::Node& n : m_WaveNodeScratch)
                {
                    InstanceGPU node{};
                    node.world._11 = static_cast<float>(n.column);
                    node.world._12 = static_cast<float>(n.row);
                    node.world._13 = static_cast<float>(n.level);
                    out.instances.push_back(node);
                }
                out.transparent.push_back(std::move(item));
            }
            else
            {
                out.transparent.push_back(makeItem(c, 1));
                out.instances.push_back(InstanceGPU{ c.world });
            }
            out.transparent.back().bounds = c.place.box;
            if (c.waves) out.transparent.back().bounds.Extents.y += 2.0f * c.wavesNow->waves.Highest();
        }

        // highlighted: the weakest style first, so where two overlap the stronger one is written last and wins
        std::stable_sort(out.highlighted.begin(), out.highlighted.end(),
                         [](const DrawItem& a, const DrawItem& b) { return a.highlight < b.highlight; });
    }

    SceneExtraction::Handover SceneExtraction::HandoverOf(const Scattered& s, const ExtractionCamera& camera) const
    {
        Handover h;
        const bool perspective = camera.projection._44 == 0.0f;
        if (!m_Impostors || !m_Config.impostors || !s.impostor || m_Config.forcedLod >= 0 || !perspective || m_TileScratch.empty()) return h;
        h.eye = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera.position;

        m_ImpostorParts.clear();
        for (const FoliagePart& part : s.model->parts) m_ImpostorParts.push_back({ part.mesh, s.MaterialOf(part), part.submesh, part.local });
        const Impostor* impostor = m_Impostors->Find(m_ImpostorParts);
        if (!impostor) return h;

        h.to = s.impostorFrom > 0.0f ? s.impostorFrom
             : 2.0f * impostor->shape.Largest() * s.largest * PixelsPerMetre(camera, 1.0f) / (ImpostorMath::kFramePixels * std::max(m_Config.impostorPixels, 0.01f));
        h.from = 0.9f * h.to;
        if (!(h.to > 0.0f)) return h;

        size_t beyond = 0;                                       // (whole tiles: a guess is enough)
        for (const FoliageTile& tile : m_TileScratch)
            if (FurthestFrom(*tile.box, h.eye) > h.to) beyond += tile.matrices->size();
        if (beyond == 0) return h;
        if (s.impostorFrom <= 0.0f)
        {
            size_t triangles = 0;                                // of one, as a mesh, where it would become a picture
            for (const FoliagePart& part : s.model->parts)
                triangles += part.mesh->GetResource()->GetLodTriangleCount(SelectLod(*part.mesh->GetResource(), s.largest, h.to, camera, m_Config));
            if (triangles < m_Config.impostorTriangles || (!impostor->ready && triangles * beyond < m_Config.impostorWorth)) return h;
        }
        if (impostor->ready) h.impostor = impostor;
        else m_Impostors->Want(*impostor);
        return h;
    }

    const std::shared_ptr<Material>& SceneExtraction::Scattered::MaterialOf(const FoliagePart& part) const
    {
        if (!own || part.slot >= own->size() || !(*own)[part.slot]) return part.material;
        const std::shared_ptr<Material>& chosen = (*own)[part.slot];
        return shape && !chosen->GetStandsFor().empty() ? part.material : chosen;        // (a stand-in for a material that is missing too)
    }

    // Every model scattered in the scene: a variant of a Scatter's item on one surface.
    // Its tiles are in m_ScatteredScratch while 'use' runs.
    template<typename Use>
    void SceneExtraction::ForEachScattered(Scene& scene, Use&& use) const
    {
        entt::registry& reg = scene.Registry();
        EachScatter(reg, [&](entt::entity entity, const ScatterComponent& scatter, const ScatterRuntime& now)
        {
            if (IsHidden(entity)) return;
            for (const ScatterRuntime::Draw& draw : now.draws)
            {
                if (draw.item >= scatter.items.size() || (m_Hidden && m_Hidden->count(draw.surface) != 0)) continue;      // (what stands on a hidden thing is hidden)
                const ScatterItem& item = scatter.items[draw.item];
                Scattered s;
                s.world = draw.world;
                s.viewDistance = item.viewDistance;
                s.castsShadows = item.castsShadows;
                s.impostor = item.impostor;
                s.impostorFrom = item.impostorFrom;
                for (const ScatterPatch::Tiles* list : draw.patch->All())
                for (size_t variant = 0; variant < item.variants.size(); ++variant)
                {
                    const ScatterPatch::Tiles& tiles = *list;
                    s.own = &item.variants[variant].materials;
                    s.shape = !item.variants[variant].loaded;
                    s.largest = 0.0f;
                    for (const std::shared_ptr<const ScatterTile>& tile : tiles) if (tile) s.largest = std::max(s.largest, tile->largest);
                    s.model = tiles.empty() ? nullptr : item.ModelOf(variant, now.shapes.get());
                    if (!s.model) continue;
                    m_ScatteredScratch.clear();
                    for (const std::shared_ptr<const ScatterTile>& tile : tiles)
                    {
                        if (!tile || variant >= tile->matrices.size() || tile->matrices[variant].empty()) continue;
                        const float reach = s.model->radius * tile->largest;
                        DirectX::BoundingBox box = tile->box;
                        box.Extents = { box.Extents.x + reach, box.Extents.y + reach, box.Extents.z + reach };
                        box.Transform(box, XMLoadFloat4x4(&draw.world));
                        m_ScatteredScratch.push_back({ &tile->matrices[variant], box });
                    }
                    if (!m_ScatteredScratch.empty()) use(s);
                }
            }
        });
    }

    void SceneExtraction::EachLook(Scene& scene, const std::function<void(const Look&)>& use) const
    {
        const entt::registry& reg = scene.Registry();
        for (const auto [entity, renderer] : reg.view<MeshRendererComponent>().each())
        {
            if (!renderer.mesh || !renderer.mesh->IsValid()) continue;
            for (size_t si = 0, n = renderer.mesh->GetDrawnSubmeshCount(); si < n; ++si)
            {
                const std::shared_ptr<Material>& material = si < renderer.materials.size() && renderer.materials[si] ? renderer.materials[si] : renderer.mesh->GetMaterial(si);
                if (!material || material->GetRenderQueue() == RenderQueue::Overlay) continue;
                Look look{ *renderer.mesh, *material };
                look.moves = !reg.all_of<SkyboxComponent>(entity);
                look.casts = look.moves && renderer.castsShadows && material->CastsShadow();
                look.holes = material->IsAlphaTest();
                if (material->GetShadingModel() == ShadingModel::Water)
                {
                    look.ripples = RuntimeOf<WaterRipplesComponent>(reg, entity).draw != nullptr;
                    if (const WaterWavesRuntime& waves = RuntimeOf<WaterWavesComponent>(reg, entity); waves.draw && waves.draw->image && waves.draw->patches[0])
                    {
                        Look moving{ *waves.draw->patches[0], *material };
                        moving.ripples = look.ripples;
                        moving.waves = true;
                        use(moving);
                        continue;
                    }
                }
                use(look);
            }
        }

        for (const auto [entity, renderer, terrain] : reg.view<MeshRendererComponent, TerrainComponent>().each())
        {
            const TerrainGpuGround* g = renderer.mesh ? nullptr : GpuGround(terrain, RuntimeOf<TerrainComponent>(reg, entity));
            if (!g || renderer.materials.empty() || !renderer.materials[0]) continue;
            const Material& material = *renderer.materials[0];
            Look ground{ *g->patch, material };
            ground.casts = renderer.castsShadows && material.GetRenderQueue() == RenderQueue::Opaque;
            ground.holes = g->holes != nullptr;
            use(ground);
            if (const CliffSkin* skin = RuntimeOf<CliffsComponent>(reg, entity).skin.get())
                for (const std::shared_ptr<CliffTile>& tile : skin->Tiles())
                    if (tile->mesh && tile->mesh->IsValid())
                    {
                        Look rock{ *tile->mesh, material };
                        rock.casts = ground.casts;
                        rock.holes = material.IsAlphaTest();
                        use(rock);
                        break;                                             // (they are all alike)
                    }
        }

        ForEachScattered(scene, [&](const Scattered& s)
        {
            m_ImpostorParts.clear();
            for (const FoliagePart& part : s.model->parts)
            {
                const std::shared_ptr<Material>& material = s.MaterialOf(part);
                if (!part.mesh || !material) continue;
                Look look{ *part.mesh, *material };
                look.casts = s.castsShadows && (!material->IsGlass() || material->CastsShadow());
                look.holes = material->IsAlphaTest();
                use(look);
                m_ImpostorParts.push_back({ part.mesh, material, part.submesh, part.local });
            }
            const Impostor* impostor = m_Impostors && m_Config.impostors && s.impostor ? m_Impostors->Find(m_ImpostorParts) : nullptr;
            if (!impostor || !impostor->card || !impostor->material) return;
            Look picture{ *impostor->card, *impostor->material };
            picture.impostor = true;
            use(picture);
            for (const ImpostorPart& part : m_ImpostorParts)
            {
                Look between{ *part.mesh, *part.material };
                between.givesWay = true;
                use(between);
                Look taken{ *part.mesh, *part.material };
                taken.bake = true;
                use(taken);
            }
        });
    }

    void SceneExtraction::ExtractShadowCasters(Scene& scene, std::vector<ShadowCaster>& items, std::vector<DirectX::BoundingSphere>& bounds,
                                               const ExtractionCamera* camera, const FoundInScene* among, std::vector<uint32_t>* places) const
    {
        items.clear();
        bounds.clear();
        m_CasterScratch.clear();
        entt::registry& reg = scene.Registry();

        const SceneIndex& index = SceneIndex::UpToDate(scene);
        if (!among) { index.All(m_FoundScratch); among = &m_FoundScratch; }
        index.List(*among, m_EntityScratch, &m_PlaceOfScratch);
        for (size_t found = 0; found < m_EntityScratch.size(); ++found)
        {
            const entt::entity entity = m_EntityScratch[found];
            const auto [transform, renderer] = reg.get<TransformComponent, MeshRendererComponent>(entity);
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
            float lodScale = 0.0f;
            if (camera && renderer.mesh->GetResource())
            {
                const MeshResource& resource = *renderer.mesh->GetResource();
                const float scale = std::max({ AxisLength(world._11, world._12, world._13), AxisLength(world._21, world._22, world._23),
                                               AxisLength(world._31, world._32, world._33) });
                lod = std::min(SelectLod(resource, scale, LodDistance(m_Config, *camera, sphere.Center, sphere.Radius), *camera, m_Config, renderer.lodBias) + 1,
                               resource.GetLodCount() - 1);
                if (m_Config.forcedLod < 0 && !skin.bones) lodScale = scale;         // (bones have a scale of their own: it keeps this level)
            }
            sphere.Radius *= m_Config.boundsMargin;

            const size_t submeshCount = renderer.mesh->GetDrawnSubmeshCount();
            for (size_t si = 0; si < submeshCount; ++si)
            {
                const std::shared_ptr<Material>& material =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!material || !material->CastsShadow())
                    continue;                                                // glass, the sky and UI do not cast (yet)

                CasterCandidate c;
                c.caster.mesh         = renderer.mesh.get();
                c.caster.material     = material.get();                      // only its cull mode matters to the shadow pass
                c.caster.submeshIndex = static_cast<uint32_t>(si);
                c.caster.lod          = lod;
                c.caster.lodScale     = lodScale;
                c.caster.world        = world;
                c.caster.boneMatrices = skin.bones;
                c.sphere              = sphere;
                c.cull                = static_cast<int>(material->GetCullMode());
                c.cutout              = c.caster.CutoutMaterial();
                c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                c.place               = m_PlaceOfScratch[found];
                m_CasterScratch.push_back(c);
            }
        }

        // terrain: one caster per quadtree node, the same nodes and slides as it is drawn with from 'camera' (only not cut to its frustum:
        // ground behind the camera shadows what is in front). The planner merges a terrain's nodes into one draw per view; each node's own
        // sphere is what the light's volume culls. A terrain with holes casts through a pixel shader that leaves them out.
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            const TerrainRuntime& now = RuntimeOf<TerrainComponent>(std::as_const(reg), entity);
            if (!renderer.visible || !renderer.castsShadows || renderer.mesh || IsHidden(entity)) continue;

            if (const TerrainGpuGround* g = camera ? GpuGround(terrain, now) : nullptr)
            {
                const std::shared_ptr<Material>* material = !renderer.materials.empty() && renderer.materials[0] ? &renderer.materials[0] : nullptr;
                if (!material || (*material)->GetRenderQueue() != RenderQueue::Opaque) continue;
                const XMFLOAT3 eyeWorld = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera->position;
                const XMFLOAT3 eye = ToTerrainSpace(transform.world, eyeWorld);
                const bool layered = DrawsLayers(terrain, **material);
                const TerrainQuadtree::Settings settings = PatchSettings(*g, terrain, layered, m_Config);
                g->tree.Select(eye, settings, nullptr, m_NodeScratch);
                m_PatchDraws.push_back(MakePatchDraw(*g, terrain, now, layered, settings, eye));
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
                    c.cutout              = c.caster.CutoutMaterial();     // its material when it has holes (ShadowCaster::CutoutMaterial)
                    c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                    m_CasterScratch.push_back(c);
                }
                if (const CliffSkin* skin = RuntimeOf<CliffsComponent>(std::as_const(reg), entity).skin.get())
                {
                    const float scale = std::max({ AxisLength(transform.world._11, transform.world._12, transform.world._13), AxisLength(transform.world._21, transform.world._22, transform.world._23),
                                                   AxisLength(transform.world._31, transform.world._32, transform.world._33) });
                    for (const std::shared_ptr<CliffTile>& tile : skin->Tiles())
                    {
                        if (!tile->mesh || !tile->mesh->IsValid()) continue;
                        CasterCandidate c;
                        c.sphere              = WorldSphereOf(tile->box, transform.world);
                        c.caster.mesh         = tile->mesh.get();
                        c.caster.material     = material->get();
                        c.caster.submeshIndex = 0;
                        c.caster.lod          = std::min(SelectLod(*tile->resource, scale, LodDistance(m_Config, *camera, c.sphere.Center, c.sphere.Radius), *camera, m_Config) + 1,
                                                         tile->resource->GetLodCount() - 1);
                        c.caster.lodScale     = m_Config.forcedLod < 0 ? scale : 0.0f;
                        c.caster.world        = transform.world;
                        c.sphere.Radius      *= m_Config.boundsMargin;
                        c.cull                = static_cast<int>((*material)->GetCullMode());
                        c.cutout              = c.caster.CutoutMaterial();
                        c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                        m_CasterScratch.push_back(c);
                    }
                }
            }
        }

        // scatters: one GROUP caster per tile, model and part (ShadowCaster::instances): the planner culls the tile as a whole against
        // each shadow view and writes its matrices only for the views it reaches. (One caster per plant cost a sort and a test per view of
        // every plant: tens of milliseconds for a ground full of them.) Out to the distance the type is drawn at.
        ForEachScattered(scene, [&](const Scattered& s)
        {
            if (!s.castsShadows) return;
            const std::vector<FoliagePart>& parts = s.model->parts;
            for (const ScatteredTile& t : m_ScatteredScratch)
            {
                if (camera && DistanceTo(t.box, camera->position) > s.viewDistance) continue;
                DirectX::BoundingSphere sphere;
                DirectX::BoundingSphere::CreateFromBoundingBox(sphere, t.box);
                // each part's level in this tile: one coarser than the tile is drawn with (see Extract)
                m_TileLods.assign(parts.size(), 0u);
                if (camera)
                {
                    const float lodDistance = DistanceTo(t.box, LodEye(m_Config, *camera));
                    for (size_t p = 0; p < parts.size(); ++p)
                        if (parts[p].mesh && parts[p].mesh->GetResource())
                        {
                            const MeshResource& resource = *parts[p].mesh->GetResource();
                            m_TileLods[p] = std::min(SelectLod(resource, s.largest, lodDistance, *camera, m_Config) + 1, resource.GetLodCount() - 1);
                        }
                }
                for (size_t p = 0; p < parts.size(); ++p)
                {
                    const FoliagePart& part = parts[p];
                    if (const auto& look = s.MaterialOf(part); look->IsGlass() && !look->CastsShadow()) continue;      // light goes through it
                    CasterCandidate c;
                    c.caster.mesh         = part.mesh.get();
                    c.caster.material     = s.MaterialOf(part).get();
                    c.caster.submeshIndex = part.submesh;
                    c.caster.lod          = m_TileLods[p];
                    c.caster.lodScale     = camera && m_Config.forcedLod < 0 ? s.largest : 0.0f;
                    if (part.moved)
                        c.caster.lodScale *= std::max({ AxisLength(part.local._11, part.local._12, part.local._13), AxisLength(part.local._21, part.local._22, part.local._23),
                                                        AxisLength(part.local._31, part.local._32, part.local._33) });
                    c.caster.world        = s.world;
                    c.caster.boneMatrices = nullptr;
                    c.caster.instances    = t.matrices;
                    c.caster.partLocal    = part.local;
                    c.caster.partMoved    = part.moved;
                    // around the instance's own position: the plant's foot, or for a moved part the part (then anywhere within twice the radius)
                    c.caster.instanceRadius = s.model->radius * s.largest * m_Config.boundsMargin * (part.moved ? 2.0f : 1.0f);
                    c.sphere              = sphere;
                    c.cull                = static_cast<int>(c.caster.material->GetCullMode());
                    c.cutout              = c.caster.CutoutMaterial();
                    c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                    m_CasterScratch.push_back(c);
                }
            }
        });

        // Sort by (mesh, submesh, cull mode, cut-out material, level): consecutive draws share vertex/index buffers AND pipeline, so the
        // planner can turn neighbours into instanced draws (the level last: a far cascade draws several levels as one). `order` keeps the
        // result deterministic.
        std::sort(m_CasterScratch.begin(), m_CasterScratch.end(), [](const CasterCandidate& a, const CasterCandidate& b)
        {
            if (a.caster.mesh != b.caster.mesh)                 return PtrLess(a.caster.mesh, b.caster.mesh);
            if (a.caster.submeshIndex != b.caster.submeshIndex) return a.caster.submeshIndex < b.caster.submeshIndex;
            if (a.cull != b.cull)                               return a.cull < b.cull;
            if (a.cutout != b.cutout)                           return PtrLess(a.cutout, b.cutout);   // solid first (null), then one run per cut-out picture
            if (a.caster.lod != b.caster.lod)                   return a.caster.lod < b.caster.lod;
            if (a.caster.terrainPatch != b.caster.terrainPatch) return PtrLess(a.caster.terrainPatch, b.caster.terrainPatch);
            return a.order < b.order;
        });
        items.reserve(m_CasterScratch.size());
        bounds.reserve(m_CasterScratch.size());
        for (const CasterCandidate& c : m_CasterScratch) { items.push_back(c.caster); bounds.push_back(c.sphere); }
        if (!places) return;
        places->clear();
        for (const CasterCandidate& c : m_CasterScratch) places->push_back(c.place);
    }
}
