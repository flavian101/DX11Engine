#pragma once
// A Scatter in a scene file: its settings, never what it places (that is worked out again from them, the same every time).
//
//     "scatter": { "seed": 1, "surfaces": [ "3f2a...", ... ], "area": [ 40, 40 ], "nextItem": 3, "items": [
//         { "id": 1, "name": "Rocks", "spacing": 4, ..., "variants": [ { "shape": "rock", "model": "assets/rocks/a.dxrock", "weight": 1 } ],
//           "rules": [ { "type": "slope", "least": 0, "most": 35, "fade": 5 } ] } ] }
//
// A variant that is an object of the scene has "object": "3f2a..." in place of "model". A rule's settings are its kind's (ScatterRuleType::fields). A rule of a kind this engine does not know is left out, and said so.
#include "scene/scatter/ScatterComponent.h"
#include <string>

namespace DXEngine
{
    struct ComponentLoadContext;
    struct ComponentSaveContext;
    namespace Json { class Value; }

    namespace ScatterJson
    {
        Json::Value ToJson(ComponentSaveContext& ctx, const ScatterComponent& scatter);
        // One item of it (a preset is a list of these: ScatterPreset). Not sanitized yet when read, and without its models.
        Json::Value ItemToJson(ComponentSaveContext& ctx, const ScatterItem& item);
        ScatterItem ItemFromJson(ComponentLoadContext& ctx, const Json::Value& j);
        // The settings alone; LoadModels brings the models the variants name.
        ScatterComponent FromJson(ComponentLoadContext& ctx, const Json::Value& j);
        void LoadModels(ComponentLoadContext& ctx, ScatterComponent& scatter);
    }
}
