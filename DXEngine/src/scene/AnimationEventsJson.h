#pragma once
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/RootMotion.h"
#include "scene/ComponentSerialization.h"

namespace DXEngine
{
    // Animation events and Root motion as they stand in a scene file. Reading never fails: what is wrong is said in ctx.warnings and left out.
    namespace AnimationEventsJson
    {
        Json::Value Write(const AnimationEventsComponent& events);
        AnimationEventsComponent Read(ComponentLoadContext& ctx, const Json::Value& from);
    }
    namespace RootMotionJson
    {
        Json::Value Write(const RootMotionComponent& root);
        RootMotionComponent Read(ComponentLoadContext& ctx, const Json::Value& from);
    }
}
