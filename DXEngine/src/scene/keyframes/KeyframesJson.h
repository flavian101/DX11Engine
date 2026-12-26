#pragma once
#include "KeyframesComponent.h"
#include "scene/ComponentSerialization.h"

namespace DXEngine
{
    // A KeyframesComponent in a scene file. A key is [ time, value... ], with how it goes on after it when that is not "smooth":
    //
    //   "keyframes": { "length": 2, "mode": "loop", "tracks": { "transform.position": [ [0, 0, 0, 0], [1.5, 0, 3, 0, "linear"] ], "light.intensity": [ ... ] } }
    namespace KeyframesJson
    {
        Json::Value Write(const KeyframesComponent& keyframes);
        KeyframesComponent Read(ComponentLoadContext& ctx, const Json::Value& from);
    }
}
