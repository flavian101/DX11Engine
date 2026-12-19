#pragma once
// A rock's settings and sculpting as JSON: what a scene stores for a Rock component (and what a rock file will).
//
//     { "preset": "Boulder", "size": [2, 1.4, 1.7], "seed": 1, "detail": 5, "faces": 7, "faceted": false, "lumps": 0.35, ...,
//       "look": { "color": [r, g, b], "coverColor": [r, g, b], "cover": 0.4, ... },
//       "sculpt": { "detail": 5, "points": "<base64 uint32>", "moves": "<base64 int32 x, y, z>" } }
//
// Only the points a brush moved are written (their numbers, then their moves in 1/16384 of the rock's size). A key that is missing keeps
// the default; every value is brought back into its range.
#include "scene/rock/RockComponent.h"
#include "serialization/Json.h"

namespace DXEngine
{
    namespace RockJson
    {
        Json::Value ToJson(const RockComponent& rock);
        // 'warning' (when given) says what was wrong with the sculpt, if anything was (it is then left out).
        RockComponent FromJson(const Json::Value& j, std::string* warning = nullptr);
    }
}
