#pragma once
// ============================================================================
// DropToRest: lets things of a scene fall until they lie still, and leaves them there: stones for a pile, a barrel that fell over. It is a tool
// for building a scene, not a part of the game: nothing needs a Collider or a Rigid body for it, and none is added.
//
// What falls is what one sees, wrapped tightly (its hull), or its Colliders when it has some, so that it lies as it will in the game. It
// falls on what one sees near it: terrains, models, solid scattered things; where something has a Collider, on that.
// ============================================================================
#include "physics/PhysicsLayers.h"
#include "scene/Scene.h"
#include <cstddef>
#include <vector>

namespace DXEngine
{
    struct DropResult
    {
        size_t moved = 0;                    // lie somewhere else now
        size_t lost = 0;                     // had nothing to land on, or rolled off: they are where they were
        size_t cannot = 0;                   // have no shape to fall with (a light, a camera), or are a terrain, water, a character
        float  seconds = 0.0f;               // that it took them in the world
    };

    // Each of 'objects' falls as one thing with all that hangs on it; one that hangs on another of them goes with that. At most 'seconds' of the
    // world's time. 'layers': who meets whom, as in the game; it falls through a wall that only stops the player.
    DropResult DropToRest(Scene& scene, const std::vector<Entity>& objects, float seconds = 15.0f, const PhysicsLayers& layers = {});
}
