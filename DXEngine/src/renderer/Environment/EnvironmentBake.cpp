// (no dxpch.h on purpose: nothing here needs the engine, so it also builds in the GPU-free tests)
#include "EnvironmentBake.h"
#include <algorithm>
#include <cstring>
#include <thread>

namespace DXEngine::EnvBake
{
    // ------------------------------------------------------------------ cube images
    int MipCountFor(int size)
    {
        int count = 1;
        while ((size >> count) > 0) ++count;
        return count;
    }

    CubeImage MakeCube(int size, int mipCount)
    {
        CubeImage cube;
        cube.size = size;
        cube.mipCount = std::max(1, std::min(mipCount, MipCountFor(size)));
        size_t offset = 0;
        for (int m = 0; m < cube.mipCount; ++m)
        {
            cube.mipOffset.push_back(offset);
            offset += size_t(cube.MipSize(m)) * cube.MipSize(m) * 4;
        }
        cube.faceStride = offset;
        cube.data.assign(offset * 6, 0.0f);
        return cube;
    }

    Vec3 FaceTexelDirection(int face, float u, float v)
    {
        const float sc = 2.0f * u - 1.0f, tc = 2.0f * v - 1.0f;      // the cube map table: major axis +- 1, the other two from sc, tc
        switch (face)
        {
        case 0:  return {  1.0f, -tc, -sc };     // +X
        case 1:  return { -1.0f, -tc,  sc };     // -X
        case 2:  return {  sc,  1.0f,  tc };     // +Y
        case 3:  return {  sc, -1.0f, -tc };     // -Y
        case 4:  return {  sc,  -tc,  1.0f };    // +Z
        default: return { -sc,  -tc, -1.0f };    // -Z
        }
    }

    void DirectionToFaceUV(const Vec3& d, int& face, float& u, float& v)
    {
        const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
        float sc, tc, ma;
        if (ax >= ay && ax >= az)      { ma = ax; if (d.x > 0) { face = 0; sc = -d.z; tc = -d.y; } else { face = 1; sc =  d.z; tc = -d.y; } }
        else if (ay >= az)             { ma = ay; if (d.y > 0) { face = 2; sc =  d.x; tc =  d.z; } else { face = 3; sc =  d.x; tc = -d.z; } }
        else                           { ma = az; if (d.z > 0) { face = 4; sc =  d.x; tc = -d.y; } else { face = 5; sc = -d.x; tc = -d.y; } }
        ma = std::max(ma, 1e-20f);
        u = 0.5f * (sc / ma + 1.0f);
        v = 0.5f * (tc / ma + 1.0f);
    }

    namespace
    {
        Vec3 Fetch(const CubeImage& c, int face, int mip, int x, int y)
        {
            const int s = c.MipSize(mip);
            x = std::min(std::max(x, 0), s - 1);
            y = std::min(std::max(y, 0), s - 1);
            const float* t = c.Texel(face, mip, x, y);
            return { t[0], t[1], t[2] };
        }

        Vec3 SampleMip(const CubeImage& c, int face, int mip, float u, float v)
        {
            const float s = float(c.MipSize(mip));
            const float fx = u * s - 0.5f, fy = v * s - 0.5f;
            const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
            const float tx = fx - x0, ty = fy - y0;
            const Vec3 top    = Lerp(Fetch(c, face, mip, x0, y0),     Fetch(c, face, mip, x0 + 1, y0),     tx);
            const Vec3 bottom = Lerp(Fetch(c, face, mip, x0, y0 + 1), Fetch(c, face, mip, x0 + 1, y0 + 1), tx);
            return Lerp(top, bottom, ty);
        }
    }

    Vec3 SampleCube(const CubeImage& cube, const Vec3& dir, float lod)
    {
        int face; float u, v;
        DirectionToFaceUV(dir, face, u, v);
        lod = std::min(std::max(lod, 0.0f), float(cube.mipCount - 1));
        const int m0 = int(std::floor(lod));
        const int m1 = std::min(m0 + 1, cube.mipCount - 1);
        const Vec3 a = SampleMip(cube, face, m0, u, v);
        if (m1 == m0) return a;
        return Lerp(a, SampleMip(cube, face, m1, u, v), lod - m0);
    }

    void BuildMips(CubeImage& cube)
    {
        for (int face = 0; face < 6; ++face)
            for (int m = 1; m < cube.mipCount; ++m)
            {
                const int s = cube.MipSize(m);
                for (int y = 0; y < s; ++y)
                    for (int x = 0; x < s; ++x)
                    {
                        float* out = cube.Texel(face, m, x, y);
                        for (int c = 0; c < 4; ++c)
                            out[c] = 0.25f * (cube.Texel(face, m - 1, 2 * x,     2 * y)[c] + cube.Texel(face, m - 1, 2 * x + 1, 2 * y)[c] +
                                              cube.Texel(face, m - 1, 2 * x, 2 * y + 1)[c] + cube.Texel(face, m - 1, 2 * x + 1, 2 * y + 1)[c]);
                    }
            }
    }

    // ------------------------------------------------------------------ sources
    CubeImage EquirectToCube(const float* rgba, int width, int height, int cubeSize, float rotationY)
    {
        CubeImage cube = MakeCube(cubeSize, MipCountFor(cubeSize));
        if (!rgba || width < 2 || height < 2) return cube;

        const float c = std::cos(rotationY), s = std::sin(rotationY);
        auto texel = [&](int x, int y) -> Vec3
        {
            x = ((x % width) + width) % width;                       // wraps around the horizon
            y = std::min(std::max(y, 0), height - 1);                // clamps at the poles
            const float* p = rgba + (size_t(y) * width + x) * 4;
            return { p[0], p[1], p[2] };
        };

        for (int face = 0; face < 6; ++face)
            for (int y = 0; y < cubeSize; ++y)
                for (int x = 0; x < cubeSize; ++x)
                {
                    Vec3 d = Normalize(FaceTexelDirection(face, (x + 0.5f) / cubeSize, (y + 0.5f) / cubeSize));
                    d = { c * d.x + s * d.z, d.y, -s * d.x + c * d.z };                  // the environment's rotation
                    const float u = 0.5f + std::atan2(d.z, d.x) / (2.0f * kPi);
                    const float v = std::acos(std::min(std::max(d.y, -1.0f), 1.0f)) / kPi;
                    const float fx = u * width - 0.5f, fy = v * height - 0.5f;
                    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                    const float tx = fx - x0, ty = fy - y0;
                    const Vec3 color = Lerp(Lerp(texel(x0, y0), texel(x0 + 1, y0), tx), Lerp(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), tx), ty);
                    float* out = cube.Texel(face, 0, x, y);
                    out[0] = color.x; out[1] = color.y; out[2] = color.z; out[3] = 1.0f;
                }
        BuildMips(cube);
        return cube;
    }

    CubeImage CubeFromFaces(const std::array<const float*, 6>& faces, int faceSize, int cubeSize)
    {
        if (faceSize <= 0 || cubeSize <= 0) return CubeImage();
        CubeImage cube = MakeCube(cubeSize, MipCountFor(cubeSize));
        const float scale = static_cast<float>(faceSize) / static_cast<float>(cubeSize);        // source texels per cube texel
        for (int face = 0; face < 6; ++face)
        {
            const float* src = faces[face];
            for (int y = 0; y < cubeSize; ++y)
                for (int x = 0; x < cubeSize; ++x)
                {
                    float* out = cube.Texel(face, 0, x, y);
                    if (!src) { out[0] = out[1] = out[2] = 0.0f; out[3] = 1.0f; continue; }
                    float rgb[3] = { 0, 0, 0 };
                    if (scale > 1.0f)
                    {
                        // smaller: the average of the source texels this one covers (nothing is skipped, no aliasing)
                        const int x0 = static_cast<int>(std::floor(x * scale)), y0 = static_cast<int>(std::floor(y * scale));
                        const int x1 = std::min(faceSize, std::max(x0 + 1, static_cast<int>(std::ceil((x + 1) * scale))));
                        const int y1 = std::min(faceSize, std::max(y0 + 1, static_cast<int>(std::ceil((y + 1) * scale))));
                        int n = 0;
                        for (int sy = y0; sy < y1; ++sy)
                            for (int sx = x0; sx < x1; ++sx)
                            {
                                const float* t = src + (size_t(sy) * faceSize + sx) * 4;
                                rgb[0] += t[0]; rgb[1] += t[1]; rgb[2] += t[2]; ++n;
                            }
                        for (float& c : rgb) c /= static_cast<float>(n);
                    }
                    else
                    {
                        // same size or larger: bilinear between the four nearest source texels (texel centres)
                        const float fx = std::max(0.0f, (x + 0.5f) * scale - 0.5f), fy = std::max(0.0f, (y + 0.5f) * scale - 0.5f);
                        const int ix = std::min(faceSize - 1, static_cast<int>(fx)), iy = std::min(faceSize - 1, static_cast<int>(fy));
                        const int jx = std::min(faceSize - 1, ix + 1), jy = std::min(faceSize - 1, iy + 1);
                        const float tx = fx - ix, ty = fy - iy;
                        const float* a = src + (size_t(iy) * faceSize + ix) * 4; const float* b = src + (size_t(iy) * faceSize + jx) * 4;
                        const float* c = src + (size_t(jy) * faceSize + ix) * 4; const float* d = src + (size_t(jy) * faceSize + jx) * 4;
                        for (int k = 0; k < 3; ++k)
                            rgb[k] = (a[k] * (1 - tx) + b[k] * tx) * (1 - ty) + (c[k] * (1 - tx) + d[k] * tx) * ty;
                    }
                    out[0] = rgb[0]; out[1] = rgb[1]; out[2] = rgb[2]; out[3] = 1.0f;
                }
        }
        BuildMips(cube);
        return cube;
    }

    void ExpandHighlights(CubeImage& cube, float boost, float knee)
    {
        if (cube.Empty() || !(boost > 1.0f)) return;
        knee = std::min(std::max(knee, 0.0f), 0.99f);
        for (int face = 0; face < 6; ++face)
            for (int y = 0; y < cube.size; ++y)
                for (int x = 0; x < cube.size; ++x)
                {
                    float* t = cube.Texel(face, 0, x, y);
                    const float luminance = 0.2126f * t[0] + 0.7152f * t[1] + 0.0722f * t[2];
                    float s = std::min(std::max((luminance - knee) / (1.0f - knee), 0.0f), 1.0f);
                    s = s * s * (3.0f - 2.0f * s);                       // smoothstep(knee, 1, l)
                    const float scale = 1.0f + (boost - 1.0f) * s * s;
                    t[0] *= scale; t[1] *= scale; t[2] *= scale;
                }
        BuildMips(cube);
    }

    namespace
    {
        // ---- the clouds: sky.hlsli line by line
        float Saturate(float v) { return std::min(std::max(v, 0.0f), 1.0f); }
        float Mix(float a, float b, float t) { return a + (b - a) * t; }
        struct Vec2 { float x, y; };

        uint32_t SkyHash(uint32_t x, uint32_t y)
        {
            uint32_t h = x * 0x9E3779B1u ^ y * 0x85EBCA77u;
            h ^= h >> 15; h *= 0x2C1B3C6Du;
            h ^= h >> 12; h *= 0x297A2D39u;
            return h ^ (h >> 15);
        }
        float SkyUnit(uint32_t h) { return float(h & 0xFFFFFFu) / 16777215.0f; }

        float SkyNoise(Vec2 p)
        {
            const float cx = std::floor(p.x), cy = std::floor(p.y);
            float fx = p.x - cx, fy = p.y - cy;
            fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
            const uint32_t x = uint32_t(int32_t(cx)), y = uint32_t(int32_t(cy));
            return Mix(Mix(SkyUnit(SkyHash(x, y)), SkyUnit(SkyHash(x + 1, y)), fx),
                       Mix(SkyUnit(SkyHash(x, y + 1)), SkyUnit(SkyHash(x + 1, y + 1)), fx), fy);
        }

        // The same, but it repeats after 'period' cells; 'seed' makes it another one.
        float TileNoise(float x, float y, uint32_t period, uint32_t seed)
        {
            const float cx = std::floor(x), cy = std::floor(y);
            float fx = x - cx, fy = y - cy;
            fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
            const uint32_t x0 = uint32_t(cx) % period, y0 = uint32_t(cy) % period, x1 = (x0 + 1) % period, y1 = (y0 + 1) % period, s = seed * 4099u;
            return Mix(Mix(SkyUnit(SkyHash(x0 + s, y0)), SkyUnit(SkyHash(x1 + s, y0)), fx), Mix(SkyUnit(SkyHash(x0 + s, y1)), SkyUnit(SkyHash(x1 + s, y1)), fx), fy);
        }

        float SkyNoise3(const Vec3& p)
        {
            const float z = std::floor(p.z);
            float f = p.z - z;
            f = f * f * (3.0f - 2.0f * f);
            return Mix(SkyNoise({ p.x + z * 37.0f, p.y + z * 17.0f }), SkyNoise({ p.x + (z + 1.0f) * 37.0f, p.y + (z + 1.0f) * 17.0f }), f);
        }
        float SkyFbm3(Vec3 p)
        {
            float sum = 0.0f, amount = 0.5f;
            for (int i = 0; i < 4; ++i)
            {
                sum += amount * SkyNoise3(p);
                p = Vec3(p.y * 2.03f + 11.3f, p.z * 2.03f + 11.3f, p.x * 2.03f + 11.3f);
                amount *= 0.5f;
            }
            return sum / 0.9375f;
        }

        // The glow of the Milky Way towards 'd': a band around the sky, brighter towards its heart, with dust along the middle.
        Vec3 MilkyWay(const ProceduralSky& sky, const Vec3& d)
        {
            const float strength = sky.milkyWay * sky.starBrightness;
            if (strength <= 0.0f || d.y <= -0.02f) return {};
            const Vec3 s(Dot(sky.starFrame[0], d), Dot(sky.starFrame[1], d), Dot(sky.starFrame[2], d));
            const float across = Dot(s, { 0.36f, 0.48f, 0.80f });
            if (std::fabs(across) > 0.6f) return {};
            const float latitude = across + 0.10f * (SkyFbm3(s * 2.5f) - 0.5f);
            const float core = 0.5f + 0.5f * Dot(s, { 0.80f, -0.60f, 0.0f });
            const float width = Mix(0.13f, 0.24f, core * core);
            const float band = std::exp(-latitude * latitude / (width * width));
            const float cloudy = SkyFbm3(s * 6.0f + Vec3(4.0f, 4.0f, 4.0f));
            float dust = Saturate((SkyFbm3(s * 9.0f + Vec3(21.0f, 21.0f, 21.0f)) + 0.25f * std::exp(-latitude * latitude / 0.0035f) - 0.05f - 0.38f) / 0.30f);
            dust = dust * dust * (3.0f - 2.0f * dust);
            const float glow = band * (0.25f + 1.1f * cloudy * cloudy) * (0.35f + 1.3f * core * core) * (1.0f - 0.85f * dust);
            float height = Saturate((d.y + 0.02f) / 0.35f);                      // near the horizon their light crosses more air
            height = height * height * (3.0f - 2.0f * height);
            return Lerp({ 0.55f, 0.68f, 1.0f }, { 1.0f, 0.82f, 0.66f }, Saturate(core * glow * 1.3f)) * (0.17f * glow * strength * height);
        }

        constexpr float kEarth = 6371000.0f, kCloudHeight = 1800.0f, kWispHeight = 8000.0f, kCloudSize = 1700.0f, kCloudDepth = 0.38f;
        constexpr float kShapeTile = 16.0f, kBillowTile = 4.0f;
        constexpr int kCloudSteps = 8;

        // skyNoise.SampleLevel(..): 'channel' at (u, v), repeating, between texels and mips
        float ReadNoise(int channel, float u, float v, float lod)
        {
            const NoiseMap& map = SkyNoiseMap();
            const auto read = [&](int mip)
            {
                const int size = map.size >> mip;
                const float x = (u - std::floor(u)) * size - 0.5f, y = (v - std::floor(v)) * size - 0.5f;
                const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
                const auto at = [&](int i, int j) { return map.data[map.mipOffset[mip] + (size_t(j & (size - 1)) * size + (i & (size - 1))) * 2 + channel]; };
                return Mix(Mix(at(x0, y0), at(x0 + 1, y0), x - x0), Mix(at(x0, y0 + 1), at(x0 + 1, y0 + 1), x - x0), y - y0);
            };
            const int last = int(map.mipOffset.size()) - 1;
            lod = std::min(std::max(lod, 0.0f), float(last));
            const int mip = int(lod);
            return lod > float(mip) ? Mix(read(mip), read(std::min(mip + 1, last)), lod - mip) : read(mip);
        }

        float SkyShell(const Vec3& dir, float height)
        {
            const float b = kEarth * dir.y, c = 2.0f * kEarth * height + height * height;
            return c / (b + std::sqrt(b * b + c));
        }

        float SkyCloudTop(const Vec2& begin, Vec2 p, float lod)
        {
            const float top = Saturate((ReadNoise(0, p.x / kShapeTile, p.y / kShapeTile, lod) - begin.x) * begin.y);
            if (lod < 0.0f || top <= 0.0f) return top;
            const float billows = ReadNoise(1, p.x / kBillowTile, p.y / kBillowTile, lod + std::log2(kShapeTile / kBillowTile));
            return Saturate(top - (1.0f - 0.75f * top) * billows * 0.62f);
        }

        // The smooth part of the sky: what the dome's cube holds.
        Vec3 SkyColor(const ProceduralSky& sky, const Vec3& d, const Vec3& sun, const Vec3& moon)
        {
            // the sun's side of the horizon and the other one
            Vec3 horizon = sky.horizon;
            const float flat = std::sqrt((d.x * d.x + d.z * d.z) * (sun.x * sun.x + sun.z * sun.z));
            if (sky.horizonTurn > 0.0f)
            {
                const float side = flat > 1e-5f ? 0.5f - 0.5f * (d.x * sun.x + d.z * sun.z) / flat : 0.5f;     // 0 towards the sun, 1 away from it
                horizon = Lerp(horizon, sky.horizonAway, sky.horizonTurn * side * side * (3.0f - 2.0f * side));
            }
            Vec3 color = d.y >= 0.0f ? Lerp(horizon, sky.zenith, std::pow(d.y, 0.55f))          // fast near the horizon, slow toward the top
                                     : Lerp(horizon, sky.ground, 1.0f - std::exp(9.0f * d.y));   // far ground is as hazy as the sky above it

            const float below = d.y < 0.0f ? std::exp(12.0f * d.y) : 1.0f;
            const float toSun = Dot(d, sun), toMoon = Dot(d, moon);
            const float wide = std::pow(0.5f + 0.5f * std::min(std::max(toSun, -1.0f), 1.0f), 6.0f) * std::exp(-4.5f * std::max(d.y, 0.0f));
            const float nearSun = std::exp(-std::acos(std::min(std::max(toSun, -1.0f), 1.0f)) / 0.16f);
            const float nearMoon = std::exp(-std::acos(std::min(std::max(toMoon, -1.0f), 1.0f)) / 0.09f);
            color += (sky.glowWide * wide + sky.glowNear * nearSun + sky.moonGlow * nearMoon) * below;
            return color * sky.intensity;
        }
    }

    const NoiseMap& SkyNoiseMap()
    {
        static const NoiseMap map = []
        {
            NoiseMap m;
            m.size = 1024;
            size_t total = 0;
            for (int s = m.size; s > 0; s /= 2) { m.mipOffset.push_back(total); total += size_t(s) * s * 2; }
            m.data.resize(total);
            std::vector<std::thread> workers;
            constexpr int kWorkers = 6;
            for (int w = 0; w < kWorkers; ++w)
                workers.emplace_back([&m, w]
                {
                    for (int y = w; y < m.size; y += kWorkers)
                        for (int x = 0; x < m.size; ++x)
                        {
                            const float u = (x + 0.5f) / m.size, v = (y + 0.5f) / m.size;
                            float* out = m.data.data() + (size_t(y) * m.size + x) * 2;
                            // each finer layer is shifted, or their cells' edges would lie on one another
                            out[0] = 0.58f * TileNoise(u * 16, v * 16, 16, 1) + 0.28f * TileNoise(u * 32 + 0.37f, v * 32 + 0.71f, 32, 2) + 0.14f * TileNoise(u * 64 + 0.61f, v * 64 + 0.23f, 64, 3);
                            out[1] = 0.0f;
                            for (int i = 0; i < 3; ++i)
                            {
                                const uint32_t cells = 32u << i;
                                out[1] += (0.5f / float(1 << i)) * std::fabs(2.0f * TileNoise(u * cells + 0.29f * i, v * cells + 0.53f * i, cells, 4 + i) - 1.0f);
                            }
                        }
                });
            for (std::thread& t : workers) t.join();
            for (size_t mip = 1; mip < m.mipOffset.size(); ++mip)
            {
                const int s = m.size >> mip;
                const float* from = m.data.data() + m.mipOffset[mip - 1];
                float* to = m.data.data() + m.mipOffset[mip];
                for (int y = 0; y < s; ++y)
                    for (int x = 0; x < s; ++x)
                        for (int c = 0; c < 2; ++c)
                        {
                            const size_t a = (size_t(2 * y) * (2 * s) + 2 * x) * 2 + c, b = a + size_t(2 * s) * 2;
                            to[(size_t(y) * s + x) * 2 + c] = 0.25f * (from[a] + from[a + 2] + from[b] + from[b + 2]);
                        }
            }
            return m;
        }();
        return map;
    }

    void CloudEdge(float cover, float& begin, float& steepness)
    {
        begin = Mix(0.78f, 0.08f, cover) - 0.32f * std::pow(cover, 8.0f);        // (the last bit closes the sky altogether)
        steepness = 1.0f / Mix(0.34f, 0.80f, cover * cover * cover);
    }

    CloudSample SkyClouds(const ProceduralSky& sky, const Vec3& dir, float pixel)
    {
        CloudSample out;
        if (dir.y <= 0.0f || (sky.cloudCover <= 0.0f && sky.cloudWisps <= 0.0f)) return out;
        const Vec3& toLight = sky.cloudFrom;
        const float forward = std::pow(Saturate(Dot(dir, toLight)), 12.0f);

        if (sky.cloudWisps > 0.0f)
        {
            const float away = SkyShell(dir, kWispHeight);
            const Vec2 p{ dir.x * away / 9000.0f, dir.z * away / 9000.0f };
            const Vec2 drawn{ 0.8f * p.x + 0.6f * p.y, 3.2f * (0.8f * p.y - 0.6f * p.x) };
            const float bend = ReadNoise(0, p.x * 0.081f + 0.31f, p.y * 0.081f + 0.31f, 0.0f);
            const float n = ReadNoise(0, (drawn.x + bend * 2.0f) / kShapeTile, (drawn.y + bend * 2.0f) / kShapeTile,
                                      std::max(std::log2(away * pixel / (std::max(dir.y, 0.05f) * 9000.0f) * 3.2f * (SkyNoiseMap().size / kShapeTile)), 0.0f));
            const float a = Saturate((n - 0.42f) * 2.2f) * sky.cloudWisps * 0.55f * std::exp(-away / 120000.0f);
            out.light = (sky.cloudLight * (0.55f + 1.2f * forward) + sky.cloudShade) * a;
            out.cover = a;
        }
        if (sky.cloudCover > 0.0f)
        {
            const float size = kCloudSize * std::max(sky.cloudSize, 0.01f), away = SkyShell(dir, kCloudHeight);
            const Vec2 p{ dir.x * away / size, dir.z * away / size };
            const float lod = std::max(std::log2(away * pixel / (std::max(dir.y, 0.05f) * size) * (SkyNoiseMap().size / kShapeTile)), 0.0f);
            Vec2 begin;
            CloudEdge(sky.cloudCover, begin.x, begin.y);
            const float slant = kCloudDepth / std::max(dir.y, 0.30f), slope = kCloudDepth / std::max(toLight.y, 0.30f);
            const Vec2 across{ dir.x * slant, dir.z * slant }, stride{ toLight.x * slope, toLight.z * slope };
            const float haze = std::exp(-away / 45000.0f);

            const Vec2 middle{ p.x + across.x * 0.4f, p.y + across.y * 0.4f };
            const float beside = SkyCloudTop(begin, { middle.x + stride.x * 0.6f, middle.y + stride.y * 0.6f }, -1.0f)
                               + SkyCloudTop(begin, { middle.x + stride.x * 1.4f, middle.y + stride.y * 1.4f }, -1.0f);
            Vec3 light;
            float through = 1.0f;
            for (int i = 0; i < kCloudSteps && through >= 0.02f; ++i)
            {
                const float h = (i + 0.5f) / kCloudSteps;
                const float top = SkyCloudTop(begin, { p.x + across.x * h, p.y + across.y * h }, lod);
                const float density = Saturate((top - h * 0.85f) * 3.5f) * Saturate(h * 6.0f + 0.35f);
                if (density <= 0.0f) continue;
                const float over = std::max(top - h, 0.0f) + 0.45f * std::max(beside - 1.2f * h, 0.0f);
                const float lit = std::exp(-1.9f * sky.cloudThickness * over) + 0.22f * std::exp(-0.5f * sky.cloudThickness * over);
                const Vec3 here = sky.cloudLight * (lit * (0.85f + 1.6f * forward)) + sky.cloudShade * Mix(0.75f, 1.2f, h);
                const float stops = 1.0f - std::exp(-density * sky.cloudThickness * (9.0f / kCloudSteps));
                light += here * (through * stops);
                through *= 1.0f - stops;
            }
            const float a = (1.0f - through) * haze;
            out.light = light * haze + out.light * (1.0f - a);
            out.cover = a + out.cover * (1.0f - a);
        }
        return out;
    }

    CubeImage MakeProceduralSky(const ProceduralSky& sky, int cubeSize, bool everything)
    {
        CubeImage cube = MakeCube(cubeSize, MipCountFor(cubeSize));
        const Vec3 sun = Normalize(sky.sunDirection), moon = Normalize(sky.moonDirection);
        const float texel = 0.5f * kPi / static_cast<float>(cubeSize);
        const float moonLit = 0.5f + 0.5f * std::cos(sky.moonPhase);                       // the part of its disc the sun shines on
        const auto fillFace = [&](int face)
        {
            for (int y = 0; y < cubeSize; ++y)
                for (int x = 0; x < cubeSize; ++x)
                {
                    const Vec3 d = Normalize(FaceTexelDirection(face, (x + 0.5f) / cubeSize, (y + 0.5f) / cubeSize));
                    Vec3 color = SkyColor(sky, d, sun, moon);
                    if (!everything) color += MilkyWay(sky, d);
                    if (everything && d.y > 0.0f)                                           // nothing is seen through the ground
                    {
                        // the sun: a disc with a soft edge (the last 20% of its radius fades out), added on top
                        const float toSun = std::acos(std::min(std::max(Dot(d, sun), -1.0f), 1.0f));
                        color += sky.sunColor * (sky.sunRadiance * sky.intensity * Saturate((sky.sunRadius - toSun) / (0.2f * sky.sunRadius)));
                        if (sky.moonRadiance > 0.0f)
                        {
                            const float toMoon = std::acos(std::min(std::max(Dot(d, moon), -1.0f), 1.0f));
                            color += kMoonColor * (0.75f * moonLit * sky.moonRadiance * Saturate((sky.moonRadius - toMoon) / (0.15f * sky.moonRadius)));
                        }
                        const CloudSample clouds = SkyClouds(sky, d, texel);
                        color = color * (1.0f - clouds.cover) + clouds.light;
                    }
                    float* out = cube.Texel(face, 0, x, y);
                    out[0] = color.x; out[1] = color.y; out[2] = color.z; out[3] = 1.0f;
                }
        };
        if (cubeSize >= 64)
        {
            std::vector<std::thread> workers;
            for (int face = 0; face < 6; ++face) workers.emplace_back(fillFace, face);
            for (std::thread& w : workers) w.join();
        }
        else
            for (int face = 0; face < 6; ++face) fillFace(face);
        BuildMips(cube);
        return cube;
    }

    // ------------------------------------------------------------------ SH9
    namespace
    {
        // The real SH basis for a unit direction (Ramamoorthi & Hanrahan order: 1, y, z, x, xy, yz, 3zz-1, xz, xx-yy).
        void BasisSH9(const Vec3& d, float out[9])
        {
            out[0] = 0.282095f;
            out[1] = 0.488603f * d.y;
            out[2] = 0.488603f * d.z;
            out[3] = 0.488603f * d.x;
            out[4] = 1.092548f * d.x * d.y;
            out[5] = 1.092548f * d.y * d.z;
            out[6] = 0.315392f * (3.0f * d.z * d.z - 1.0f);
            out[7] = 1.092548f * d.x * d.z;
            out[8] = 0.546274f * (d.x * d.x - d.y * d.y);
        }
        // The cosine lobe's coefficients per band, divided by pi: 1, 2/3, 1/4.
        constexpr float kBand[9] = { 1.0f, 2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f };
    }

    SH9 ProjectSH9(const CubeImage& cube)
    {
        int mip = 0;
        while (mip + 1 < cube.mipCount && cube.MipSize(mip) > 16) ++mip;    // 16 texels per face is plenty for 9 coefficients
        const int s = cube.MipSize(mip);

        SH9 sh{};
        double weightSum = 0.0;
        for (int face = 0; face < 6; ++face)
            for (int y = 0; y < s; ++y)
                for (int x = 0; x < s; ++x)
                {
                    const float u = (x + 0.5f) / s, v = (y + 0.5f) / s;
                    const float sc = 2.0f * u - 1.0f, tc = 2.0f * v - 1.0f;
                    // solid angle of a texel: its area on the cube face (4 / s^2) over (1 + sc^2 + tc^2)^(3/2)
                    const float weight = (4.0f / (float(s) * s)) / std::pow(1.0f + sc * sc + tc * tc, 1.5f);
                    const Vec3 d = Normalize(FaceTexelDirection(face, u, v));
                    float basis[9]; BasisSH9(d, basis);
                    const float* t = cube.Texel(face, mip, x, y);
                    for (int i = 0; i < 9; ++i)
                        sh.c[i] += Vec3(t[0], t[1], t[2]) * (basis[i] * weight);
                    weightSum += weight;
                }
        // the weights add up to 4 pi (the whole sphere); renormalise so a rounding error cannot brighten or darken the sky
        const float fix = float(4.0 * kPi / weightSum);
        for (int i = 0; i < 9; ++i) sh.c[i] = sh.c[i] * fix;
        return sh;
    }

    Vec3 EvalDiffuseSH(const SH9& sh, const Vec3& n)
    {
        float basis[9]; BasisSH9(n, basis);
        Vec3 e;
        for (int i = 0; i < 9; ++i) e += sh.c[i] * (basis[i] * kBand[i]);
        return { std::max(e.x, 0.0f), std::max(e.y, 0.0f), std::max(e.z, 0.0f) };   // SH can ring below zero next to a bright sun
    }

    void PackSH9ForShader(const SH9& sh, Vec3 out[9])
    {
        // Basis constants with the cosine lobe: the shader then multiplies by plain monomials of the normal.
        static const float k[9] = { 0.282095f, 0.488603f, 0.488603f, 0.488603f, 1.092548f, 1.092548f, 0.315392f, 1.092548f, 0.546274f };
        for (int i = 0; i < 9; ++i) out[i] = sh.c[i] * (k[i] * kBand[i]);
    }

    // ------------------------------------------------------------------ sampling
    Vec3 Hammersley(uint32_t i, uint32_t n)
    {
        uint32_t bits = i;                                         // the radical inverse in base 2
        bits = (bits << 16u) | (bits >> 16u);
        bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
        bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
        bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
        bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
        return { float(i) / float(n), float(bits) * 2.3283064365386963e-10f, 0.0f };
    }

    float DistributionGGX(float nDotH, float alpha)
    {
        const float a2 = alpha * alpha;
        const float d = nDotH * nDotH * (a2 - 1.0f) + 1.0f;
        return a2 / std::max(kPi * d * d, 1e-12f);
    }

    Vec3 ImportanceSampleGGX(float u1, float u2, float alpha, const Vec3& n)
    {
        const float phi = 2.0f * kPi * u1;
        const float cosTheta = std::sqrt((1.0f - u2) / (1.0f + (alpha * alpha - 1.0f) * u2));
        const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
        const Vec3 h(sinTheta * std::cos(phi), sinTheta * std::sin(phi), cosTheta);       // in tangent space

        const Vec3 up = std::fabs(n.z) < 0.999f ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
        const Vec3 tx = Normalize(Cross(up, n));
        const Vec3 ty = Cross(n, tx);
        return Normalize(tx * h.x + ty * h.y + n * h.z);
    }

    // ------------------------------------------------------------------ prefilter
    namespace
    {
        void PrefilterFace(const CubeImage& src, CubeImage& dst, int face, int sampleCount)
        {
            const float srcTexelSolidAngle = 4.0f * kPi / (6.0f * float(src.size) * src.size);
            for (int m = 0; m < dst.mipCount; ++m)
            {
                const int s = dst.MipSize(m);
                const float roughness = dst.mipCount > 1 ? float(m) / float(dst.mipCount - 1) : 0.0f;
                const float alpha = roughness * roughness;

                for (int y = 0; y < s; ++y)
                    for (int x = 0; x < s; ++x)
                    {
                        const Vec3 n = Normalize(FaceTexelDirection(face, (x + 0.5f) / s, (y + 0.5f) / s));
                        Vec3 sum; float weight = 0.0f;

                        if (m == 0)
                        {
                            sum = SampleCube(src, n, 0.0f); weight = 1.0f;            // roughness 0: the sky itself
                        }
                        else
                        {
                            // N = V = R, the usual split-sum assumption
                            for (int i = 0; i < sampleCount; ++i)
                            {
                                const Vec3 xi = Hammersley(uint32_t(i), uint32_t(sampleCount));
                                const Vec3 h = ImportanceSampleGGX(xi.x, xi.y, alpha, n);
                                const Vec3 l = h * (2.0f * Dot(n, h)) - n;
                                const float nDotL = Dot(n, l);
                                if (nDotL <= 0.0f) continue;

                                // Filtered importance sampling: a sample that stands for a big piece of the lobe reads a blurrier
                                // mip of the source, so few samples give a smooth result instead of noise.
                                const float nDotH = std::max(Dot(n, h), 0.0f);
                                const float pdf = DistributionGGX(nDotH, alpha) * 0.25f;          // D * NdotH / (4 VdotH) with N = V
                                const float sampleSolidAngle = 1.0f / (float(sampleCount) * std::max(pdf, 1e-8f));
                                const float lod = std::max(0.5f * std::log2(sampleSolidAngle / srcTexelSolidAngle) + 1.0f, 0.0f);
                                sum += SampleCube(src, l, lod) * nDotL;
                                weight += nDotL;
                            }
                        }
                        const float inv = weight > 0.0f ? 1.0f / weight : 0.0f;
                        float* out = dst.Texel(face, m, x, y);
                        out[0] = sum.x * inv; out[1] = sum.y * inv; out[2] = sum.z * inv; out[3] = 1.0f;
                    }
            }
        }
    }

    CubeImage PrefilterGGX(const CubeImage& source, int size, int mipCount, int sampleCount, int threads)
    {
        CubeImage dst = MakeCube(size, mipCount);
        if (source.Empty()) return dst;

        const int count = threads > 0 ? std::min(threads, 6) : 6;
        std::vector<std::thread> workers;
        // every face is its own piece of work and writes its own part of 'dst'
        for (int t = 0; t < count; ++t)
            workers.emplace_back([&, t]()
            {
                for (int face = t; face < 6; face += count)
                    PrefilterFace(source, dst, face, sampleCount);
            });
        for (std::thread& w : workers) w.join();
        return dst;
    }

    // ------------------------------------------------------------------ BRDF table
    std::vector<float> IntegrateBrdfLut(int size, int sampleCount)
    {
        std::vector<float> lut(size_t(size) * size * 2, 0.0f);
        for (int j = 0; j < size; ++j)
        {
            const float roughness = (j + 0.5f) / size;
            const float alpha = roughness * roughness;
            for (int i = 0; i < size; ++i)
            {
                const float nv = std::max((i + 0.5f) / size, 1e-3f);
                const Vec3 v(std::sqrt(1.0f - nv * nv), 0.0f, nv);
                float a = 0.0f, b = 0.0f;
                for (int s = 0; s < sampleCount; ++s)
                {
                    const Vec3 xi = Hammersley(uint32_t(s), uint32_t(sampleCount));
                    const Vec3 h = ImportanceSampleGGX(xi.x, xi.y, alpha, Vec3(0, 0, 1));
                    const Vec3 l = h * (2.0f * Dot(v, h)) - v;
                    const float nl = l.z, nh = std::max(h.z, 0.0f), vh = std::max(Dot(v, h), 0.0f);
                    if (nl <= 0.0f || nh <= 0.0f) continue;
                    const float gVis = 4.0f * nl * VisibilitySmith(nv, nl, alpha) * vh / nh;       // (the same as every light's)
                    const float fc = std::pow(1.0f - vh, 5.0f);
                    a += (1.0f - fc) * gVis;
                    b += fc * gVis;
                }
                lut[(size_t(j) * size + i) * 2 + 0] = a / sampleCount;
                lut[(size_t(j) * size + i) * 2 + 1] = b / sampleCount;
            }
        }
        return lut;
    }

    // ------------------------------------------------------------------ for the GPU
    uint16_t FloatToHalf(float value)
    {
        if (std::isnan(value)) return 0;
        uint32_t bits;
        static_assert(sizeof(bits) == sizeof(value), "float must be 32 bits");
        std::memcpy(&bits, &value, sizeof(bits));
        const uint16_t sign = uint16_t((bits >> 16) & 0x8000u);
        value = std::fabs(value);
        if (value >= 65504.0f) return uint16_t(sign | 0x7BFFu);              // the largest finite half (also for +-infinity)
        std::memcpy(&bits, &value, sizeof(bits));

        const int exponent = int((bits >> 23) & 0xFF) - 127 + 15;
        uint32_t mantissa = bits & 0x7FFFFFu;
        if (exponent <= 0)
        {
            if (exponent < -10) return sign;                                  // too small even for a denormal half: zero
            mantissa |= 0x800000u;                                            // denormal half: shift the implicit one in
            const int shift = 14 - exponent;
            uint32_t half = mantissa >> shift;
            const uint32_t remainder = mantissa & ((1u << shift) - 1u), halfway = 1u << (shift - 1);
            if (remainder > halfway || (remainder == halfway && (half & 1u))) ++half;   // round to nearest even
            return uint16_t(sign | half);
        }
        uint32_t half = (uint32_t(exponent) << 10) | (mantissa >> 13);
        const uint32_t remainder = mantissa & 0x1FFFu;
        if (remainder > 0x1000u || (remainder == 0x1000u && (half & 1u))) ++half;       // may carry into the exponent: that is correct
        if (half >= 0x7C00u) half = 0x7BFFu;                                  // rounding up must not reach infinity
        return uint16_t(sign | half);
    }

    float HalfToFloat(uint16_t half)
    {
        const uint32_t sign = uint32_t(half & 0x8000u) << 16;
        const uint32_t exponent = (half >> 10) & 0x1Fu;
        uint32_t mantissa = half & 0x3FFu;
        uint32_t bits;
        if (exponent == 0)
        {
            if (mantissa == 0) bits = sign;
            else
            {
                int e = -1;                                                   // a denormal half: normalise it
                do { ++e; mantissa <<= 1; } while ((mantissa & 0x400u) == 0);
                bits = sign | (uint32_t(127 - 15 - e) << 23) | ((mantissa & 0x3FFu) << 13);
            }
        }
        else if (exponent == 31) bits = sign | 0x7F800000u | (mantissa << 13);
        else bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
        float out;
        std::memcpy(&out, &bits, sizeof(out));
        return out;
    }

    std::vector<uint16_t> ToHalfRGBA(const CubeImage& cube)
    {
        std::vector<uint16_t> out(cube.data.size());
        for (size_t i = 0; i < cube.data.size(); ++i) out[i] = FloatToHalf(cube.data[i]);
        return out;
    }

    std::vector<uint16_t> ToHalfRG(const std::vector<float>& rg)
    {
        std::vector<uint16_t> out(rg.size());
        for (size_t i = 0; i < rg.size(); ++i) out[i] = FloatToHalf(rg[i]);
        return out;
    }
}
