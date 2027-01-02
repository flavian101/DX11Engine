#pragma once
// The first step of ScatterGenerator: where on a terrain or a model something may stand, evenly apart and the same every time. What stands there, and whether,
// comes after (ScatterGenerator.cpp). For those two files only.
#include "ScatterGenerator.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

namespace DXEngine::ScatterSpotting
{
    inline uint64_t Mix(uint64_t a, uint64_t b)             // (splitmix64's finish: well spread, the same on every machine)
    {
        uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2));
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    inline float ToUnit(uint64_t bits) { return static_cast<float>(bits >> 40) / 16777216.0f; }

    inline int32_t Cell(float v, float size) { return static_cast<int32_t>(std::floor(v / size)); }
    inline DirectX::XMMATRIX StretchOf(const ScatterSurface& s) { return DirectX::XMLoadFloat3x3(&s.stretch); }

    struct GroundPlan
    {
        float halfWidth = 0.0f, halfDepth = 0.0f;    // metric
        float spacing = 0.0f;
        std::array<int32_t, 4> cells{};
        bool limited = false;
    };
    // The cells to look at for things 'spacing' metres apart (fewer when they would be too many).
    GroundPlan PlanGround(const ScatterInputs& in, const ScatterSurface& surface, float spacing);
    std::shared_ptr<const ScatterSpots> SpotsOnGround(uint64_t key, const GroundPlan& plan, const std::function<bool()>& stop);
    // Of a model's triangles, as large as it stands there.
    double AreaOf(const ScatterSurface& surface);
    std::shared_ptr<const ScatterSpots> SpotsOnModel(uint64_t key, const ScatterSurface& surface, float spacing);
}
