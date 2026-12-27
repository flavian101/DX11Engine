#pragma once
#include "AnimationSpan.h"
#include "scene/Uuid.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Animation events: something happens at a moment of a clip. A hoof comes down, a sword hits, a hand lets go. A component beside the Animator,
    // with or without Animation states; the clips are named, so a model that is imported again keeps its events.
    //
    //   Without code   an event can do something by itself while the game runs: particles, a sound, a signal for the animation states, somebody's
    //                  keyframes (game/AnimationEventsSystem.cpp)
    //   With code      a game system asks what happened since its last frame:
    //                      if (AnimationEvents::Happened(events, "Hit")) ...
    //
    // Which clip counts, when several are seen:
    //   - of clips blended in one state the one that is seen the most. (A walk and a run each have their footsteps; two sounds a step are wrong)
    //   - of two states the new one. The one that is left has events only when it was left because it came to its end: it plays out. An attack
    //     that is interrupted does not hit any more
    // A moment that is jumped to (the time is dragged, a state is entered in its middle) is not one that was played.
    // ==================================================================
    enum class AnimationEventDoes
    {
        Nothing,            // it is there for the game's code
        Particles,          // a Particle emitter gives off 'amount' particles at once
        Signal,             // a signal of Animation states is fired
        Keyframes,          // somebody's Keyframes play, from their start
        Sound               // a Sound is heard: a footstep
    };

    struct AnimationEvent
    {
        std::string clip;
        std::string name;                                   // several may have the same: "Footstep" four times in a gallop
        float       at = 0.0f;                              // 0 = the clip's start, 1 = its end
        AnimationEventDoes does = AnimationEventDoes::Nothing;
        Uuid        target{};                               // whose; none: the first there is on this entity or below it, or on its character's
        std::string signal;                                 // Signal: which
        int         amount = 10;                            // Particles: how many

        static constexpr int kMostParticles = 1000;
    };

    struct AnimationHappened
    {
        std::string name, clip;
        int         event = -1;                             // its place in the list
    };

    struct AnimationEventsRuntime
    {
        std::vector<AnimationHappened> happened;            // in the last AnimationSystem::Update, in order

        // The editor holds a clip still at one moment, to see where a foot is: the next AnimationSystem::Update shows that picture and moves nothing on.
        // Asked for again in every frame ('part' below 0: not).
        std::string lookClip;
        float       lookPart = -1.0f;

        AnimationEventsRuntime() = default;
        AnimationEventsRuntime(const AnimationEventsRuntime&) {}
        AnimationEventsRuntime& operator=(const AnimationEventsRuntime&) { happened.clear(); lookPart = -1.0f; return *this; }
        AnimationEventsRuntime(AnimationEventsRuntime&&) = default;
        AnimationEventsRuntime& operator=(AnimationEventsRuntime&&) = default;
    };

    struct AnimationEventsComponent
    {
        std::vector<AnimationEvent> events;

        AnimationEventsRuntime runtime;
    };

    namespace AnimationEvents
    {
        // How often an event of this name happened since the frame before.
        int Happened(const AnimationEventsComponent& events, const std::string& name);

        // What the clips that played went past (AnimationSystem's): 'happened' is made anew.
        void Collect(AnimationEventsComponent& events, const std::vector<AnimationPlayed>& heard);
    }
}
