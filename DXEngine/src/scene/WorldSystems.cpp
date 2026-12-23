#include "dxpch.h"
#include "core/CpuProfiler.h"
#include "scene/terrain/TerrainLayerArrays.h"
#include "scene/WorldSystems.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/Heightfield.h"
#include <unordered_map>

namespace DXEngine
{
    namespace
    {
        struct KeptFoliage
        {
            std::shared_ptr<FoliageCache> cache;
            std::shared_ptr<const Heightfield> ground;      // what the matrices stand on
        };
        // per scene (a snapshot is loaded into the same Scene object), then per terrain; main thread only
        std::unordered_map<const Scene*, std::unordered_map<Uuid, KeptFoliage>>& KeptFoliageCaches()
        {
            static std::unordered_map<const Scene*, std::unordered_map<Uuid, KeptFoliage>> kept;
            return kept;
        }

        // The kept matrices for this terrain's new ground: the tiles under ground that is not the same tile object are placed again.
        std::shared_ptr<FoliageCache> Adopt(KeptFoliage& kept, const Heightfield& ground)
        {
            if (!kept.cache || !kept.ground || kept.ground->Columns() != ground.Columns() || kept.ground->Rows() != ground.Rows()
                || kept.ground->Spacing() != ground.Spacing()) return nullptr;
            std::shared_ptr<FoliageCache> cache = std::move(kept.cache);
            if (kept.ground.get() != &ground)
                for (uint32_t row = 0; row < ground.Rows(); row += Heightfield::kTile)
                    for (uint32_t column = 0; column < ground.Columns(); column += Heightfield::kTile)
                    {
                        if (ground.SharesTileWith(*kept.ground, column, row)) continue;
                        const uint32_t c0 = column > 0 ? column - 1 : 0, r0 = row > 0 ? row - 1 : 0;
                        const uint32_t c1 = std::min(column + Heightfield::kTile, ground.Columns() - 1), r1 = std::min(row + Heightfield::kTile, ground.Rows() - 1);
                        cache->Invalidate(ground.SampleX(c0), ground.SampleZ(r0), ground.SampleX(c1), ground.SampleZ(r1));
                    }
            return cache;
        }
    }

    void FoliageSystem::KeepBuilt(Scene& alive)
    {
        auto& kept = KeptFoliageCaches()[&alive];
        kept.clear();
        for (auto [id, terrain, foliage] : alive.Registry().view<TerrainComponent, FoliageComponent>().each())
            if (foliage.runtime.cache && terrain.heightfield && terrain.reshaped.empty())
                kept[alive.GetUuid(alive.Wrap(id))] = { foliage.runtime.cache, terrain.heightfield };
        if (kept.empty()) KeptFoliageCaches().erase(&alive);
    }

    size_t FoliageSystem::KeptCount(const Scene& scene)
    {
        const auto it = KeptFoliageCaches().find(&scene);
        return it == KeptFoliageCaches().end() ? 0 : it->second.size();
    }

    void KeepBuiltWorld(Scene& alive)
    {
        FoliageSystem::KeepBuilt(alive);
        RockSystem::KeepBuilt(alive);
        TerrainWater::KeepBuilt(alive);
        ScatterSystem::KeepBuilt(alive);
    }

    void FoliageSystem::Update(Scene& scene, std::shared_ptr<const FoliageModels>& shapes, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        std::unordered_map<Uuid, KeptFoliage> kept;
        if (const auto it = KeptFoliageCaches().find(&scene); it != KeptFoliageCaches().end())
        {
            kept = std::move(it->second);
            KeptFoliageCaches().erase(it);
        }
        for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
        {
            FoliageComponent* foliage = scene.Registry().try_get<FoliageComponent>(id);
            const std::vector<DirectX::XMFLOAT4> reshaped = std::move(terrain.reshaped);
            terrain.reshaped.clear();
            if (!foliage) continue;

            FoliageComponent::Runtime& run = foliage->runtime;
            if (!terrain.foliage || terrain.foliage->Empty() || !terrain.heightfield || foliage->types.empty())
            {
                run.cache.reset();                           // nothing to draw: let the matrices go
                continue;
            }
            if (!run.shapes)
            {
                if (!shapes) shapes = CreateFoliageModels(device);
                run.shapes = shapes;
            }
            run.models.resize(foliage->types.size());        // (a type without its own model draws its shape)
            if (!run.cache && !kept.empty())
                if (const auto k = kept.find(scene.GetUuid(scene.Wrap(id))); k != kept.end())
                    run.cache = Adopt(k->second, *terrain.heightfield);
            // a duplicate starts with the original's matrices: its own from the first frame, since its ground may change apart
            if (!run.cache || run.cache.use_count() > 1) run.cache = std::make_shared<FoliageCache>();
            for (const DirectX::XMFLOAT4& r : reshaped) run.cache->Invalidate(r.x, r.y, r.z, r.w);     // what stands there moves with the ground
            run.cache->Update(*terrain.foliage, *terrain.heightfield, foliage->types);
        }
    }

    void FoliageSystem::Update(Scene& scene)
    {
        static std::shared_ptr<const FoliageModels> s_Shapes;      // no GPU in them: safe to keep until the program ends
        Update(scene, s_Shapes, nullptr);
    }

    bool WorldSystems::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        bool rebuilt = false;
        { DX_CPU_SCOPE("Terrain seams"); rebuilt = m_Seams.Update(scene, device); }      // the slope at a joined edge looks into the neighbour
        { DX_CPU_SCOPE("Foliage"); FoliageSystem::Update(scene, m_FoliageShapes, device); }
        { DX_CPU_SCOPE("Water"); rebuilt |= m_Water.Update(scene, device, m_Shaping); }
        { DX_CPU_SCOPE("Terrain layer arrays"); TerrainLayerArrays::Update(scene, device); }                    // the layers' images as the shader reads them (when they changed)
        { DX_CPU_SCOPE("Rocks"); rebuilt |= RockSystem::Update(scene, device); }                                // a rock whose shape, sculpt or look changed
        { DX_CPU_SCOPE("Scatter"); ScatterSystem::Update(scene, m_FoliageShapes, device); }                     // on the ground, the water and the rocks as they are now
        return rebuilt;
    }

    bool WorldSystems::Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        return TerrainWater::DigChanged(scene, device);
    }
}
