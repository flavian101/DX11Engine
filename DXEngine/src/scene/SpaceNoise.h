#pragma once
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

// ============================================================================
// SpaceNoise: noise in space, the same for the same place and seed on every machine. What rocks (scene/rock) and cliffs (scene/terrain/CliffShape)
// are shaped with.
// ============================================================================
namespace DXEngine::SpaceNoise
{
    inline uint32_t Hash(int x, int y, int z, uint32_t seed)
    {
        uint32_t h = seed * 0x9E3779B1u ^ static_cast<uint32_t>(x) * 0x85EBCA77u ^ static_cast<uint32_t>(y) * 0xC2B2AE3Du
                   ^ static_cast<uint32_t>(z) * 0x27D4EB2Fu;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
        return h;
    }
    inline float Unit(uint32_t h) { return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f; }

    // -1 .. 1, smooth between whole-number corners
    inline float Value(const DirectX::XMFLOAT3& p, uint32_t seed)
    {
        const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
        const int x = static_cast<int>(fx), y = static_cast<int>(fy), z = static_cast<int>(fz);
        const auto fade = [](float t) { return t * t * (3.0f - 2.0f * t); };
        const float u = fade(p.x - fx), v = fade(p.y - fy), w = fade(p.z - fz);
        const auto across = [&](int dy, int dz)
        {
            const float a = Unit(Hash(x, y + dy, z + dz, seed)) * 2.0f - 1.0f, b = Unit(Hash(x + 1, y + dy, z + dz, seed)) * 2.0f - 1.0f;
            return a + (b - a) * u;
        };
        const float a = across(0, 0), b = across(1, 0), c = across(0, 1), d = across(1, 1);
        const float lower = a + (b - a) * v, upper = c + (d - c) * v;
        return lower + (upper - lower) * w;
    }

    // octaves of Value, each twice as fine and half as strong: -1 .. 1
    inline float Fbm(const DirectX::XMFLOAT3& p, int octaves, uint32_t seed)
    {
        float sum = 0.0f, amplitude = 1.0f, total = 0.0f, scale = 1.0f;
        for (int o = 0; o < octaves; ++o)
        {
            sum += amplitude * Value({ p.x * scale, p.y * scale, p.z * scale }, seed + static_cast<uint32_t>(o) * 1013u);
            total += amplitude;
            amplitude *= 0.5f;
            scale *= 2.03f;
        }
        return sum / total;
    }

    // Cells (Worley), one point a cell, scattered. 'border': how far from the line between the two nearest cells, 0 on it. 'cell': a number that
    // is the nearest one's own, 'from': from its point to here.
    struct CellAt { float border; uint32_t cell; DirectX::XMFLOAT3 from; };
    inline CellAt Cells(const DirectX::XMFLOAT3& p, uint32_t seed)
    {
        const int x = static_cast<int>(std::floor(p.x)), y = static_cast<int>(std::floor(p.y)), z = static_cast<int>(std::floor(p.z));
        // the cell it is in first, and none whose nearest side is further away than the two nearest points so far
        constexpr int kOrder[3] = { 0, -1, 1 };
        const float fx = p.x - static_cast<float>(x), fy = p.y - static_cast<float>(y), fz = p.z - static_cast<float>(z);
        const float sideX[3] = { 0.0f, fx * fx, (1.0f - fx) * (1.0f - fx) }, sideY[3] = { 0.0f, fy * fy, (1.0f - fy) * (1.0f - fy) }, sideZ[3] = { 0.0f, fz * fz, (1.0f - fz) * (1.0f - fz) };
        float first = 1e9f, second = 1e9f;
        CellAt at{};
        for (int c = 0; c < 3; ++c)
            for (int b = 0; b < 3; ++b)
                for (int a = 0; a < 3; ++a)
                {
                    if ((sideX[a] + sideY[b] + sideZ[c]) * 0.9999f > second) continue;
                    const int dx = kOrder[a], dy = kOrder[b], dz = kOrder[c];
                    const uint32_t h = Hash(x + dx, y + dy, z + dz, seed);
                    const DirectX::XMFLOAT3 d{ static_cast<float>(x + dx) + Unit(h) - p.x, static_cast<float>(y + dy) + Unit(h * 747796405u + 1u) - p.y,
                                               static_cast<float>(z + dz) + Unit(h * 2891336453u + 7u) - p.z };
                    const float distance = d.x * d.x + d.y * d.y + d.z * d.z;
                    if (distance < first) { second = first; first = distance; at.cell = h; at.from = { -d.x, -d.y, -d.z }; }
                    else if (distance < second) second = distance;
                }
        at.border = std::sqrt(second) - std::sqrt(first);
        return at;
    }
    inline float CellBorder(const DirectX::XMFLOAT3& p, uint32_t seed) { return Cells(p, seed).border; }
}
