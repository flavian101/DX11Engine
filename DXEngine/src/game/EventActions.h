#pragma once
#include "core/EventAction.h"
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <optional>

namespace DXEngine
{
    // Does what an EventAction says, and says to whom. The game systems do it for what happened (animation events, contact events); the editor asks who an event
    // is about, and lets one be tried.
    namespace EventActions
    {
        // What a blow adds: a light one is quieter and stirs up less dust, and both come from where it struck.
        struct How
        {
            struct Place { DirectX::XMFLOAT3 at, up; };          // in the world; up: away from what was struck
            float strength = 1.0f;                               // 0..1: of a Sound's loudness and of the particles
            std::optional<Place> place;                          // none: where the Sound or the emitter stands
        };

        // Who an action of this entity is about: who it names, or the nearest there is with what it needs: on the entity, below it, then on or
        // below its character. Invalid: nobody (or it does nothing). By place, not by name, so a copy of a character uses its own.
        Entity TargetOf(Scene& scene, Entity whose, const EventAction& action);
        // False: there was nobody to do it to.
        bool Do(Scene& scene, Entity whose, const EventAction& action, const How& how = {});
    }
}
