// ScatterOnTerrain: where trees go. No GPU, no window.
#include "scene/terrain/TerrainScatter.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static Heightfield Hills()
{
    Heightfield hf(129, 129, 1.5f);                 // 192 m square
    hf.FillNoise(3, 12.0f, 60.0f, 4);
    return hf;
}

static void TestRulesAreRespected()
{
    Heightfield hf = Hills();
    ScatterSettings s; s.seed = 5; s.count = 150; s.minDistance = 5.0f; s.maxSlopeDegrees = 25.0f; s.edgeMargin = 4.0f;
    auto pts = ScatterOnTerrain(hf, s);
    CHECK(pts.size() > 50 && pts.size() <= s.count);
    for (size_t i = 0; i < pts.size(); ++i)
    {
        const auto& p = pts[i];
        float nx, ny, nz; hf.NormalAt(p.x, p.z, nx, ny, nz);
        CHECK(std::fabs(p.y - hf.HeightAt(p.x, p.z)) < 1e-4f);             // stands on the ground
        CHECK(ny >= std::cos(25.0f * 3.14159265f / 180.0f) - 1e-4f);        // not on a cliff
        CHECK(std::fabs(p.x) <= hf.Width() * 0.5f - 4.0f + 1e-3f);          // inside the margin
        CHECK(std::fabs(p.z) <= hf.Depth() * 0.5f - 4.0f + 1e-3f);
        CHECK(p.scale >= s.minScale && p.scale <= s.maxScale);
        for (size_t j = i + 1; j < pts.size(); ++j)
        {
            const float dx = p.x - pts[j].x, dz = p.z - pts[j].z;
            CHECK(dx * dx + dz * dz >= 25.0f - 1e-3f);                      // never closer than minDistance
        }
    }
}

static void TestDeterministic()
{
    Heightfield hf = Hills();
    ScatterSettings s; s.seed = 11; s.count = 80;
    auto a = ScatterOnTerrain(hf, s), b = ScatterOnTerrain(hf, s);
    CHECK(a.size() == b.size());
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) same = a[i].x == b[i].x && a[i].z == b[i].z && a[i].yawDegrees == b[i].yawDegrees;
    CHECK(same);
    s.seed = 12;
    auto c = ScatterOnTerrain(hf, s);
    CHECK(c.empty() || a.empty() || c[0].x != a[0].x);
}

static void TestCrowdedAreaGivesFewerNotForever()
{
    Heightfield hf(11, 11, 1.0f);                   // 10 m square
    ScatterSettings s; s.count = 1000; s.minDistance = 4.0f; s.edgeMargin = 1.0f;
    auto pts = ScatterOnTerrain(hf, s);
    CHECK(pts.size() >= 1 && pts.size() < 20);      // returned, and not 1000

    s.edgeMargin = 50.0f;                           // margin bigger than the terrain: nothing, no crash
    CHECK(ScatterOnTerrain(hf, s).empty());
}

static void TestCliffsGetNothing()
{
    Heightfield wall(33, 33, 1.0f);                 // a 3 m rise per metre: far steeper than any limit
    for (uint32_t r = 0; r < 33; ++r)
        for (uint32_t c = 0; c < 33; ++c) wall.At(c, r) = 3.0f * c;
    ScatterSettings s; s.count = 50; s.edgeMargin = 2.0f; s.maxSlopeDegrees = 30.0f;
    CHECK(ScatterOnTerrain(wall, s).empty());
}

int main()
{
    TestRulesAreRespected();
    TestDeterministic();
    TestCrowdedAreaGivesFewerNotForever();
    TestCliffsGetNothing();
    std::printf(g_failed ? "terrain_scatter_tests: %d FAILED\n" : "terrain_scatter_tests: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
