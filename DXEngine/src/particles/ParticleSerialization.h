#pragma once
#include "ParticleEmitterComponent.h"
#include "serialization/Json.h"
#include <string>
#include <vector>

namespace DXEngine
{
    // The scene file's form of a ParticleEmitterComponent (roadmap P3): the settings and whether it is playing, nothing of the running
    // simulation (a loaded emitter starts its effect again, from its seed). Without this an emitter would be lost on every undo step and when
    // play mode puts the edit scene back, because both go through SceneSerializer.
    //
    //   "particles": { "playing": true, "timeScale": 1, "maxParticles": 1000, "seed": 1, "spawnRate": 10, "bursts": [{ "time": 0, "count": 30 }],
    //                  "duration": 0, "loop": true, "lifetime": [1, 2], "startVelocity": [0, 1, 0], "velocityJitter": [0, 0, 0],
    //                  "gravity": [0, -9.81, 0], "drag": 0, "windInfluence": 0,
    //                  "shape": { "type": "cone", "axis": [0, 1, 0], "boxSize": [1, 1, 1], "radius": 0.5, "length": 1, "spread": 20, "launchSpeed": [1, 2] },
    //                  "sizeOverLife": [[t, value], ...], "alphaOverLife": [[t, value], ...], "colorOverLife": [[t, r, g, b], ...], "sizeVariation": 0,
    //                  "render": { "blend": "alpha" | "additive", "sort": "auto" | "always" | "never", "texture": "", "size": 0.5, "randomRotation": 0,
    //                              "flipbook": { "columns": 1, "rows": 1, "frames": 1, "overLife": true, "fps": 12, "randomStart": false, "blendFrames": true } } }
    namespace ParticleSerialization
    {
        Json::Value ToJson(const ParticleEmitterComponent& emitter);

        // Reads what the object holds over the defaults of 'out'. Never fails: a key of the wrong kind is a warning ("<who>: ...") and keeps
        // the default; a number that is not finite or out of range is repaired by EmitterSettings::Clamp at the end.
        void FromJson(const Json::Value& json, ParticleEmitterComponent& out, std::vector<std::string>& warnings, const std::string& who);
    }
}
