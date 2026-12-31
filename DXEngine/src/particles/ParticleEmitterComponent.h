#pragma once
#include "ParticleSim.h"
#include "core/Uuid.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    // ------------------------------------------------------------------
    // ParticleEmitter: a source of particles at the entity's position (roadmap P3). The SETTINGS are plain data (the Inspector edits them,
    // the scene file stores them, duplicating an entity copies them); the Emitter that simulates is the RUNTIME beside them, built by
    // ParticleSystem when it is missing, like the Animator's controller. A duplicate therefore starts with no particles.
    //
    // How a change reaches the simulation: write 'settings' and call MarkChanged() of the runtime (the Inspector does); the next ParticleSystem::Update gives
    // the emitter the new numbers WITHOUT restarting it, except the seed, which only applies at a restart (Restart()).
    // ------------------------------------------------------------------
    struct ParticleEmitterRuntime
    {
        std::shared_ptr<Particles::Emitter> emitter;     // null until the first ParticleSystem::Update
        // A running game's (GameSystems::MakeParticlesSystem):
        bool held = false;                               // it waits for its Trigger: nothing is born
        bool begun = false;                              // somebody has been in there
        Particles::SolidQuery solid;                     // what is solid; empty = the terrains only

        // requests for the next ParticleSystem::Update (it clears them)
        bool settingsChanged  = false;
        bool restartRequested = false;
        int  emitRequested    = 0;
        struct Elsewhere { int count; Particles::Float3 at, up; };
        std::vector<Elsewhere> emitElsewhere;

        void MarkChanged() { settingsChanged = true; }
        void Restart()     { restartRequested = true; }
        // So many more at once, beside what it gives off by itself. An emitter with a rate of 0 and no bursts gives off only these.
        void Emit(int count) { if (count > 0) emitRequested += count; }
        // The same from another place in the world, not from where the emitter is. up: where its own Y points there (a cone of dust stands on the wall that was hit).
        void EmitAt(int count, const Particles::Float3& at, const Particles::Float3& up) { if (count > 0) emitElsewhere.push_back({ count, at, up }); }
    };

    struct ParticleEmitterComponent
    {
        using Runtime = ParticleEmitterRuntime;

        Particles::EmitterSettings settings;
        bool  playing   = true;       // false = frozen: nothing is born or moves, what is alive stays drawn (the Inspector's Pause)
        float timeScale = 1.0f;       // 1 = real time; 0.1 shows a fast effect slowly, 2 shows a slow one quickly. 0..kTimeScaleMax

        static constexpr float kTimeScaleMax = 10.0f;

        Uuid trigger;                 // in a running game nothing is born until somebody is in this Trigger; then its time begins anew. None: from the start
        bool goesOn = false;          // false: it ends when they leave (and begins again with the next who comes), true: it goes on from then on
    };
}
