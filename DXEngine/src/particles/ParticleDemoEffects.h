#pragma once
// Ready-made effects for the editor's Add menu while presets as files (roadmap P6) do not exist yet: fire, embers, smoke, mist, rain.
// Pure data, no Direct3D. They exist to GIVE the renderer something real to draw and are tested to be valid settings (nothing for Clamp to change) and
// to run in a steady state without dropping births. They are numbers, not code paths: nothing in the engine knows what a campfire is.
#include "ParticleSim.h"

namespace DXEngine::Particles {

EmitterSettings CampfireEffect();   // Additive blend: hot colours, rising, fading in and out, ~70 particles alive
EmitterSettings DustEffect();       // Alpha blend: a small puff at the ground, only when it is asked for (Emitter::Emit): a foot that comes down
EmitterSettings SmokeEffect();      // Alpha blend: dark grey puffs that grow and fade, sorted far to near, ~50 alive
EmitterSettings EmbersEffect();     // Additive blend: sparks with a ribbon that fall, bounce off the ground and go out
EmitterSettings MistEffect();       // Alpha blend: wide, thin, lit puffs that drift over the ground with the wind
EmitterSettings RainEffect();       // Alpha blend: streaks from a box over a place, gone where they touch something

}  // namespace DXEngine::Particles
