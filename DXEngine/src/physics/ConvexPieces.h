#pragma once
// ============================================================================
// ConvexPieces: a model cut into a few pieces that each have (nearly) no hollow, so that something which falls keeps its shape. A
// physics library can only push convex things about; one tight wrap round a statue with raised arms on a wide base is a cone. A dozen
// wraps, one round the base, one round the body, one round each arm, are a statue.
//
// How: the model is filled with small cubes. The piece with the most air inside its wrap is cut in two by the plane that leaves the
// least (what a cut separates, two arms say, become pieces of their own), again and again; then pieces that are as good as one are put
// together. The cubes only decide where to cut: each piece's points are the model's own, cut off exactly at the planes.
//
// Pure (no scene, no GPU), any thread. It takes from a few milliseconds to a second: keep the result (ShapeCache does).
// ============================================================================
#include <DirectXMath.h>
#include <cstddef>
#include <vector>

namespace DXEngine
{
    namespace ConvexPieces
    {
        struct Settings
        {
            size_t mostPieces = 16;
            size_t cubes = 30'000;               // the box round the model is divided into about this many
            float  air = 0.02f;                  // a piece is good enough when the air in its wrap is less than this share of the whole model's wrap
        };

        // 'corners': triangles, three points each. One set of points per piece (wrap each: PhysicsShapes::Hull); a model without hollows is
        // one piece. Empty when there is nothing to cut (no triangles, or a size of nothing).
        std::vector<std::vector<DirectX::XMFLOAT3>> Split(const std::vector<DirectX::XMFLOAT3>& corners, const Settings& settings = {});
    }
}
