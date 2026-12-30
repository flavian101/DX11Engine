#pragma once
#include "scene/animation/AnimationStates.h"
#include "scene/ComponentSerialization.h"

namespace DXEngine
{
    // An AnimationStatesComponent in a scene file: values and states by their names, so a prefab's copy that changed one state still follows the
    // file in the others; the transitions as a list, because their order counts.
    //
    //   "animationStates": { "start": "Move",
    //       "values": { "Speed": { "kind": "number", "source": "speed" }, "On the ground": { "kind": "yesNo", "source": "onGround", "start": 1 } },
    //       "states": { "Move": { "clips": [ { "clip": "Idle", "at": 0, "inStep": false }, { "clip": "Walk", "at": 1.6 } ], "blendBy": "Speed" }, ... },
    //       "transitions": [ { "from": "Move", "to": "Jump", "seconds": 0.1, "if": [ { "value": "On the ground", "is": "no" } ] } ] }
    namespace AnimationStatesJson
    {
        Json::Value Write(const AnimationStatesComponent& states);
        AnimationStatesComponent Read(ComponentLoadContext& ctx, const Json::Value& from);
    }
}
