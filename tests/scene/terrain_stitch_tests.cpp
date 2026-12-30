// Terrains side by side (TerrainStitch): which are neighbours, closing the joins between them, a new terrain beside an old one,
// the slope (and so the lighting) carried across a join, and a sculpt stroke over two of them. No GPU, no window.
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainMesh.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainChunks.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/terrain/TerrainStitch.h"
#include "scene/terrain/Splatmap.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static TerrainBrush Brush(float radius)
{
    TerrainBrush b; b.radius = radius; b.strength = 1.0f; b.hardness = 0.5f;
    return b;
}

// 65 x 65 samples 1 m apart: 64 m across, centred on (x, z)
static Entity MakeTerrain(Scene& scene, float x, float z, float spacing = 1.0f)
{
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, spacing);
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    e.Get<TransformComponent>().position = { x, 0.0f, z };
    TransformSystem::Update(scene);
    return e;
}

static const Heightfield& Ground(Entity e) { return *e.Get<TerrainComponent>().heightfield; }

static void Fill(Scene& scene, Entity e, uint32_t seed, float amplitude)
{
    TerrainEditing::MakeSculptable(scene, e);
    e.Get<TerrainComponent>().heightfield->FillNoise(seed, amplitude, 20.0f, 3);
}

// The widest gap along what the two share, in metres; negative when they share nothing.
static float Gap(Entity a, Entity b)
{
    const auto pa = a.Get<TransformComponent>().WorldPosition(), pb = b.Get<TransformComponent>().WorldPosition();
    float worst = -1.0f;
    for (uint32_t row = 0; row < Ground(a).Rows(); ++row)
        for (uint32_t column = 0; column < Ground(a).Columns(); ++column)
        {
            const float x = pa.x + Ground(a).SampleX(column) - pb.x, z = pa.z + Ground(a).SampleZ(row) - pb.z;
            if (std::fabs(x) > Ground(b).Width() * 0.5f + 0.01f || std::fabs(z) > Ground(b).Depth() * 0.5f + 0.01f) continue;
            worst = std::max(worst, std::fabs(pa.y + Ground(a).At(column, row) - pb.y - Ground(b).HeightAt(x, z)));
        }
    return worst;
}

static void TestWhoIsANeighbour()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    Entity corner = MakeTerrain(scene, -64, -64);
    MakeTerrain(scene, 0, 90);                  // a gap
    MakeTerrain(scene, 40, -10);                // overlapping
    MakeTerrain(scene, 0, -48, 0.5f);           // touching, but another grid
    Entity turned = MakeTerrain(scene, -64, 0);
    turned.Get<TransformComponent>().scale = { 2, 1, 1 };
    TransformSystem::Update(scene);

    const auto found = TerrainStitch::Neighbours(scene, a);
    CHECK(found.size() == 2);
    for (const auto& n : found)
    {
        CHECK(n.entity == east || n.entity == corner);
        if (n.entity == east) CHECK(n.column == 64 && n.row == 0);
        if (n.entity == corner) CHECK(n.column == -64 && n.row == -64);
    }
    CHECK(TerrainStitch::Neighbours(scene, turned).empty());
}

static void TestJoining()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    Entity north = MakeTerrain(scene, 0, 64);
    Entity corner = MakeTerrain(scene, 64, 64);
    Fill(scene, a, 5, 8.0f);
    Fill(scene, east, 9, 8.0f);
    Fill(scene, north, 13, 8.0f);
    Fill(scene, corner, 21, 8.0f);
    const Heightfield aBefore = Ground(a), eastBefore = Ground(east);
    const uint32_t revision = east.Get<TerrainComponent>().settings.revision;
    CHECK(Gap(a, east) > 1.0f);

    CHECK(TerrainStitch::JoinNeighbours(scene, a, 20.0f, nullptr) == 3);
    CHECK(Ground(a).SameIn(aBefore, 0, 0, 64, 64));                        // the chosen one does not move
    CHECK(Gap(a, east) == 0.0f && Gap(a, north) == 0.0f && Gap(a, corner) == 0.0f);
    CHECK(Gap(east, corner) < 1e-5f && Gap(north, corner) < 1e-5f);        // and the others meet each other
    // faded out: untouched further in than the blend (away from the neighbours' own joins)
    CHECK(Ground(east).At(30, 30) == eastBefore.At(30, 30) && Ground(east).At(5, 30) != eastBefore.At(5, 30));
    const TerrainSettings& s = east.Get<TerrainComponent>().settings;
    CHECK(s.revision != revision && TerrainDataStore::Instance().Has(s.dataId, s.revision) && TerrainDataStore::Instance().Has(s.dataId, revision));
    CHECK(TerrainStitch::JoinNeighbours(scene, a, 20.0f, nullptr) == 0);   // nothing left to do
}

// The steepest step between two samples next to each other, in metres.
static float Steepest(Entity e)
{
    float worst = 0.0f;
    for (uint32_t row = 0; row < Ground(e).Rows(); ++row)
        for (uint32_t column = 0; column < Ground(e).Columns(); ++column)
        {
            if (column + 1 < Ground(e).Columns()) worst = std::max(worst, std::fabs(Ground(e).At(column + 1, row) - Ground(e).At(column, row)));
            if (row + 1 < Ground(e).Rows()) worst = std::max(worst, std::fabs(Ground(e).At(column, row + 1) - Ground(e).At(column, row)));
        }
    return worst;
}

static void SetLevel(Scene& scene, Entity e, float height)
{
    TerrainEditing::MakeSculptable(scene, e);
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 0; column < 65; ++column) e.Get<TerrainComponent>().heightfield->At(column, row) = height;
}

// Where two neighbours of the chosen terrain meet each other they are faded too, and a terrain further out that was joined
// stays joined.
static void TestNeighboursMeetSmoothly()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    Entity north = MakeTerrain(scene, 0, 64);
    Entity corner = MakeTerrain(scene, 64, 64);
    Entity beyond = MakeTerrain(scene, 64, 128);        // beyond the corner one: no neighbour of 'a', but joined
    SetLevel(scene, east, 6.0f);
    SetLevel(scene, corner, 10.0f);
    SetLevel(scene, beyond, 10.0f);
    CHECK(Gap(corner, beyond) == 0.0f);

    CHECK(TerrainStitch::JoinNeighbours(scene, a, 24.0f, nullptr) == 4);       // east, north, corner and the one beyond
    CHECK(Gap(a, east) == 0.0f && Gap(a, corner) == 0.0f && Gap(a, north) == 0.0f);
    CHECK(Gap(east, corner) < 1e-5f && Gap(north, corner) < 1e-5f && Gap(corner, beyond) < 1e-5f);
    // 10 m faded over 24 m is at most 0.625 m a sample; an edge averaged without a fade steps several metres
    CHECK(Steepest(east) < 1.0f && Steepest(corner) < 1.0f && Steepest(north) < 1.0f && Steepest(beyond) < 1.0f);
}

static void TestAddingNeighbours()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Fill(scene, a, 5, 8.0f);
    const Heightfield aBefore = Ground(a);

    Entity east = TerrainStitch::AddNeighbour(scene, a, TerrainStitch::Side::East, 24.0f, nullptr);
    CHECK(east.IsValid() && east != a);
    if (!east.IsValid()) return;
    CHECK(east.Get<TransformComponent>().WorldPosition().x == 64.0f && Ground(east).Columns() == 65 && Ground(east).Spacing() == 1.0f);
    CHECK(Gap(a, east) == 0.0f);
    CHECK(!TerrainStitch::AddNeighbour(scene, a, TerrainStitch::Side::East, 24.0f, nullptr).IsValid());     // taken

    // round a square: the last one meets two edges (and a corner) at once
    Entity north = TerrainStitch::AddNeighbour(scene, a, TerrainStitch::Side::North, 24.0f, nullptr);
    CHECK(north.IsValid() && Gap(north, a) == 0.0f && Gap(north, east) == 0.0f);
    const Entity northEast = TerrainStitch::AddNeighbour(scene, east, TerrainStitch::Side::North, 24.0f, nullptr);
    Entity last = northEast;
    CHECK(last.IsValid() && Gap(last, east) == 0.0f && Gap(last, north) < 1e-5f && Gap(last, a) < 1e-5f);
    CHECK(TerrainStitch::Neighbours(scene, last).size() == 3);
    CHECK(Ground(a).SameIn(aBefore, 0, 0, 64, 64));
}

static void TestTheSlopeCrossesAJoin()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    Fill(scene, a, 5, 10.0f);
    Fill(scene, east, 9, 10.0f);
    TerrainStitch::JoinNeighbours(scene, a, 16.0f, nullptr);

    const auto worst = [&]
    {
        float difference = 0.0f;
        for (float z = -32.0f; z <= 32.0f; z += 1.0f)
        {
            float ax, az, bx, bz;
            Ground(a).SlopeAt(32.0f, z, ax, az);
            Ground(east).SlopeAt(-32.0f, z, bx, bz);
            difference = std::max({ difference, std::fabs(ax - bx), std::fabs(az - bz) });
        }
        return difference;
    };
    CHECK(worst() > 0.01f);                                 // each knows its own side only
    TerrainSeams seams;
    CHECK(seams.Update(scene, nullptr));
    CHECK(worst() < 1e-5f);
    CHECK(!seams.Update(scene, nullptr));                   // nothing changed
    CHECK(Ground(a).Apron() && Ground(east).Apron());

    east.Get<TransformComponent>().position = { 80.0f, 0.0f, 0.0f };     // apart: no longer one ground
    TransformSystem::Update(scene);
    CHECK(seams.Update(scene, nullptr));
    CHECK(!Ground(a).Apron() && !Ground(east).Apron());
}

static void TestSculptingAcrossAJoin()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    Entity north = MakeTerrain(scene, 0, 64);

    {   // away from the joins: the neighbours are not touched
        TerrainEditing::SeamStroke stroke(scene, a, TerrainTool::Raise, Brush(8.0f), 0, 0, nullptr);
        CHECK(stroke.valid() && stroke.Move(0, 0, 0.5f) && stroke.Finish());
        CHECK(east.Get<TerrainComponent>().settings.source != TerrainSettings::Source::Data);
    }
    {   // on the join: both rise, and stay closed
        TerrainEditing::SeamStroke stroke(scene, a, TerrainTool::Raise, Brush(10.0f), 32, 0, nullptr);
        for (int i = 0; i < 5; ++i) stroke.Move(32, 0, 0.1f);
        CHECK(stroke.Finish());
        CHECK(Ground(a).At(64, 32) > 0.5f && Ground(east).At(0, 32) == Ground(a).At(64, 32) && Ground(east).At(4, 32) > 0.5f);
        CHECK(Gap(a, east) == 0.0f);
        CHECK(north.Get<TerrainComponent>().settings.source != TerrainSettings::Source::Data);
    }
    {   // smoothing sees one side at a time; the join is closed again after it
        TerrainEditing::SeamStroke stroke(scene, a, TerrainTool::Smooth, Brush(12.0f), 30, 0, nullptr);
        for (int i = 0; i < 20; ++i) stroke.Move(30.0f + 0.2f * static_cast<float>(i), 0.3f * static_cast<float>(i), 0.1f);
        stroke.Finish();
        CHECK(Gap(a, east) < 1e-5f);
    }
    {   // a stroke that starts over the neighbour
        const float before = Ground(east).At(40, 32);
        TerrainEditing::SeamStroke stroke(scene, a, TerrainTool::Raise, Brush(6.0f), 72, 0, nullptr);
        stroke.Move(72, 0, 0.5f);
        CHECK(stroke.Finish() && Ground(east).At(40, 32) > before);
    }
    {   // a join that was open stays as it was
        Entity raised = east;
        raised.Get<TransformComponent>().position = { 64.0f, 5.0f, 0.0f };
        TransformSystem::Update(scene);
        TerrainEditing::SeamStroke stroke(scene, a, TerrainTool::Raise, Brush(10.0f), 32, 0, nullptr);
        stroke.Move(32, 0, 0.1f);
        stroke.Finish();
        CHECK(Gap(a, east) > 3.0f);
    }
}

// A step far larger than the blend: the fade goes further instead of leaving a cliff.
static void TestALargeStepIsNoCliff()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    SetLevel(scene, a, 20.0f);
    CHECK(std::fabs(TerrainStitch::Step(scene, a) - 20.0f) < 1e-4f);
    CHECK(TerrainStitch::JoinNeighbours(scene, a, 8.0f, nullptr) == 1);
    // 20 m over 8 m would be 3.75 m a sample; kept under about 35 degrees it is 0.7 m
    CHECK(Gap(a, east) == 0.0f && Steepest(east) < 0.75f);
    CHECK(TerrainStitch::Step(scene, a) == 0.0f);
}

static void TestNoBlendMovesTheEdgeOnly()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    SetLevel(scene, a, 5.0f);
    CHECK(TerrainStitch::JoinNeighbours(scene, a, 0.0f, nullptr) == 1);
    CHECK(Ground(east).At(0, 30) == 5.0f && Ground(east).At(1, 30) == 0.0f);
}

static void TestMeetingHalfway()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    SetLevel(scene, a, 12.0f);
    CHECK(TerrainStitch::JoinNeighbours(scene, a, 16.0f, nullptr, true) == 2);       // both changed
    CHECK(Gap(a, east) == 0.0f && Ground(a).At(64, 30) == 6.0f && Ground(east).At(0, 30) == 6.0f);
    CHECK(Ground(a).At(2, 30) == 12.0f && Ground(east).At(62, 30) == 0.0f);          // away from the join: as they were
    CHECK(Steepest(a) < 0.75f && Steepest(east) < 0.75f);
}

static void TestLiningUpAStray()
{
    Scene scene;
    MakeTerrain(scene, 0, 0);
    Entity stray = MakeTerrain(scene, 70.3f, 3.6f);       // dragged by hand: near the east side, on no grid
    CHECK(TerrainStitch::Neighbours(scene, stray).empty());
    DirectX::XMFLOAT3 move{};
    CHECK(TerrainStitch::BesideNearest(scene, stray, move));
    auto& transform = stray.Get<TransformComponent>();
    transform.position = { transform.position.x + move.x, transform.position.y, transform.position.z + move.z };
    TransformSystem::Update(scene);
    CHECK(std::fabs(transform.position.x - 64.0f) < 1e-3f && std::fabs(transform.position.z - 4.0f) < 1e-3f);
    CHECK(TerrainStitch::Neighbours(scene, stray).size() == 1);
    CHECK(!TerrainStitch::BesideNearest(scene, stray, move));          // it has one now

    Entity apart = MakeTerrain(scene, 300, 0);                            // meant to be apart
    CHECK(!TerrainStitch::BesideNearest(scene, apart, move));
}

// Along a join the ground's slope looks into the neighbour (its apron), and a mesh of it (the reference the patch shader is tested
// against) gives the normals the ground gives there.
static void TestMeshesAtAJoin()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    Fill(scene, a, 5, 10.0f);
    Fill(scene, east, 9, 10.0f);
    TerrainStitch::JoinNeighbours(scene, a, 16.0f, nullptr);

    TerrainSeams seams;
    CHECK(seams.Update(scene, nullptr));
    CHECK(Ground(a).Apron() != nullptr);
    CHECK(!seams.Update(scene, nullptr));                                  // nothing changed since

    bool alike = true;
    for (const TerrainChunk& chunk : TerrainChunks::Split(Ground(a), 256))
    {
        const auto mesh = TerrainMesh::CreateChunk(nullptr, Ground(a), chunk, 1.0f);
        const VertexData& vertices = *mesh->GetResource()->GetVertexData();
        for (size_t v = 0; v < vertices.GetVertexCount(); ++v)
        {
            const auto p = vertices.GetAttribute<DirectX::XMFLOAT3>(v, RHI::VertexAttributeType::Position);
            const auto n = vertices.GetAttribute<DirectX::XMFLOAT3>(v, RHI::VertexAttributeType::Normal);
            float nx, ny, nz;
            Ground(a).NormalAt(p.x, p.z, nx, ny, nz);
            alike = alike && std::fabs(n.x - nx) < 1e-5f && std::fabs(n.y - ny) < 1e-5f && std::fabs(n.z - nz) < 1e-5f;
        }
    }
    CHECK(alike);
}

// Ground from one shape of the WORLD: terrains side by side are joined everywhere, and one big terrain over both has the same heights.
// Along x = 32 (the join below) the slope runs from about 34 to 56 degrees and the height from 1 to 17 m: rule edges cross it.
static float Hills(float x, float z) { return 10.0f * std::sin(x / 11.0f) + 8.0f * std::cos(z / 6.0f) + 0.2f * x; }

static void ShapeAsHills(Scene& scene, Entity e)
{
    TerrainEditing::MakeSculptable(scene, e);
    Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
    const auto at = e.Get<TransformComponent>().WorldPosition();
    for (uint32_t row = 0; row < ground.Rows(); ++row)
        for (uint32_t column = 0; column < ground.Columns(); ++column)
            ground.At(column, row) = Hills(at.x + ground.SampleX(column), at.z + ground.SampleZ(row));
}

// Rock on the steep parts, sand low down, snow up high: every edge ragged, so the noise shows wherever an edge crosses the join.
static TerrainLayerRules RaggedRules()
{
    TerrainLayerRules rules;
    rules[2].enabled = true; rules[2].minSlope = 35.0f; rules[2].ragged = 0.6f;
    rules[3].enabled = true; rules[3].maxSlope = 25.0f; rules[3].useMaxHeight = true; rules[3].maxHeight = -6.0f; rules[3].ragged = 0.8f;
    rules[4].enabled = true; rules[4].maxSlope = 40.0f; rules[4].useMinHeight = true; rules[4].minHeight = 10.0f; rules[4].ragged = 0.8f;
    return rules;
}

static void GiveRules(Entity e)
{
    std::vector<TerrainLayer>& layers = e.Get<TerrainComponent>().layers;
    TerrainLayers::Grow(layers, 5);
    TerrainLayers::SetRules(layers, RaggedRules());
}

// The paint the layer rules give two joined terrains is the paint they give ONE terrain over both: no line along the join. Their ragged
// edges are noise laid out in the world, and the slope at the shared samples looks over the join (the apron) on both sides.
static void TestRulePaintIsOneAcrossAJoin()
{
    Scene scene;
    Entity a = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    for (Entity e : { a, east })
    {
        ShapeAsHills(scene, e);
        GiveRules(e);
        CHECK(TerrainEditing::ApplyRules(scene, e, nullptr));
    }
    CHECK(TerrainStitch::Step(scene, a) == 0.0f);
    TerrainSeams seams;
    CHECK(seams.Update(scene, nullptr));                                  // the aprons, and the paint along the join with them

    Scene alone;
    Entity whole = SceneFactory::CreateTerrain(alone, nullptr, "whole", TerrainEditing::FlatSettings(129, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    whole.Get<TransformComponent>().position = { 32.0f, 0.0f, 0.0f };
    TransformSystem::Update(alone);
    ShapeAsHills(alone, whole);
    GiveRules(whole);
    CHECK(TerrainEditing::ApplyRules(alone, whole, nullptr));

    const Splatmap& west = *a.Get<TerrainComponent>().splat;
    const Splatmap& eastPaint = *east.Get<TerrainComponent>().splat;
    const Splatmap& both = *whole.Get<TerrainComponent>().splat;
    int differ = 0, mixed = 0;
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 0; column < 65; ++column)
        {
            differ += west.At(column, row) != both.At(column, row);
            differ += eastPaint.At(column, row) != both.At(column + 64, row);
        }
    for (uint32_t row = 0; row < 65; ++row)                               // the join itself crosses rule edges (so this compares something)
    {
        const Splatmap::Weights w = west.At(64, row);
        mixed += std::count_if(w.begin(), w.end(), [](uint16_t v) { return v > 0; }) > 1;
    }
    CHECK(differ == 0);
    CHECK(mixed > 0);
    for (uint32_t layer : { 2u, 3u, 4u })                                 // rock, sand and snow all show
    {
        bool shows = false;
        for (uint32_t row = 0; row < 65; ++row)
            for (uint32_t column = 0; column < 129; ++column) shows = shows || both.Weight(column, row, layer) > Splatmap::kOne / 2;
        CHECK(shows);
    }

    // the ragged edges are where the ground is, not where its own grid is: laid out at the old place, the east one differs
    Splatmap atZero(65, 65, 1.0f);
    TerrainRules::Fill(Ground(east), RaggedRules(), atZero);
    CHECK(!atZero.SameAs(eastPaint));
    CHECK(!seams.Update(scene, nullptr));                                 // nothing changed since

    // moved away, a stroke fills it all again where it is now (a part filled at the new place would not meet the rest)
    whole.Get<TransformComponent>().position = { 500.0f, 0.0f, -200.0f };
    TransformSystem::Update(alone);
    TerrainEditing::Stroke raise(alone, whole, TerrainTool::Raise, Brush(4.0f), 0.0f, 0.0f, nullptr);
    CHECK(raise.Move(0.0f, 0.0f, 0.25f));
    CHECK(raise.Finish());
    Splatmap expected(129, 65, 1.0f);
    TerrainRules::Fill(Ground(whole), RaggedRules(), expected, nullptr, nullptr, RulePlace{ 500.0f, -200.0f });
    CHECK(whole.Get<TerrainComponent>().splat->SameAs(expected));

    for (Entity e : { a, east }) TerrainDataStore::Instance().Forget(e.Get<TerrainComponent>().settings.dataId);
    TerrainDataStore::Instance().Forget(whole.Get<TerrainComponent>().settings.dataId);
}

int main()
{
    TestWhoIsANeighbour();
    TestJoining();
    TestNeighboursMeetSmoothly();
    TestAddingNeighbours();
    TestTheSlopeCrossesAJoin();
    TestSculptingAcrossAJoin();
    TestALargeStepIsNoCliff();
    TestNoBlendMovesTheEdgeOnly();
    TestMeetingHalfway();
    TestLiningUpAStray();
    TestMeshesAtAJoin();
    TestRulePaintIsOneAcrossAJoin();
    std::printf(g_failed ? "terrain_stitch_tests: %d FAILED\n" : "terrain_stitch_tests: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
