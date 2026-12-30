#pragma once
#include "AnimationClip.h"
#include "scene/Uuid.h"
#include <DirectXMath.h>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class AnimationStatePlayer;

    // ==================================================================
    // Animation states: WHICH animation an Animator plays, decided by rules instead of by hand. A component of its own beside the Animator
    // (which keeps the skeleton and the clips): with it the states choose the clips, without it the Animator plays its one clip as before.
    //
    //   Values        what the rules look at: a number (speed), a yes or no (on the ground), a signal (hit!: true once, then used up). The engine
    //                 fills in the ones that have a source while the game runs (game/AnimationSources.h); a game's code sets the others:
    //                     AnimationStates::SetNumber(states, "Anger", 0.8f);   AnimationStates::Fire(states, "Attack");
    //   States        what can be on screen: one clip, or several blended by a number (idle, walk and run by the speed: ONE state, their feet
    //                 kept in step), over and over or once
    //   Transitions   when to go from one state to another, and how long the two are blended: all its conditions hold, at any moment or when
    //                 the clip has got somewhere. From "Any" (empty): whatever plays
    //
    // Everything names everything else by its name; the helpers below keep the names unique and follow a rename. Plain data: the scene file
    // stores it, undo and prefabs work on it. What plays right now is in 'runtime', which is neither saved nor copied.
    // ==================================================================
    enum class AnimationValueKind { Number, YesNo, Signal };

    // Who fills a value in while the game runs. The ones about moving are those of the character this animator belongs to (the nearest entity
    // above it, or itself, with a Character controller; without one, of the entity itself).
    enum class AnimationSource
    {
        Game,              // nobody: the game's code, or the start value
        Speed,             // number: metres a second over the ground
        ForwardSpeed,      // number: the same, only what goes forward (backward: below 0)
        SidewaysSpeed,     // number: to its right (to its left: below 0)
        UpSpeed,           // number: metres a second up (falling: below 0)
        SecondsInAir,      // number: since it left the ground (0 on it)
        OnGround,          // yes or no
        InTrigger,         // yes or no: somebody is in a Trigger. Signal: somebody came in
        Jumped,            // signal: it left the ground upwards
        Key                // an input action (input/InputActions.h). Signal: its key was pressed. Yes or no: it is held
    };

    struct AnimationValue
    {
        std::string        name;
        AnimationValueKind kind = AnimationValueKind::Number;
        float              start = 0.0f;          // what it is until something sets it (yes: 1)
        AnimationSource    source = AnimationSource::Game;
        Uuid               trigger{};             // InTrigger: which one
        std::string        action;                // Key: which one, by its name
        float              smooth = 0.1f;         // number: seconds a BLEND takes to follow it (conditions see it at once)
        float              keep = 0.2f;           // signal: seconds it waits for a transition that wants it; then it is forgotten
    };

    struct AnimationMotion
    {
        std::string clip;
        float       at = 0.0f;                    // blended: the number at which only this clip is seen (for walking: the metres a second it walks)
        bool        inStep = true;                // blended: its feet move with the others' (idle: no, it keeps its own time)
    };

    struct AnimationState
    {
        std::string name;
        std::vector<AnimationMotion> clips;       // one, or several blended by 'blendBy'
        std::string blendBy;                      // a number value; "" = the first clip alone
        bool        keepUp = false;               // blended: steps as fast as it has to for the feet not to slide ('blendBy' and 'at' are speeds)
        float       speed = 1.0f;                 // 1 = as made; below 0: backwards
        bool        loop = true;                  // false: once, and its last picture stays
        DirectX::XMFLOAT2 place{ 0.0f, 0.0f };    // where its box is in the editor
    };

    enum class AnimationTest { Above, Below, Is, IsNot, Fired };

    struct AnimationCondition
    {
        std::string   value;
        AnimationTest test = AnimationTest::Above;
        float         than = 0.0f;                // Above / Below
    };

    enum class AnimationMoment
    {
        Any,                                      // as soon as the conditions hold
        AtEnd,                                    // so that the blend is over when the clip is
        AtPoint                                   // once the clip has got to 'point' (one that repeats: each time it passes it)
    };

    struct AnimationTransition
    {
        std::string from;                         // "" = Any: from whatever plays
        std::string to;
        float       seconds = 0.2f;               // of blending (0: a cut)
        AnimationMoment moment = AnimationMoment::Any;
        float       point = 0.5f;                 // AtPoint: 0 = its start, 1 = its end
        bool        restarts = false;             // from Any: also when 'to' is what plays (it starts over). Only with a signal
        std::vector<AnimationCondition> conditions;   // all of them. None, and no moment either: it is never taken
    };

    // A value as it is now.
    struct AnimationLive
    {
        std::string        name;
        AnimationValueKind kind = AnimationValueKind::Number;
        float              now = 0.0f;
        float              smooth = 0.0f;         // what blends see
        bool               fresh = true;          // 'smooth' has not followed anything yet: it starts where 'now' is
        float              left = -1.0f;          // signal: seconds it still waits (below 0: not fired)
    };

    struct AnimationStatesRuntime
    {
        std::vector<AnimationLive> values;
        std::shared_ptr<AnimationStatePlayer> player;

        AnimationStatesRuntime() = default;
        AnimationStatesRuntime(const AnimationStatesRuntime&) {}                       // a copy starts at the start
        AnimationStatesRuntime& operator=(const AnimationStatesRuntime&) { values.clear(); player.reset(); return *this; }
        AnimationStatesRuntime(AnimationStatesRuntime&&) = default;
        AnimationStatesRuntime& operator=(AnimationStatesRuntime&&) = default;
    };

    struct AnimationStatesComponent
    {
        std::vector<AnimationValue>      values;
        std::vector<AnimationState>      states;
        std::vector<AnimationTransition> transitions;     // the first one that can be taken is; those from Any before the others
        std::string                      start;           // the first state ("" or unknown: the first of the list)

        AnimationStatesRuntime runtime;
    };

    namespace AnimationStates
    {
        // ---- for a game's code. False (and nothing happens) when there is no value of that name and kind.
        bool SetNumber(AnimationStatesComponent& states, const std::string& value, float number);
        bool SetYesNo(AnimationStatesComponent& states, const std::string& value, bool yes);
        bool Fire(AnimationStatesComponent& states, const std::string& signal);
        // As it is now (0 when there is no such value; yes = 1; a signal: 1 while it waits).
        float Get(const AnimationStatesComponent& states, const std::string& value);
        // Goes to a state whatever the rules say. It is on screen after the next AnimationSystem::Update.
        bool GoTo(AnimationStatesComponent& states, const std::string& state, float seconds = 0.2f);
        // The state that plays (while two are blended: the one it goes to). "" before the first update.
        const std::string& Current(const AnimationStatesComponent& states);
        // Back to the start state and the start values.
        void Restart(AnimationStatesComponent& states);

        // The live values made to match the described ones (by name): new ones begin at their start.
        void SyncValues(const AnimationStatesComponent& states, std::vector<AnimationLive>& live);
        const AnimationLive* FindLive(const std::vector<AnimationLive>& live, const std::string& name);
        // Whether a condition holds. False when its value does not exist or is of another kind than it asks about.
        bool Holds(const AnimationCondition& condition, const std::vector<AnimationLive>& live);

        // ---- for building and editing one
        const AnimationState* FindState(const AnimationStatesComponent& states, const std::string& name);
        AnimationState*       FindState(AnimationStatesComponent& states, const std::string& name);
        const AnimationValue* FindValue(const AnimationStatesComponent& states, const std::string& name);
        AnimationValue*       FindValue(AnimationStatesComponent& states, const std::string& name);
        // The state it starts in (null: there is none at all).
        const AnimationState* StartOf(const AnimationStatesComponent& states);

        // Add one under this name, or with a number behind it when there is one of that name. The reference is good until the next Add.
        // (A state's box goes to 'place', or under what is there already.)
        AnimationState& AddState(AnimationStatesComponent& states, const std::string& name, DirectX::XMFLOAT2 place = { 0.0f, 0.0f });
        AnimationValue& AddValue(AnimationStatesComponent& states, const std::string& name, AnimationValueKind kind);
        // Everything that names it follows. Gives the name it got (made unique; unchanged when 'name' is empty).
        std::string RenameState(AnimationStatesComponent& states, const std::string& from, const std::string& name);
        std::string RenameValue(AnimationStatesComponent& states, const std::string& from, const std::string& name);
        // A state takes its transitions along; a value the conditions that ask about it.
        void RemoveState(AnimationStatesComponent& states, const std::string& name);
        void RemoveValue(AnimationStatesComponent& states, const std::string& name);

        // Does this source fill in values of this kind?
        bool Fits(AnimationSource source, AnimationValueKind kind);
        // The test a new condition about a value of this kind starts with.
        AnimationTest FirstTest(AnimationValueKind kind);
        bool Fits(AnimationTest test, AnimationValueKind kind);

        // What would not work, in words for whoever made it: a clip that is not there, a transition that is never taken ...
        struct Problem
        {
            std::string text;
            std::string state;                    // it is about this state ("" = not about one)
            int         transition = -1;          // it is about this transition (-1 = not about one)
        };
        std::vector<Problem> Problems(const AnimationStatesComponent& states, const std::vector<std::shared_ptr<AnimationClip>>& clips);
    }
}
