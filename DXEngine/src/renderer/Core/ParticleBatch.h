#pragma once
#include "particles/ParticleRenderPack.h"
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // One emitter's particles for this frame: a range of ParticleBatch::instances, drawn by ONE instanced draw (6 vertices x instanceCount).
    struct ParticleDraw
    {
        // The emitter's draw settings (blend, sprite, flipbook). NON-OWNING: the component keeps them alive for the frame, like a
        // ShadowCaster's mesh, so a hundred emitters cost no copies of the sprite's name.
        const Particles::ParticleRenderSettings* render = nullptr;
        uint32_t firstInstance = 0;
        uint32_t instanceCount = 0;
        uint32_t trailPoints   = 0;      // 0: a quad for each instance. Else ribbons: instanceCount of them, each of so many instances
        float    distance      = 0.0f;   // from the camera to the middle of the effect: far effects are drawn first (alpha needs the order)
    };

    // Every living, visible particle of the frame in ONE array (one upload), plus the draws that say which range belongs to which emitter.
    // Written by ParticleExtraction, read by ParticlePass.
    struct ParticleBatch
    {
        std::vector<Particles::ParticleInstance> instances;
        std::vector<ParticleDraw>                draws;

        void Clear() { instances.clear(); draws.clear(); }     // capacity is kept: a steady effect allocates nothing after a few frames
        bool Empty() const { return draws.empty(); }
    };

    // The instance buffer grows in powers of two and never shrinks, like the light and object instance buffers. kMaxParticleInstances is a
    // safety net (48 MB), not a design limit: particles past it are not drawn and are counted in RenderStatistics::particlesDropped.
    inline constexpr uint32_t kMinParticleCapacity = 1024;
    inline constexpr uint32_t kMaxParticleInstances = 1u << 20;
    inline uint32_t ParticleBufferCapacityFor(uint32_t count)
    {
        uint32_t capacity = kMinParticleCapacity;
        while (capacity < count && capacity < kMaxParticleInstances)
            capacity *= 2;
        return capacity;
    }
}
