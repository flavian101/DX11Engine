#include "dxpch.h"
#include "WaterImages.h"
#include "core/JobSystem.h"
#include <DirectXMath.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>

namespace DXEngine
{
    using namespace DirectX;

    namespace WaterImages
    {
        const float kDetailLost[kLevels] = { 0.0f, 0.024f, 0.100f, 0.280f, 0.538f, 0.841f, 0.982f, 1.0f, 1.0f };
        const float kLeastLight[kLevels] = { 0.420f, 0.443f, 0.487f, 0.580f, 0.733f, 0.862f, 0.930f, 0.980f, 1.0f };
        const float kRippleLost[kLevels] = { 0.0f, 0.050f, 0.192f, 0.430f, 0.703f, 0.935f, 0.998f, 1.0f, 1.0f };
    }

    namespace
    {
        constexpr int n = static_cast<int>(WaterImages::kSize);
        using Plane = std::vector<float>;

        int Wrapped(int i, int size) { i %= size; return i < 0 ? i + size : i; }
        float Smooth(float t) { return t * t * (3.0f - 2.0f * t); }
        uint32_t Mixed(uint32_t x, uint32_t y, uint32_t seed)
        {
            uint32_t h = x * 0x8da6b343u + y * 0xd8163841u + seed * 0xcb1ab31fu;
            h = (h ^ (h >> 13)) * 0x5bd1e995u;
            return h ^ (h >> 15);
        }
        float Chance(uint32_t x, uint32_t y, uint32_t seed) { return static_cast<float>(Mixed(x, y, seed) & 0xffffffu) / 16777216.0f; }

        template <class Make> Plane Filled(Make make)
        {
            Plane out(static_cast<size_t>(n) * n);
            JobSystem::Get().ParallelFor(static_cast<size_t>(n), [&](size_t y)
            {
                for (int x = 0; x < n; ++x) out[y * n + x] = make(x, static_cast<int>(y));
            });
            return out;
        }

        // Smooth noise 0..1 that repeats after 'across' x 'up' cells; u and v go once round in 0..1.
        float Noise(float u, float v, int across, int up, uint32_t seed)
        {
            const float x = u * across, y = v * up;
            const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
            const float s = Smooth(x - i), t = Smooth(y - j);
            const auto at = [&](int a, int b) { return Chance(static_cast<uint32_t>(Wrapped(a, across)), static_cast<uint32_t>(Wrapped(b, up)), seed); };
            return (at(i, j) * (1.0f - s) + at(i + 1, j) * s) * (1.0f - t) + (at(i, j + 1) * (1.0f - s) + at(i + 1, j + 1) * s) * t;
        }
        float Clouds(float u, float v, int across, int up, int octaves, uint32_t seed)
        {
            float sum = 0.0f, much = 1.0f, all = 0.0f;
            for (int o = 0; o < octaves; ++o, much *= 0.55f)
            {
                sum += much * Noise(u, v, across << o, up << o, seed + static_cast<uint32_t>(o));
                all += much;
            }
            return sum / all;
        }

        // How far it is from the border between the cells of the two nearest of 'cells' x 'cells' scattered points: 0 on the border.
        float ToBorder(float u, float v, int cells, uint32_t seed)
        {
            const float x = u * cells, y = v * cells;
            const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
            float first = 9.0f, second = 9.0f;
            for (int b = j - 1; b <= j + 1; ++b)
                for (int a = i - 1; a <= i + 1; ++a)
                {
                    const uint32_t ca = static_cast<uint32_t>(Wrapped(a, cells)), cb = static_cast<uint32_t>(Wrapped(b, cells));
                    const float d = std::hypot(a + Chance(ca, cb, seed) - x, b + Chance(ca, cb, seed + 1u) - y);
                    if (d < first) { second = first; first = d; }
                    else second = std::min(second, d);
                }
            return second - first;
        }

        // Each number replaced by its place in the order: spread evenly over 0..1.
        void SpreadEvenly(Plane& p)
        {
            std::vector<uint32_t> order(p.size());
            std::iota(order.begin(), order.end(), 0u);
            std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return p[a] != p[b] ? p[a] < p[b] : a < b; });
            for (size_t i = 0; i < order.size(); ++i) p[order[i]] = (static_cast<float>(i) + 0.5f) / static_cast<float>(order.size());
        }

        void ScaleToOne(Plane& x, Plane& y)
        {
            double squares = 0.0;
            for (size_t i = 0; i < x.size(); ++i) squares += static_cast<double>(x[i]) * x[i] + static_cast<double>(y[i]) * y[i];
            const float scale = 1.0f / static_cast<float>(std::sqrt(std::max(squares / static_cast<double>(x.size()), 1e-12)));
            for (float& f : x) f *= scale;
            for (float& f : y) f *= scale;
        }

        uint8_t Byte(float f) { return static_cast<uint8_t>(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f)); }

        // Four planes of 0..1, and every smaller level of them
        std::vector<WaterImages::Texel> Packed(std::array<Plane, 4> planes)
        {
            std::vector<WaterImages::Texel> texels;
            texels.reserve(static_cast<size_t>(n) * n * 4 / 3 + 1);
            for (int size = n;; size /= 2)
            {
                for (size_t i = 0; i < planes[0].size(); ++i)
                    texels.push_back({ Byte(planes[0][i]), Byte(planes[1][i]), Byte(planes[2][i]), Byte(planes[3][i]) });
                if (size == 1) return texels;
                const int half = size / 2;
                for (Plane& p : planes)
                {
                    Plane next(static_cast<size_t>(half) * half);
                    for (int y = 0; y < half; ++y)
                        for (int x = 0; x < half; ++x)
                        {
                            const size_t a = static_cast<size_t>(2 * y) * size + 2 * x, b = a + size;
                            next[static_cast<size_t>(y) * half + x] = 0.25f * (p[a] + p[a + 1] + p[b] + p[b + 1]);
                        }
                    p = std::move(next);
                }
            }
        }
    }

    std::vector<WaterImages::Texel> WaterImages::Detail()
    {
        // ---- the ripples: waves that go every way, from long to short, each a whole number of times into the square both ways
        struct Wave { int x, y; uint32_t from; float steep, length; };
        std::vector<Wave> waves;
        std::minstd_rand dice(11);                                      // (the same everywhere: std's distributions are not)
        const auto chance = [&] { return static_cast<float>(dice() % 65536u) / 65536.0f; };
        constexpr int kWaves = 72;
        for (int i = 0; i < kWaves; ++i)
        {
            const float many = 3.0f * std::pow(28.0f / 3.0f, (i + chance()) / kWaves);
            const float angle = XM_2PI * (static_cast<float>(i) * 0.61803399f + 0.08f * chance());      // (the golden angle: no way is left out)
            Wave w{ static_cast<int>(std::lround(many * std::cos(angle))), static_cast<int>(std::lround(many * std::sin(angle))), static_cast<uint32_t>(chance() * n), 0.0f, 0.0f };
            w.length = std::hypot(static_cast<float>(w.x), static_cast<float>(w.y));
            if (w.length < 1.0f) continue;
            w.steep = std::pow(w.length, -0.35f);
            waves.push_back(w);
        }
        float along[n], up[n];
        for (int t = 0; t < n; ++t)
        {
            const float at = XM_2PI * t / n, top = 0.5f + 0.5f * std::sin(at);
            along[t] = top * std::cos(at);                              // crests narrower than troughs
            up[t] = top * top;
        }
        Plane slopeX(static_cast<size_t>(n) * n), slopeY(slopeX), height(slopeX);
        JobSystem::Get().ParallelFor(static_cast<size_t>(n), [&](size_t y)
        {
            for (int x = 0; x < n; ++x)
            {
                float sx = 0.0f, sy = 0.0f, h = 0.0f;
                for (const Wave& w : waves)
                {
                    const uint32_t at = (w.from + static_cast<uint32_t>(x) * static_cast<uint32_t>(w.x) + static_cast<uint32_t>(y) * static_cast<uint32_t>(w.y)) % kSize;
                    sx += w.steep * along[at] * w.x / w.length;
                    sy += w.steep * along[at] * w.y / w.length;
                    h  += w.steep * up[at] / w.length;
                }
                slopeX[y * n + x] = sx;
                slopeY[y * n + x] = sy;
                height[y * n + x] = h;
            }
        });
        ScaleToOne(slopeX, slopeY);

        // ---- foam: threads between bubbles, large ones and small ones, thicker in some patches than in others
        Plane foam = Filled([](int x, int y)
        {
            const float u = (x + 0.5f) / n, v = (y + 0.5f) / n;
            const float bu = u + 0.035f * (Clouds(u, v, 5, 5, 3, 21u) - 0.5f) * 2.0f, bv = v + 0.035f * (Clouds(u, v, 5, 5, 3, 31u) - 0.5f) * 2.0f;
            return 0.75f * Clouds(u, v, 4, 4, 4, 41u) - 0.55f * std::min(ToBorder(bu, bv, 9, 51u), 0.6f) - 0.30f * std::min(ToBorder(bu, bv, 23, 61u), 0.6f);
        });
        SpreadEvenly(foam);

        // ---- light on the bed: rays through every part of the surface, bent by its slope (a wide surface: only the longer ripples gather any)
        Plane bed(static_cast<size_t>(n) * n, 0.0f);
        Plane wideX(slopeX.size()), wideY(slopeX.size());
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
            {
                float sx = 0.0f, sy = 0.0f;
                for (int b = -3; b <= 3; ++b)
                    for (int a = -3; a <= 3; ++a)
                    {
                        const size_t i = static_cast<size_t>(Wrapped(y + b, n)) * n + Wrapped(x + a, n);
                        sx += slopeX[i];
                        sy += slopeY[i];
                    }
                wideX[static_cast<size_t>(y) * n + x] = sx / 49.0f;
                wideY[static_cast<size_t>(y) * n + x] = sy / 49.0f;
            }
        constexpr float kBends = 7.5f;                                  // texels a slope of 1 moves the light
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                for (int s = 0; s < 9; ++s)
                {
                    const float fx = (s % 3) / 3.0f, fy = (s / 3) / 3.0f;
                    const size_t i = static_cast<size_t>(y) * n + x, right = static_cast<size_t>(y) * n + Wrapped(x + 1, n), above = static_cast<size_t>(Wrapped(y + 1, n)) * n + x;
                    const float sx = wideX[i] + (wideX[right] - wideX[i]) * fx + (wideX[above] - wideX[i]) * fy;
                    const float sy = wideY[i] + (wideY[right] - wideY[i]) * fx + (wideY[above] - wideY[i]) * fy;
                    const float px = x + fx - sx * kBends, py = y + fy - sy * kBends;
                    const int ix = static_cast<int>(std::floor(px)), iy = static_cast<int>(std::floor(py));
                    const float rx = px - ix, ry = py - iy;
                    const auto add = [&](int a, int b, float w) { bed[static_cast<size_t>(Wrapped(b, n)) * n + Wrapped(a, n)] += w / 9.0f; };
                    add(ix, iy, (1 - rx) * (1 - ry)); add(ix + 1, iy, rx * (1 - ry)); add(ix, iy + 1, (1 - rx) * ry); add(ix + 1, iy + 1, rx * ry);
                }

        for (float& f : slopeX) f = 0.5f + 0.5f * f / kMostSlope;
        for (float& f : slopeY) f = 0.5f + 0.5f * f / kMostSlope;
        // (cut off where it is brightest, and still 1 on average)
        for (int i = 0; i < 6; ++i)
        {
            double sum = 0.0;
            for (const float f : bed) sum += std::min(f, kMostLight);
            for (float& f : bed) f *= static_cast<float>(static_cast<double>(bed.size()) / std::max(sum, 1e-6));
        }
        for (float& f : bed) f = std::min(f, kMostLight) / kMostLight;
        return Packed({ std::move(slopeX), std::move(slopeY), std::move(foam), std::move(bed) });
    }

    std::vector<WaterImages::Texel> WaterImages::Fall()
    {
        // ---- clumps: a round head below, a tail that thins out above; larger v is further up
        struct Clump { float u, v, wide, tall, much; };
        std::vector<Clump> clumps;
        for (uint32_t i = 0; i < 130; ++i)
        {
            const float big = Chance(i, 2, 77u) * Chance(i, 2, 77u);
            clumps.push_back({ Chance(i, 0, 77u), Chance(i, 1, 77u), 0.012f + 0.045f * big, 0.05f + 0.15f * big, 0.55f + 0.45f * Chance(i, 3, 77u) });
        }
        Plane shape = Filled([&](int x, int y)
        {
            const float v = (y + 0.5f) / n;
            // their outlines waver
            const float u = (x + 0.5f) / n + 0.012f * (Clouds((x + 0.5f) / n, v, 16, 16, 2, 91u) - 0.5f) * 2.0f;
            float most = 0.0f;
            for (const Clump& c : clumps)
            {
                float du = u - c.u, dv = v - c.v;
                du -= std::round(du);
                dv -= std::floor(dv + 0.3f);                            // -0.3 .. 0.7: the head's lower half, then the tail
                float here;
                if (dv < 0.0f)
                    here = std::exp(-(du * du) / (c.wide * c.wide) - (dv * dv) / (0.25f * c.wide * c.wide));
                else
                {
                    const float t = dv / c.tall;
                    if (t >= 1.0f) continue;
                    const float wide = c.wide * (1.0f - 0.55f * t);
                    here = std::pow(1.0f - t, 1.6f) * std::exp(-(du * du) / (wide * wide));
                }
                most = std::max(most, here * c.much);
            }
            return std::clamp(0.8f * most + 0.45f * (Clouds((x + 0.5f) / n, v, 16, 6, 4, 13u) - 0.35f), 0.0f, 1.0f);
        });
        Plane noise = Filled([](int x, int y) { return Clouds((x + 0.5f) / n, (y + 0.5f) / n, 12, 6, 4, 5u); });
        // (value noise keeps to the middle: drawn out to 0..1)
        const auto [low, high] = std::minmax_element(noise.begin(), noise.end());
        const float from = *low, range = std::max(*high - *low, 1e-3f);
        for (float& f : noise) f = (f - from) / range;

        const Plane across = Filled([&](int x, int y) { return 0.5f + 1.5f * (shape[static_cast<size_t>(y) * n + Wrapped(x + 1, n)] - shape[static_cast<size_t>(y) * n + Wrapped(x - 1, n)]); });
        const Plane upwards = Filled([&](int x, int y) { return 0.5f + 1.5f * (shape[static_cast<size_t>(Wrapped(y + 1, n)) * n + x] - shape[static_cast<size_t>(Wrapped(y - 1, n)) * n + x]); });
        return Packed({ std::move(shape), std::move(noise), across, upwards });
    }
}
