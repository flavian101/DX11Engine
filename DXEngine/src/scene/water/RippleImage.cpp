#include "dxpch.h"
#include "RippleImage.h"
#include <algorithm>
#include <cmath>
#include <random>

namespace DXEngine
{
    using namespace DirectX;

    std::vector<PackedVector::XMHALF2> RippleImage::Slopes()
    {
        constexpr int n = static_cast<int>(kSize);
        std::vector<XMFLOAT2> now(static_cast<size_t>(n) * n, XMFLOAT2(0.0f, 0.0f));
        std::minstd_rand dice(7);                                   // (the same everywhere: std's distributions are not)
        const auto chance = [&] { return static_cast<float>(dice() % 65536u) / 65536.0f; };
        constexpr int kWaves = 64;
        for (int i = 0; i < kWaves; ++i)
        {
            // from long to short, each a whole number of times into the square both ways; half of them within 30 degrees of the wind
            const float many = kLongest * std::pow(static_cast<float>(kShortest) / kLongest, (i + chance()) / kWaves);
            const float side = 2.0f * chance() - 1.0f, angle = 1.35f * side * std::sqrt(std::fabs(side));
            const int mx = static_cast<int>(std::lround(many * std::cos(angle))), mz = static_cast<int>(std::lround(many * std::sin(angle)));
            const float length = std::hypot(static_cast<float>(mx), static_cast<float>(mz));
            if (length < 1.0f) continue;
            // crests narrower than troughs, so the light catches lines and not dots
            float along[kSize];
            for (int t = 0; t < n; ++t)
            {
                const float at = XM_2PI * t / n, top = 0.5f + 0.5f * std::sin(at);
                along[t] = top * std::cos(at);
            }
            const float steep = std::pow(length, -0.3f);
            const uint32_t from = static_cast<uint32_t>(chance() * n), stepX = static_cast<uint32_t>(mx), stepZ = static_cast<uint32_t>(mz);      // (round the circle: below 0 is as good)
            for (uint32_t z = 0; z < kSize; ++z)
                for (uint32_t x = 0; x < kSize; ++x)
                {
                    const float rise = steep * along[(from + x * stepX + z * stepZ) % kSize];
                    XMFLOAT2& s = now[static_cast<size_t>(z) * kSize + x];
                    s.x += rise * mx / length;
                    s.y += rise * mz / length;
                }
        }
        double squares = 0.0;
        for (const XMFLOAT2& s : now) squares += static_cast<double>(s.x) * s.x + static_cast<double>(s.y) * s.y;
        const float scale = 1.0f / static_cast<float>(std::sqrt(squares / now.size()));
        for (XMFLOAT2& s : now) { s.x *= scale; s.y *= scale; }

        std::vector<PackedVector::XMHALF2> texels;
        for (int size = n;; size /= 2)
        {
            for (const XMFLOAT2& s : now) texels.emplace_back(s.x, s.y);
            if (size == 1) return texels;
            std::vector<XMFLOAT2> half(static_cast<size_t>(size / 2) * (size / 2));
            for (int z = 0; z < size / 2; ++z)
                for (int x = 0; x < size / 2; ++x)
                {
                    const XMFLOAT2 &a = now[static_cast<size_t>(2 * z) * size + 2 * x], &b = now[static_cast<size_t>(2 * z) * size + 2 * x + 1];
                    const XMFLOAT2 &c = now[static_cast<size_t>(2 * z + 1) * size + 2 * x], &d = now[static_cast<size_t>(2 * z + 1) * size + 2 * x + 1];
                    half[static_cast<size_t>(z) * (size / 2) + x] = { 0.25f * (a.x + b.x + c.x + d.x), 0.25f * (a.y + b.y + c.y + d.y) };
                }
            now = std::move(half);
        }
    }
}
