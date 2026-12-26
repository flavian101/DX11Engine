#include "dxpch.h"
#include "WaterWaves.h"
#include "scene/Components.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterBed.h"
#include "scene/water/WaterQuery.h"
#include "scene/water/WaterWavesComponent.h"
#include <cmath>

namespace DXEngine
{
    void WaterWaves::Update(Scene& scene, double seconds)
    {
        if (std::isfinite(seconds) && seconds > 0.0) m_Clock += seconds;
        auto waters = scene.Registry().view<WaterWavesComponent>();
        if (waters.begin() == waters.end()) { m_Kept.clear(); return; }

        std::unordered_map<Uuid, Kept> kept;
        for (const entt::entity id : waters)
        {
            const Entity water = scene.Wrap(id);
            WaterWavesComponent& component = waters.get<WaterWavesComponent>(id);
            WaterWavesRuntime& rt = component.runtime;

            // the bed changes with the mesh: both are made from the ground
            const uint64_t stamp = water.Has<LakeComponent>() || water.Has<SeaComponent>() ? WaterQuery::StampOf(water) : 0;
            Kept& mine = kept[scene.GetUuid(water)];
            if (const auto was = m_Kept.find(scene.GetUuid(water)); was != m_Kept.end()) mine = was->second;
            if (stamp == 0) mine = {};
            else if (mine.stamp != stamp || !mine.bed)
            {
                mine.stamp = stamp;
                mine.bed = TerrainWater::BedOf(scene, water);
                mine.draw.reset();
            }
            if (rt.bed != mine.bed) { rt.bed = mine.bed; rt.draw = mine.draw; }
            else mine.draw = rt.draw;

            if (!(rt.made == component.settings) || rt.waves.Highest() == 0.0f)
            {
                rt.waves = WaveSet(component.settings);
                rt.made = component.settings;
            }
            rt.time = m_Clock;
            rt.now = rt.waves.At(m_Clock);
        }
        m_Kept = std::move(kept);
    }

    float WaterWaves::LiftAt(Entity water, float x, float z, double ahead)
    {
        const WaterWavesComponent* w = water.IsValid() ? water.TryGet<WaterWavesComponent>() : nullptr;
        if (!w || !w->runtime.bed) return 0.0f;
        const WaterBed& bed = *w->runtime.bed;
        const auto depth = [&](float px, float pz) { return bed.DepthAt(px, pz); };
        return ahead == 0.0 ? w->runtime.waves.HeightAt(w->runtime.now, x, z, depth)
                            : w->runtime.waves.HeightAt(w->runtime.waves.At(w->runtime.time + ahead), x, z, depth);
    }
}
