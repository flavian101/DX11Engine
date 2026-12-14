#include "dxpch.h"
#include "scene/terrain/TerrainScatter.h"
#include <algorithm>
#include <cmath>
#include <random>

namespace DXEngine
{
    std::vector<ScatterPoint> ScatterOnTerrain(const Heightfield& terrain, const ScatterSettings& s)
    {
        std::vector<ScatterPoint> placed;
        placed.reserve(s.count);

        // mt19937 itself is specified exactly by the standard (the distributions are not), so the points are the same on every compiler
        std::mt19937 rng(s.seed);
        auto unit = [&rng]() { return static_cast<float>(rng() & 0xFFFFFFu) / 16777216.0f; };   // [0, 1)

        const float halfW = terrain.Width() * 0.5f - s.edgeMargin;
        const float halfD = terrain.Depth() * 0.5f - s.edgeMargin;
        if (halfW <= 0.0f || halfD <= 0.0f) return placed;

        const float minSlopeNormalY = std::cos(s.maxSlopeDegrees * 3.14159265f / 180.0f);   // flat ground has normal.y = 1
        const float minDistSq = s.minDistance * s.minDistance;
        const uint32_t attempts = s.count * 20u;                                              // bounded: a crowded area just gives fewer points

        for (uint32_t i = 0; i < attempts && placed.size() < s.count; ++i)
        {
            const float x = (unit() * 2.0f - 1.0f) * halfW;
            const float z = (unit() * 2.0f - 1.0f) * halfD;
            const float yaw = unit() * 360.0f;
            const float scale = s.minScale + (s.maxScale - s.minScale) * unit();

            float nx, ny, nz;
            terrain.NormalAt(x, z, nx, ny, nz);
            if (ny < minSlopeNormalY || terrain.HoleAt(x, z)) continue;                                               // too steep

            bool tooClose = false;
            for (const ScatterPoint& p : placed)                                              // O(n^2): fine for hundreds, a grid is the upgrade for thousands
            {
                const float dx = p.x - x, dz = p.z - z;
                if (dx * dx + dz * dz < minDistSq) { tooClose = true; break; }
            }
            if (tooClose) continue;

            placed.push_back({ x, terrain.HeightAt(x, z), z, yaw, scale });
        }
        return placed;
    }
}
