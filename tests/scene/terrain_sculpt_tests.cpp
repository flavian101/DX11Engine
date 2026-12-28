// Sculpted terrain: tiled copy-on-write heights, the revision store, the .terrain file, brush maths, the ground raycast, which chunks an
// edit touches. No GPU, no window.
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainRaycast.h"
#include "scene/terrain/TerrainSculpt.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

static void TestTilesAreSharedUntilWritten()
{
    Heightfield a(200, 200, 1.0f);                   // 4 x 4 tiles of 64
    CHECK(a.TileCount() == 16);
    a.At(5, 5) = 3.0f;
    a.At(130, 70) = 4.0f;
    CHECK(a.PrivateTileCount() >= 2);

    Heightfield b = a;                               // a copy: every tile shared
    CHECK(b.PrivateTileCount() == 0 && a.PrivateTileCount() == 0);
    CHECK(a.SharesTileWith(b, 5, 5) && a.SharesTileWith(b, 199, 199));

    b.At(5, 5) = 9.0f;                               // writing detaches ONE tile, in the writer only
    CHECK(Near(a.At(5, 5), 3.0f) && Near(b.At(5, 5), 9.0f));
    CHECK(!a.SharesTileWith(b, 5, 5));
    CHECK(a.SharesTileWith(b, 130, 70) && a.SharesTileWith(b, 199, 199));
    const Heightfield& readB = b;                    // READ through a const reference: writing through b.At would detach the tile it reads
    CHECK(Near(readB.At(130, 70), 4.0f));            // the rest of b is intact
    CHECK(b.PrivateTileCount() == 1);

    const Heightfield& c = b;                        // reading through a const reference never detaches
    Heightfield d = b;
    for (uint32_t r = 0; r < 200; r += 7) for (uint32_t col = 0; col < 200; col += 7) (void)c.At(col, r);
    CHECK(d.SharesTileWith(b, 5, 5));
}

// The whole ground at once: slopes change, level ground and the rim (where another terrain is joined) do not, the same every time.
static void TestWeatherAWholeGround()
{
    const auto hill = []
    {
        Heightfield h(257, 257, 2.0f);
        for (uint32_t r = 0; r < 257; ++r)
            for (uint32_t c = 0; c < 257; ++c) h.At(c, r) = 60.0f * std::exp(-(std::pow((c - 128.0f) / 40.0f, 2.0f) + std::pow((r - 128.0f) / 40.0f, 2.0f)));
        return h;
    };
    const Heightfield before = hill();
    Heightfield a = hill(), b = hill();
    TerrainWeather how;
    const SampleRect rect = TerrainSculpt::Weather(a, how);
    TerrainSculpt::Weather(b, how);
    CHECK(!rect.empty());
    const Heightfield& after = a;
    float most = 0.0f, level = 0.0f, rim = 0.0f, lost = 0.0f;
    bool same = true, finite = true;
    for (uint32_t r = 0; r < 257; ++r)
        for (uint32_t c = 0; c < 257; ++c)
        {
            const float change = after.At(c, r) - before.At(c, r), away = std::hypot(c - 128.0f, r - 128.0f);
            finite &= std::isfinite(change);
            same &= after.At(c, r) == static_cast<const Heightfield&>(b).At(c, r);
            most = std::max(most, std::fabs(change));
            if (away > 118.0f) level = std::max(level, std::fabs(change));
            if (c == 0 || r == 0 || c == 256 || r == 256) rim = std::max(rim, std::fabs(change));
            lost += change;
        }
    std::printf("  weathered: at most %.2f m, on level ground %.3f m, on average %.3f m\n", most, level, lost / (257.0f * 257.0f));
    CHECK(finite && same && most > 1.0f && most < 15.0f && level < 0.1f && rim == 0.0f);
    CHECK(std::fabs(lost / (257.0f * 257.0f)) < 0.5f);                      // moved, not taken

    how.seed = 2;
    Heightfield c = hill();
    TerrainSculpt::Weather(c, how);
    CHECK(static_cast<const Heightfield&>(c).At(150, 128) != after.At(150, 128));
    how.ridges = how.rain = 0.0f;
    CHECK(TerrainSculpt::Weather(c, how).empty());
    Heightfield flat(65, 65, 1.0f);
    CHECK(TerrainSculpt::Weather(flat, TerrainWeather()).empty());          // nothing for the rain to run down

    // a wall of 40 m over 4: rain runs down it, but leaves no spikes on it or at its foot
    Heightfield wall(257, 257, 0.5f);
    const auto wallAt = [](float z) { return 10.0f * std::clamp(z, 0.0f, 4.0f) + 0.4f * std::max(z - 4.0f, 0.0f); };
    for (uint32_t r = 0; r < 257; ++r)
        for (uint32_t col = 0; col < 257; ++col) wall.At(col, r) = wallAt(wall.SampleZ(r));
    how = TerrainWeather();
    how.ridges = how.rain = 1.0f;
    CHECK(!TerrainSculpt::Weather(wall, how).empty());
    const Heightfield& rained = wall;
    float spike = 0.0f, face = 0.0f;
    for (uint32_t r = 1; r < 256; ++r)
        for (uint32_t col = 1; col < 256; ++col)
        {
            const float beside = std::max(rained.At(col - 1, r), rained.At(col + 1, r));             // (along the wall, where all was level)
            spike = std::max(spike, rained.At(col, r) - beside);
            if (const float z = wall.SampleZ(r); z > 1.2f && z < 2.8f) face = std::max(face, std::fabs(rained.At(col, r) - wallAt(z)));
        }
    std::printf("  a wall: a sample stands out by %.2f m at most, its face changed by %.3f m\n", spike, face);
    CHECK(spike < 0.6f && face < 0.01f);

    Heightfield big(1025, 1025, 2.0f);
    for (uint32_t r = 0; r < 1025; ++r)
        for (uint32_t col = 0; col < 1025; ++col) big.At(col, r) = 40.0f * std::sin(col * 0.02f) * std::cos(r * 0.017f);
    const auto start = std::chrono::steady_clock::now();
    TerrainSculpt::Weather(big, TerrainWeather());
    std::printf("  2 km of it: %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}

static void TestFreshGroundIsOneSharedTile()
{
    Heightfield big(1025, 1025, 2.0f);
    CHECK(big.TileCount() == 17 * 17);
    CHECK(big.PrivateTileCount() == 0);              // every tile is the one zero tile
    big.At(1000, 1000) = 1.0f;
    CHECK(big.PrivateTileCount() == 1);
    CHECK(Near(big.At(0, 0), 0.0f) && Near(big.At(1000, 1000), 1.0f) && Near(big.At(1024, 1024), 0.0f));
}

static void TestEdgeTilesHoldTheLastSamples()
{
    Heightfield h(65, 70, 1.0f);                     // one tile wide plus one sample, two rows of tiles
    h.At(64, 69) = 7.0f;
    h.At(63, 63) = 2.0f;
    CHECK(Near(h.At(64, 69), 7.0f) && Near(h.At(63, 63), 2.0f) && Near(h.At(64, 0), 0.0f));
    float lo, hi;
    h.RangeIn(0, 0, 64, 69, lo, hi);
    CHECK(Near(lo, 0.0f) && Near(hi, 7.0f));
    h.RangeIn(60, 60, 64, 64, lo, hi);
    CHECK(Near(lo, 0.0f) && Near(hi, 2.0f));
    h.RangeIn(10, 10, 5, 5, lo, hi);                 // empty rectangle
    CHECK(lo == 0.0f && hi == 0.0f);
}

static void TestCopyOutAndIn()
{
    Heightfield a(70, 66, 1.0f);
    for (uint32_t r = 0; r < 66; ++r) for (uint32_t c = 0; c < 70; ++c) a.At(c, r) = float(r * 100 + c);
    std::vector<float> flat;
    a.CopyOut(flat);
    CHECK(flat.size() == 70u * 66u && Near(flat[3 * 70 + 5], 305.0f));
    Heightfield b(70, 66, 1.0f);
    b.CopyIn(flat.data());
    bool same = true;
    for (uint32_t r = 0; r < 66; ++r) for (uint32_t c = 0; c < 70; ++c) same = same && a.At(c, r) == b.At(c, r);
    CHECK(same);
}

static void TestStoreKeepsVersions()
{
    TerrainDataStore store;
    const uint64_t id = store.NewId();
    CHECK(id != 0 && store.NewId() != id);
    CHECK(store.NextRevision(id) == 1);

    Heightfield g(100, 100, 1.0f);
    g.At(10, 10) = 5.0f;
    store.Put(id, 1, g);
    g.At(10, 10) = 8.0f;                              // the live ground moves on; version 1 must not
    store.Put(id, 2, g);
    g.At(10, 10) = 11.0f;

    const auto v1 = store.Get(id, 1), v2 = store.Get(id, 2);
    CHECK(v1 && v2 && Near(v1->At(10, 10), 5.0f) && Near(v2->At(10, 10), 8.0f) && Near(g.At(10, 10), 11.0f));
    CHECK(store.Get(id, 3) == nullptr && store.Get(id + 1, 1) == nullptr);
    CHECK(store.NextRevision(id) == 3);

    // the two versions share every tile the edit did not touch
    CHECK(v1->SharesTileWith(*v2, 90, 90) && !v1->SharesTileWith(*v2, 10, 10));

    store.Forget(id);
    CHECK(store.Get(id, 1) == nullptr && store.NextRevision(id) == 1);
}

static void TestStoreNeverReusesARevision()
{
    TerrainDataStore store;
    const uint64_t id = store.NewId();
    Heightfield g(8, 8, 1.0f);
    for (uint32_t r = 1; r <= 5; ++r) store.Put(id, r, g);
    // undo went back to revision 3 and the user sculpts again: the new version is 6, so redo's 4 and 5 are not overwritten
    CHECK(store.NextRevision(id) == 6);
}

static void TestStorePrunesTheOldest()
{
    TerrainDataStore store;
    const uint64_t id = store.NewId();
    Heightfield g(8, 8, 1.0f);
    const uint32_t total = static_cast<uint32_t>(TerrainDataStore::kKeepRevisions) + 20;
    for (uint32_t r = 1; r <= total; ++r) store.Put(id, r, g);
    CHECK(store.VersionCount(id) == TerrainDataStore::kKeepRevisions);
    CHECK(store.Get(id, 1) == nullptr && store.Get(id, total) != nullptr);
    CHECK(store.NextRevision(id) == total + 1);
}

static void TestStoreRetainOnly()
{
    TerrainDataStore store;
    const uint64_t a = store.NewId(), b = store.NewId(), c = store.NewId();
    Heightfield g(8, 8, 1.0f);
    store.Put(a, 1, g); store.Put(b, 1, g); store.Put(b, 2, g); store.Put(c, 1, g);
    store.RetainOnly({ b });
    CHECK(store.Get(a, 1) == nullptr && store.Get(c, 1) == nullptr);
    CHECK(store.Get(b, 1) && store.Get(b, 2));                   // every version of what is kept
    store.RetainOnly({});
    CHECK(store.VersionCount(b) == 0);
}

static void TestFileRoundTrip()
{
    Heightfield g(130, 77, 2.5f);
    g.FillNoise(5, 20.0f, 40.0f, 3);
    g.At(129, 76) = -3.25f;
    const std::vector<uint8_t> bytes = TerrainFile::Write(g, 42);
    const TerrainFile::Loaded back = TerrainFile::Read(bytes);
    CHECK(back.ok() && back.revision == 42);
    if (back.ok())
    {
        CHECK(back.ground->Columns() == 130 && back.ground->Rows() == 77 && Near(back.ground->Spacing(), 2.5f));
        bool same = true;
        for (uint32_t r = 0; r < 77; ++r) for (uint32_t c = 0; c < 130; ++c) same = same && g.At(c, r) == back.ground->At(c, r);
        CHECK(same);
    }
}

static void TestFileRefusesBadInput()
{
    Heightfield g(10, 10, 1.0f);
    std::vector<uint8_t> bytes = TerrainFile::Write(g, 1);
    CHECK(!TerrainFile::Read({}).ok());
    CHECK(!TerrainFile::Read(std::vector<uint8_t>(100, 0)).ok());          // not ours
    std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 5);
    const TerrainFile::Loaded c = TerrainFile::Read(cut);
    CHECK(!c.ok() && !c.error.empty());                                    // cut short
    std::vector<uint8_t> future = bytes;
    future[4] = 99;                                                        // a newer version
    CHECK(!TerrainFile::Read(future).ok());
    std::vector<uint8_t> huge = bytes;
    huge[12] = 0xFF; huge[13] = 0xFF; huge[14] = 0xFF; huge[15] = 0x7F;    // an impossible width
    CHECK(!TerrainFile::Read(huge).ok());

    // a NaN height becomes 0 instead of reaching the mesh
    std::vector<uint8_t> nan = bytes;
    const size_t at = 24 + 4 * 11;
    nan[at] = 0x00; nan[at + 1] = 0x00; nan[at + 2] = 0xC0; nan[at + 3] = 0x7F;
    const TerrainFile::Loaded n = TerrainFile::Read(nan);
    CHECK(n.ok() && n.ground->At(1, 1) == 0.0f);
}

static void TestFilePathIsStable()
{
    CHECK(TerrainFile::PathFor(0x1) == "terrains/0000000000000001.terrain");
    CHECK(TerrainFile::PathFor(0xABCDEF0123456789ull) == "terrains/abcdef0123456789.terrain");
}

static void TestWeightFalloff()
{
    CHECK(Near(TerrainSculpt::Weight(0.0f, 10.0f, 0.3f), 1.0f));
    CHECK(Near(TerrainSculpt::Weight(3.0f, 10.0f, 0.3f), 1.0f));            // inside the full-strength disc
    CHECK(Near(TerrainSculpt::Weight(10.0f, 10.0f, 0.3f), 0.0f));
    CHECK(Near(TerrainSculpt::Weight(12.0f, 10.0f, 0.3f), 0.0f));
    float last = 1.0f;
    bool falling = true;
    for (float d = 3.0f; d < 10.0f; d += 0.5f) { const float w = TerrainSculpt::Weight(d, 10.0f, 0.3f); falling = falling && w <= last + 1e-6f; last = w; }
    CHECK(falling);
    CHECK(Near(TerrainSculpt::Weight(5.0f, 10.0f, 1.0f), 1.0f));            // hardness 1 = a flat disc, no division by zero
    CHECK(Near(TerrainSculpt::Weight(9.99f, 10.0f, 1.0f), 1.0f));
    CHECK(Near(TerrainSculpt::Weight(10.0f, 10.0f, 1.0f), 0.0f));
}

static void TestRaiseAndLower()
{
    Heightfield g(129, 129, 1.0f);                                          // x, z in [-64, 64]
    TerrainBrush brush; brush.radius = 10.0f; brush.strength = 1.0f; brush.hardness = 0.5f;
    const SampleRect r = TerrainSculpt::Stamp(g, TerrainTool::Raise, brush, 0.0f, 0.0f, 1.0f, 0.0f);
    CHECK(!r.empty());
    CHECK(Near(g.HeightAt(0, 0), TerrainBrush::kRaiseSpeed));               // one second at full strength, centre
    CHECK(g.HeightAt(7, 0) > 0.0f && g.HeightAt(7, 0) < g.HeightAt(0, 0));
    CHECK(Near(g.HeightAt(11, 0), 0.0f) && Near(g.HeightAt(0, 30), 0.0f));  // outside the radius nothing moved
    CHECK(r.column0 >= 53 && r.column1 <= 75 && r.row0 >= 53 && r.row1 <= 75);   // the rectangle is the window on the brush

    TerrainSculpt::Stamp(g, TerrainTool::Lower, brush, 0.0f, 0.0f, 1.0f, 0.0f);
    CHECK(Near(g.HeightAt(0, 0), 0.0f) && Near(g.HeightAt(7, 0), 0.0f));    // lowering undoes it exactly
}

// A brush smaller than a couple of samples: wherever it lands between them, a stamp moves about the same amount of ground (the brush's
// area, not however many sample points happen to fall inside it), and it always moves some. (Each sample stands for the cell around it.)
static void TestASmallBrushIsTheSameWhereverItLands()
{
    TerrainBrush brush; brush.radius = 1.0f; brush.strength = 1.0f; brush.hardness = 0.5f;
    for (const float spacing : { 1.5f, 1.0f, 0.5f })
    {
        float least = 1e30f, most = 0.0f, highestLeast = 1e30f, highestMost = 0.0f;
        for (int i = 0; i <= 10; ++i)
            for (int j = 0; j <= 10; ++j)
            {
                Heightfield g(33, 33, spacing);
                const float x = spacing * 0.1f * static_cast<float>(i), z = spacing * 0.1f * static_cast<float>(j);   // across one cell
                TerrainSculpt::Stamp(g, TerrainTool::Raise, brush, x, z, 0.05f, 0.0f);
                float volume = 0.0f, highest = 0.0f;
                for (uint32_t r = 0; r < 33; ++r)
                    for (uint32_t c = 0; c < 33; ++c) { volume += g.At(c, r) * spacing * spacing; highest = std::max(highest, g.At(c, r)); }
                least = std::min(least, volume); most = std::max(most, volume);
                highestLeast = std::min(highestLeast, highest); highestMost = std::max(highestMost, highest);
            }
        std::printf("  a 1 m brush on a %.1f m grid: %.3f to %.3f m3 a stamp, highest %.3f to %.3f m\n", spacing, least, most, highestLeast, highestMost);
        CHECK(least > 0.0f);                                   // never nothing
        CHECK(most < least * 1.25f);                           // about the same wherever it is
    }
}

static void TestStampOffTheGroundDoesNothing()
{
    Heightfield g(33, 33, 1.0f);
    TerrainBrush brush; brush.radius = 5.0f; brush.strength = 1.0f;
    CHECK(TerrainSculpt::Stamp(g, TerrainTool::Raise, brush, 500.0f, 0.0f, 1.0f, 0.0f).empty());
    CHECK(TerrainSculpt::Stamp(g, TerrainTool::Raise, brush, 0.0f, 0.0f, 0.0f, 0.0f).empty());     // no time, no change
    CHECK(TerrainSculpt::Stamp(g, TerrainTool::Raise, brush, NAN, 0.0f, 1.0f, 0.0f).empty());
    // half the brush hanging over the edge still sculpts the part that is on the ground
    const SampleRect edge = TerrainSculpt::Stamp(g, TerrainTool::Raise, brush, 16.0f, 0.0f, 1.0f, 0.0f);
    CHECK(!edge.empty() && edge.column1 == 32 && g.At(32, 16) > 0.0f);
}

static void TestSmoothSoftensAPeakAndKeepsTheVolumeClose()
{
    Heightfield g(65, 65, 1.0f);
    g.At(32, 32) = 9.0f;
    TerrainBrush brush; brush.radius = 8.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    for (int i = 0; i < 6; ++i) TerrainSculpt::Stamp(g, TerrainTool::Smooth, brush, 0.0f, 0.0f, 0.25f, 0.0f);
    CHECK(g.At(32, 32) < 4.0f && g.At(33, 32) > 0.2f);                       // the peak spread to its neighbours
    float sum = 0.0f;
    for (uint32_t r = 0; r < 65; ++r) for (uint32_t c = 0; c < 65; ++c) sum += g.At(c, r);
    CHECK(Near(sum, 9.0f, 0.2f));                                            // and nothing was created or lost on the way
}

static void TestSmoothDoesNotDependOnVisitOrder()
{
    // a ramp is the same ramp however it is smoothed from either side: a result that depended on the order would tilt it
    Heightfield g(33, 33, 1.0f);
    for (uint32_t r = 0; r < 33; ++r) for (uint32_t c = 0; c < 33; ++c) g.At(c, r) = 0.5f * float(c) + 0.25f * float(r);
    Heightfield before = g;
    TerrainBrush brush; brush.radius = 6.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainSculpt::Stamp(g, TerrainTool::Smooth, brush, 0.0f, 0.0f, 0.5f, 0.0f);
    CHECK(Near(g.At(16, 16), before.At(16, 16), 1e-3f) && Near(g.At(14, 17), before.At(14, 17), 1e-3f));
}

static void TestFlattenPullsToTheStartHeight()
{
    Heightfield g(65, 65, 1.0f);
    for (uint32_t r = 0; r < 65; ++r) for (uint32_t c = 0; c < 65; ++c) g.At(c, r) = 0.3f * float(c);     // a slope
    TerrainBrush brush; brush.radius = 10.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    const float target = g.HeightAt(0.0f, 0.0f);
    for (int i = 0; i < 20; ++i) TerrainSculpt::Stamp(g, TerrainTool::Flatten, brush, 0.0f, 0.0f, 0.2f, target);
    CHECK(Near(g.HeightAt(-6.0f, 0.0f), target, 0.05f) && Near(g.HeightAt(6.0f, 0.0f), target, 0.05f));
    CHECK(Near(g.HeightAt(30.0f, 0.0f), 0.3f * (30.0f + 32.0f), 1e-3f));    // outside the brush the slope stays
}

static void TestStrokeIsFrameRateIndependent()
{
    // the same one second of dragging along 20 m, drawn in 10 frames or 60: the same ground
    const auto drag = [](int frames)
    {
        Heightfield g(129, 129, 1.0f);
        TerrainBrush brush; brush.radius = 8.0f; brush.strength = 0.6f; brush.hardness = 0.4f;
        TerrainSculpt::Stroke stroke(TerrainTool::Raise, brush, 0.0f);
        for (int f = 0; f <= frames; ++f)
        {
            const float t = static_cast<float>(f) / static_cast<float>(frames);
            stroke.Move(g, -10.0f + 20.0f * t, 0.0f, f == 0 ? 0.0f : 1.0f / static_cast<float>(frames));
        }
        return g;
    };
    Heightfield coarse = drag(10), fine = drag(60);
    float worst = 0.0f, peak = 0.0f;
    for (uint32_t r = 0; r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c)
        {
            worst = std::max(worst, std::fabs(coarse.At(c, r) - fine.At(c, r)));
            peak = std::max(peak, fine.At(c, r));
        }
    CHECK(peak > 0.5f);
    CHECK(worst < 0.12f * peak);                                            // close: the stamps sit at slightly different places
}

static void TestStrokeIsDeterministicAndStandingStillStamps()
{
    const auto run = []()
    {
        Heightfield g(65, 65, 1.0f);
        TerrainBrush brush; brush.radius = 6.0f; brush.strength = 0.5f;
        TerrainSculpt::Stroke stroke(TerrainTool::Raise, brush, 0.0f);
        stroke.Move(g, 0.0f, 0.0f, 0.016f);
        stroke.Move(g, 0.0f, 0.0f, 0.016f);                                 // the mouse did not move: it still digs in
        stroke.Move(g, 12.0f, 3.0f, 0.016f);
        return g;
    };
    Heightfield a = run(), b = run();
    bool same = true;
    for (uint32_t r = 0; r < 65; ++r) for (uint32_t c = 0; c < 65; ++c) same = same && a.At(c, r) == b.At(c, r);
    CHECK(same);
    CHECK(a.HeightAt(0, 0) > 0.0f);

    Heightfield g(65, 65, 1.0f);
    TerrainBrush brush; brush.radius = 6.0f;
    TerrainSculpt::Stroke stroke(TerrainTool::Raise, brush, 0.0f);
    stroke.Move(g, 0.0f, 0.0f, 0.016f);
    const uint32_t one = stroke.StampCount();
    stroke.Move(g, 20.0f, 0.0f, 0.016f);                                    // 20 m with a stamp every 1.5 m
    CHECK(one == 1 && stroke.StampCount() - one >= 13);
    stroke.Move(g, 20.0f, 0.0f, std::nanf(""));                             // a bad frame time is ignored, not turned into NaN ground
    bool finite = true;
    for (uint32_t r = 0; r < 65; ++r) for (uint32_t c = 0; c < 65; ++c) finite = finite && std::isfinite(g.At(c, r));
    CHECK(finite);
}

static void TestBrushClamp()
{
    TerrainBrush b; b.radius = -5.0f; b.strength = 7.0f; b.hardness = NAN;
    b.Clamp();
    CHECK(b.radius == TerrainBrush::kMinRadius && b.strength == 1.0f && b.hardness == 0.3f);
    b.radius = 1e9f; b.Clamp();
    CHECK(b.radius == TerrainBrush::kMaxRadius);
}

static void TestSampleRect()
{
    SampleRect none;
    CHECK(none.empty());
    SampleRect a; a.column0 = 5; a.row0 = 5; a.column1 = 9; a.row1 = 9;
    SampleRect u = none; u.Include(a);
    CHECK(!u.empty() && u.column0 == 5 && u.column1 == 9);
    SampleRect b; b.column0 = 2; b.row0 = 8; b.column1 = 6; b.row1 = 20;
    u.Include(b);
    CHECK(u.column0 == 2 && u.row0 == 5 && u.column1 == 9 && u.row1 == 20);
    const SampleRect grown = a.Grown(3, 11, 100);
    CHECK(grown.column0 == 2 && grown.column1 == 10 && grown.row0 == 2 && grown.row1 == 12);          // kept inside an 11-wide grid
    CHECK(none.Grown(2, 10, 10).empty());
}

static void TestRaycastFindsTheGround()
{
    Heightfield g(129, 129, 1.0f);                                          // flat at 0
    float t = 0.0f;
    CHECK(TerrainRaycast::Cast(g, 5, 20, 7, 0, -1, 0, 1e9f, t) && Near(t, 20.0f, 1e-2f));              // straight down
    CHECK(TerrainRaycast::Cast(g, 0, 10, -30, 0, -1, 1, 1e9f, t) && Near(t, 10.0f, 1e-2f));            // slanted: lands at z = -20 (t is in units of |d|)
    CHECK(!TerrainRaycast::Cast(g, 5, 20, 7, 0, 1, 0, 1e9f, t));                                       // looking up
    CHECK(!TerrainRaycast::Cast(g, 5, -2, 7, 0, 1, 0, 1e9f, t));                                       // under the ground
    CHECK(!TerrainRaycast::Cast(g, 200, 20, 7, 0, -1, 0, 1e9f, t));                                    // beside the ground
    CHECK(!TerrainRaycast::Cast(g, 0, 10, 0, 1, 0, 0, 1e9f, t));                                       // level, never meets it
    CHECK(!TerrainRaycast::Cast(g, 0, 10, 0, 0, -1, 0, 5.0f, t));                                      // too short to reach it

    // a hill: the ray from the side hits its flank, not the flat behind
    for (uint32_t r = 0; r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c)
        {
            const float x = g.SampleX(c), z = g.SampleZ(r);
            g.At(c, r) = std::max(0.0f, 10.0f - 0.5f * std::sqrt(x * x + z * z));                       // a cone, 10 m tall, base radius 20
        }
    CHECK(TerrainRaycast::Cast(g, -30, 5, 0, 1, 0, 0, 1e9f, t));
    CHECK(Near(-30.0f + t, -10.0f, 0.05f));                                                              // 5 m up the cone is 10 m from its axis

    // what the ray reports is on the ground
    CHECK(TerrainRaycast::Cast(g, -40, 30, 3, 1, -0.6f, 0.1f, 1e9f, t));
    const float hx = -40 + t * 1, hy = 30 + t * -0.6f, hz = 3 + t * 0.1f;
    CHECK(Near(hy, g.HeightAt(hx, hz), 0.02f));
}

static void TestRaycastUsesTheDistanceParameterOfTheDirection()
{
    Heightfield g(65, 65, 1.0f);
    float t1, t2;
    CHECK(TerrainRaycast::Cast(g, 0, 10, 0, 0, -1, 0, 1e9f, t1));
    CHECK(TerrainRaycast::Cast(g, 0, 10, 0, 0, -4, 0, 1e9f, t2));                                       // a longer direction: a shorter t
    CHECK(Near(t1, 10.0f, 1e-2f) && Near(t2, 2.5f, 1e-2f));
}

static void TestRoughenBreaksUpASlope()
{
    Heightfield g(129, 129, 1.0f);
    for (uint32_t r = 0; r < 129; ++r) for (uint32_t c = 0; c < 129; ++c) g.At(c, r) = 0.5f * float(c);
    const Heightfield before = g;
    TerrainBrush brush; brush.radius = 20.0f; brush.strength = 1.0f; brush.hardness = 1.0f; brush.detail = 10.0f;
    Heightfield again = g;
    TerrainSculpt::Stamp(g, TerrainTool::Roughen, brush, 0.0f, 0.0f, 1.0f, 0.0f);
    TerrainSculpt::Stamp(again, TerrainTool::Roughen, brush, 0.0f, 0.0f, 1.0f, 0.0f);
    float lowest = 0.0f, highest = 0.0f;
    for (uint32_t c = 50; c < 79; ++c)
    {
        const float added = g.At(c, 64) - before.At(c, 64);
        lowest = std::min(lowest, added); highest = std::max(highest, added);
    }
    CHECK(highest - lowest > 1.0f);                                            // ridges and hollows, not one lift
    CHECK(g.SameIn(again, 0, 0, 128, 128));                                    // the same ground every time
    CHECK(g.At(100, 64) == before.At(100, 64) && g.At(64, 100) == before.At(64, 100));    // outside the brush: as it was

    // the ridges belong to the WORLD: a ground 40 m further along gets the same ones at the same places
    Heightfield beside(129, 129, 1.0f);
    for (uint32_t r = 0; r < 129; ++r) for (uint32_t c = 0; c < 129; ++c) beside.At(c, r) = 0.5f * float(c + 40);
    TerrainSculpt::Stamp(beside, TerrainTool::Roughen, brush, -40.0f, 0.0f, 1.0f, 0.0f, 40.0f, 0.0f);
    CHECK(Near(beside.At(24, 64), g.At(64, 64), 1e-4f));
}

static void TestErodeCutsGulliesIntoAHill()
{
    Heightfield g(129, 129, 1.0f);
    for (uint32_t r = 0; r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c)
            g.At(c, r) = std::max(0.0f, 30.0f - std::hypot(float(c) - 64.0f, float(r) - 64.0f));      // a smooth cone
    const Heightfield cone = g;
    TerrainBrush brush; brush.radius = 45.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    Heightfield again = g;
    for (uint32_t i = 0; i < 8; ++i)
    {
        TerrainSculpt::Stamp(g, TerrainTool::Erode, brush, 0.0f, 0.0f, 0.25f, 0.0f, 0.0f, 0.0f, i);
        TerrainSculpt::Stamp(again, TerrainTool::Erode, brush, 0.0f, 0.0f, 0.25f, 0.0f, 0.0f, 0.0f, i);
    }
    CHECK(g.SameIn(again, 0, 0, 128, 128));

    double before = 0.0, after = 0.0;
    for (uint32_t r = 0; r < 129; ++r) for (uint32_t c = 0; c < 129; ++c) { before += cone.At(c, r); after += g.At(c, r); }
    CHECK(after <= before * 1.001 && after > before * 0.8);                    // moved about, not made or thrown away

    // round a circle on the flank the cone was level; now it goes up and down: gullies
    float lowest = 1000.0f, highest = -1000.0f;
    for (int i = 0; i < 180; ++i)
    {
        const float a = float(i) * 6.2831853f / 180.0f, h = g.HeightAt(18.0f * std::cos(a), 18.0f * std::sin(a));
        lowest = std::min(lowest, h); highest = std::max(highest, h);
    }
    CHECK(highest - lowest > 1.0f);
    CHECK(g.At(64, 0) == cone.At(64, 0) && g.At(5, 5) == cone.At(5, 5));       // outside the brush: as it was

    Heightfield flat(65, 65, 1.0f);
    TerrainSculpt::Stamp(flat, TerrainTool::Erode, brush, 0.0f, 0.0f, 1.0f, 0.0f);
    CHECK(flat.SameIn(Heightfield(65, 65, 1.0f), 0, 0, 64, 64));               // rain on level ground moves nothing
}

int main()
{
    std::printf("terrain_sculpt_tests\n");
    TestTilesAreSharedUntilWritten();
    TestFreshGroundIsOneSharedTile();
    TestEdgeTilesHoldTheLastSamples();
    TestCopyOutAndIn();
    TestStoreKeepsVersions();
    TestStoreNeverReusesARevision();
    TestStorePrunesTheOldest();
    TestStoreRetainOnly();
    TestFileRoundTrip();
    TestFileRefusesBadInput();
    TestFilePathIsStable();
    TestWeightFalloff();
    TestRaiseAndLower();
    TestASmallBrushIsTheSameWhereverItLands();
    TestStampOffTheGroundDoesNothing();
    TestSmoothSoftensAPeakAndKeepsTheVolumeClose();
    TestSmoothDoesNotDependOnVisitOrder();
    TestFlattenPullsToTheStartHeight();
    TestRoughenBreaksUpASlope();
    TestErodeCutsGulliesIntoAHill();
    TestStrokeIsFrameRateIndependent();
    TestStrokeIsDeterministicAndStandingStillStamps();
    TestWeatherAWholeGround();
    TestBrushClamp();
    TestSampleRect();
    TestRaycastFindsTheGround();
    TestRaycastUsesTheDistanceParameterOfTheDirection();
    if (g_failed) { std::printf("%d check(s) failed\n", g_failed); return 1; }
    std::printf("all passed\n");
    return 0;
}
