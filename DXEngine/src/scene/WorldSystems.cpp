#include "dxpch.h"
#include "core/CpuProfiler.h"
#include "scene/terrain/TerrainLayerArrays.h"
#include "scene/WorldSystems.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/rock/RockComponent.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/GroundPainting.h"
#include "scene/terrain/GroundShaping.h"
#include "scene/scatter/ScatterSystem.h"

namespace DXEngine
{
    void KeepBuiltWorld(Scene& alive)
    {
        RockSystem::KeepBuilt(alive);
        CliffSystem::KeepBuilt(alive);
        TerrainWater::KeepBuilt(alive);
        ScatterSystem::KeepBuilt(alive);
    }

    bool WorldSystems::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, float seconds)
    {
        bool rebuilt = false;
        { DX_CPU_SCOPE("Terrain seams"); rebuilt = m_Seams.Update(scene, device); }      // the slope at a joined edge looks into the neighbour
        { DX_CPU_SCOPE("Water"); rebuilt |= m_Water.Update(scene, device, m_Shaping); }
        { DX_CPU_SCOPE("Water waves"); m_Waves.Update(scene, seconds); }
        { DX_CPU_SCOPE("Terrain layer arrays"); TerrainLayerArrays::Update(scene, device); }                    // the layers' images as the shader reads them (when they changed)
        { DX_CPU_SCOPE("Rocks"); rebuilt |= RockSystem::Update(scene, device); }                                // a rock whose shape, sculpt or look changed
        { DX_CPU_SCOPE("Cliffs"); rebuilt |= CliffSystem::Update(scene, device); }                              // the rock of steep ground (on worker threads: it follows a moment later)
        { DX_CPU_SCOPE("Scatter"); ScatterSystem::Update(scene, m_Shapes, device); }                     // on the ground, the water and the rocks as they are now
        return rebuilt;
    }

    bool WorldSystems::Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool opened)
    {
        bool changed = GroundShaping::Settle(scene, device, opened);
        changed |= TerrainWater::DigChanged(scene, device, opened);
        if (!opened) changed |= GroundPainting::Settle(scene, device);
        return changed;
    }
}
