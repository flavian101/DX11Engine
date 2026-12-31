// Holes in a terrain (the way into a cave): cells cut out of the ground with a brush. They are cut by the terrain's pixel shaders
// (drawn and in its shadow: terrain_gpu_render_tests), picking goes through them, nothing grows in them, a stroke is one version of the terrain's data and the
// .terrain file keeps them. No GPU, no window.
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/terrain/Heightfield.h"
#include "scene/Ray.h"
#include "scene/SceneFactory.h"
#include "scene/ScenePicking.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainRaycast.h"
#include "scene/TransformSystem.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/WorldSystems.h"
#include <cstdio>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static TerrainBrush Brush(float radius)
{
    TerrainBrush b; b.radius = radius; b.strength = 1.0f; b.hardness = 1.0f;
    return b;
}

static Entity MakeFlatTerrain(Scene& scene)
{
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);       // 64 m across, centred on the origin
    return SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
}

static void TestTheHeightfieldKeepsHoles()
{
    Heightfield ground(129, 129, 1.0f);
    CHECK(ground.HoleCount() == 0 && !ground.HoleAt(0.0f, 0.0f));
    const Heightfield before = ground;
    CHECK(ground.SetHole(64, 64, true));
    CHECK(!ground.SetHole(64, 64, true));                                  // already one
    CHECK(!ground.SetHole(128, 3, true) && !ground.IsHole(128, 3));        // there is no cell past the last sample
    CHECK(ground.HoleCount() == 1 && ground.IsHole(64, 64) && !before.IsHole(64, 64) && before.HoleCount() == 0);
    CHECK(ground.HoleAt(0.5f, 0.5f) && !ground.HoleAt(-0.5f, 0.5f) && !ground.HoleAt(500.0f, 0.5f));
    CHECK(!ground.SameIn(before, 60, 60, 70, 70) && ground.SameIn(before, 0, 0, 40, 40));
    CHECK(ground.HasHolesIn(0, 0, 127, 127) && !ground.HasHolesIn(0, 0, 63, 63));
    CHECK(ground.SetHole(64, 64, false) && ground.HoleCount() == 0 && ground.SameIn(before, 0, 0, 128, 128));
}

static void TestTheRayPassesThrough()
{
    Heightfield ground(65, 65, 1.0f);
    for (uint32_t r = 30; r < 34; ++r)
        for (uint32_t c = 30; c < 34; ++c) ground.SetHole(c, r, true);     // 4 x 4 m around the origin
    float t = 0.0f;
    CHECK(TerrainRaycast::Cast(ground, 0, 10, 0, 0, -1, 0, 100.0f, t));                  // a brush still meets the whole ground
    CHECK(!TerrainRaycast::Cast(ground, 0, 10, 0, 0, -1, 0, 100.0f, t, true));           // the eye does not
    CHECK(TerrainRaycast::Cast(ground, 10, 10, 0, 0, -1, 0, 100.0f, t, true));
    // slanting through the hole: under the ground from there on, and the underside is not hit
    CHECK(!TerrainRaycast::Cast(ground, -5, 5, 0.2f, 1, -1, 0, 100.0f, t, true));
    CHECK(TerrainRaycast::Cast(ground, -15, 5, 0.2f, 1, -1, 0, 100.0f, t, true));        // lands short of it
}

static void TestAStrokeCutsAndFills()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(t.heightfield->HoleCount() == 0);

    TerrainEditing::HoleStroke cut(scene, ground, Brush(4.0f), false, nullptr);
    CHECK(cut.valid() && cut.Move(0.0f, 0.0f));                            // at the middle of the ground
    CHECK(!cut.Move(0.0f, 0.0f));                                          // nothing left to cut there
    CHECK(cut.Finish());
    const uint32_t holes = t.heightfield->HoleCount();
    CHECK(holes >= 40 && holes <= 60);                                     // about pi * 4 * 4 cells
    CHECK(t.heightfield->IsHole(31, 31) && t.heightfield->IsHole(32, 32) && !t.heightfield->IsHole(10, 10));   // (drawn: terrain_gpu_render_tests)
    CHECK(t.settings.revision == 2 && TerrainDataStore::Instance().Get(t.settings.dataId, 2)->HoleCount() == holes);

    // what undo does: the version before has no holes
    TerrainSettings earlier = t.settings;
    earlier.revision = 1;
    const TerrainBuild undone = TerrainBuilder::Build(earlier, nullptr, nullptr);
    CHECK(undone.ok() && undone.heightfield->HoleCount() == 0);

    // picking goes through the hole
    TransformSystem::Update(scene);
    Ray ray;
    ray.Origin = DirectX::XMVectorSet(0.0f, 10.0f, 0.0f, 1.0f);
    ray.Direction = DirectX::XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f);
    CHECK(!ScenePicking::Raycast(scene, ray).entity.IsValid());

    TerrainEditing::HoleStroke fill(scene, ground, Brush(10.0f), true, nullptr);
    CHECK(fill.Move(0.0f, 0.0f) && fill.Finish());
    CHECK(t.heightfield->HoleCount() == 0);
    CHECK(ScenePicking::Raycast(scene, ray).entity == ground);

    // a brush smaller than a cell still cuts the one under it, and a drag leaves no gaps
    TerrainEditing::HoleStroke line(scene, ground, Brush(0.5f), false, nullptr);
    line.Move(-10.5f, 5.5f);
    line.Move(10.5f, 5.5f);
    CHECK(line.Finish());
    for (float x = -10.0f; x <= 10.0f; x += 1.0f) CHECK(t.heightfield->HoleAt(x, 5.5f));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestAWholeGroundCutAwayStillBuilds()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::HoleStroke cut(scene, ground, Brush(200.0f), false, nullptr);
    CHECK(cut.Move(0.0f, 0.0f) && cut.Finish());
    CHECK(t.heightfield->HoleCount() == 64 * 64);
    TerrainSettings again = t.settings;                                    // and the version with every cell cut builds again
    CHECK(TerrainBuilder::Build(again, nullptr, nullptr).ok());
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestNothingGrowsInAHole()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    Entity scatter = scene.CreateEntity("scatter");
    {
        ScatterComponent& s = scatter.Add<ScatterComponent>();
        s.surfaces.push_back(scene.GetUuid(ground));
        s.AddItem(ScatterComponent::ItemOf("rock"))->density = 0.0f;
        ScatterPlanted& rocks = *s.PlantedOf(s.items[0].id, s.surfaces[0], true);
        for (int row = -12; row <= 12; ++row) for (int column = -12; column <= 12; ++column) rocks.Add({ column + 0.3f, row + 0.3f, 0.0f, 1.0f });
    }
    const size_t placed = 25 * 25;
    const auto drawn = [&]
    {
        TransformSystem::Update(scene);
        ScatterSystem::Finish(scene);
        return scatter.Runtime<ScatterComponent>().Count();
    };
    CHECK(drawn() == placed);

    TerrainEditing::HoleStroke cut(scene, ground, Brush(6.0f), false, nullptr);
    CHECK(cut.Move(0.0f, 0.0f) && cut.Finish());
    CHECK(drawn() < placed && scatter.Get<ScatterComponent>().planted[0].Count() == placed);               // hidden, not thrown away

    TerrainEditing::HoleStroke fill(scene, ground, Brush(20.0f), true, nullptr);
    CHECK(fill.Move(0.0f, 0.0f) && fill.Finish());
    CHECK(drawn() == placed);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestTheTerrainFileKeepsThem()
{
    Heightfield ground(70, 40, 1.0f);
    ground.At(3, 4) = 2.5f;
    CHECK(TerrainFile::Write(ground, 1)[4] == 1);                          // no holes: the old format
    ground.SetHole(0, 0, true);
    ground.SetHole(68, 38, true);                                          // the last cell
    ground.SetHole(10, 20, true);

    Splatmap splat(70, 40, 1.0f);
    FoliageMap map;
    map.Add(FoliageInstance{ 1.0f, 2.0f, 0.0f, 1.0f, 0 });
    for (const Splatmap* paint : { static_cast<const Splatmap*>(nullptr), static_cast<const Splatmap*>(&splat) })
        for (const FoliageMap* plants : { static_cast<const FoliageMap*>(nullptr), static_cast<const FoliageMap*>(&map) })
        {
            const auto bytes = TerrainFile::Write(ground, 3, paint, plants);
            CHECK(bytes[4] == 4);
            const auto loaded = TerrainFile::Read(bytes);
            CHECK(loaded.ok() && loaded.ground->HoleCount() == 3 && loaded.ground->SameIn(ground, 0, 0, 69, 39));
            CHECK((loaded.splat != nullptr) == (paint != nullptr) && (loaded.foliage != nullptr) == (plants != nullptr));
            std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 1);
            CHECK(!TerrainFile::Read(cut).ok());
        }
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "holes: the heightfield keeps them",            TestTheHeightfieldKeepsHoles },
        { "holes: the ray passes through",                TestTheRayPassesThrough },
        { "holes: a stroke cuts and fills",               TestAStrokeCutsAndFills },
        { "holes: a ground cut away whole still builds",  TestAWholeGroundCutAwayStillBuilds },
        { "holes: nothing grows in one",                  TestNothingGrowsInAHole },
        { "holes: the terrain file keeps them",           TestTheTerrainFileKeepsThem },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll hole tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
