#pragma once
#include "scene/Uuid.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class PathLine;

    // ==================================================================
    // A path: a line through points, and nothing more. It draws nothing and changes nothing. Other parts use it:
    //
    //   GroundShapeComponent    shapes the ground along it, or the area it goes round (a road, a dam, a terrace, a cliff)
    //   GroundPaintComponent    paints the ground along it, or that area, with one of its texture layers
    //   PathFollowerComponent   goes along it (a cart, an animal, a camera on rails)
    //   the Scatter rule        "Distance to objects" measures from it: nothing grows on the road, or only inside an outline
    //
    // The line goes through every point, smoothly, or turns there at once (a corner). Its points have heights of their own: it need not lie
    // on the ground. The numbers of it are PathLine's.
    // ==================================================================
    struct PathPoint
    {
        DirectX::XMFLOAT3 at{ 0.0f, 0.0f, 0.0f };        // relative to its entity
        float width = 1.0f;                              // how wide it is here, times PathComponent::width
        bool  corner = false;
        bool operator==(const PathPoint& o) const { return at.x == o.at.x && at.y == o.at.y && at.z == o.at.z && width == o.width && corner == o.corner; }
    };

    // The line as it lies in the world, made when it is first asked for (Paths::LineOf). A copy makes its own.
    struct PathRuntime
    {
        std::shared_ptr<const PathLine> line;
        uint64_t madeFrom = 0;
        PathRuntime() = default;
        PathRuntime(const PathRuntime&) {}
        PathRuntime& operator=(const PathRuntime&) { line.reset(); madeFrom = 0; return *this; }
    };

    struct PathComponent
    {
        static constexpr size_t kMostPoints = 1000;
        static constexpr float kWidest = 1000.0f;

        std::vector<PathPoint> points;
        float width = 4.0f;                              // metres, from side to side (the size of the entity does not change it)
        bool  closed = false;                            // the last point goes on to the first: a round, or the outline of an area

        PathRuntime runtime;
    };

    // ------------------------------------------------------------------
    // Goes along a path while the game runs. It starts 'start' metres from the beginning, and goes for ever, there and back, or once.
    // ------------------------------------------------------------------
    enum class PathEnd : uint8_t { Stop, Back, Again };        // Again: from the beginning (on a closed path that is simply round and round)

    struct PathFollowerRuntime
    {
        bool  started = false;
        float time = 0.0f;                               // seconds of the way it has gone
        bool  out = false;                               // with a Trigger: on its way to the end, or there
        float alone = 0.0f;                              // with a Trigger: seconds since the last one left it
        float yaw = 0.0f, pitch = 0.0f;                  // which way it looks, radians
        PathFollowerRuntime() = default;
        PathFollowerRuntime(const PathFollowerRuntime&) {}
        PathFollowerRuntime& operator=(const PathFollowerRuntime&) { started = false; time = 0.0f; out = false; alone = 0.0f; yaw = pitch = 0.0f; return *this; }
    };

    struct PathFollowerComponent
    {
        Uuid    path{};                                  // the entity with the PathComponent. Null or gone: it stays where it is
        float   speed = 2.0f;                            // metres a second
        float   start = 0.0f;                            // metres along the path
        bool    backwards = false;                       // from the end to the beginning
        PathEnd atEnd = PathEnd::Again;
        float   ease = 0.0f;                             // seconds to get going and to come to rest (not with Again)

        float   side = 0.0f, up = 0.0f;                  // metres beside the line (to its right) and above it
        bool    onGround = false;                        // on the ground below or above the line, 'up' metres over it

        bool    turns = true;                            // looks where it goes; else it keeps the way it stands
        bool    level = true;                            // ... but not up and down with the slope
        float   turnSpeed = 240.0f;                      // degrees a second at most (0 = at once)
        float   yaw = 0.0f;                              // degrees: for a model that was not made looking along +Z

        // As a Mover's: an entity with a TriggerComponent (null: it goes by itself). It goes once somebody is in it. With Back it goes back
        // 'stay' seconds after the last one left; otherwise it goes on.
        Uuid    trigger{};
        float   stay = 1.0f;

        PathFollowerRuntime runtime;
    };
}
