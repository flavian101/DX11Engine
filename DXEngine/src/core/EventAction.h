#pragma once
#include "Uuid.h"
#include <cstdint>
#include <string>

namespace DXEngine
{
    enum class EventDoes : uint8_t
    {
        Nothing,            // it is there for the game's code
        Particles,          // a Particle emitter gives off 'amount' particles at once
        Signal,             // a signal of Animation states is fired
        Keyframes,          // somebody's Keyframes play, from their start
        Sound               // a Sound is heard: a footstep, a blow
    };

    // What happens by itself when something happens: at a moment of an animation (scene/animation/AnimationEvents.h), when something is struck
    // (physics/ContactEvents.h). It is done by EventActions (game/EventActions.h), kept by EventActionJson and drawn in the Inspector by EventActionRows; whatever
    // has one more occasion to offer takes all three.
    struct EventAction
    {
        EventDoes   does = EventDoes::Nothing;
        Uuid        target{};                               // whose; none: the first there is on this entity or below it, or on its character's
        std::string signal;                                 // Signal: which
        int         amount = 10;                            // Particles: how many

        static constexpr int kMostParticles = 1000;
    };
}
