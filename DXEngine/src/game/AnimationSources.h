#pragma once
#include "input/PlayerInput.h"
#include "scene/GameRuntime.h"
#include <DirectXMath.h>
#include <memory>

namespace DXEngine
{
    class Scene;
    class Entity;

    // ==================================================================
    // AnimationSources: while the game runs, fills in the values of every AnimationStatesComponent that have a source (AnimationSource): how fast
    // its character goes, whether it stands on something, who is in a Trigger, which keys are pressed (the actions of its InputActionsComponent; not
    // for a character the player does not drive). A system of its own, the last of the built-in ones: it sees
    // where everybody went in this frame, and the animation that is worked out right after it sees what it wrote. In the editor nothing runs,
    // so the values can be tried by hand there.
    // ==================================================================
    namespace AnimationSources
    {
        // How somebody goes, in metres and seconds. Without a Character controller it is measured from where the entity is.
        struct Going
        {
            float speed = 0.0f, forward = 0.0f, sideways = 0.0f, up = 0.0f;
            bool  onGround = true;
            float secondsInAir = 0.0f;
            bool  jumped = false;               // in this frame
        };

        // Who carries this Animator about: the nearest entity from itself upwards with a Character controller, else itself.
        Entity BodyOf(Scene& scene, Entity animated);
    }

    namespace GameSystems { std::unique_ptr<IGameSystem> MakeAnimationSourcesSystem(PlayerInputSource input = {}); }
}
