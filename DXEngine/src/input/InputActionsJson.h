#pragma once
#include "InputActions.h"
#include "scene/ComponentSerialization.h"

namespace DXEngine
{
    // Input actions as they stand in a scene file: { "Attack": [ "Left mouse" ], "Jump": [ "Space" ] }. Reading never fails: a key nobody knows is said
    // in ctx.warnings and left out.
    namespace InputActionsJson
    {
        Json::Value Write(const InputActionsComponent& actions);
        InputActionsComponent Read(ComponentLoadContext& ctx, const Json::Value& from);
    }
}
