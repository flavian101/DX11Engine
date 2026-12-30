// Waves with a height as numbers (scene/water/WaveSet, WaterBed, WaveGrid, WaterWaves): as high, as long and as steep as asked, calm in the
// shallows, never turned over into loops; how high the water stands over a place; the bed of lakes and seas; a grid without gaps, only where water is.
// No GPU. water_waves_tests --cost: what asking for a height and choosing the grid cost.
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/water/RippleImage.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterBed.h"
#include "scene/water/WaterWaves.h"
#include "scene/water/WaterWavesComponent.h"
#include "scene/water/WaveGrid.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static float Deep(float, float) { return 1000.0f; }

static void TestShape()
{
    for (const WaveKind& kind : WaveKinds())
    {
        const WaveSet waves(kind.settings);
        // the higher ones (four times the average stray) are as high as asked, and none passes the bound
        double squares = 0.0;
        float most = -1000.0f, least = 1000.0f, side = 0.0f;
        int n = 0;
        for (int t = 0; t < 40; ++t)
        {
            const WaveSet::Phases now = waves.At(t * 7.3);
            for (int i = 0; i < 400; ++i, ++n)
            {
                const XMFLOAT3 d = waves.Displace(now, i * kind.settings.length * 0.37f, i * kind.settings.length * -0.21f, 1000.0f);
                squares += static_cast<double>(d.y) * d.y;
                most = std::max(most, d.y); least = std::min(least, d.y); side = std::max(side, std::hypot(d.x, d.z));
            }
        }
        const float height = 4.0f * static_cast<float>(std::sqrt(squares / n));
        std::printf("  %-12s asked %.2f m: %.2f m, from %.2f to %.2f, %.2f m to the side\n", kind.name, kind.settings.height, height, least, most, side);
        CHECK(kind.settings.DrawnHeight() == kind.settings.height);
        CHECK(std::fabs(height - kind.settings.height) < 0.08f * kind.settings.height);
        CHECK(most <= waves.Highest() && least >= -waves.Highest() && side <= waves.Furthest() * 1.0001f && waves.Highest() < 1.1f * kind.settings.height);

        // no loops: along any line the points stay in order, also with everything turned up
        WaveSettings wild = kind.settings;
        wild.choppiness = 1.0f; wild.height = 1000.0f;
        for (const WaveSettings& s : { kind.settings, wild })
        {
            const WaveSet set(s);
            const WaveSet::Phases now = set.At(3.0);
            const float dx = std::sin(XMConvertToRadians(s.direction)), dz = std::cos(XMConvertToRadians(s.direction)), step = set.Shortest() / 40.0f;
            float last = -1.0e9f;
            bool order = true;
            for (int i = 0; i < 20000; ++i)
            {
                const XMFLOAT3 d = set.Displace(now, dx * step * i, dz * step * i, 1000.0f);
                const float at = step * i + d.x * dx + d.z * dz;
                order &= at > last;
                last = at;
            }
            CHECK(order);
        }
    }
    WaveSettings steep;
    steep.height = 10.0f; steep.length = 14.0f;
    CHECK(std::fabs(steep.DrawnHeight() - 2.0f) < 1e-4f);
    CHECK(WaveSet(WaveSettings{ 0.0f }).Highest() == 0.0f);
}

static void TestMoves()
{
    // one way only: what is here now is further along later, as fast as waves of that length go in deep water
    WaveSettings s{ 0.5f, 30.0f, 90.0f, 0.0f, 0.0f };
    const WaveSet waves(s);
    const WaveSet::Train& t = waves.Trains()[0];
    CHECK(t.kx > 0.0f && std::fabs(t.kz) < 1e-6f);                                    // 90 = towards +x
    const float speed = t.faster / t.k;
    CHECK(std::fabs(speed - std::sqrt(9.81f * 30.0f / XM_2PI)) < 0.01f);
    s.direction = 0.0f;
    CHECK(WaveSet(s).Trains()[0].kz > 0.0f && std::fabs(WaveSet(s).Trains()[0].kx) < 1e-6f);      // 0 = towards +z

    // after days it still goes on evenly: a frame later nothing has jumped
    const double late = 500000.0;
    const WaveSet::Phases a = waves.At(late), b = waves.At(late + 1.0 / 60.0);
    for (int i = 0; i < WaveSet::kTrains; ++i)
    {
        const float gone = std::remainder(a[i] - b[i], XM_2PI);
        CHECK(std::fabs(gone - waves.Trains()[i].faster / 60.0f) < 1e-3f);
    }
}

static void TestHeightOver()
{
    // the height over a place is that of the point the waves brought there
    const auto beach = [](float x, float) { return std::clamp(x * 0.08f, -1.0f, 30.0f); };
    for (const WaveKind& kind : WaveKinds())
    {
        WaveSettings s = kind.settings;
        s.choppiness = 1.0f;
        const WaveSet waves(s);
        const WaveSet::Phases now = waves.At(12.0);
        float worst = 0.0f, shore = 0.0f;
        for (int i = 0; i < 4000; ++i)
        {
            const float x = i * 0.137f, z = i * -0.091f;
            const XMFLOAT3 d = waves.Displace(now, x, z, 1000.0f);
            worst = std::max(worst, std::fabs(waves.HeightAt(now, x + d.x, z + d.z, Deep) - d.y));
            const float px = i * 0.02f, depth = beach(px, 0.0f);
            const XMFLOAT3 e = waves.Displace(now, px, z, depth);
            shore = std::max(shore, std::fabs(waves.HeightAt(now, px + e.x, z + e.z, beach) - e.y));
            if (depth <= 0.0f) CHECK(e.x == 0.0f && e.y == 0.0f && e.z == 0.0f);
            else CHECK(std::fabs(e.y) < std::max(depth, 0.0f) * 1.2f + 0.02f);        // the bed never shows in a trough
        }
        std::printf("  %-12s the height over a place is off by %.4f m at most, on a beach %.4f m\n", kind.name, worst, shore);
        CHECK(worst < 0.01f && shore < 0.01f);
    }
}

static Entity Ground(Scene& scene, float (*height)(float, float))
{
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    TerrainEditing::MakeSculptable(scene, ground);
    Heightfield& field = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < field.Rows(); ++r)
        for (uint32_t c = 0; c < field.Columns(); ++c) field.At(c, r) = height(c - 64.0f, r - 64.0f);
    TerrainEditing::Publish(scene, ground, { 0, 0, 128, 128 }, nullptr);
    TransformSystem::Update(scene);
    return ground;
}

// two hollows, 5 m deep and 20 m across, at x = -30 and x = 30
static float Hollows(float x, float z) { return std::min({ std::hypot(x + 30.0f, z) * 0.25f - 5.0f, std::hypot(x - 30.0f, z) * 0.25f - 5.0f, 2.0f }); }
static float Beach(float x, float) { return std::clamp(x * -0.1f, -5.0f, 5.0f); }

static void TestBeds()
{
    Scene scene;
    Ground(scene, Hollows);
    Entity lake = TerrainWater::CreateLake(scene, -30.0f, 0.0f, 0.0f, nullptr);
    TransformSystem::Update(scene);
    const auto bed = TerrainWater::BedOf(scene, lake);
    CHECK(bed && !bed->Empty() && !bed->open);
    CHECK(std::fabs(bed->DepthAt(-30.0f, 0.0f) - 5.0f) < 0.3f && bed->WetAt(-30.0f, 0.0f));
    CHECK(bed->DepthAt(30.0f, 0.0f) > 4.0f && !bed->WetAt(30.0f, 0.0f));                   // the other hollow is as low, and none of its water
    CHECK(bed->left > -52.0f && bed->right < -8.0f && !bed->AnyWet(5.0f, -30.0f, 60.0f, 30.0f) && bed->AnyWet(-31.0f, -1.0f, -29.0f, 1.0f));
    CHECK(!bed->AnyWet(-50.0f, -20.0f, -47.0f, -17.0f));                                    // a corner of its square, dry

    Scene coast;
    Ground(coast, Beach);
    Entity sea = TerrainWater::CreateSea(coast, 0.0f, 500.0f, nullptr);
    TransformSystem::Update(coast);
    const auto wide = TerrainWater::BedOf(coast, sea);
    CHECK(wide && wide->open && std::fabs(wide->right - 564.0f) < 0.01f && std::fabs(wide->left + 564.0f) < 0.01f);
    CHECK(std::fabs(wide->DepthAt(20.0f, 0.0f) - 2.0f) < 0.05f && wide->DepthAt(-20.0f, 0.0f) < -1.9f);
    CHECK(wide->DepthAt(63.9f, 0.0f) > 4.9f && std::fabs(wide->DepthAt(64.1f, 0.0f) - 5.0f) < 0.1f && wide->DepthAt(164.0f, 0.0f) > 15.0f);      // past the ground no step
    CHECK(wide->WetAt(300.0f, 0.0f) && wide->WetAt(20.0f, 0.0f) && !wide->WetAt(-20.0f, 0.0f) && !wide->WetAt(600.0f, 0.0f));
    CHECK(!TerrainWater::BedOf(coast, coast.CreateEntity("nothing")));

    // no ground at all: an ocean all the same
    Scene empty;
    Entity ocean = TerrainWater::CreateSea(empty, 1.0f, 800.0f, nullptr);
    TransformSystem::Update(empty);
    const auto deep = TerrainWater::BedOf(empty, ocean);
    CHECK(deep && deep->WetAt(700.0f, -700.0f) && !deep->WetAt(801.0f, 0.0f) && deep->DepthAt(5.0f, 5.0f) >= WaterBed::kDeep && deep->AnyWet(100.0f, 100.0f, 101.0f, 101.0f));
}

// Two scenes with the same water: the grid's triangles cover it once, and where two nodes meet both have the same points.
static void TestGrid()
{
    Scene scene;
    Ground(scene, Beach);
    Entity sea = TerrainWater::CreateSea(scene, 0.0f, 3000.0f, nullptr);
    TransformSystem::Update(scene);
    const auto bed = TerrainWater::BedOf(scene, sea);
    const WaveGrid grid(*bed, 3.5f);
    CHECK(!grid.Empty() && grid.Spacing() < 0.36f);
    std::vector<WaveGrid::Node> nodes;
    for (const XMFLOAT3 eye : { XMFLOAT3{ 40.0f, 2.0f, 0.0f }, XMFLOAT3{ 211.0f, 35.0f, -97.0f }, XMFLOAT3{ -900.0f, 400.0f, 2000.0f }, XMFLOAT3{ 5000.0f, 10.0f, 0.0f } })
    {
        grid.Select(*bed, eye, 1.0f, 1.0f, nullptr, nodes);
        CHECK(!nodes.empty() && nodes.size() < 600);
        // Every edge of every triangle, by where its ends come to lie: each is shared by two, but at the water's own border and round dry nodes.
        // (To the last bit: a gap is a gap, however narrow.)
        std::vector<std::pair<XMFLOAT2, XMFLOAT2>> edges;
        double area = 0.0;
        const auto less = [](const XMFLOAT2& a, const XMFLOAT2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; };
        const auto same = [](const XMFLOAT2& a, const XMFLOAT2& b) { return a.x == b.x && a.y == b.y; };
        for (const WaveGrid::Node& n : nodes)
        {
            std::vector<XMFLOAT2> at;
            for (uint32_t z = 0; z <= WaveGrid::kPatchCells; ++z)
                for (uint32_t x = 0; x <= WaveGrid::kPatchCells; ++x) at.push_back(grid.PointAt(n, x, z, eye, bed->level));
            for (uint32_t z = 0; z < WaveGrid::kPatchCells; ++z)
                for (uint32_t x = 0; x < WaveGrid::kPatchCells; ++x)
                {
                    const uint32_t a = z * (WaveGrid::kPatchCells + 1) + x, b = a + 1, c = a + WaveGrid::kPatchCells + 1, d = c + 1;
                    for (const auto& tri : { std::array<uint32_t, 3>{ a, c, b }, std::array<uint32_t, 3>{ b, c, d } })
                    {
                        const XMFLOAT2 p = at[tri[0]], q = at[tri[1]], r = at[tri[2]];
                        if (same(p, q) || same(q, r) || same(r, p)) continue;                            // slid into nothing
                        const double twice = (static_cast<double>(q.x) - p.x) * (static_cast<double>(r.y) - p.y) - (static_cast<double>(r.x) - p.x) * (static_cast<double>(q.y) - p.y);
                        area += std::fabs(twice) * 0.5;
                        for (const auto& [from, to] : { std::pair(p, q), std::pair(q, r), std::pair(r, p) }) edges.push_back(less(from, to) ? std::pair(from, to) : std::pair(to, from));
                    }
                }
        }
        size_t open = 0, wrong = 0;
        std::sort(edges.begin(), edges.end(), [&](const auto& a, const auto& b) { return same(a.first, b.first) ? less(a.second, b.second) : less(a.first, b.first); });
        for (size_t i = 0, count = 0; i < edges.size(); i += count)
        {
            for (count = 1; i + count < edges.size() && same(edges[i].first, edges[i + count].first) && same(edges[i].second, edges[i + count].second);) ++count;
            if (count == 2) continue;
            if (count % 2 == 0) continue;                      // (slivers folded flat, their edges two by two)
            if (count > 2) { ++wrong; continue; }
            const float x = 0.5f * (edges[i].first.x + edges[i].second.x), z = 0.5f * (edges[i].first.y + edges[i].second.y);
            const bool border = x < bed->left + 0.1f || x > bed->right - 0.1f || z < bed->front + 0.1f || z > bed->back - 0.1f;
            if (!border && bed->AnyWet(x - 0.05f, z - 0.05f, x + 0.05f, z + 0.05f)) ++open;
        }
        std::printf("  eye %6.0f %4.0f %5.0f: %3zu nodes, %zu edges, %zu open, %zu wrong, %.3f km2\n", eye.x, eye.y, eye.z, nodes.size(), edges.size(), open, wrong, area * 1e-6);
        CHECK(open == 0 && wrong == 0);
        const double all = static_cast<double>(bed->right - bed->left) * (bed->back - bed->front);
        CHECK(area <= all * 1.14 && area > all * 0.98);
    }
    // only what is seen, and nothing on dry land
    BoundingFrustum ahead(XMMatrixPerspectiveFovLH(1.0f, 1.6f, 0.1f, 2000.0f));
    ahead.Origin = { 40.0f, 2.0f, 0.0f };
    grid.Select(*bed, ahead.Origin, 1.0f, 1.0f, nullptr, nodes);
    const size_t all = nodes.size();
    const ViewVolume seen(ahead);
    grid.Select(*bed, ahead.Origin, 1.0f, 1.0f, &seen, nodes);
    CHECK(!nodes.empty() && nodes.size() < all / 2);
    for (const WaveGrid::Node& n : nodes)
    {
        const float x = grid.Left() + n.column * grid.Spacing(), z = grid.Front() + n.row * grid.Spacing(), size = (WaveGrid::kPatchCells << n.level) * grid.Spacing();
        CHECK(bed->AnyWet(x, z, x + size, z + size));
    }
}

// The square of small ripples: as steep as it says, level on average, no seam where it joins itself, and every level is there.
static void TestRippleImage()
{
    const std::vector<PackedVector::XMHALF2> texels = RippleImage::Slopes();
    size_t all = 0;
    for (uint32_t size = RippleImage::kSize, level = 0; level < RippleImage::kLevels; ++level, size /= 2) all += static_cast<size_t>(size) * size;
    CHECK(texels.size() == all);
    const int n = RippleImage::kSize;
    const auto at = [&](int x, int z) { XMFLOAT2 s; XMStoreFloat2(&s, PackedVector::XMLoadHalf2(&texels[static_cast<size_t>((z + n) % n) * n + (x + n) % n])); return s; };
    double squares = 0.0, x = 0.0, z = 0.0, inside = 0.0, seam = 0.0;
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c)
        {
            const XMFLOAT2 s = at(c, r), next = at(c + 1, r), below = at(c, r + 1);
            squares += s.x * s.x + s.y * s.y; x += s.x; z += s.y;
            const double step = std::hypot(next.x - s.x, next.y - s.y) + std::hypot(below.x - s.x, below.y - s.y);
            (c == n - 1 || r == n - 1 ? seam : inside) += step;
        }
    const double count = static_cast<double>(n) * n, border = 2.0 * n - 1.0;
    CHECK(std::fabs(squares / count - 1.0) < 0.01 && std::fabs(x / count) < 0.01 && std::fabs(z / count) < 0.01);
    CHECK(seam / border < 1.3 * inside / (count - border));
    const XMVECTOR last = PackedVector::XMLoadHalf2(&texels.back());
    CHECK(std::fabs(XMVectorGetX(last)) < 0.01f && std::fabs(XMVectorGetY(last)) < 0.01f);        // far away they are gone
    const std::vector<PackedVector::XMHALF2> again = RippleImage::Slopes();
    CHECK(std::memcmp(again.data(), texels.data(), texels.size() * sizeof(texels[0])) == 0);
}

// What is drawn are flat triangles between the grid's points: how far they lie from the waves, near the eye and further away.
static void TestDrawnHeight()
{
    WaterBed bed;
    bed.open = true; bed.left = bed.front = -400.0f; bed.right = bed.back = 400.0f;
    bed.columns = bed.rows = 1; bed.depth = { WaterBed::kDeep }; bed.wet = { 1 };
    bed.Finish();
    for (const WaveKind& kind : WaveKinds())
    {
        const WaveSet waves(kind.settings);
        const WaveSet::Phases now = waves.At(4.0);
        const WaveGrid grid(bed, waves.Shortest());
        const XMFLOAT3 eye{ 3.0f, 2.0f, -5.0f };
        std::vector<WaveGrid::Node> nodes;
        grid.Select(bed, eye, waves.Highest(), waves.Furthest(), nullptr, nodes);
        float most[3] = {};                              // within 10 m, 25 m, 60 m
        for (const WaveGrid::Node& n : nodes)
            for (uint32_t z = 0; z < WaveGrid::kPatchCells; ++z)
                for (uint32_t x = 0; x < WaveGrid::kPatchCells; ++x)
                {
                    const XMFLOAT2 b = grid.PointAt(n, x + 1, z, eye, 0.0f), c = grid.PointAt(n, x, z + 1, eye, 0.0f);        // (the edge they share is the longest)
                    const float away = std::hypot(b.x - eye.x, b.y - eye.z);
                    if (away > 60.0f) continue;
                    const XMFLOAT3 p = waves.Displace(now, b.x, b.y, 1000.0f), q = waves.Displace(now, c.x, c.y, 1000.0f);
                    const float px = 0.5f * (b.x + p.x + c.x + q.x), pz = 0.5f * (b.y + p.z + c.y + q.z);
                    const float off = std::fabs(0.5f * (p.y + q.y) - waves.HeightAt(now, px, pz, Deep));
                    for (int i = 0; i < 3; ++i) if (away < (i == 0 ? 10.0f : i == 1 ? 25.0f : 60.0f)) most[i] = std::max(most[i], off);
                }
        std::printf("  %-12s shortest %.2f m, a point every %.2f m: drawn %.1f cm off at most within 10 m, %.1f within 25 m, %.1f within 60 m; %zu nodes\n",
                    kind.name, waves.Shortest(), grid.Spacing(), most[0] * 100.0f, most[1] * 100.0f, most[2] * 100.0f, nodes.size());
        CHECK(most[0] < 0.02f);
    }
}

static void TestInScene()
{
    Scene scene;
    Entity ground = Ground(scene, Beach);
    Entity sea = TerrainWater::CreateSea(scene, 0.0f, 500.0f, nullptr);
    TransformSystem::Update(scene);
    WaterBodies bodies;
    WaterWaves waves;
    bodies.Update(scene, nullptr);
    double now = 0.5;                                                        // seconds: how late it is
    waves.Update(scene, now);
    CHECK(WaterWaves::LiftAt(sea, 200.0f, 0.0f) == 0.0f);                    // it has none
    sea.Add<WaterWavesComponent>().settings = { 1.0f, 20.0f, 90.0f, 0.5f, 0.6f };
    CHECK(WaterWaves::LiftAt(sea, 200.0f, 0.0f) == 0.0f);                    // not looked at yet
    waves.Update(scene, now);
    const WaterWavesRuntime& rt = sea.Get<WaterWavesComponent>().runtime;
    CHECK(rt.bed && rt.time == 0.5);
    float most = 0.0f, land = 0.0f;
    for (int i = 0; i < 300; ++i)
    {
        waves.Update(scene, now += 1.0 / 60.0);
        most = std::max(most, std::fabs(WaterWaves::LiftAt(sea, 200.0f, 0.0f)));
        land = std::max(land, std::fabs(WaterWaves::LiftAt(sea, -30.0f, 0.0f)));
    }
    CHECK(most > 0.2f && most < 1.1f && land == 0.0f);
    // 'ahead' is what it will be then
    const float soon = WaterWaves::LiftAt(sea, 200.0f, 0.0f, 0.25);
    waves.Update(scene, now += 0.25);
    CHECK(std::fabs(soon - WaterWaves::LiftAt(sea, 200.0f, 0.0f)) < 1e-3f);

    // the ground rises: its bed is read again, and only then
    const std::shared_ptr<const WaterBed> before = sea.Get<WaterWavesComponent>().runtime.bed;
    waves.Update(scene, now);
    CHECK(sea.Get<WaterWavesComponent>().runtime.bed == before);
    ground.Get<TerrainComponent>().heightfield->At(100, 64) = -1.0f;
    TerrainEditing::Publish(scene, ground, { 100, 64, 100, 64 }, nullptr);
    bodies.Update(scene, nullptr);
    waves.Update(scene, now);
    CHECK(sea.Get<WaterWavesComponent>().runtime.bed != before && std::fabs(sea.Get<WaterWavesComponent>().runtime.bed->DepthAt(36.0f, 0.0f) - 1.0f) < 1e-3f);

    // a component that comes back from text (undo) finds the bed and the clock again
    const std::shared_ptr<const WaterBed> known = sea.Get<WaterWavesComponent>().runtime.bed;
    const float here = WaterWaves::LiftAt(sea, 200.0f, 0.0f);
    const WaveSettings settings = sea.Get<WaterWavesComponent>().settings;
    sea.Remove<WaterWavesComponent>();
    sea.Add<WaterWavesComponent>().settings = settings;
    waves.Update(scene, now);
    CHECK(sea.Get<WaterWavesComponent>().runtime.bed == known && WaterWaves::LiftAt(sea, 200.0f, 0.0f) == here);

    // on a river it does nothing
    Entity river = TerrainWater::CreateRiver(scene, { { -50, 0, -40 }, { -20, 0, 40 } }, nullptr);
    river.Add<WaterWavesComponent>();
    TransformSystem::Update(scene);
    bodies.Update(scene, nullptr);
    waves.Update(scene, now += 0.1);
    CHECK(!river.Get<WaterWavesComponent>().runtime.bed && WaterWaves::LiftAt(river, -35.0f, 0.0f) == 0.0f);
}

static int Cost()
{
    const auto ms = [](auto&& work) { const auto from = std::chrono::steady_clock::now(); work(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count(); };
    const WaveSet waves(WaveKinds()[4].settings);
    const WaveSet::Phases now = waves.At(5.0);
    float sum = 0.0f;
    const double asked = ms([&] { for (int i = 0; i < 100000; ++i) sum += waves.HeightAt(now, i * 0.3f, i * 0.7f, Deep); });
    std::printf("the height over a place: %.2f us (%g)\n", asked / 100.0, sum);
    std::printf("the picture of the ripples, once: %.1f ms\n", ms([] { RippleImage::Slopes(); }));
    Scene scene;
    Ground(scene, Beach);
    Entity sea = TerrainWater::CreateSea(scene, 0.0f, 3000.0f, nullptr);
    TransformSystem::Update(scene);
    std::shared_ptr<const WaterBed> bed;
    std::printf("its bed, 129 x 129 points: %.2f ms\n", ms([&] { bed = TerrainWater::BedOf(scene, sea); }));
    const WaveGrid grid(*bed, waves.Shortest());
    std::vector<WaveGrid::Node> nodes;
    std::printf("choosing the grid: %.4f ms\n", ms([&] { for (int i = 0; i < 1000; ++i) grid.Select(*bed, { 100.0f + i * 0.1f, 5.0f, 0.0f }, 2.0f, 2.0f, nullptr, nodes); }) / 1000.0);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 1 && std::strcmp(argv[1], "--cost") == 0) return Cost();
    TestShape();
    TestMoves();
    TestHeightOver();
    TestBeds();
    TestGrid();
    TestRippleImage();
    TestDrawnHeight();
    TestInScene();
    std::printf(g_failed ? "%d check(s) failed\n" : "all water wave tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
