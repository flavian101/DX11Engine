#pragma once
// Two ready-made effects for the editor's Add menu while presets as files (roadmap P6) do not exist yet: a campfire (additive) and smoke (alpha).
// Pure data, no Direct3D. They exist to GIVE the renderer something real to draw and are tested to be valid settings (nothing for Clamp to change) and
// to run in a steady state without dropping births. They are numbers, not code paths: nothing in the engine knows what a campfire is.
#include "ParticleSim.h"

namespace DXEngine::Particles {

EmitterSettings CampfireEffect();   // Additive blend: hot colours, rising, fading in and out, ~70 particles alive
EmitterSettings DustEffect();       // Alpha blend: a small puff at the ground, only when it is asked for (Emitter::Emit): a foot that comes down
EmitterSettings SmokeEffect();      // Alpha blend: dark grey puffs that grow and fade, sorted far to near, ~50 alive

}  // namespace DXEngine::Particles
