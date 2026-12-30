#pragma once
#include "scene/water/WaveSet.h"
#include <cstdint>
#include <memory>

namespace DXEngine
{
    struct WaterBed;
    struct WaveSurfaceDraw;                                  // what the shader needs of it (renderer/Systems/WavesGpu.h)

    // The waves of one lake or sea as they are now (written by WaterWaves; never saved, a copy starts anew).
    struct WaterWavesRuntime
    {
        std::shared_ptr<const WaterBed> bed;                 // null: not looked at yet, or no lake and no sea
        WaveSet waves;                                       // from the settings it was looked at with
        WaveSettings made;
        double time = 0.0;                                   // seconds, the clock of all water: what is drawn next
        WaveSet::Phases now{};                               // of 'waves' at that time
        std::shared_ptr<WaveSurfaceDraw> draw;               // the renderer's (WavesGpu::Update)

        WaterWavesRuntime() = default;
        WaterWavesRuntime(const WaterWavesRuntime&) {}
        WaterWavesRuntime& operator=(const WaterWavesRuntime&) { bed.reset(); draw.reset(); return *this; }
    };

    // ------------------------------------------------------------------
    // Water waves: on a lake or a sea (LakeComponent, SeaComponent). Its surface goes up and down instead of lying flat with waves painted on it.
    // Calm where it is shallow. Without it the water is drawn as it was and costs what it did. (A river runs downhill: none there.)
    // ------------------------------------------------------------------
    struct WaterWavesComponent
    {
        WaveSettings settings;
        WaterWavesRuntime runtime;
    };
}
