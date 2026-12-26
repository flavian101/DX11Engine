#pragma once
#include "scene/Uuid.h"
#include "scene/Scene.h"
#include <cstdint>
#include <memory>
#include <unordered_map>

namespace DXEngine
{
    struct WaterBed;
    struct WaveSurfaceDraw;

    // ==================================================================
    // WaterWaves: keeps WaterWavesComponent::runtime of every lake and sea of a scene (WorldSystems, once a frame after the water's meshes were made),
    // and says how high the water stands where. All waters go by one clock, which an undo or the end of a game does not set back.
    // ==================================================================
    class WaterWaves
    {
    public:
        // 'seconds' since the last time.
        void Update(Scene& scene, double seconds);
        double Clock() const { return m_Clock; }

        // How far the waves lift the surface over (x, z) of the world, metres; 'ahead' seconds from now. 0 for water that has none.
        static float LiftAt(Entity water, float x, float z, double ahead = 0.0);

    private:
        // what a water's bed was read for: a scene that is put back from text (undo) finds it again
        struct Kept { uint64_t stamp = 0; std::shared_ptr<const WaterBed> bed; std::shared_ptr<WaveSurfaceDraw> draw; };
        std::unordered_map<Uuid, Kept> m_Kept;
        double m_Clock = 0.0;
    };
}
