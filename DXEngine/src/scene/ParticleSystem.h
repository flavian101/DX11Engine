#pragma once
#include "Components.h"

namespace DXEngine
{
    class Scene;

    // ==================================================================
    // ParticleSystem: advances every ParticleEmitterComponent of a scene (roadmap P3). CPU only, no GPU objects: the particles are drawn
    // by ParticlePass from what ParticleExtraction packs, this only moves them.
    //
    // Call it once per frame AFTER TransformSystem::Update (the emitter is born where its entity is in the world) and before the scene is
    // drawn. The editor calls it in edit mode too, so an effect can be looked at while it is being edited; play mode and the Game call it
    // from their own loops.
    //
    // Per emitter, in this order:
    //   1. no Emitter yet           -> one is made from the settings
    //   2. restart requested        -> the settings are applied (the seed too) and the effect starts again from time 0
    //   3. settings changed         -> the new numbers apply to the running effect
    //   4. the origin follows the entity's world position (particles already alive stay where they are: a moving emitter leaves a trail)
    //   5. playing                  -> simulate dt * timeScale (a frame longer than kMaxFrameSeconds is cut: a breakpoint or a hitch must not
    //                                  make a thousand particles at once)
    // ==================================================================
    class ParticleSystem
    {
    public:
        static constexpr float kMaxFrameSeconds = 0.25f;

        static void Update(Scene& scene, float deltaSeconds);

        // One emitter, the steps above (what Update does for each; the tests and the Inspector's preview use it directly).
        static void UpdateEmitter(ParticleEmitterComponent& component, const DirectX::XMFLOAT3& worldPosition, float deltaSeconds);

        // Living particles and what was never born because the emitter was full (0 when it has not run yet).
        static std::size_t AliveCount(const ParticleEmitterComponent& component);
        static std::uint64_t DroppedCount(const ParticleEmitterComponent& component);
    };
}
