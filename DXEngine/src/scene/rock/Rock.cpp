#include "dxpch.h"
#include "scene/rock/Rock.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/terrain/TerrainParallel.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kTau = 6.28318531f;

        // ---------------------------------------------------------------- small vector helpers (XMFLOAT3, no SIMD loads)
        XMFLOAT3 Add(const XMFLOAT3& a, const XMFLOAT3& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
        XMFLOAT3 Sub(const XMFLOAT3& a, const XMFLOAT3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
        XMFLOAT3 Mul(const XMFLOAT3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
        XMFLOAT3 Mul(const XMFLOAT3& a, const XMFLOAT3& b) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
        float Dot(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        XMFLOAT3 Cross(const XMFLOAT3& a, const XMFLOAT3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
        float Length(const XMFLOAT3& a) { return std::sqrt(Dot(a, a)); }
        XMFLOAT3 Normalized(const XMFLOAT3& a, const XMFLOAT3& fallback = { 0, 1, 0 })
        {
            const float l = Length(a);
            return l > 1e-12f ? Mul(a, 1.0f / l) : fallback;
        }
        float Saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
        float Smoothstep(float a, float b, float v)
        {
            const float t = Saturate((v - a) / std::max(b - a, 1e-6f));
            return t * t * (3.0f - 2.0f * t);
        }

        // fn(i) for every i below n, in blocks side by side (Release; one after another in Debug, see ForEachPart)
        template<class Fn> void ForEachPoint(size_t n, Fn&& fn)
        {
            constexpr size_t kBlock = 1024;
            std::vector<size_t> blocks((n + kBlock - 1) / kBlock);
            for (size_t b = 0; b < blocks.size(); ++b) blocks[b] = b * kBlock;
            ForEachPart(blocks.begin(), blocks.end(), [&](size_t first)
            {
                const size_t last = std::min(n, first + kBlock);
                for (size_t i = first; i < last; ++i) fn(i);
            });
        }

        // ---------------------------------------------------------------- noise in space, the same for the same place and seed
        uint32_t Hash(int x, int y, int z, uint32_t seed)
        {
            uint32_t h = seed * 0x9E3779B1u ^ static_cast<uint32_t>(x) * 0x85EBCA77u ^ static_cast<uint32_t>(y) * 0xC2B2AE3Du
                       ^ static_cast<uint32_t>(z) * 0x27D4EB2Fu;
            h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
            return h;
        }
        float Unit(uint32_t h) { return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f; }

        // -1 .. 1, smooth between whole-number corners
        float Value(const XMFLOAT3& p, uint32_t seed)
        {
            const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
            const int x = static_cast<int>(fx), y = static_cast<int>(fy), z = static_cast<int>(fz);
            const auto fade = [](float t) { return t * t * (3.0f - 2.0f * t); };
            const float u = fade(p.x - fx), v = fade(p.y - fy), w = fade(p.z - fz);
            const auto at = [&](int dx, int dy, int dz) { return Unit(Hash(x + dx, y + dy, z + dz, seed)) * 2.0f - 1.0f; };
            const float a = at(0, 0, 0) + (at(1, 0, 0) - at(0, 0, 0)) * u, b = at(0, 1, 0) + (at(1, 1, 0) - at(0, 1, 0)) * u;
            const float c = at(0, 0, 1) + (at(1, 0, 1) - at(0, 0, 1)) * u, d = at(0, 1, 1) + (at(1, 1, 1) - at(0, 1, 1)) * u;
            const float lower = a + (b - a) * v, upper = c + (d - c) * v;
            return lower + (upper - lower) * w;
        }

        // octaves of Value, each twice as fine and half as strong: -1 .. 1
        float Fbm(const XMFLOAT3& p, int octaves, uint32_t seed)
        {
            float sum = 0.0f, amplitude = 1.0f, total = 0.0f, scale = 1.0f;
            for (int o = 0; o < octaves; ++o)
            {
                sum += amplitude * Value(Mul(p, scale), seed + static_cast<uint32_t>(o) * 1013u);
                total += amplitude;
                amplitude *= 0.5f;
                scale *= 2.03f;
            }
            return sum / total;
        }

        // Cells (Worley): how far from the line between the two nearest cells, 0 on it. One point a cell, scattered.
        float CellBorder(const XMFLOAT3& p, uint32_t seed)
        {
            const int x = static_cast<int>(std::floor(p.x)), y = static_cast<int>(std::floor(p.y)), z = static_cast<int>(std::floor(p.z));
            float first = 1e9f, second = 1e9f;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        const uint32_t h = Hash(x + dx, y + dy, z + dz, seed);
                        const XMFLOAT3 point{ static_cast<float>(x + dx) + Unit(h), static_cast<float>(y + dy) + Unit(h * 747796405u + 1u),
                                              static_cast<float>(z + dz) + Unit(h * 2891336453u + 7u) };
                        const XMFLOAT3 d = Sub(point, p);
                        const float distance = Dot(d, d);
                        if (distance < first) { second = first; first = distance; }
                        else if (distance < second) second = distance;
                    }
            return std::sqrt(second) - std::sqrt(first);
        }

        XMFLOAT3 SeedOffset(uint32_t seed, uint32_t salt)
        {
            return { Unit(Hash(static_cast<int>(salt), 1, 0, seed)) * 97.0f, Unit(Hash(static_cast<int>(salt), 2, 0, seed)) * 97.0f,
                     Unit(Hash(static_cast<int>(salt), 3, 0, seed)) * 97.0f };
        }

        // ---------------------------------------------------------------- the ball
        std::shared_ptr<RockBall> Icosahedron()
        {
            auto ball = std::make_shared<RockBall>();
            const float g = 1.6180340f;
            const XMFLOAT3 corners[12] = { { -1, g, 0 }, { 1, g, 0 }, { -1, -g, 0 }, { 1, -g, 0 }, { 0, -1, g }, { 0, 1, g },
                                           { 0, -1, -g }, { 0, 1, -g }, { g, 0, -1 }, { g, 0, 1 }, { -g, 0, -1 }, { -g, 0, 1 } };
            const uint32_t faces[20][3] = { { 0, 11, 5 }, { 0, 5, 1 }, { 0, 1, 7 }, { 0, 7, 10 }, { 0, 10, 11 }, { 1, 5, 9 }, { 5, 11, 4 },
                                            { 11, 10, 2 }, { 10, 7, 6 }, { 7, 1, 8 }, { 3, 9, 4 }, { 3, 4, 2 }, { 3, 2, 6 }, { 3, 6, 8 },
                                            { 3, 8, 9 }, { 4, 9, 5 }, { 2, 4, 11 }, { 6, 2, 10 }, { 8, 6, 7 }, { 9, 8, 1 } };
            for (uint32_t i = 0; i < 12; ++i)
            {
                ball->directions.push_back(Normalized(corners[i]));
                ball->parents.push_back({ i, i });
            }
            for (const auto& f : faces)
            {
                uint32_t a = f[0], b = f[1], c = f[2];
                // front faces are wound so that cross(b - a, c - a) points out
                const XMFLOAT3& pa = ball->directions[a];
                if (Dot(Cross(Sub(ball->directions[b], pa), Sub(ball->directions[c], pa)), Add(Add(pa, ball->directions[b]), ball->directions[c])) < 0.0f)
                    std::swap(b, c);
                ball->indices.insert(ball->indices.end(), { a, b, c });
            }
            return ball;
        }

        std::shared_ptr<RockBall> Split(const RockBall& from)
        {
            auto ball = std::make_shared<RockBall>();
            ball->detail = from.detail + 1;
            ball->directions = from.directions;
            ball->parents = from.parents;
            std::unordered_map<uint64_t, uint32_t> middles;
            middles.reserve(from.indices.size());
            const auto middle = [&](uint32_t a, uint32_t b)
            {
                const uint64_t key = (static_cast<uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
                const auto found = middles.find(key);
                if (found != middles.end()) return found->second;
                const uint32_t index = static_cast<uint32_t>(ball->directions.size());
                ball->directions.push_back(Normalized(Add(ball->directions[a], ball->directions[b])));
                ball->parents.push_back({ std::min(a, b), std::max(a, b) });
                middles.emplace(key, index);
                return index;
            };
            ball->indices.reserve(from.indices.size() * 4);
            for (size_t t = 0; t + 2 < from.indices.size(); t += 3)
            {
                const uint32_t a = from.indices[t], b = from.indices[t + 1], c = from.indices[t + 2];
                const uint32_t ab = middle(a, b), bc = middle(b, c), ca = middle(c, a);
                ball->indices.insert(ball->indices.end(), { a, ab, ca,  ab, b, bc,  ca, bc, c,  ab, bc, ca });
            }
            return ball;
        }

        void Link(RockBall& ball)
        {
            const size_t n = ball.directions.size();
            std::vector<std::vector<uint32_t>> next(n);
            for (size_t t = 0; t + 2 < ball.indices.size(); t += 3)
                for (int k = 0; k < 3; ++k)
                {
                    const uint32_t a = ball.indices[t + k], b = ball.indices[t + (k + 1) % 3];
                    if (std::find(next[a].begin(), next[a].end(), b) == next[a].end()) next[a].push_back(b);
                    if (std::find(next[b].begin(), next[b].end(), a) == next[b].end()) next[b].push_back(a);
                }
            ball.neighbourStart.assign(n + 1, 0);
            for (size_t i = 0; i < n; ++i) ball.neighbourStart[i + 1] = ball.neighbourStart[i] + static_cast<uint32_t>(next[i].size());
            ball.neighbours.reserve(ball.neighbourStart[n]);
            for (const auto& list : next) ball.neighbours.insert(ball.neighbours.end(), list.begin(), list.end());
        }

        // ---------------------------------------------------------------- the surface's derived parts
        void Normals(RockSurface& s)
        {
            s.normals.assign(s.positions.size(), XMFLOAT3{ 0, 0, 0 });
            const auto& indices = s.ball->indices;
            for (size_t t = 0; t + 2 < indices.size(); t += 3)
            {
                const uint32_t a = indices[t], b = indices[t + 1], c = indices[t + 2];
                const XMFLOAT3 n = Cross(Sub(s.positions[b], s.positions[a]), Sub(s.positions[c], s.positions[a]));     // area-weighted
                s.normals[a] = Add(s.normals[a], n);
                s.normals[b] = Add(s.normals[b], n);
                s.normals[c] = Add(s.normals[c], n);
            }
            for (size_t i = 0; i < s.normals.size(); ++i) s.normals[i] = Normalized(s.normals[i], Normalized(s.positions[i]));
        }

        void Bounds(RockSurface& s)
        {
            if (s.positions.empty()) return;
            s.lowest = s.highest = s.positions.front();
            for (const XMFLOAT3& p : s.positions)
            {
                s.lowest = { std::min(s.lowest.x, p.x), std::min(s.lowest.y, p.y), std::min(s.lowest.z, p.z) };
                s.highest = { std::max(s.highest.x, p.x), std::max(s.highest.y, p.y), std::max(s.highest.z, p.z) };
            }
        }

        // The mean of each point's neighbours, from 'from'.
        XMFLOAT3 NeighbourMean(const RockBall& ball, const std::vector<XMFLOAT3>& from, size_t i)
        {
            XMFLOAT3 sum{ 0, 0, 0 };
            const uint32_t begin = ball.neighbourStart[i], end = ball.neighbourStart[i + 1];
            for (uint32_t k = begin; k < end; ++k) sum = Add(sum, from[ball.neighbours[k]]);
            return end > begin ? Mul(sum, 1.0f / static_cast<float>(end - begin)) : from[i];
        }

        // Smoothing that does not shrink (Taubin): a step toward the neighbours, then a slightly larger one back.
        void Soften(const RockBall& ball, std::vector<XMFLOAT3>& positions, int passes)
        {
            std::vector<XMFLOAT3> next(positions.size());
            for (int pass = 0; pass < passes * 2; ++pass)
            {
                const float step = pass % 2 == 0 ? 0.5f : -0.53f;
                ForEachPoint(positions.size(), [&](size_t i) { next[i] = Add(positions[i], Mul(Sub(NeighbourMean(ball, positions, i), positions[i]), step)); });
                positions.swap(next);
            }
        }

        float Falloff(float distance, float radius)
        {
            if (distance >= radius) return 0.0f;
            const float t = 1.0f - (distance * distance) / (radius * radius);
            return t * t;
        }

        // ---------------------------------------------------------------- presets
        RockShape Shape(XMFLOAT3 size, float lumps, uint32_t faces, float cuts, float cracks, float erosion, float flatBase)
        {
            RockShape s;
            s.size = size; s.lumps = lumps; s.faces = faces; s.cuts = cuts; s.cracks = cracks; s.erosion = erosion; s.flatBase = flatBase;
            return s;
        }
    }

    // ==================================================================== the settings
    bool RockShape::operator==(const RockShape& o) const
    {
        return size.x == o.size.x && size.y == o.size.y && size.z == o.size.z && seed == o.seed && detail == o.detail && lumps == o.lumps
            && lumpScale == o.lumpScale && roughness == o.roughness && faces == o.faces && cuts == o.cuts && cracks == o.cracks
            && crackScale == o.crackScale && strata == o.strata && strataSpacing == o.strataSpacing && strataTilt == o.strataTilt
            && taper == o.taper && erosion == o.erosion && flatBase == o.flatBase && faceted == o.faceted;
    }

    bool RockLook::operator==(const RockLook& o) const
    {
        const auto same = [](const XMFLOAT3& a, const XMFLOAT3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
        return same(color, o.color) && variation == o.variation && cavity == o.cavity && edgeWear == o.edgeWear
            && same(coverColor, o.coverColor) && cover == o.cover && coverSoftness == o.coverSoftness && tile == o.tile;
    }

    bool RockSculpt::Empty() const
    {
        for (const XMFLOAT3& o : offsets)
            if (o.x != 0.0f || o.y != 0.0f || o.z != 0.0f) return false;
        return true;
    }

    bool RockSculpt::Same(const RockSculpt& o) const
    {
        if (Empty() && o.Empty()) return true;
        if (offsets.size() != o.offsets.size()) return false;
        for (size_t i = 0; i < offsets.size(); ++i)
            if (offsets[i].x != o.offsets[i].x || offsets[i].y != o.offsets[i].y || offsets[i].z != o.offsets[i].z) return false;
        return true;
    }

    namespace Rocks
    {
        const std::vector<Preset>& Presets()
        {
            static const std::vector<Preset> presets = []
            {
                std::vector<Preset> list;
                const RockLook granite{};
                RockLook sandstone;
                sandstone.color = { 0.42f, 0.27f, 0.16f };
                sandstone.variation = 0.5f;
                RockLook basalt;
                basalt.color = { 0.11f, 0.11f, 0.11f };
                basalt.edgeWear = 0.45f;
                RockLook mossy;
                mossy.cover = 0.45f;

                list.push_back({ "Boulder", "A big rounded stone with a few broken faces.",
                                 Shape({ 2.0f, 1.4f, 1.7f }, 0.35f, 7, 0.45f, 0.25f, 0.3f, 0.3f), granite });
                RockShape slab = Shape({ 2.6f, 0.6f, 1.8f }, 0.2f, 10, 0.6f, 0.35f, 0.15f, 0.6f);
                slab.strata = 0.35f; slab.strataSpacing = 0.12f;
                list.push_back({ "Slab", "Flat and wide, split along its layers.", slab, granite });
                RockShape spire = Shape({ 1.2f, 4.0f, 1.1f }, 0.3f, 9, 0.55f, 0.4f, 0.2f, 0.4f);
                spire.taper = 0.55f; spire.crackScale = 1.6f;
                list.push_back({ "Spire", "Tall and narrowing: a standing stone, a sea stack.", spire, basalt });
                RockShape pebble = Shape({ 0.35f, 0.22f, 0.3f }, 0.15f, 2, 0.2f, 0.0f, 0.8f, 0.2f);
                pebble.detail = 4; pebble.roughness = 0.1f;
                list.push_back({ "Pebble", "Small and worn smooth by water.", pebble, granite });
                RockShape chunk = Shape({ 1.6f, 1.3f, 1.5f }, 0.25f, 16, 0.8f, 0.2f, 0.05f, 0.35f);
                chunk.roughness = 0.3f;
                list.push_back({ "Broken chunk", "Freshly broken: many sharp faces.", chunk, granite });
                RockShape ledge = Shape({ 3.0f, 1.6f, 2.2f }, 0.25f, 6, 0.4f, 0.3f, 0.25f, 0.4f);
                ledge.strata = 0.8f; ledge.strataSpacing = 0.22f; ledge.strataTilt = 8.0f;
                list.push_back({ "Layered ledge", "Sandstone in ledges, its layers tilted.", ledge, sandstone });
                list.push_back({ "Mossy boulder", "A boulder with moss on top.",
                                 Shape({ 2.2f, 1.5f, 1.9f }, 0.4f, 5, 0.35f, 0.2f, 0.5f, 0.3f), mossy });
                return list;
            }();
            return presets;
        }

        const Preset* FindPreset(const std::string& name)
        {
            for (const Preset& p : Presets())
                if (name == p.name) return &p;
            return nullptr;
        }

        const std::vector<Cover>& Covers()
        {
            static const std::vector<Cover> covers = {
                { "Moss", { 0.10f, 0.16f, 0.04f } }, { "Lichen", { 0.32f, 0.33f, 0.16f } }, { "Snow", { 0.85f, 0.87f, 0.90f } },
                { "Sand", { 0.45f, 0.36f, 0.22f } }, { "Dust", { 0.30f, 0.26f, 0.20f } } };
            return covers;
        }

        void Sanitize(RockShape& s)
        {
            const auto fix = [](float& v, float lo, float hi, float fallback) { v = std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
            const RockShape d{};
            fix(s.size.x, 0.02f, 200.0f, d.size.x); fix(s.size.y, 0.02f, 200.0f, d.size.y); fix(s.size.z, 0.02f, 200.0f, d.size.z);
            s.detail = std::clamp(s.detail, kMinDetail, kMaxDetail);
            fix(s.lumps, 0.0f, 1.0f, d.lumps); fix(s.lumpScale, 0.3f, 4.0f, d.lumpScale); fix(s.roughness, 0.0f, 1.0f, d.roughness);
            s.faces = std::min(s.faces, 24u);
            fix(s.cuts, 0.0f, 1.0f, d.cuts); fix(s.cracks, 0.0f, 1.0f, d.cracks); fix(s.crackScale, 0.3f, 4.0f, d.crackScale);
            fix(s.strata, 0.0f, 1.0f, d.strata); fix(s.strataSpacing, 0.02f, 20.0f, d.strataSpacing); fix(s.strataTilt, 0.0f, 90.0f, d.strataTilt);
            fix(s.taper, -1.0f, 1.0f, d.taper); fix(s.erosion, 0.0f, 1.0f, d.erosion); fix(s.flatBase, 0.0f, 1.0f, d.flatBase);
        }

        void Sanitize(RockLook& l)
        {
            const auto fix = [](float& v, float lo, float hi, float fallback) { v = std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
            const RockLook d{};
            fix(l.color.x, 0.0f, 1.0f, d.color.x); fix(l.color.y, 0.0f, 1.0f, d.color.y); fix(l.color.z, 0.0f, 1.0f, d.color.z);
            fix(l.coverColor.x, 0.0f, 1.0f, d.coverColor.x); fix(l.coverColor.y, 0.0f, 1.0f, d.coverColor.y); fix(l.coverColor.z, 0.0f, 1.0f, d.coverColor.z);
            fix(l.variation, 0.0f, 1.0f, d.variation); fix(l.cavity, 0.0f, 1.0f, d.cavity); fix(l.edgeWear, 0.0f, 1.0f, d.edgeWear);
            fix(l.cover, 0.0f, 1.0f, d.cover); fix(l.coverSoftness, 0.0f, 1.0f, d.coverSoftness); fix(l.tile, 0.05f, 100.0f, d.tile);
        }

        std::shared_ptr<const RockBall> BallAt(uint32_t detail)
        {
            static std::mutex lock;
            static std::shared_ptr<const RockBall> balls[kMaxDetail + 1];
            detail = std::min(detail, kMaxDetail);
            std::lock_guard<std::mutex> hold(lock);
            if (!balls[detail])
            {
                std::shared_ptr<RockBall> current = Icosahedron();
                for (uint32_t level = 0; level < detail; ++level) current = Split(*current);
                Link(*current);
                balls[detail] = current;
            }
            return balls[detail];
        }

        std::shared_ptr<RockSurface> Base(const RockShape& settings)
        {
            RockShape shape = settings;
            Sanitize(shape);
            auto surface = std::make_shared<RockSurface>();
            surface->ball = BallAt(shape.detail);
            surface->scale = shape.size;
            const RockBall& ball = *surface->ball;
            const size_t n = ball.directions.size();
            const XMFLOAT3 radii = Mul(shape.size, 0.5f);
            const float smallest = std::min({ radii.x, radii.y, radii.z });
            const uint32_t seed = shape.seed;
            const XMFLOAT3 lumpAt = SeedOffset(seed, 1), bumpAt = SeedOffset(seed, 2), crackAt = SeedOffset(seed, 3), strataAt = SeedOffset(seed, 4);

            // the axis the layers stand along: up, leaning 'strataTilt' toward a direction the seed picks
            const float tilt = XMConvertToRadians(shape.strataTilt), heading = kTau * Unit(Hash(9, 9, 9, seed));
            const XMFLOAT3 layerAxis{ std::sin(tilt) * std::cos(heading), std::cos(tilt), std::sin(tilt) * std::sin(heading) };

            surface->positions.resize(n);
            surface->crack.assign(n, 0.0f);
            ForEachPoint(n, [&](size_t i)
            {
                const XMFLOAT3& d = ball.directions[i];
                // lumps and bumps push along the direction
                float push = 1.0f + shape.lumps * 0.45f * Fbm(Add(Mul(d, 1.4f * shape.lumpScale), lumpAt), 3, seed)
                                  + shape.roughness * 0.07f * Fbm(Add(Mul(d, 7.0f), bumpAt), 3, seed + 17u);
                // cracks: narrow grooves along the borders of cells
                const float border = CellBorder(Add(Mul(d, 2.2f * shape.crackScale), crackAt), seed + 31u);
                const float inCrack = 1.0f - Smoothstep(0.0f, 0.11f, border);
                surface->crack[i] = inCrack * (shape.cracks > 0.0f ? 1.0f : 0.0f);
                push *= 1.0f - shape.cracks * 0.11f * inCrack * inCrack;

                XMFLOAT3 p = Mul(Mul(d, radii), push);
                // a taper: narrower toward the top (wider with a negative taper)
                const float up = 0.5f * (d.y + 1.0f);
                const float across = std::max(0.05f, 1.0f - shape.taper * 0.65f * up);
                p.x *= across;
                p.z *= across;
                // layered ledges: within each layer the stone steps in toward the layer's top, so every layer ends in a ledge
                if (shape.strata > 0.0f)
                {
                    const float along = Dot(p, layerAxis);
                    const float h = along / shape.strataSpacing + 0.35f * Value(Add(Mul(d, 2.0f), strataAt), seed + 5u);
                    const float f = h - std::floor(h);
                    const XMFLOAT3 side = Sub(p, Mul(layerAxis, along));
                    p = Add(Mul(layerAxis, along), Mul(side, 1.0f - shape.strata * 0.12f * Smoothstep(0.0f, 0.85f, f)));
                }
                surface->positions[i] = p;
            });

            // flat faces: planes from the seed that slice the outside off
            for (uint32_t k = 0; k < shape.faces; ++k)
            {
                const float u = Unit(Hash(static_cast<int>(k), 100, 0, seed)), v = Unit(Hash(static_cast<int>(k), 101, 0, seed));
                const float z = v * 2.0f - 1.0f, ring = std::sqrt(std::max(0.0f, 1.0f - z * z)), angle = kTau * u;
                XMFLOAT3 normal{ ring * std::cos(angle), z, ring * std::sin(angle) };
                if (normal.y < -0.6f) normal.y = -normal.y;              // the base is the flat base's business
                normal = Normalized(normal);
                const float reach = Length(Mul(normal, radii)) * (1.0f + shape.lumps * 0.15f);     // how far the stone reaches that way
                const float depth = shape.cuts * (0.1f + 0.3f * Unit(Hash(static_cast<int>(k), 102, 0, seed)));
                const float plane = reach * (1.0f - depth);
                for (XMFLOAT3& p : surface->positions)
                    if (const float out = Dot(p, normal) - plane; out > 0.0f) p = Sub(p, Mul(normal, out));
            }

            // weathering rounds what the cuts left sharp
            if (const int passes = static_cast<int>(std::lround(shape.erosion * 8.0f)); passes > 0) Soften(ball, surface->positions, passes);

            // the base, cut flat to sit on the ground
            if (shape.flatBase > 0.0f)
            {
                float lowest = 0.0f;
                for (const XMFLOAT3& p : surface->positions) lowest = std::min(lowest, p.y);
                const float floor = lowest * (1.0f - shape.flatBase * 0.55f);
                for (XMFLOAT3& p : surface->positions) p.y = std::max(p.y, floor);
            }

            // its foot at y = 0, a little below so it sits in the ground
            float lowest = 1e9f;
            for (const XMFLOAT3& p : surface->positions) lowest = std::min(lowest, p.y);
            const float lift = -lowest - 0.03f * shape.size.y;
            for (XMFLOAT3& p : surface->positions) p.y += lift;
            (void)smallest;

            Normals(*surface);
            Bounds(*surface);
            return surface;
        }

        RockSculpt Resampled(const RockSculpt& sculpt, uint32_t detail)
        {
            RockSculpt out;
            out.detail = std::clamp(detail, kMinDetail, kMaxDetail);
            out.version = sculpt.version;
            const std::shared_ptr<const RockBall> ball = BallAt(out.detail);
            const size_t n = ball->directions.size();
            out.offsets.assign(n, XMFLOAT3{ 0, 0, 0 });
            if (sculpt.Empty()) return out;
            const size_t keep = std::min(n, sculpt.offsets.size());
            std::copy(sculpt.offsets.begin(), sculpt.offsets.begin() + static_cast<std::ptrdiff_t>(keep), out.offsets.begin());
            for (size_t i = keep; i < n; ++i)                     // new points: between the two they were split from (both earlier)
            {
                const auto& [a, b] = ball->parents[i];
                out.offsets[i] = Mul(Add(out.offsets[a], out.offsets[b]), 0.5f);
            }
            return out;
        }

        std::shared_ptr<RockSurface> Sculpted(const RockSurface& base, const RockSculpt& sculpt)
        {
            auto surface = std::make_shared<RockSurface>(base);
            if (sculpt.Empty()) return surface;
            const RockSculpt moved = sculpt.detail == base.ball->detail && sculpt.offsets.size() == base.Points()
                                   ? RockSculpt{} : Resampled(sculpt, base.ball->detail);
            const std::vector<XMFLOAT3>& offsets = moved.offsets.empty() ? sculpt.offsets : moved.offsets;
            for (size_t i = 0; i < surface->positions.size() && i < offsets.size(); ++i)
                surface->positions[i] = Add(surface->positions[i], Mul(offsets[i], surface->scale));
            Normals(*surface);
            Bounds(*surface);
            return surface;
        }

        std::vector<XMFLOAT4> Colors(const RockSurface& s, const RockLook& settings, uint32_t seed)
        {
            RockLook look = settings;
            Sanitize(look);
            const RockBall& ball = *s.ball;
            const size_t n = s.positions.size();
            std::vector<XMFLOAT4> colors(n);
            const float height = std::max(s.highest.y, 1e-3f);
            const XMFLOAT3 patchAt = SeedOffset(seed, 11), coverAt = SeedOffset(seed, 12);
            const float t = 1.0f - 2.0f * look.cover, soft = 0.04f + look.coverSoftness * 0.45f;
            ForEachPoint(n, [&](size_t i)
            {
                const XMFLOAT3& p = s.positions[i];
                const XMFLOAT3& normal = s.normals[i];
                // how hollow (+) or sharp (-) the stone is here, against the length of its edges
                const XMFLOAT3 mean = NeighbourMean(ball, s.positions, i);
                float edge = 0.0f;
                for (uint32_t k = ball.neighbourStart[i]; k < ball.neighbourStart[i + 1]; ++k) edge += Length(Sub(s.positions[ball.neighbours[k]], p));
                edge /= std::max<uint32_t>(1, ball.neighbourStart[i + 1] - ball.neighbourStart[i]);
                const float bend = Dot(Sub(mean, p), normal) / std::max(edge, 1e-6f);
                const float hollow = Saturate(bend * 2.5f), sharp = Saturate(-bend * 2.5f);

                // the stone: patches, and bands one above the other
                const float band = Unit(Hash(static_cast<int>(std::floor(p.y / 0.18f)), 7, 7, seed)) * 2.0f - 1.0f;
                const float shade = 1.0f + look.variation * (0.28f * Fbm(Add(Mul(p, 1.1f), patchAt), 3, seed + 3u) + 0.1f * band);
                const float dark = 1.0f - look.cavity * (0.55f * hollow + 0.55f * (i < s.crack.size() ? s.crack[i] : 0.0f));
                const float ground = 1.0f - look.cavity * 0.3f * (1.0f - Saturate(p.y / (0.15f * height)));
                const float worn = 1.0f + look.edgeWear * 0.6f * sharp;
                const float light = std::max(0.12f, dark * ground) * worn * shade;
                XMFLOAT3 c = Mul(look.color, light);

                // moss, snow, sand on what faces up
                if (look.cover > 0.0f)
                {
                    const float noise = Fbm(Add(Mul(p, 2.3f), coverAt), 3, seed + 9u);
                    const float m = Smoothstep(t - soft, t + soft, normal.y + 0.3f * noise) * (1.0f - 0.6f * (i < s.crack.size() ? s.crack[i] : 0.0f));
                    const XMFLOAT3 cover = Mul(look.coverColor, (0.85f + 0.3f * (0.5f + 0.5f * noise)) * std::max(0.35f, 0.4f + 0.6f * dark));
                    c = Add(Mul(c, 1.0f - m), Mul(cover, m));
                }
                colors[i] = { Saturate(c.x), Saturate(c.y), Saturate(c.z), 1.0f };
            });
            return colors;
        }

        std::shared_ptr<Mesh> MakeMesh(const RockSurface& s, const RockLook& look, const RockShape& shape,
                                       const std::shared_ptr<RHI::IGraphicsDevice>& device, const char* name)
        {
            const std::vector<XMFLOAT4> colors = Colors(s, look, shape.seed);
            const float tile = std::max(look.tile, 0.05f);
            const auto& indices = s.ball->indices;

            struct Corner { XMFLOAT3 position, normal; XMFLOAT4 tangent; XMFLOAT2 uv; XMFLOAT4 color; };
            std::vector<Corner> corners;
            std::vector<uint32_t> triangles;
            triangles.reserve(indices.size());
            // a texture is laid from the side a triangle faces most (box mapping); a point used from two sides is two vertices
            std::vector<int32_t> made(shape.faceted ? 0 : s.positions.size() * 3, -1);
            const auto corner = [&](uint32_t point, int axis, const XMFLOAT3& faceNormal)
            {
                if (!shape.faceted && made[point * 3 + axis] >= 0) return static_cast<uint32_t>(made[point * 3 + axis]);
                const XMFLOAT3& p = s.positions[point];
                const XMFLOAT3 normal = shape.faceted ? faceNormal : s.normals[point];
                XMFLOAT2 uv;
                XMFLOAT3 u, v;
                if (axis == 0)      { uv = { p.z / tile, -p.y / tile }; u = { 0, 0, 1 }; v = { 0, -1, 0 }; }
                else if (axis == 1) { uv = { p.x / tile, p.z / tile };  u = { 1, 0, 0 }; v = { 0, 0, 1 }; }
                else                { uv = { p.x / tile, -p.y / tile }; u = { 1, 0, 0 }; v = { 0, -1, 0 }; }
                const XMFLOAT3 tangent = Normalized(Sub(u, Mul(normal, Dot(normal, u))), Normalized(Cross(normal, { 0, 1, 0.01f })));
                const float handed = Dot(Cross(normal, tangent), v) < 0.0f ? -1.0f : 1.0f;
                corners.push_back({ p, normal, { tangent.x, tangent.y, tangent.z, handed }, uv, colors[point] });
                const uint32_t index = static_cast<uint32_t>(corners.size() - 1);
                if (!shape.faceted) made[point * 3 + axis] = static_cast<int32_t>(index);
                return index;
            };
            for (size_t t = 0; t + 2 < indices.size(); t += 3)
            {
                const uint32_t a = indices[t], b = indices[t + 1], c = indices[t + 2];
                const XMFLOAT3 face = Normalized(Cross(Sub(s.positions[b], s.positions[a]), Sub(s.positions[c], s.positions[a])));
                const float ax = std::fabs(face.x), ay = std::fabs(face.y), az = std::fabs(face.z);
                const int axis = ax >= ay && ax >= az ? 0 : ay >= az ? 1 : 2;
                triangles.push_back(corner(a, axis, face));
                triangles.push_back(corner(b, axis, face));
                triangles.push_back(corner(c, axis, face));
            }

            VertexLayout layout;
            layout.Position().Normal().Tangent().TexCoord(0).Color(0).Finalize();
            auto vertices = std::make_unique<VertexData>(layout);
            vertices->Resize(corners.size());
            for (size_t i = 0; i < corners.size(); ++i)
            {
                const Corner& c = corners[i];
                vertices->SetAttribute(i, RHI::VertexAttributeType::Position, c.position);
                vertices->SetAttribute(i, RHI::VertexAttributeType::Normal, c.normal);
                vertices->SetAttribute(i, RHI::VertexAttributeType::Tangent, c.tangent);
                vertices->SetAttribute(i, RHI::VertexAttributeType::TexCoord0, c.uv);
                vertices->SetAttribute(i, RHI::VertexAttributeType::Color0, c.color);
            }
            auto index = std::make_unique<IndexData>(IndexType::UInt32);
            index->SetIndices(triangles);
            auto resource = std::make_unique<MeshResource>(name ? name : "Rock");
            resource->SetVertexData(std::move(vertices));
            resource->SetIndexData(std::move(index));
            resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
            return std::make_shared<Mesh>(std::move(resource), device);
        }
    }

    // ==================================================================== picking
    bool RockSurface::Raycast(const XMFLOAT3& origin, const XMFLOAT3& direction, float& distance, XMFLOAT3& normal) const
    {
        if (!ball || positions.empty()) return false;
        // the box first: most rays miss the rock
        float enter = 0.0f, leave = 1e30f;
        const float o[3] = { origin.x, origin.y, origin.z }, d[3] = { direction.x, direction.y, direction.z };
        const float lo[3] = { lowest.x, lowest.y, lowest.z }, hi[3] = { highest.x, highest.y, highest.z };
        for (int k = 0; k < 3; ++k)
        {
            if (std::fabs(d[k]) < 1e-12f) { if (o[k] < lo[k] || o[k] > hi[k]) return false; continue; }
            float a = (lo[k] - o[k]) / d[k], b = (hi[k] - o[k]) / d[k];
            if (a > b) std::swap(a, b);
            enter = std::max(enter, a);
            leave = std::min(leave, b);
            if (enter > leave) return false;
        }

        bool hit = false;
        float best = 1e30f;
        const auto& indices = ball->indices;
        for (size_t t = 0; t + 2 < indices.size(); t += 3)
        {
            const XMFLOAT3& a = positions[indices[t]];
            const XMFLOAT3 e1 = Sub(positions[indices[t + 1]], a), e2 = Sub(positions[indices[t + 2]], a);
            const XMFLOAT3 pv = Cross(direction, e2);
            const float det = Dot(e1, pv);
            if (std::fabs(det) < 1e-12f) continue;
            const float inv = 1.0f / det;
            const XMFLOAT3 tv = Sub(origin, a);
            const float u = Dot(tv, pv) * inv;
            if (u < 0.0f || u > 1.0f) continue;
            const XMFLOAT3 qv = Cross(tv, e1);
            const float v = Dot(direction, qv) * inv;
            if (v < 0.0f || u + v > 1.0f) continue;
            const float along = Dot(e2, qv) * inv;
            if (along <= 0.0f || along >= best) continue;
            best = along;
            hit = true;
            const XMFLOAT3 n = Add(Add(Mul(normals[indices[t]], 1.0f - u - v), Mul(normals[indices[t + 1]], u)), Mul(normals[indices[t + 2]], v));
            normal = Normalized(n);
        }
        if (hit) distance = best;
        return hit;
    }

    // ==================================================================== sculpting
    namespace RockSculpting
    {
        const char* ToolName(Tool tool)
        {
            switch (tool)
            {
            case Tool::Grab:    return "Grab";
            case Tool::Inflate: return "Inflate";
            case Tool::Smooth:  return "Smooth";
            case Tool::Flatten: return "Flatten";
            case Tool::Chisel:  return "Chisel";
            case Tool::Roughen: return "Roughen";
            case Tool::Count:   break;
            }
            return "";
        }

        const char* ToolTip(Tool tool)
        {
            switch (tool)
            {
            case Tool::Grab:    return "Pull the stone where you drag it.";
            case Tool::Inflate: return "Swell the stone out (Shift: push it in).";
            case Tool::Smooth:  return "Round off bumps and sharp edges.";
            case Tool::Flatten: return "Level the stone toward the surface where the stroke started.";
            case Tool::Chisel:  return "Cut a flat face where the stroke started, like a broken stone (Shift: fill up to it).";
            case Tool::Roughen: return "Add bumps and pits.";
            case Tool::Count:   break;
            }
            return "";
        }

        void ChoosePlane(const RockSurface& surface, Dab& dab)
        {
            XMFLOAT3 point{ 0, 0, 0 }, normal{ 0, 0, 0 };
            float total = 0.0f;
            for (size_t i = 0; i < surface.positions.size(); ++i)
            {
                const float w = Falloff(Length(Sub(surface.positions[i], dab.centre)), dab.radius);
                if (w <= 0.0f) continue;
                point = Add(point, Mul(surface.positions[i], w));
                normal = Add(normal, Mul(surface.normals[i], w));
                total += w;
            }
            dab.planePoint = total > 0.0f ? Mul(point, 1.0f / total) : dab.centre;
            dab.planeNormal = Normalized(normal, dab.normal);
            if (dab.tool == Tool::Chisel)                      // a little into the stone: the first touch cuts a face
                dab.planePoint = Sub(dab.planePoint, Mul(dab.planeNormal, dab.radius * (0.05f + 0.15f * dab.strength)));
        }

        bool Apply(const RockSurface& surface, RockSculpt& sculpt, const Dab& dab)
        {
            if (!surface.ball || surface.positions.empty() || dab.radius <= 0.0f) return false;
            const uint32_t detail = surface.ball->detail;
            if (sculpt.detail != detail || sculpt.offsets.size() != surface.Points())
            {
                const uint32_t version = sculpt.version;
                sculpt = Rocks::Resampled(sculpt, detail);
                sculpt.version = version;
            }
            const XMFLOAT3 size{ std::max(surface.scale.x, 1e-4f), std::max(surface.scale.y, 1e-4f), std::max(surface.scale.z, 1e-4f) };
            const float dt = std::clamp(dab.dt, 0.0f, 0.1f);
            const float strength = Saturate(dab.strength);
            const float sign = dab.invert ? -1.0f : 1.0f;
            const uint32_t noiseSeed = 77u;
            bool changed = false;

            const auto pass = [&](const Dab& b)
            {
                for (size_t i = 0; i < surface.positions.size(); ++i)
                {
                    const XMFLOAT3& p = surface.positions[i];
                    const float w = Falloff(Length(Sub(p, b.centre)), b.radius);
                    if (w <= 0.0f) continue;
                    XMFLOAT3 move{ 0, 0, 0 };
                    switch (b.tool)
                    {
                    case Tool::Grab:
                        move = Mul(b.drag, w);
                        break;
                    case Tool::Inflate:
                        move = Mul(surface.normals[i], sign * b.radius * 1.2f * strength * w * dt);
                        break;
                    case Tool::Smooth:
                        move = Mul(Sub(NeighbourMean(*surface.ball, surface.positions, i), p), std::min(1.0f, strength * w * dt * 14.0f));
                        break;
                    case Tool::Flatten:
                    {
                        const float off = Dot(Sub(p, b.planePoint), b.planeNormal);
                        move = Mul(b.planeNormal, -off * std::min(1.0f, strength * w * dt * 10.0f));
                        break;
                    }
                    case Tool::Chisel:
                    {
                        // only what stands above the plane goes (Shift: only what lies below it comes up): a hard, flat face
                        const float off = Dot(Sub(p, b.planePoint), b.planeNormal);
                        if (b.invert ? off >= 0.0f : off <= 0.0f) break;
                        const float hard = w > 0.15f ? 1.0f : w / 0.15f;
                        move = Mul(b.planeNormal, -off * std::min(1.0f, (0.35f + strength) * hard * dt * 25.0f));
                        break;
                    }
                    case Tool::Roughen:
                    {
                        const float bump = Fbm(Mul(p, 3.5f / b.radius), 2, noiseSeed);
                        move = Mul(surface.normals[i], sign * bump * b.radius * 0.8f * strength * w * dt);
                        break;
                    }
                    case Tool::Count: break;
                    }
                    if (move.x == 0.0f && move.y == 0.0f && move.z == 0.0f) continue;
                    XMFLOAT3& o = sculpt.offsets[i];
                    o = { o.x + move.x / size.x, o.y + move.y / size.y, o.z + move.z / size.z };
                    changed = true;
                }
            };
            pass(dab);
            if (dab.mirror && std::fabs(dab.centre.x) > dab.radius * 0.25f)
            {
                Dab other = dab;
                other.centre.x = -other.centre.x;
                other.normal.x = -other.normal.x;
                other.drag.x = -other.drag.x;
                other.planePoint.x = -other.planePoint.x;
                other.planeNormal.x = -other.planeNormal.x;
                pass(other);
            }
            if (changed) ++sculpt.version;
            return changed;
        }
    }
}
