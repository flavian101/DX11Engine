#pragma once
#include "scene/ComponentSerialization.h"
#include "core/EventAction.h"

namespace DXEngine
{
    // An EventAction as it stands in a scene file: among the keys of whatever it belongs to. Reading never fails: what is wrong is said in ctx.warnings.
    namespace EventActionJson
    {
        void Write(const EventAction& action, Json::Value& into);
        // 'what' is what a warning calls it: "animation event 'Step'"
        void Read(ComponentLoadContext& ctx, const Json::Value& from, const std::string& what, EventAction& action);
    }
}
