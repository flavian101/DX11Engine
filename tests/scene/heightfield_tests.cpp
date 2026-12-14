// Heightfield: the height grid behind terrain. No GPU, no window.
#include "scene/terrain/Heightfield.h"
#include <cmath>
#include <cstdio>
#include <vector>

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

// ---- the ground from a picture (a heightmap)

static void TestPictureOrientationIsAMapSeenFromAbove()
{
    // 3 x 3 picture, row 0 = the top. Brighter to the right, and the top row is brighter than the bottom row.
    //   top    :  100  200  300
    //   middle :  100  200  300
    //   bottom :    0  100  200
    const uint16_t picture[9] = { 100, 200, 300,   100, 200, 300,   0, 100, 200 };
    Heightfield hf(3, 3, 1.0f);                 // x, z in [-1, 1]
    hf.FillFromGrid16(picture, 3, 3, 0.0f, 65535.0f);        // scale 65535: a sample's height is its number

    // x: the picture's left is -x, its right is +x
    CHECK(Near(hf.At(0, 1), 100.0f) && Near(hf.At(1, 1), 200.0f) && Near(hf.At(2, 1), 300.0f));
    // z: the picture's TOP is the far side (+z = the last row of the grid), its bottom is -z
    CHECK(Near(hf.At(0, 2), 100.0f) && Near(hf.At(2, 2), 300.0f));     // grid row 2 (z = +1) = the picture's top row
    CHECK(Near(hf.At(0, 0), 0.0f) && Near(hf.At(2, 0), 200.0f));       // grid row 0 (z = -1) = the picture's bottom row
    CHECK(hf.HeightAt(1, 1) > hf.HeightAt(-1, -1));                      // so the far right corner is higher than the near left one
}

static void TestPictureBaseScaleAndPrecision()
{
    // black = baseHeight, white = baseHeight + heightScale, and ONE step of 16 bits is not lost
    const uint16_t row[8] = { 0, 1, 32768, 65535,   0, 1, 32768, 65535 };
    Heightfield g(4, 2, 1.0f);
    g.FillFromGrid16(row, 4, 2, -5.0f, 100.0f);
    CHECK(Near(g.At(0, 0), -5.0f));
    CHECK(Near(g.At(3, 0), 95.0f));
    CHECK(Near(g.At(2, 0), -5.0f + 100.0f * 32768.0f / 65535.0f));
    CHECK(g.At(1, 0) > g.At(0, 0));                             // sample value 1 is above 0: 8 bits would have lost it
    CHECK(Near(g.At(1, 0) - g.At(0, 0), 100.0f / 65535.0f, 1e-5f));
}

static void TestPictureResamplesToAnyGridSize()
{
    // 2 x 2 picture laid on a 5 x 5 grid: bilinear, so the middle is the average and the corners are the picture's corners
    const uint16_t picture[4] = { 0, 40000,   20000, 60000 };     // top: 0 40000, bottom: 20000 60000
    Heightfield hf(5, 5, 1.0f);
    hf.FillFromGrid16(picture, 2, 2, 0.0f, 65535.0f);
    CHECK(Near(hf.At(0, 4), 0.0f) && Near(hf.At(4, 4), 40000.0f));          // the top row is the far (last) grid row
    CHECK(Near(hf.At(0, 0), 20000.0f) && Near(hf.At(4, 0), 60000.0f));
    CHECK(Near(hf.At(2, 2), (0.0f + 40000.0f + 20000.0f + 60000.0f) / 4.0f, 0.5f));
    CHECK(Near(hf.At(2, 4), 20000.0f, 0.5f));                                // halfway along the top edge

    // a picture bigger than the grid is sampled down: the corners are still the corners
    std::vector<uint16_t> big(65 * 65, 1000);
    big[0] = 9000; big[64] = 7000;                                           // top-left, top-right of the picture
    Heightfield small(3, 3, 1.0f);
    small.FillFromGrid16(big.data(), 65, 65, 0.0f, 65535.0f);
    CHECK(Near(small.At(0, 2), 9000.0f) && Near(small.At(2, 2), 7000.0f));

    // nothing to do for an empty picture
    Heightfield untouched(3, 3, 1.0f);
    untouched.At(1, 1) = 42.0f;
    untouched.FillFromGrid16(nullptr, 3, 3, 0.0f, 1.0f);
    untouched.FillFromGrid16(picture, 0, 2, 0.0f, 1.0f);
    CHECK(Near(untouched.At(1, 1), 42.0f));
}

int main()
{
    TestLayoutIsCentred();
    TestHeightAtInterpolatesAndClamps();
    TestNormals();
    TestNoiseIsDeterministicSmoothAndBounded();
    TestPictureOrientationIsAMapSeenFromAbove();
    TestPictureBaseScaleAndPrecision();
    TestPictureResamplesToAnyGridSize();
    std::printf(g_failed ? "heightfield_tests: %d FAILED\n" : "heightfield_tests: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
