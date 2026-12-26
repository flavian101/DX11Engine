// Rings on water as numbers: how they spread, come back from a wall, die on a beach and stay where they are when the window moves
// (scene/water/RippleField). No GPU, no scene.
// ripple_field_tests --cost: what a step and the picture of it cost.
#include "scene/water/RippleField.h"
#include <DirectXPackedVector.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// deep water at height 5 everywhere
static void Deep(const RippleField::Block& b)
{
    for (int i = 0; i < b.columns * b.rows; ++i) { b.level[i] = 5.0f; b.depth[i] = 10.0f; }
}

// 'depth' says how deep it is at a place
template<typename Depth> static RippleField::Water By(Depth depth)
{
    return [depth](const RippleField::Block& b)
    {
        for (int r = 0; r < b.rows; ++r)
            for (int c = 0; c < b.columns; ++c)
            {
                b.level[r * b.columns + c] = 5.0f;
                b.depth[r * b.columns + c] = depth(b.left + (c + 0.5f) * b.cell, b.front + (r + 0.5f) * b.cell);
            }
    };
}

static RippleField::Dent Round(float x, float z, float radius, float height) { return { x, z, radius * radius, 0.0f, radius * radius, height }; }

static void Run(RippleField& f, float seconds) { for (int i = 0, n = static_cast<int>(std::lround(seconds / RippleField::kStep)); i < n; ++i) f.Step(); }

// the largest height on the way from (x0, z0) to (x1, z1), and how far along it is
static float Highest(const RippleField& f, float x0, float z0, float x1, float z1, float* where = nullptr)
{
    float most = 0.0f;
    for (int i = 0; i <= 1000; ++i)
    {
        const float t = i / 1000.0f, h = std::fabs(f.HeightAt(x0 + (x1 - x0) * t, z0 + (z1 - z0) * t));
        if (h > most) { most = h; if (where) *where = t * std::hypot(x1 - x0, z1 - z0); }
    }
    return most;
}

static DirectX::XMFLOAT2 Slope(const std::vector<uint32_t>& texels, const RippleField& f, float x, float z)
{
    const int c = static_cast<int>((x - f.Left()) / f.Cell()), r = static_cast<int>((z - f.Front()) / f.Cell());
    const uint32_t t = texels[static_cast<size_t>(r) * f.Cells() + c];
    return { DirectX::PackedVector::XMConvertHalfToFloat(static_cast<uint16_t>(t & 0xFFFF)), DirectX::PackedVector::XMConvertHalfToFloat(static_cast<uint16_t>(t >> 16)) };
}

static void TestSpreads()
{
    RippleField f(256, 0.125f);
    CHECK(f.Cells() == 256 && f.Width() == 32.0f && f.Calm());
    CHECK(f.MoveTo(0, 0, Deep) && f.AnyWater() && f.Left() == -16.0f && f.Front() == -16.0f);
    float level = 0.0f;
    CHECK(f.LevelAt(3, -4, level) && level == 5.0f && !f.LevelAt(17, 0, level));

    f.Push({}, Round(0, 0, 0.4f, 0.1f));
    CHECK(!f.Calm() && f.HeightAt(0, 0) > 0.08f);
    // the ring's front goes at kSpeed, the same in every direction
    float along = 0.0f, across = 0.0f;
    Run(f, 1.5f);
    const float a = Highest(f, 1.0f, 0, 8, 0, &along), b = Highest(f, 1.0f / std::sqrt(2.0f), 1.0f / std::sqrt(2.0f), 6, 6, &across);
    CHECK(a > 0.002f && a < 0.05f && std::fabs(a - b) < 0.25f * a);
    CHECK(std::fabs(along + 1.0f - 1.5f * RippleField::kSpeed) < 0.6f && std::fabs(along - across) < 0.3f);
    CHECK(Highest(f, 4.0f, 0, 12, 0) < 0.0005f);                                   // nothing runs ahead of it
    CHECK(std::fabs(f.HeightAt(2, 1) - f.HeightAt(-2.0f, 1)) < 0.002f);

    // it is gone after a while, and then the field rests
    Run(f, 14.0f);
    CHECK(f.Calm() && f.HeightAt(1, 1) == 0.0f);
}

static void TestFade()
{
    const auto left = [](float fade)
    {
        RippleField f(256, 0.125f);
        f.MoveTo(0, 0, Deep);
        f.SetFade(fade);
        f.Push({}, Round(0, 0, 0.4f, 0.1f));
        Run(f, 2.0f);
        return Highest(f, 0, 0, 8, 0);
    };
    const float slow = left(20.0f), usual = left(4.0f), quick = left(0.5f);
    std::printf("  after 2 s: %.4f of a slow one, %.4f of a usual one, %.4f of a quick one\n", slow, usual, quick);
    CHECK(slow > usual * 1.5f && usual > quick * 10.0f);
}

static void TestStandingStill()
{
    RippleField f(128, 0.125f);
    f.MoveTo(0, 0, Deep);
    const RippleField::Dent here = Round(1, 1, 0.4f, 0.1f);
    for (int i = 0; i < 100; ++i) { f.Push(here, here); f.Step(); }
    CHECK(f.Calm());
    // what comes and goes leaves as much water as there was (rings that fade go back to level, and take their water along: none here)
    f.SetFade(1000.0f);
    RippleField::Dent at = here;
    f.Push({}, at);
    for (int i = 0; i < 30; ++i) { RippleField::Dent next = at; next.x += 0.03f; f.Push(at, next); at = next; f.Step(); }
    f.Push(at, {});
    double sum = 0.0;
    for (float x = -7.9f; x < 7.9f; x += 0.0625f) for (float z = -7.9f; z < 7.9f; z += 0.0625f) sum += f.HeightAt(x, z);
    CHECK(std::fabs(sum * 0.0625 * 0.0625) < 0.002);                              // cubic metres; a dent alone is 0.02
}

// The wake of something faster than the rings is a V: behind it, and nothing before it.
static void TestWake()
{
    RippleField f(256, 0.125f);
    f.MoveTo(0, 0, Deep);
    RippleField::Dent at = Round(-6, 0, 0.4f, 0.09f);
    f.Push(at, at);
    for (int i = 0; i < 180; ++i) { RippleField::Dent next = at; next.x += 4.0f * RippleField::kStep; f.Push(at, next); at = next; f.Step(); }
    CHECK(std::fabs(at.x - 6.0f) < 0.01f);
    CHECK(Highest(f, 7.0f, 0, 10, 0) < 0.0005f);
    float wide1 = 0.0f, wide2 = 0.0f;
    const float one = Highest(f, 4, 0.5f, 4, 8, &wide1), two = Highest(f, 1, 0.5f, 1, 8, &wide2);
    CHECK(one > 0.004f && two > 0.004f && wide2 > wide1 + 0.6f);
}

static void TestBanks()
{
    // a wall at x = 2: nothing gets behind it, and the ring comes back
    RippleField open(256, 0.125f), wall(256, 0.125f), beach(256, 0.125f);
    open.MoveTo(0, 0, Deep);
    wall.MoveTo(0, 0, By([](float x, float) { return x < 2.0f ? 10.0f : 0.0f; }));
    beach.MoveTo(0, 0, By([](float x, float) { return x < 2.0f ? (2.0f - x) * 0.15f : 0.0f; }));
    for (RippleField* f : { &open, &wall, &beach }) { f->SetFade(20.0f); f->Push({}, Round(0, 0, 0.4f, 0.1f)); Run(*f, 2.2f); }
    CHECK(Highest(wall, 2.2f, 0, 10, 0) == 0.0f && Highest(beach, 2.2f, 0, 10, 0) == 0.0f && Highest(open, 2.2f, 0, 10, 0) > 0.004f);
    const float back = Highest(wall, 0.0f, 0, 1.9f, 0), none = Highest(open, 0.0f, 0, 1.0f, 0), died = Highest(beach, 0.0f, 0, 1.9f, 0);
    CHECK(back > none * 1.5f && died < back * 0.5f);
    // no slope is shown on land, and none is made by the bank itself
    std::vector<uint32_t> texels;
    wall.Write(1.0f, texels);
    CHECK(Slope(texels, wall, 2.3f, 0).x == 0.0f && std::fabs(Slope(texels, wall, 1.9f, 0).x) < 0.2f);

    // all land: nothing to do
    RippleField land(64, 0.125f);
    land.MoveTo(0, 0, By([](float, float) { return -1.0f; }));
    CHECK(!land.AnyWater());
    land.Push({}, Round(0, 0, 0.4f, 0.1f));
    land.Step();
    CHECK(land.Calm());
}

// The window goes with the player; what is on the water stays where it is.
static void TestMoves()
{
    RippleField still(256, 0.125f), f(256, 0.125f);
    int asked = 0;
    const RippleField::Water count = [&](const RippleField::Block& b) { asked += b.columns * b.rows; Deep(b); };
    still.MoveTo(0, 0, Deep);
    f.MoveTo(0, 0, count);
    CHECK(asked == 256 * 256);
    for (RippleField* one : { &still, &f }) one->Push({}, Round(1, -1, 0.4f, 0.1f));
    asked = 0;
    CHECK(!f.MoveTo(0.2f, 0.2f, count) && asked == 0);
    for (int i = 0; i < 60; ++i) { still.Step(); f.Step(); f.MoveTo(i * 0.05f, i * -0.03f, count); }
    CHECK(f.Left() > -14.0f && asked > 0 && asked < 256 * 256 / 3);
    float worst = 0.0f;
    for (float x = -4; x <= 4; x += 0.11f) for (float z = -4; z <= 4; z += 0.11f) worst = std::max(worst, std::fabs(f.HeightAt(x, z) - still.HeightAt(x, z)));
    CHECK(worst < 1e-5f && Highest(f, 0, -1, 4, -1) > 0.002f);
    // the water it finds is the right one there
    RippleField shore(128, 0.125f);
    const auto half = By([](float x, float z) { return 20.0f - x + 0.0f * z; });
    float level = 0.0f;
    shore.MoveTo(10, 0, half);
    for (float x = 10; x < 24; x += 0.7f) shore.MoveTo(x, x - 10, half);
    CHECK(shore.LevelAt(19.9f, 13, level) && !shore.LevelAt(20.1f, 13, level) && shore.LevelAt(19.0f, 9, level));
    // far away nothing is left
    CHECK(f.MoveTo(500, 500, count) && f.Calm());
    // it goes on in the far corners of a world, and with no number at all
    f.MoveTo(-1.0e30f, 1.0e30f, count);
    f.Push({}, { NAN, 0, 1, 0, 1, 0.1f });
    f.Push({}, Round(0, 0, INFINITY, 0.1f));
    f.Step();
    CHECK(std::isfinite(f.HeightAt(0, 0)));
}

static void TestWrite()
{
    RippleField f(256, 0.125f);
    f.MoveTo(0, 0, Deep);
    std::vector<uint32_t> texels;
    f.Write(1.0f, texels);
    CHECK(texels.size() == 256 * 256 && texels[1000] == 0);
    f.Push({}, Round(0, 0, 1.0f, 0.1f));
    f.Step();
    f.Step();
    f.Write(1.0f, texels);
    for (const DirectX::XMFLOAT2 p : { DirectX::XMFLOAT2{ 0.5f, 0.1f }, { -0.5f, 0.3f }, { 0.2f, -0.6f } })
    {
        // the middle of the cell, and the slope as a difference of heights
        const float x = (std::floor(p.x / 0.125f) + 0.5f) * 0.125f, z = (std::floor(p.y / 0.125f) + 0.5f) * 0.125f;
        const DirectX::XMFLOAT2 s = Slope(texels, f, x, z);
        const float sx = (f.HeightAt(x + 0.125f, z) - f.HeightAt(x - 0.125f, z)) / 0.25f, sz = (f.HeightAt(x, z + 0.125f) - f.HeightAt(x, z - 0.125f)) / 0.25f;
        CHECK(std::fabs(s.x - sx) < 2e-4f && std::fabs(s.y - sz) < 2e-4f && std::fabs(sx) + std::fabs(sz) > 0.01f);
    }
    // between two steps is between their pictures
    std::vector<uint32_t> before, middle;
    f.Write(0.0f, before);
    f.Write(0.5f, middle);
    const float a = Slope(before, f, 0.6f, 0).x, b = Slope(texels, f, 0.6f, 0).x, m = Slope(middle, f, 0.6f, 0).x;
    CHECK(std::fabs(m - 0.5f * (a + b)) < 2e-4f && a != b);
    // whatever is done to it, the picture is of numbers and steep at most by kSteepest; its border is level
    for (int i = 0; i < 200; ++i) { f.Push({}, Round(-15.0f + 0.15f * i, 3, 0.3f, i % 2 ? 5.0f : -5.0f)); f.Step(); }
    f.Write(1.0f, texels);
    bool fine = true, level = true;
    for (int r = 0; r < 256; ++r)
        for (int c = 0; c < 256; ++c)
        {
            const uint32_t t = texels[r * 256 + c] & 0x7FFF7FFFu;                     // (without the signs)
            for (const uint32_t half : { t & 0xFFFFu, t >> 16 }) fine &= std::fabs(DirectX::PackedVector::XMConvertHalfToFloat(static_cast<uint16_t>(half))) <= RippleField::kSteepest;
            if (r == 0 || c == 0 || r == 255 || c == 255) level &= t == 0;
        }
    CHECK(fine && level);
    Run(f, 30.0f);
    CHECK(f.Calm());                                                               // it did not tear itself apart
}

// Only where something moves is worked on: a ring in a corner goes through all of it as one in a field where everything moves does.
static void TestOnlyWhereItMoves()
{
    RippleField alone(128, 0.125f), busy(128, 0.125f), all(128, 0.125f);
    for (RippleField* f : { &alone, &busy, &all }) { f->MoveTo(0, 0, Deep); f->SetFade(20.0f); }
    int first = 0, last = 0;
    CHECK(!alone.WrittenRows(first, last));
    for (RippleField* f : { &busy, &all }) for (float x = -7.5f; x < 8; x += 0.5f) for (float z = -7.5f; z < 8; z += 0.5f) f->Push({}, Round(x, z, 0.3f, 0.02f));
    for (RippleField* f : { &alone, &busy }) f->Push({}, Round(-3, 2, 0.4f, 0.1f));
    CHECK(alone.WrittenRows(first, last) && first >= 74 && last <= 86);
    std::vector<uint32_t> texels;
    float worst = 0.0f;
    for (int i = 0; i < 200; ++i)
    {
        for (RippleField* f : { &alone, &busy, &all }) f->Step();
        if (i % 40) continue;
        for (float x = -6; x < 6; x += 0.2f) for (float z = -6; z < 6; z += 0.2f) worst = std::max(worst, std::fabs(busy.HeightAt(x, z) - all.HeightAt(x, z) - alone.HeightAt(x, z)));
        CHECK(alone.WrittenRows(first, last));
        alone.Write(1.0f, texels);
        bool none = true;
        for (int r = 0; r < 128; ++r) for (int c = 0; c < 128; ++c) if (r < first || r > last) none &= texels[r * 128 + c] == 0;
        CHECK(none);
    }
    std::printf("  a ring by itself and among others: %.6f m apart at most\n", worst);
    CHECK(worst < 1.0e-4f);
}

static void TestRainDrop()
{
    RippleField f(256, 0.08f);
    f.MoveTo(0, 0, Deep);
    f.Drop(0, 0, 0.02f);
    CHECK(f.HeightAt(0.04f, 0.04f) < -0.003f);
    double sum = 0.0;
    for (float x = -1; x < 1; x += 0.02f) for (float z = -1; z < 1; z += 0.02f) sum += f.HeightAt(x, z) * 0.0004;
    CHECK(std::fabs(sum) < 1e-4);
    Run(f, 0.5f);
    CHECK(Highest(f, 0.4f, 0, 3, 0) > 0.0002f);
}

static int Cost()
{
    using Clock = std::chrono::steady_clock;
    for (const int cells : { 128, 256, 512 })
    {
        RippleField f(cells, 0.125f);
        f.MoveTo(0, 0, Deep);
        f.SetFade(100.0f);
        std::vector<uint32_t> texels;
        double step = 1e9, write = 1e9, push = 1e9;
        for (int i = 0; i < 400; ++i)
        {
            const RippleField::Dent a = Round(i * 0.01f, 0, 0.4f, 0.1f), b = Round(i * 0.01f + 0.01f, 0, 0.4f, 0.1f);
            const auto t0 = Clock::now(); f.Push(a, b);
            const auto t1 = Clock::now(); f.Step();
            const auto t2 = Clock::now(); f.Write(0.5f, texels);
            const auto t3 = Clock::now();
            const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
            push = std::min(push, ms(t1 - t0)); step = std::min(step, ms(t2 - t1)); write = std::min(write, ms(t3 - t2));
        }
        std::printf("%d x %d: a step %.3f ms, its picture %.3f ms, a push %.4f ms\n", cells, cells, step, write, push);
    }
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 1 && !std::strcmp(argv[1], "--cost")) return Cost();
    TestSpreads();
    TestFade();
    TestStandingStill();
    TestWake();
    TestBanks();
    TestMoves();
    TestWrite();
    TestRainDrop();
    TestOnlyWhereItMoves();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
