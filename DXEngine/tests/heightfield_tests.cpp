// Heightfield: the height grid behind terrain. No GPU, no window.
#include "scene/Heightfield.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

static void TestLayoutIsCentred()
{
    Heightfield hf(5, 3, 2.0f);
    CHECK(Near(hf.Width(), 8.0f) && Near(hf.Depth(), 4.0f));
    CHECK(Near(hf.SampleX(0), -4.0f) && Near(hf.SampleX(4), 4.0f));
    CHECK(Near(hf.SampleZ(0), -2.0f) && Near(hf.SampleZ(2), 2.0f));
}

static void TestHeightAtInterpolatesAndClamps()
{
    Heightfield hf(3, 3, 1.0f);                 // x, z in [-1, 1]
    hf.At(0, 0) = 0; hf.At(1, 0) = 2; hf.At(2, 0) = 4;
    hf.At(0, 1) = 0; hf.At(1, 1) = 2; hf.At(2, 1) = 4;
    hf.At(0, 2) = 6; hf.At(1, 2) = 8; hf.At(2, 2) = 10;
    CHECK(Near(hf.HeightAt(-1, -1), 0.0f));     // exactly on a sample
    CHECK(Near(hf.HeightAt(0, -1), 2.0f));
    CHECK(Near(hf.HeightAt(-0.5f, -1), 1.0f));  // halfway between two samples
    CHECK(Near(hf.HeightAt(0, 0.5f), 5.0f));    // halfway between row 1 (2) and row 2 (8)
    CHECK(Near(hf.HeightAt(99, 99), 10.0f));    // outside: the nearest edge
    CHECK(Near(hf.HeightAt(-99, -99), 0.0f));
}

static void TestNormals()
{
    Heightfield flat(9, 9, 1.0f);
    float nx, ny, nz;
    flat.NormalAt(0.3f, -0.7f, nx, ny, nz);
    CHECK(Near(nx, 0) && Near(ny, 1) && Near(nz, 0));

    Heightfield ramp(9, 9, 1.0f);               // height = 0.5 * x: rises towards +x
    for (uint32_t r = 0; r < 9; ++r)
        for (uint32_t c = 0; c < 9; ++c) ramp.At(c, r) = 0.5f * ramp.SampleX(c);
    ramp.NormalAt(0, 0, nx, ny, nz);
    const float len = std::sqrt(0.25f + 1.0f);
    CHECK(Near(nx, -0.5f / len) && Near(ny, 1.0f / len) && Near(nz, 0));   // leans away from the uphill side
    CHECK(Near(nx * nx + ny * ny + nz * nz, 1.0f));
}

static void TestNoiseIsDeterministicSmoothAndBounded()
{
    Heightfield a(65, 65, 1.0f), b(65, 65, 1.0f), c(65, 65, 1.0f);
    a.FillNoise(7, 10.0f, 32.0f, 4);
    b.FillNoise(7, 10.0f, 32.0f, 4);
    c.FillNoise(8, 10.0f, 32.0f, 4);

    float lo = 1e9f, hi = -1e9f, maxStep = 0.0f, maxDiffSeed = 0.0f;
    bool same = true;
    for (uint32_t r = 0; r < 65; ++r)
        for (uint32_t col = 0; col < 65; ++col)
        {
            const float h = a.At(col, r);
            lo = std::fmin(lo, h); hi = std::fmax(hi, h);
            same = same && (h == b.At(col, r));
            maxDiffSeed = std::fmax(maxDiffSeed, std::fabs(h - c.At(col, r)));
            if (col > 0) maxStep = std::fmax(maxStep, std::fabs(h - a.At(col - 1, r)));
        }
    CHECK(same);                    // same seed, same hills
    CHECK(maxDiffSeed > 0.5f);      // another seed, other hills
    CHECK(lo >= 0.0f && hi <= 10.0f);
    CHECK(hi - lo > 2.0f);          // not flat
    CHECK(maxStep < 2.5f);          // smooth: one metre sideways never changes the height by a quarter of the whole range
    std::printf("noise: heights %.2f .. %.2f, steepest one-metre step %.2f\n", lo, hi, maxStep);
}

int main()
{
    TestLayoutIsCentred();
    TestHeightAtInterpolatesAndClamps();
    TestNormals();
    TestNoiseIsDeterministicSmoothAndBounded();
    std::printf(g_failed ? "heightfield_tests: %d FAILED\n" : "heightfield_tests: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
