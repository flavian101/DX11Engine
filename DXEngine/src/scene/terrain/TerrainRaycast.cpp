#include "dxpch.h"
#include "scene/terrain/TerrainRaycast.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::TerrainRaycast
{
    bool Cast(const Heightfield& ground, float ox, float oy, float oz, float dx, float dy, float dz, float maxT, float& t, bool throughHoles)
    {
        const float halfW = ground.Width() * 0.5f, halfD = ground.Depth() * 0.5f;

        // 1. the part of the ray that is over the grid: slab test in x and z (the height is not bounded, see the loop)
        float tNear = 0.0f, tFar = maxT;
        const float origin[2] = { ox, oz }, dir[2] = { dx, dz }, half[2] = { halfW, halfD };
        for (int a = 0; a < 2; ++a)
        {
            if (std::fabs(dir[a]) < 1e-12f)
            {
                if (origin[a] < -half[a] || origin[a] > half[a]) return false;
                continue;
            }
            float t0 = (-half[a] - origin[a]) / dir[a], t1 = (half[a] - origin[a]) / dir[a];
            if (t0 > t1) std::swap(t0, t1);
            tNear = std::max(tNear, t0);
            tFar = std::min(tFar, t1);
            if (tNear > tFar) return false;
        }

        const auto above = [&](float at) { return (oy + at * dy) - ground.HeightAt(ox + at * dx, oz + at * dz); };

        // 2. walk along it, half a sample at a time (a bilinear surface cannot be crossed twice inside half a cell without a sample between)
        const float horizontal = std::sqrt(dx * dx + dz * dz);
        float step;
        if (horizontal < 1e-9f)
        {
            // straight up or down: only one column of ground is under the ray, and the start is the only place to look from
            const float h = above(tNear);
            if (throughHoles && ground.HoleAt(ox, oz)) return false;
            if (h > 0.0f && dy < 0.0f) { t = tNear + h / -dy; return t <= tFar; }
            return false;
        }
        step = 0.5f * ground.Spacing() / horizontal;

        float previous = tNear;
        if (above(previous) < 0.0f) return false;                 // starts under the ground
        for (float at = tNear + step;; at += step)
        {
            const bool last = at >= tFar;
            if (last) at = tFar;
            if (above(previous) >= 0.0f && above(at) <= 0.0f)
            {
                // between 'previous' (above) and 'at' (on or below): halve the gap until it is a hair wide
                float lo = previous, hi = at;
                for (int i = 0; i < 20; ++i)
                {
                    const float mid = 0.5f * (lo + hi);
                    (above(mid) > 0.0f ? lo : hi) = mid;
                }
                t = 0.5f * (lo + hi);
                if (!throughHoles || !ground.HoleAt(ox + t * dx, oz + t * dz)) return true;      // through the hole: the ray goes on
            }
            if (last) return false;
            previous = at;
        }
    }
}
