#include "dxpch.h"
#include "SceneExtractionParts.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainLayerArrays.h"
#include "scene/terrain/TerrainSplatGpu.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace DXEngine
{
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

    // ONE instanced draw of the patch per terrain, a quadtree node per instance (nearest first), raised by the height image
    // in TerrainPatch.vs.hlsl. A terrain whose ground is not on the GPU yet (no device: WorldSystems makes it) draws nothing.
    void SceneExtraction::AddTerrain(Scene& scene, const ExtractionCamera& camera, const ViewVolume& frustum, BatchQueue& out, RenderStatistics& stats) const
    {
        entt::registry& reg = scene.Registry();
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
    }
}
