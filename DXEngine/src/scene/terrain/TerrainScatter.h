#pragma once
#include "scene/terrain/Heightfield.h"
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // One thing to place on the ground (a tree, a rock): where, which way it faces, how big.
    struct ScatterPoint
    {
        float x, y, z;      // y is the ground height at (x, z)
        float yawDegrees;   // random turn around the vertical axis, so copies do not look alike
        float scale;        // 1 = the model's own size
    };

    struct ScatterSettings
    {
        uint32_t seed = 1;
        uint32_t count = 100;           // how many to try to place; fewer come back if the area is too crowded
        float minDistance = 4.0f;       // metres between two points (their centres)
        float maxSlopeDegrees = 30.0f;  // steeper ground gets nothing: trees do not grow on cliffs
        float minScale = 0.8f, maxScale = 1.3f;
        float edgeMargin = 2.0f;        // metres kept free along the border of the terrain
    };

    // Random points on the terrain that respect the settings. Deterministic: same terrain + same settings = same points.
    // Tries each candidate once, so the cost is bounded (count * attempts, never an endless search).
    std::vector<ScatterPoint> ScatterOnTerrain(const Heightfield& terrain, const ScatterSettings& settings);
}
