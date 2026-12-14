#pragma once
#include "scene/Components.h"
#include <DirectXMath.h>
#include <functional>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // What a river is between the few places its course goes through: a smooth, wandering line that runs downhill, with a width,
    // a depth, a speed and a foam at every step. Riffles where the ground steepens, falls where it drops, a pool under each fall,
    // the deep side on the outside of bends. Numbers only: the mesh and the digging are made from it (TerrainWater).
    // ==================================================================
    struct RiverNode
    {
        DirectX::XMFLOAT3 centre{};      // world, at the water's surface
        DirectX::XMFLOAT2 side{};        // unit, level (x, z): across the river
        float half = 1.0f;               // half the width
        float depth = 1.0f;
        float thalweg = 0.0f;            // metres towards 'side' where the bed is deepest
        float speed = 1.0f;              // 1 = calm, more where it is steep
        float foam = 0.0f;               // 0..1
        float slope = 0.0f;              // metres down a metre along
        float along = 0.0f;              // metres from the source
    };

    struct RiverShape
    {
        std::vector<RiverNode> nodes;    // source to mouth
        std::vector<size_t> pointNode;   // for each point of the component (its order), the node there
        bool reversed = false;           // the water runs from the last point to the first
    };

    // The height of the ground at (x, z) of the world; false where there is none.
    using GroundFunction = std::function<bool(float x, float z, float& height)>;

    // 'origin' is where the river's entity is. Empty with fewer than two places apart, or none of them over ground.
    RiverShape ShapeRiver(const RiverComponent& river, const DirectX::XMFLOAT3& origin, const GroundFunction& ground);
}
