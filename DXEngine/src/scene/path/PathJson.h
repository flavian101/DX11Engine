#pragma once
// Paths in a scene file, and what uses them.
//
//     "path": { "width": 4, "closed": false, "points": [ x, y, z, width, ... ], "corners": [ 2, 5 ] }
//     "groundShape": { "height": 0, "side": "soft", ..., "record": { "of": "3f2a...", "course": "...", "terrains": [ ... ] } }
//     "groundPaint": { "layer": 1, ..., "record": { ... } }
//     "followPath": { "path": "3f2a...", "speed": 2, "atEnd": "again", ... }
//
// A record belongs to the entity it names: a copy (one of a prefab) that has another's changed nothing yet.
#include "scene/path/PathComponent.h"
#include "scene/terrain/GroundShapeComponent.h"

namespace DXEngine
{
    struct ComponentLoadContext;
    namespace Json { class Value; }

    namespace PathJson
    {
        Json::Value ToJson(const PathComponent& path);
        PathComponent PathFromJson(ComponentLoadContext& ctx, const Json::Value& j);
        Json::Value ToJson(const PathFollowerComponent& follower);
        PathFollowerComponent FollowerFromJson(ComponentLoadContext& ctx, const Json::Value& j);
        Json::Value ToJson(const GroundShapeComponent& shape);
        GroundShapeComponent ShapeFromJson(ComponentLoadContext& ctx, const Json::Value& j);
        Json::Value ToJson(const GroundPaintComponent& paint);
        GroundPaintComponent PaintFromJson(ComponentLoadContext& ctx, const Json::Value& j);
    }
}
