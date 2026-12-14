// The texture layers of a terrain: the Splatmap (tiled weights), the paint brush, the revision store and the .terrain file with the weights in it.
// No GPU, no window.
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainPaint.h"
#include <cmath>
#include <cstdio>
#include <numeric>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static int Sum(const Splatmap::Weights& w) { return std::accumulate(w.begin(), w.end(), 0); }
static constexpr int kOne = static_cast<int>(Splatmap::kOne);
static int Byte(uint16_t w) { return (w + 128) / 257; }       // a weight as the 8 bits the shader gets

// every sample of the map adds up to one whole
static bool AllSumTo255(const Splatmap& s)
{
    for (uint32_t r = 0; r < s.Rows(); ++r)
        for (uint32_t c = 0; c < s.Columns(); ++c)
            if (Sum(s.At(c, r)) != kOne) return false;
    return true;
}

static void TestFreshMapIsLayerZero()
{
    Splatmap s(130, 70, 2.0f);
    CHECK(s.Columns() == 130 && s.Rows() == 70);
    CHECK(s.TileCount() == 3 * 2);
    CHECK(s.PrivateTileCount() == 0);                           // one shared tile until painted
    const Splatmap::Weights w = s.At(129, 69);
    CHECK(w[0] == kOne && Sum(w) == kOne);
    CHECK(s.Weight(5, 5, 0) == kOne && s.Weight(5, 5, 1) == 0 && s.Weight(5, 5, 99) == 0);
    CHECK(AllSumTo255(s));
    CHECK(s.At(500, 500)[0] == kOne);                            // off the map: layer 0, never garbage
}

static void TestNormalizeKeepsProportionsAndSum()
{
    Splatmap::Weights w{};
    w[1] = 10; w[3] = 30;                                       // 1 : 3
    const Splatmap::Weights n = Splatmap::Normalize(w);
    CHECK(Sum(n) == kOne);
    CHECK(n[0] == 0 && n[2] == 0);
    CHECK(std::abs(n[3] - 3 * n[1]) <= 3);                      // still 1 : 3, to the rounding

    CHECK(Splatmap::Normalize(Splatmap::Weights{}) == Splatmap::Single(0));        // nothing: layer 0
    const Splatmap::Weights already = Splatmap::Single(4);
    CHECK(Splatmap::Normalize(already) == already);

    for (uint32_t seed = 1; seed < 200; ++seed)                 // any bytes become a valid sample, deterministically
    {
        Splatmap::Weights r{};
        uint32_t x = seed * 2654435761u;
        for (auto& v : r) { x = x * 1664525u + 1013904223u; v = static_cast<uint16_t>(x >> 16); }
        const Splatmap::Weights a = Splatmap::Normalize(r), b = Splatmap::Normalize(r);
        CHECK(Sum(a) == kOne && a == b);
    }
}

static void TestFromFloatsRejectsBadNumbers()
{
    std::array<float, 8> f{};
    f[2] = std::nanf(""); f[3] = -5.0f; f[5] = 0.5f; f[6] = 0.5f;
    const Splatmap::Weights w = Splatmap::FromFloats(f);
    CHECK(Sum(w) == kOne && w[2] == 0 && w[3] == 0 && w[5] + w[6] == kOne && std::abs(w[5] - w[6]) <= 1);
    std::array<float, 8> none{};
    CHECK(Splatmap::FromFloats(none) == Splatmap::Single(0));
}

static void TestSetNormalizesAndSharesTiles()
{
    Splatmap a(200, 200, 1.0f);
    Splatmap::Weights w{};
    w[2] = 1; w[3] = 1;
    a.Set(10, 10, w);
    CHECK(Sum(a.At(10, 10)) == kOne && a.At(10, 10)[2] > 30000 && a.At(10, 10)[3] > 30000);
    CHECK(a.PrivateTileCount() == 1);

    Splatmap b = a;                                             // a copy shares every tile
    CHECK(a.PrivateTileCount() == 0 && a.SharesTileWith(b, 10, 10));
    b.Set(10, 10, Splatmap::Single(1));
    CHECK(!a.SharesTileWith(b, 10, 10) && a.SharesTileWith(b, 150, 150));
    CHECK(a.At(10, 10)[1] == 0 && b.At(10, 10)[1] == kOne);       // the original is untouched

    Splatmap c = b;
    c.Set(10, 10, b.At(10, 10));                                // writing what is already there copies nothing
    CHECK(c.SharesTileWith(b, 10, 10));
    c.Set(9999, 9999, Splatmap::Single(3));                     // off the map: ignored
    CHECK(AllSumTo255(a) && AllSumTo255(b) && AllSumTo255(c));
}

static void TestFillAndSingle()
{
    Splatmap s(70, 70, 1.0f);
    s.Fill(3);
    CHECK(s.At(0, 0) == Splatmap::Single(3) && s.At(69, 69) == Splatmap::Single(3));
    s.Fill(99);                                                 // clamped to the last layer
    CHECK(s.At(5, 5) == Splatmap::Single(7));
    CHECK(Splatmap::Single(100) == Splatmap::Single(7));
}

static void TestCopyOutInAndPack()
{
    Splatmap s(100, 66, 1.0f);
    s.Set(99, 65, Splatmap::Single(6));
    Splatmap::Weights mix{};
    mix[0] = 25700; mix[5] = 39835;                             // 100 : 155 of 255
    s.Set(0, 0, mix);

    std::vector<uint8_t> bytes;
    s.CopyOut(bytes);
    CHECK(bytes.size() == 100u * 66u * 8u);
    Splatmap t(100, 66, 1.0f);
    t.CopyIn(bytes.data());
    bool same = true;
    for (uint32_t r = 0; r < 66; ++r) for (uint32_t c = 0; c < 100; ++c) same = same && s.At(c, r) == t.At(c, r);
    CHECK(same);

    std::vector<uint8_t> a, b;
    s.Pack(a, b);
    CHECK(a.size() == 100u * 66u * 4u && b.size() == a.size());
    CHECK(a[0] == 100 && b[1] == 155);                          // sample (0,0): layers 0..3 in the first image, 4..7 in the second (layer 5 = G)
    CHECK(a[0] + a[1] + a[2] + a[3] + b[0] + b[1] + b[2] + b[3] == 255);
    const size_t last = (65u * 100u + 99u) * 4u;
    CHECK(b[last + 2] == 255 && a[last] == 0);                  // layer 6 = B of the second image
}

static void TestAddRaisesOneLayerAndKeepsTheSum()
{
    Splatmap::Weights w = Splatmap::Single(0);
    w = TerrainPaint::Add(w, 1, 0.25f);
    CHECK(Sum(w) == kOne && std::abs(w[1] - kOne / 4) <= 2 && std::abs(w[0] - kOne * 3 / 4) <= 2);

    Splatmap::Weights mix{};
    mix[0] = 25700; mix[2] = 25700; mix[4] = 14135;               // 100 : 100 : 55 of 255
    const Splatmap::Weights p = TerrainPaint::Add(mix, 3, 0.4f);
    CHECK(Sum(p) == kOne && std::abs(p[3] - static_cast<int>(0.4f * kOne)) <= 2);
    CHECK(p[0] == p[2] || std::abs(p[0] - p[2]) <= 1);           // the others shrank in proportion: equal ones stay equal
    CHECK(p[4] < 14135 && p[0] < 25700 && p[1] == 0);

    CHECK(TerrainPaint::Add(w, 1, 1.0f) == Splatmap::Single(1));  // enough paint covers everything
    CHECK(TerrainPaint::Add(Splatmap::Single(2), 2, 0.5f) == Splatmap::Single(2));   // already all of it
    CHECK(TerrainPaint::Add(w, 9, 0.5f) == w);                   // no such layer
    CHECK(TerrainPaint::Add(w, 1, -1.0f) == w && TerrainPaint::Add(w, 1, std::nanf("")) == w);
}

static void TestStampPaintsAFalloffDisc()
{
    Splatmap s(65, 65, 1.0f);                                    // 64 m, centred on the origin
    TerrainBrush brush;
    brush.radius = 8.0f; brush.strength = 1.0f; brush.hardness = 0.5f;
    const SampleRect r = TerrainPaint::Stamp(s, 2, brush, 0.0f, 0.0f, 0.5f);       // 0.5 s at full strength: 1.0 of paint at the centre
    CHECK(!r.empty());
    CHECK(s.Weight(32, 32, 2) == Splatmap::kOne);                                  // the centre: all layer 2
    CHECK(s.Weight(32 + 6, 32, 2) > 0 && s.Weight(32 + 6, 32, 2) < Splatmap::kOne);   // on the fall-off: some
    CHECK(s.Weight(32 + 9, 32, 2) == 0 && s.Weight(0, 0, 2) == 0);                 // outside: none
    CHECK(AllSumTo255(s));
    CHECK(r.column0 <= 32 - 8 + 1 && r.column1 >= 32 + 7);                          // what it reports covers what it changed
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t col = 0; col < 65; ++col)
            if (s.Weight(col, row, 2) > 0) CHECK(col >= r.column0 && col <= r.column1 && row >= r.row0 && row <= r.row1);

    Splatmap off(65, 65, 1.0f);
    CHECK(TerrainPaint::Stamp(off, 1, brush, 500.0f, 0.0f, 0.5f).empty());          // all off the ground
    CHECK(TerrainPaint::Stamp(off, 9, brush, 0.0f, 0.0f, 0.5f).empty());            // no such layer
    CHECK(TerrainPaint::Stamp(off, 1, brush, 0.0f, 0.0f, 0.0f).empty());            // no time
    CHECK(off.PrivateTileCount() == 0);
}

static void TestPaintingLayerZeroErases()
{
    Splatmap s(65, 65, 1.0f);
    TerrainBrush brush;
    brush.radius = 10.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainPaint::Stamp(s, 3, brush, 0.0f, 0.0f, 1.0f);
    CHECK(s.At(32, 32) == Splatmap::Single(3));
    TerrainPaint::Stamp(s, 0, brush, 0.0f, 0.0f, 1.0f);
    CHECK(s.At(32, 32) == Splatmap::Single(0));
}

static void TestStrokeIsFrameRateIndependent()
{
    TerrainBrush brush;
    brush.radius = 6.0f; brush.strength = 0.3f; brush.hardness = 0.3f;
    // the same second of painting at 20 fps and at 60 fps, mouse standing still
    Splatmap slow(65, 65, 1.0f), fast(65, 65, 1.0f);
    TerrainPaint::Stroke a(1, brush), b(1, brush);
    for (int i = 0; i < 20; ++i) a.Move(slow, 0.0f, 0.0f, 1.0f / 20.0f);
    for (int i = 0; i < 60; ++i) b.Move(fast, 0.0f, 0.0f, 1.0f / 60.0f);
    CHECK(std::abs(static_cast<int>(slow.Weight(32, 32, 1)) - static_cast<int>(fast.Weight(32, 32, 1))) <= 40);        // (a few hundredths of a percent)
    CHECK(slow.Weight(32, 32, 1) > kOne / 4 && slow.Weight(32, 32, 1) < kOne * 3 / 4);          // it painted something, but not everything

    // a fast flick across the ground leaves a continuous line, not dots
    Splatmap line(129, 65, 1.0f);
    TerrainPaint::Stroke flick(2, brush);
    flick.Move(line, -50.0f, 0.0f, 0.016f);
    flick.Move(line, 50.0f, 0.0f, 0.1f);
    CHECK(flick.StampCount() > 10);
    int gaps = 0;
    for (uint32_t col = 20; col < 110; ++col) if (line.Weight(col, 32, 2) == 0) ++gaps;
    CHECK(gaps == 0);

    // determinism
    Splatmap x(65, 65, 1.0f), y(65, 65, 1.0f);
    TerrainPaint::Stroke s1(4, brush), s2(4, brush);
    for (int i = 0; i < 15; ++i) { s1.Move(x, -10.0f + i, 3.0f, 0.016f); s2.Move(y, -10.0f + i, 3.0f, 0.016f); }
    std::vector<uint8_t> bx, by;
    x.CopyOut(bx); y.CopyOut(by);
    CHECK(bx == by && AllSumTo255(x));

    CHECK(TerrainPaint::Stroke(99, brush).Layer() == 7);                            // clamped
    TerrainPaint::Stroke bad(1, brush);
    CHECK(bad.Move(x, std::nanf(""), 0.0f, 0.016f).empty());
}

static void TestFileWithoutPaintStaysVersionOne()
{
    Heightfield g(20, 20, 1.0f);
    const std::vector<uint8_t> plain = TerrainFile::Write(g, 3);
    CHECK(plain[4] == 1);                                       // nobody painted: older programs can read it
    const TerrainFile::Loaded back = TerrainFile::Read(plain);
    CHECK(back.ok() && back.splat == nullptr);
}

static void TestFileRoundTripWithPaint()
{
    Heightfield g(70, 40, 2.0f);
    g.FillNoise(3, 5.0f, 20.0f, 2);
    Splatmap s(70, 40, 2.0f);
    TerrainBrush brush;
    brush.radius = 20.0f; brush.strength = 1.0f; brush.hardness = 0.4f;
    TerrainPaint::Stamp(s, 5, brush, 10.0f, 0.0f, 0.4f);
    TerrainPaint::Stamp(s, 1, brush, -30.0f, 10.0f, 0.2f);

    const std::vector<uint8_t> bytes = TerrainFile::Write(g, 9, &s);
    CHECK(bytes[4] == 2 && bytes.size() == 24u + 70u * 40u * 4u + 70u * 40u * 8u);
    const TerrainFile::Loaded back = TerrainFile::Read(bytes);
    CHECK(back.ok() && back.splat && back.revision == 9);
    if (back.ok() && back.splat)
    {
        CHECK(back.splat->Columns() == 70 && back.splat->Rows() == 40 && std::fabs(back.splat->Spacing() - 2.0f) < 1e-6f);
        // the file keeps 8 bits per weight: what was shown (the bytes of the GPU images) comes back exactly, and a second save gives the same file
        std::vector<uint8_t> before, after;
        s.CopyOut(before);
        back.splat->CopyOut(after);
        CHECK(before == after);
        CHECK(TerrainFile::Write(g, 9, back.splat.get()) == bytes);
        for (uint32_t r = 0; r < 40; ++r) for (uint32_t c = 0; c < 70; ++c)
            for (uint32_t layer = 0; layer < 8; ++layer)
                CHECK(std::abs(Byte(back.splat->Weight(c, r, layer)) - Byte(s.Weight(c, r, layer))) <= 1);
    }

    // a splatmap of another grid is not written (it would not line up with the heights)
    Splatmap other(10, 10, 2.0f);
    CHECK(TerrainFile::Write(g, 9, &other)[4] == 1);

    // a version 2 file cut inside the weights is refused; a corrupt sample is repaired, not trusted
    std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 3);
    CHECK(!TerrainFile::Read(cut).ok());
    std::vector<uint8_t> bad = bytes;
    const size_t first = 24 + 70 * 40 * 4;
    for (int i = 0; i < 8; ++i) bad[first + i] = 0;             // a sample whose weights add up to 0
    const TerrainFile::Loaded fixed = TerrainFile::Read(bad);
    CHECK(fixed.ok() && fixed.splat && fixed.splat->At(0, 0) == Splatmap::Single(0));
    for (int i = 0; i < 8; ++i) bad[first + 8 + i] = 200;       // ... or to far more than 255
    CHECK(Sum(TerrainFile::Read(bad).splat->At(1, 0)) == kOne);
}

static void TestStoreKeepsPaintPerVersion()
{
    TerrainDataStore& store = TerrainDataStore::Instance();
    const uint64_t id = store.NewId();
    Heightfield g(70, 70, 1.0f);
    Splatmap s(70, 70, 1.0f);

    store.Put(id, 1, g);                                         // a ground nobody painted
    CHECK(store.Get(id, 1) && store.GetSplat(id, 1) == nullptr);

    TerrainBrush brush;
    brush.radius = 10.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainPaint::Stamp(s, 2, brush, 0.0f, 0.0f, 1.0f);
    store.Put(id, 2, g, &s);
    TerrainPaint::Stamp(s, 3, brush, 0.0f, 0.0f, 1.0f);          // painting more after the put does not change the kept version
    store.Put(id, 3, g, &s);

    const auto v2 = store.GetSplat(id, 2), v3 = store.GetSplat(id, 3);
    CHECK(v2 && v3);
    if (v2 && v3)
    {
        CHECK(v2->At(35, 35) == Splatmap::Single(2) && v3->At(35, 35) == Splatmap::Single(3));
    }
    CHECK(store.GetSplat(id, 1) == nullptr);                     // undoing back past the first stroke has no paint

    Splatmap wrong(10, 10, 1.0f);                                // another grid: not kept
    store.Put(id, 4, g, &wrong);
    CHECK(store.Get(id, 4) && store.GetSplat(id, 4) == nullptr);
    store.Forget(id);
}

static void TestStoreSharesTilesBetweenVersions()
{
    TerrainDataStore& store = TerrainDataStore::Instance();
    const uint64_t id = store.NewId();
    Heightfield g(200, 200, 1.0f);
    Splatmap s(200, 200, 1.0f);
    store.Put(id, 1, g, &s);
    TerrainBrush brush;
    brush.radius = 5.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainPaint::Stamp(s, 1, brush, -90.0f, -90.0f, 1.0f);      // a corner: one or two tiles
    store.Put(id, 2, g, &s);
    const auto a = store.GetSplat(id, 1), b = store.GetSplat(id, 2);
    CHECK(a && b && !a->SharesTileWith(*b, 10, 10) && a->SharesTileWith(*b, 190, 190) && a->SharesTileWith(*b, 100, 100));
    store.Forget(id);
}

static void TestDefaultLayerColours()
{
    for (uint32_t i = 0; i < 8; ++i)
    {
        const TerrainLayers::LayerDefault& d = TerrainLayers::Default(i);
        CHECK(d.name && d.name[0]);
        CHECK(d.r >= 0.0f && d.r <= 1.0f && d.g >= 0.0f && d.g <= 1.0f && d.b >= 0.0f && d.b <= 1.0f);
    }
    CHECK(&TerrainLayers::Default(50) == &TerrainLayers::Default(7));
}

int main()
{
    std::printf("terrain_splat_tests\n");
    TestFreshMapIsLayerZero();
    TestNormalizeKeepsProportionsAndSum();
    TestFromFloatsRejectsBadNumbers();
    TestSetNormalizesAndSharesTiles();
    TestFillAndSingle();
    TestCopyOutInAndPack();
    TestAddRaisesOneLayerAndKeepsTheSum();
    TestStampPaintsAFalloffDisc();
    TestPaintingLayerZeroErases();
    TestStrokeIsFrameRateIndependent();
    TestFileWithoutPaintStaysVersionOne();
    TestFileRoundTripWithPaint();
    TestStoreKeepsPaintPerVersion();
    TestStoreSharesTilesBetweenVersions();
    TestDefaultLayerColours();
    if (g_failed) { std::printf("%d check(s) failed\n", g_failed); return 1; }
    std::printf("all passed\n");
    return 0;
}
