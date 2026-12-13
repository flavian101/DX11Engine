// What the sculpt tools do to a terrain ENTITY: the first stroke makes it sculpted data, a stroke rebuilds only the chunks it touched,
// finishing publishes a revision that a scene can name again, a duplicate gets its own data. No GPU: meshes are built without a device.
#include "scene/Heightfield.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TerrainBuilder.h"
#include "scene/TerrainData.h"
#include "scene/TerrainEditing.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

static Entity MakeFlatTerrain(Scene& scene, const char* name = "ground")
{
    TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);      // 128 m across, centred on the origin
    s.chunkCells = 32;                                                       // 4 x 4 chunks
    return SceneFactory::CreateTerrain(scene, nullptr, name, s, MaterialFactory::CreateLitMaterial("grass"));
}

// a frame's time: the stroke ignores more than a quarter of a second per move (a hitch must not dig a crater)
static constexpr float kFrame = 0.25f;
static constexpr float kStepHeight = kFrame * TerrainBrush::kRaiseSpeed;     // what one full-strength stamp at the centre raises

static TerrainBrush Brush(float radius = 10.0f)
{
    TerrainBrush b; b.radius = radius; b.strength = 1.0f; b.hardness = 0.5f;
    return b;
}

static void TestFirstStrokeMakesTheTerrainSculptedData()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(t.settings.source == TerrainSettings::Source::Noise && t.settings.dataId == 0 && t.chunks.size() == 16);

    TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, Brush(), 0, 0, nullptr);
    CHECK(stroke.valid());
    CHECK(t.settings.source == TerrainSettings::Source::Data && t.settings.dataId != 0 && t.settings.revision == 1);
    CHECK(TerrainDataStore::Instance().Has(t.settings.dataId, 1));           // the ground as it was is the first version
    CHECK(stroke.Move(0.0f, 0.0f, kFrame));
    CHECK(Near(t.heightfield->HeightAt(0, 0), kStepHeight));
    CHECK(t.settings.revision == 1);                                         // not published until the stroke ends
    CHECK(stroke.Finish());
    CHECK(t.settings.revision == 2 && TerrainDataStore::Instance().Has(t.settings.dataId, 2));

    // the two versions are two grounds: the one before and the one after
    const auto before = TerrainDataStore::Instance().Get(t.settings.dataId, 1);
    const auto after = TerrainDataStore::Instance().Get(t.settings.dataId, 2);
    CHECK(before && after && Near(before->HeightAt(0, 0), 0.0f) && Near(after->HeightAt(0, 0), kStepHeight));
    CHECK(before->SharesTileWith(*after, 5, 5));                             // far from the brush: the same tile, not a copy
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestOnlyTouchedChunksAreRebuilt()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    const auto before = t.chunks;

    TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, Brush(10.0f), 0, 0, nullptr);
    stroke.Move(0.0f, 0.0f, kFrame);

    // the brush at the centre reaches samples 54..74; the chunk borders are at 32, 64, 96: the four chunks around the middle
    int rebuilt = 0;
    for (size_t i = 0; i < t.chunks.size(); ++i)
    {
        const bool changed = t.chunks[i].mesh != before[i].mesh;
        const uint32_t ix = t.chunks[i].chunk.indexX, iz = t.chunks[i].chunk.indexZ;
        const bool central = (ix == 1 || ix == 2) && (iz == 1 || iz == 2);
        CHECK(changed == central);
        if (changed) ++rebuilt;
        CHECK(t.chunks[i].chunk.indexX == before[i].chunk.indexX && t.chunks[i].chunk.firstColumn == before[i].chunk.firstColumn);
    }
    CHECK(rebuilt == 4);
    for (const TerrainChunkMesh& c : t.chunks)                               // the height range of a rebuilt chunk follows the new ground
        if (c.chunk.indexX == 1 && c.chunk.indexZ == 1) CHECK(c.chunk.maxHeight > 1.0f);
    stroke.Finish();
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestAStrokeThatChangesNothingPublishesNothing()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, Brush(), 0, 0, nullptr);
    CHECK(!stroke.Move(5000.0f, 5000.0f, kFrame));                             // off the ground
    CHECK(!stroke.changed() && !stroke.Finish());
    CHECK(t.settings.revision == 1);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestUndoAndRedoCanRebuildEveryRevision()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();

    const auto stroke = [&](float x)
    {
        TerrainEditing::Stroke s(scene, ground, TerrainTool::Raise, Brush(8.0f), x, 0, nullptr);
        s.Move(x, 0.0f, kFrame);
        return s.Finish();
    };
    CHECK(stroke(-20.0f) && stroke(20.0f) && stroke(0.0f));
    CHECK(t.settings.revision == 4);                                         // 1 = flat, then one version per stroke

    // what Undo does: the scene's text names an earlier version and the terrain is built from the store again
    for (uint32_t revision = 1; revision <= 4; ++revision)
    {
        TerrainSettings named = t.settings; named.revision = revision;
        const TerrainBuild built = TerrainBuilder::Build(named, nullptr, nullptr);
        CHECK(built.ok());
        if (!built.ok()) continue;
        const bool left = built.heightfield->HeightAt(-20, 0) > 1.0f, right = built.heightfield->HeightAt(20, 0) > 1.0f, middle = built.heightfield->HeightAt(0, 0) > 1.0f;
        CHECK(left == (revision >= 2) && right == (revision >= 3) && middle == (revision >= 4));
    }

    // go back to version 2 and sculpt again: the new version is 5, so redo's 3 and 4 are not overwritten
    TerrainSettings back = t.settings; back.revision = 2;
    SceneFactory::SetTerrain(ground, back, TerrainBuilder::Build(back, nullptr, nullptr));
    CHECK(stroke(40.0f) && t.settings.revision == 5);
    CHECK(TerrainDataStore::Instance().Has(t.settings.dataId, 3) && TerrainDataStore::Instance().Has(t.settings.dataId, 4));
    CHECK(t.heightfield->HeightAt(-20, 0) > 1.0f && t.heightfield->HeightAt(20, 0) < 0.5f && t.heightfield->HeightAt(40, 0) > 1.0f);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestADuplicateGetsItsOwnGroundWhenSculpted()
{
    Scene scene;
    Entity a = MakeFlatTerrain(scene, "a");
    {
        TerrainEditing::Stroke s(scene, a, TerrainTool::Raise, Brush(), 0, 0, nullptr);
        s.Move(0, 0, kFrame);
        s.Finish();
    }
    // a duplicate shares the settings, the heightfield and the chunks of its original
    Entity b = scene.CreateEntity("b");
    b.Add<TerrainComponent>(a.Get<TerrainComponent>());
    b.Add<MeshRendererComponent>(a.Get<MeshRendererComponent>());
    const uint64_t shared = a.Get<TerrainComponent>().settings.dataId;
    CHECK(b.Get<TerrainComponent>().settings.dataId == shared);

    {
        TerrainEditing::Stroke s(scene, b, TerrainTool::Lower, Brush(), 0, 0, nullptr);
        s.Move(0, 0, kFrame);
        CHECK(s.Finish());
    }
    const TerrainComponent& ta = a.Get<TerrainComponent>();
    const TerrainComponent& tb = b.Get<TerrainComponent>();
    CHECK(tb.settings.dataId != shared && ta.settings.dataId == shared);     // the one that was sculpted forked
    CHECK(Near(ta.heightfield->HeightAt(0, 0), kStepHeight));                                // the original is as it was
    CHECK(tb.heightfield->HeightAt(0, 0) < ta.heightfield->HeightAt(0, 0));
    CHECK(tb.settings.revision == 2);                                        // its own history starts with its own first version
    TerrainDataStore::Instance().Forget(shared);
    TerrainDataStore::Instance().Forget(tb.settings.dataId);
}

static void TestFlattenUsesTheHeightWhereTheStrokeStarted()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    {   // a plateau of 6 m at x = -30
        TerrainEditing::Stroke s(scene, ground, TerrainTool::Raise, Brush(10.0f), -30, 0, nullptr);
        for (int i = 0; i < 3; ++i) s.Move(-30, 0, kFrame);                  // standing still digs in: 3 stamps
        s.Finish();
    }
    const float plateau = t.heightfield->HeightAt(-30, 0);
    CHECK(Near(plateau, 3.0f * kStepHeight, 0.01f));
    {   // start on the plateau, drag across the flat ground: the ground is pulled to the plateau's height
        TerrainEditing::Stroke s(scene, ground, TerrainTool::Flatten, Brush(8.0f), -30, 0, nullptr);
        for (int i = 0; i <= 30; ++i) s.Move(-30.0f + float(i), 0.0f, 0.1f);
        s.Finish();
    }
    CHECK(Near(t.heightfield->HeightAt(-5, 0), plateau, 0.6f));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestNonTerrainsAreRefused()
{
    Scene scene;
    Entity plain = scene.CreateEntity("plain");
    CHECK(!TerrainEditing::MakeSculptable(scene, plain));
    TerrainEditing::Stroke s(scene, plain, TerrainTool::Raise, Brush(), 0, 0, nullptr);
    CHECK(!s.valid() && !s.Move(0, 0, 1.0f) && !s.Finish());
    CHECK(!TerrainEditing::MakeSculptable(scene, Entity{}));
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "edit: the first stroke makes the terrain sculpted data", TestFirstStrokeMakesTheTerrainSculptedData },
        { "edit: only the touched chunks are rebuilt",            TestOnlyTouchedChunksAreRebuilt },
        { "edit: a stroke that changes nothing publishes nothing",TestAStrokeThatChangesNothingPublishesNothing },
        { "edit: undo and redo can rebuild every revision",       TestUndoAndRedoCanRebuildEveryRevision },
        { "edit: sculpting a duplicate forks its ground",         TestADuplicateGetsItsOwnGroundWhenSculpted },
        { "edit: flatten pulls to the starting height",           TestFlattenUsesTheHeightWhereTheStrokeStarted },
        { "edit: things that are no terrain are refused",         TestNonTerrainsAreRefused },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll terrain edit tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
