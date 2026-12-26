#pragma once
#include "scene/animation/AnimationEvents.h"

namespace DXEngine
{
    class Scene;
    class Entity;

    // What animation events do by themselves (AnimationEventDoes) and to whom. The game system does it for everything that happened in the frame
    // before; the editor asks who an event is about, and lets one be tried.
    namespace AnimationEventDoing
    {
        // Who an event of this Animator's entity is about: who it names, or the nearest there is with what it needs: on the entity, below it, then on or
        // below its character. Invalid: nobody (or it does nothing). By place, not by name, so a copy of a character uses its own.
        Entity TargetOf(Scene& scene, Entity animated, const AnimationEvent& e);
        // False: there was nobody to do it to.
        bool Do(Scene& scene, Entity animated, const AnimationEvent& e);
    }
}
