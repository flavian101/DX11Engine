#include "dxpch.h"
#include "core/CpuProfiler.h"
#include "scene/terrain/TerrainGpu.h"
#include "scene/terrain/TerrainLayerArrays.h"
#include "scene/WorldSystems.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/foliage/FoliageModels.h"

namespace DXEngine
{
    void FoliageSystem::Update(Scene& scene, std::shared_ptr<const FoliageModels>& shapes, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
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
        { DX_CPU_SCOPE("Terrain seams"); rebuilt = m_Seams.Update(scene, device, m_Shaping); }      // the slope at a joined edge looks into the neighbour
        { DX_CPU_SCOPE("Foliage"); FoliageSystem::Update(scene, m_FoliageShapes, device); }
        { DX_CPU_SCOPE("Water"); rebuilt |= m_Water.Update(scene, device, m_Shaping); }
        { DX_CPU_SCOPE("Terrain layer arrays"); TerrainLayerArrays::Update(scene, device); }                    // the layers' images as the shader reads them (when they changed)
        { DX_CPU_SCOPE("Terrain height images"); TerrainGpu::Update(scene, device); }                         // the ground as the GPU terrain reads it (the tiles that changed)
        return rebuilt;
    }

    bool WorldSystems::Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        return TerrainWater::DigChanged(scene, device);
    }
}
