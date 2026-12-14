#include "dxpch.h"
#include "scene/WorldSystems.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/foliage/TerrainFoliage.h"

namespace DXEngine
{
    void FoliageSystem::Update(Scene& scene)
    {
        for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
        {
            if (!terrain.foliage || terrain.foliage->Empty() || !terrain.foliageModels || !terrain.heightfield)
            {
                terrain.foliageCache.reset();                // nothing to draw: let the matrices go
                continue;
            }
            if (!terrain.foliageCache) terrain.foliageCache = std::make_shared<FoliageCache>();
            terrain.foliageCache->Update(*terrain.foliage, *terrain.heightfield);
        }
    }

    bool WorldSystems::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        bool rebuilt = m_Seams.Update(scene, device, m_Shaping);       // the slope at a joined edge looks into the neighbour
        FoliageSystem::Update(scene);
        rebuilt |= m_Water.Update(scene, device, m_Shaping);
        return rebuilt;
    }

    bool WorldSystems::Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        return TerrainWater::DigChanged(scene, device);
    }
}
