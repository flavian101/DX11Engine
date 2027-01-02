#pragma once
// What the three files of SceneExtraction have in common: SceneExtraction.cpp (the meshes, what casts shadows), SceneExtractionTerrain.cpp (the ground and its
// cliffs), SceneExtractionScatters.cpp (the things of a Scatter). For those only.
#include "SceneExtraction.h"
#include "scene/Scene.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/rock/LooseStones.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/TerrainGpu.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace DXEngine
{
    using namespace DirectX;

    inline float AxisLength(float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); }

    // How far the furthest corner of a box is.
    inline float FurthestFrom(const DirectX::BoundingBox& box, const XMFLOAT3& p)
    {
        return AxisLength(std::fabs(box.Center.x - p.x) + box.Extents.x, std::fabs(box.Center.y - p.y) + box.Extents.y, std::fabs(box.Center.z - p.z) + box.Extents.z);
    }

    inline float DistanceTo(const DirectX::BoundingBox& box, const XMFLOAT3& p)
    {
        const float dx = std::max(std::fabs(p.x - box.Center.x) - box.Extents.x, 0.0f);
        const float dy = std::max(std::fabs(p.y - box.Center.y) - box.Extents.y, 0.0f);
        const float dz = std::max(std::fabs(p.z - box.Center.z) - box.Extents.z, 0.0f);
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    // Where levels of detail are judged from: the camera, or the place they were frozen at.
    inline const XMFLOAT3& LodEye(const ExtractionConfig& config, const ExtractionCamera& camera)
    {
        return config.lodFrozen ? config.lodFrozenAt : camera.position;
    }

    // The distance a level is chosen by: to the nearest point of the object's sphere (from inside it: 0, full detail).
    inline float LodDistance(const ExtractionConfig& config, const ExtractionCamera& camera, const XMFLOAT3& center, float radius)
    {
        const XMFLOAT3& eye = LodEye(config, camera);
        const float dx = center.x - eye.x, dy = center.y - eye.y, dz = center.z - eye.z;
        return std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - radius, 0.0f);
    }

    // The material an object at 'lod' is drawn with: its own, or its level's colour in the debug view.
    inline const std::shared_ptr<Material>& LodColour(const ExtractionConfig& config, uint32_t lod, const std::shared_ptr<Material>& own)
    {
        if (config.lodColours.empty()) return own;
        const std::shared_ptr<Material>& colour = config.lodColours[std::min<size_t>(lod, config.lodColours.size() - 1)];
        return colour ? colour : own;
    }

    // ---- the ground on the GPU (SceneExtractionTerrain.cpp, where each is explained)
    XMFLOAT4X4 NodeInstance(const XMFLOAT4X4& world, const TerrainQuadtree::Node& node);
    const TerrainGpuGround* GpuGround(const TerrainComponent& terrain, const TerrainRuntime& now);
    bool DrawsLayers(const TerrainComponent& terrain, const Material& material);
    TerrainQuadtree::Settings PatchSettings(const TerrainGpuGround& g, const TerrainComponent& terrain, bool layered, const ExtractionConfig& config);
    TerrainPatchDraw MakePatchDraw(const TerrainGpuGround& g, const TerrainComponent& terrain, const TerrainRuntime& now, bool layered, const TerrainQuadtree::Settings& s, const XMFLOAT3& eye);
    const CliffSkin* CliffsOf(const entt::registry& reg, entt::entity entity, TerrainPatchDraw& draw);
    XMFLOAT3 ToTerrainSpace(const XMFLOAT4X4& world, const XMFLOAT3& p);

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
}
