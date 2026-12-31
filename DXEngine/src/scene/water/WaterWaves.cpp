#include "dxpch.h"
#include "WaterWaves.h"
#include "scene/Components.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterBed.h"
#include "scene/water/WaterQuery.h"
#include "scene/water/WaterWavesComponent.h"

namespace DXEngine
{
    void WaterWaves::Update(Scene& scene, double now)
    {
        auto waters = scene.Registry().view<WaterWavesComponent>();
        if (waters.begin() == waters.end()) { m_Kept.clear(); return; }

        std::unordered_map<Uuid, Kept> kept;
        for (const entt::entity id : waters)
        {
            Entity water = scene.Wrap(id);
            const WaterWavesComponent& component = waters.get<WaterWavesComponent>(id);
            WaterWavesRuntime& rt = RuntimeOf<WaterWavesComponent>(scene.Registry(), id);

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
            rt.time = now;
            rt.now = rt.waves.At(now);
        }
        m_Kept = std::move(kept);
    }

    float WaterWaves::LiftAt(Entity water, float x, float z, double ahead)
    {
        if (!water.Has<WaterWavesComponent>()) return 0.0f;
        const WaterWavesRuntime& rt = water.Runtime<WaterWavesComponent>();
        if (!rt.bed) return 0.0f;
        const WaterBed& bed = *rt.bed;
        const auto depth = [&](float px, float pz) { return bed.DepthAt(px, pz); };
        return ahead == 0.0 ? rt.waves.HeightAt(rt.now, x, z, depth)
                            : rt.waves.HeightAt(rt.waves.At(rt.time + ahead), x, z, depth);
    }
}
