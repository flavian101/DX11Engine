#pragma once
#include "AnimationClip.h"
#include "AnimationStates.h"
#include <DirectXMath.h>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // AnimationSetup: animation states made from what a model brings along. It finds out which clip is the walk from the names, and how fast
    // that walk goes from its feet; what it makes is an ordinary set of states, to be changed by hand from there.
    // ==================================================================
    namespace AnimationSetup
    {
        // How fast the ground has to go by for a clip's feet not to slide, in metres a second: the speed of the lowest bone while it is down.
        // 'toWorld' is the Animator entity's world matrix (a model made in centimetres; a turned one).
        struct Ground
        {
            float speed = 0.0f;
            float travels = 0.0f;       // metres the clip itself moves the body on in one round: such a clip runs away from its entity and jumps back
        };
        Ground GroundOf(const AnimationClip& clip, const Skeleton& skeleton, DirectX::FXMMATRIX toWorld);

        // When feet come down in a clip: parts of its length (0..1), in order. A foot is what comes down to the ground and is lifted again; two that land
        // together are one. 'loop': the clip is played over and over, so one that is in the air at its end lands at its start. What the
        // footsteps among the Animation events are made from.
        std::vector<float> FootfallsOf(const AnimationClip& clip, const Skeleton& skeleton, DirectX::FXMMATRIX toWorld, bool loop = true);

        // The clips of a character, by their names ("Armature|Walk_Loop" is a walk, "Jump_Land" a landing): an index each, -1 = none found.
        struct Character { int idle = -1, walk = -1, run = -1, jump = -1, fall = -1, land = -1; };
        Character FindCharacter(const std::vector<std::shared_ptr<AnimationClip>>& clips);

        // States for somebody who stands, walks, runs, jumps, falls and lands, as far as there are clips for it, with the values they need and
        // their sources. 'walkSpeed' and 'runSpeed' (a Character controller's) place a clip whose feet say nothing. Without any clip that is
        // recognised: one state with the first clip.
        AnimationStatesComponent ForCharacter(const std::vector<std::shared_ptr<AnimationClip>>& clips, const Character& found, const Skeleton* skeleton,
                                              DirectX::FXMMATRIX toWorld, float walkSpeed = 4.0f, float runSpeed = 8.0f);

        // One more animation, on an input action (a key): a value that asks for the action, a state with the clip, from whatever plays to it, and back to the
        // start state. Once: the key is pressed, it plays to its end (one in which somebody dies stays there). Held: over and over as long as the key is down.
        // The state it made; the one that is there already when this action plays this clip this way.
        enum class OnKey { Once, Held };
        std::string AddOnKey(AnimationStatesComponent& states, const std::string& clip, const std::string& action, OnKey how = OnKey::Once);

        // "Skeleton|7 Jump_Land" -> "Jump Land": a clip's name as a person would say it.
        std::string Readable(const std::string& clip);
    }
}
