// Foliage: rocks and plants scattered over a terrain with a brush. The brush fills to the spacing and no further, keeps off steep
// ground, a stroke is one version of the terrain's data, what stands on the ground follows it when it is sculpted, the .terrain
// file keeps it, and the renderer is handed one instanced draw per model part. No GPU, no window.
#include "assets/EngineAssetBridge.h"
#include "assets/model/ModelAsset.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

static TerrainBrush Brush(float radius, float hardness = 1.0f)
{
    TerrainBrush b; b.radius = radius; b.strength = 1.0f; b.hardness = hardness;
    return b;
}

static Entity MakeFlatTerrain(Scene& scene)
{
    TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);      // 128 m across, centred on the origin
    s.chunkCells = 32;
    return SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
}

static std::vector<FoliageInstance> All(const FoliageMap& map)
{
    std::vector<FoliageInstance> out;
    for (const auto& [key, tile] : map.GetTiles()) out.insert(out.end(), tile->begin(), tile->end());
    return out;
}

static void Fill(FoliageStroke& stroke, FoliageMap& map, const Heightfield& ground, float x, float z)
{
    for (int i = 0; i < 200; ++i) stroke.Move(map, ground, x, z, 0.05f);
}

static void TestTheBrushFillsToTheSpacingAndNoFurther()
{
    const Heightfield ground(129, 129, 1.0f);
    FoliageMap map;
    FoliageRule rule;
    rule.spacing = 3.0f; rule.minScale = 0.5f; rule.maxScale = 2.0f;
    FoliageStroke stroke(FoliageKind::Rock, rule, Brush(15.0f), false, 7);
    CHECK(stroke.Move(map, ground, 0.0f, 0.0f, 0.0f));          // a click with no time passed still places one
    CHECK(map.Count() == 1);
    Fill(stroke, map, ground, 0.0f, 0.0f);

    const auto placed = All(map);
    CHECK(placed.size() > 40 && placed.size() == map.Count() && map.Count(FoliageKind::Rock) == map.Count());
    bool apart = true, inside = true, sized = true;
    for (size_t i = 0; i < placed.size(); ++i)
    {
        inside = inside && std::hypot(placed[i].x, placed[i].z) <= 15.001f;
        sized = sized && placed[i].scale >= 0.5f && placed[i].scale <= 2.0f && placed[i].kind == FoliageKind::Rock;
        for (size_t j = i + 1; j < placed.size(); ++j)
            apart = apart && std::hypot(placed[i].x - placed[j].x, placed[i].z - placed[j].z) >= 3.0f - 1e-3f;
    }
    CHECK(apart);
    CHECK(inside);
    CHECK(sized);

    const size_t full = map.Count();                             // going over it again finds next to no room
    Fill(stroke, map, ground, 0.0f, 0.0f);
    CHECK(map.Count() <= full + full / 8);

    FoliageStroke grass(FoliageKind::Grass, rule, Brush(15.0f), false, 8);      // another kind has its own spacing
    Fill(grass, map, ground, 0.0f, 0.0f);
    CHECK(map.Count(FoliageKind::Grass) > 40);
}

static void TestSteepGroundGetsNone()
{
    Heightfield ground(129, 129, 1.0f);
    for (uint32_t row = 0; row < 129; ++row)
        for (uint32_t column = 64; column < 129; ++column)
            ground.At(column, row) = static_cast<float>(column - 64) * 2.0f;      // flat west, 63 degrees east
    FoliageMap map;
    FoliageStroke stroke(FoliageKind::Pine, DefaultFoliageRules()[1], Brush(20.0f), false, 3);
    Fill(stroke, map, ground, 0.0f, 0.0f);
    CHECK(!map.Empty());
    for (const FoliageInstance& i : All(map)) CHECK(i.x <= 1.0f);
}

static void TestEraseTakesOnlyTheChosenKind()
{
    const Heightfield ground(129, 129, 1.0f);
    FoliageMap map;
    FoliageRule rule;
    FoliageStroke rocks(FoliageKind::Rock, rule, Brush(20.0f), false, 1), bushes(FoliageKind::Bush, rule, Brush(20.0f), false, 2);
    Fill(rocks, map, ground, 0.0f, 0.0f);
    Fill(bushes, map, ground, 0.0f, 0.0f);
    const size_t bushCount = map.Count(FoliageKind::Bush), rockCount = map.Count(FoliageKind::Rock);

    FoliageStroke erase(FoliageKind::Rock, rule, Brush(8.0f), true, 0);
    CHECK(erase.Move(map, ground, 0.0f, 0.0f, 0.016f));
    CHECK(map.Count(FoliageKind::Bush) == bushCount);
    CHECK(map.Count(FoliageKind::Rock) < rockCount);
    for (const FoliageInstance& i : All(map))
        if (i.kind == FoliageKind::Rock) CHECK(std::hypot(i.x, i.z) > 8.0f);
    CHECK(map.Count() == All(map).size());
    CHECK(!erase.Move(map, ground, 0.0f, 0.0f, 0.016f));        // nothing left there
}

static void TestACopySharesWhatNeitherChanged()
{
    FoliageMap map;
    map.Add({ 1.0f, 1.0f, 0.0f, 1.0f, FoliageKind::Rock });
    map.Add({ 100.0f, 1.0f, 0.0f, 1.0f, FoliageKind::Rock });
    FoliageMap copy = map;
    CHECK(copy.SameAs(map));
    copy.Add({ 2.0f, 2.0f, 0.0f, 1.0f, FoliageKind::Bush });
    CHECK(map.Count() == 2 && copy.Count() == 3 && !copy.SameAs(map));
    CHECK(map.GetTiles().at(FoliageMap::KeyOf(100.0f, 1.0f)) == copy.GetTiles().at(FoliageMap::KeyOf(100.0f, 1.0f)));
    CHECK(map.GetTiles().at(FoliageMap::KeyOf(1.0f, 1.0f)) != copy.GetTiles().at(FoliageMap::KeyOf(1.0f, 1.0f)));
}

static void TestTheTerrainFileKeepsIt()
{
    Heightfield ground(65, 65, 1.0f);
    ground.At(3, 4) = 2.5f;
    Splatmap splat(65, 65, 1.0f);
    FoliageMap map;
    map.Add({ -5.0f, 7.0f, 1.25f, 0.75f, FoliageKind::Pine });
    map.Add({ 20.0f, -9.0f, 0.5f, 1.5f, FoliageKind::Grass });

    for (const Splatmap* paint : { static_cast<const Splatmap*>(nullptr), static_cast<const Splatmap*>(&splat) })
    {
        const auto bytes = TerrainFile::Write(ground, 7, paint, &map);
        const auto loaded = TerrainFile::Read(bytes);
        CHECK(loaded.ok() && loaded.revision == 7 && loaded.foliage && loaded.foliage->SameAs(map));
        CHECK((loaded.splat != nullptr) == (paint != nullptr));
        CHECK(loaded.ground && Near(loaded.ground->At(3, 4), 2.5f));
        std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 1);
        CHECK(!TerrainFile::Read(cut).ok());
    }
    const FoliageMap none;                                       // nothing scattered: the old format, which old programs read
    CHECK(TerrainFile::Write(ground, 1, nullptr, &none) == TerrainFile::Write(ground, 1));
    CHECK(TerrainFile::Write(ground, 1)[4] == 1);
}

static void TestAStrokeIsOneVersionOfTheTerrain()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainDataStore& store = TerrainDataStore::Instance();

    TerrainEditing::ScatterStroke stroke(scene, ground, FoliageKind::Rock, Brush(12.0f), false, nullptr);
    CHECK(stroke.valid() && t.foliage && t.foliageModels);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    const size_t placed = t.foliage->Count();
    CHECK(placed > 5 && t.settings.revision == 2);
    CHECK(store.GetFoliage(t.settings.dataId, 2) && store.GetFoliage(t.settings.dataId, 2)->Count() == placed);
    CHECK(!store.GetFoliage(t.settings.dataId, 1));              // what undo goes back to: none

    // what undo, redo and loading do: build the terrain again from a version
    const TerrainBuild redo = TerrainBuilder::Build(t.settings, nullptr, nullptr);
    CHECK(redo.ok() && redo.foliage && redo.foliageModels && redo.foliage->SameAs(*t.foliage));
    TerrainSettings earlier = t.settings;
    earlier.revision = 1;
    const TerrainBuild undo = TerrainBuilder::Build(earlier, nullptr, nullptr);
    CHECK(undo.ok() && !undo.foliage);

    // sculpting and painting keep what is scattered
    TerrainEditing::Stroke raise(scene, ground, TerrainTool::Raise, Brush(12.0f, 0.5f), 0, 0, nullptr);
    raise.Move(0.0f, 0.0f, 0.25f);
    CHECK(raise.Finish());
    CHECK(store.GetFoliage(t.settings.dataId, t.settings.revision) && store.GetFoliage(t.settings.dataId, t.settings.revision)->Count() == placed);
    TerrainEditing::PaintStroke paint(scene, ground, 2, Brush(12.0f), nullptr);
    paint.Move(0.0f, 0.0f, 0.25f);
    CHECK(paint.Finish());
    CHECK(store.GetFoliage(t.settings.dataId, t.settings.revision) && store.GetFoliage(t.settings.dataId, t.settings.revision)->Count() == placed);
    store.Forget(t.settings.dataId);
}

static void TestWhatStandsOnTheGroundFollowsIt()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::ScatterStroke stroke(scene, ground, FoliageKind::Pine, Brush(10.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());

    FoliageCache cache;
    cache.Update(*t.foliage, *t.heightfield);
    const auto heights = [&](const FoliageCache& c)
    {
        std::vector<float> out;
        for (const auto& [key, cell] : c.cells)
            for (const auto& m : cell.matrices[1]) out.push_back(m._42);
        return out;
    };
    for (const float y : heights(cache)) CHECK(Near(y, 0.0f));
    CHECK(heights(cache).size() == t.foliage->Count());

    TerrainEditing::Stroke raise(scene, ground, TerrainTool::Raise, Brush(30.0f), 0, 0, nullptr);
    raise.Move(0.0f, 0.0f, 0.25f);
    raise.Finish();
    cache.Invalidate(-30.0f, -30.0f, 30.0f, 30.0f);
    cache.Update(*t.foliage, *t.heightfield);
    for (const float y : heights(cache)) CHECK(y > 1.0f);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestTheRendererGetsInstancedDraws()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::ScatterStroke stroke(scene, ground, FoliageKind::Pine, Brush(12.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    const uint32_t count = static_cast<uint32_t>(t.foliage->Count());
    const auto& pine = t.foliageModels->kinds[1];
    CHECK(pine.size() == 2 && t.foliageModels->radius[1] > 4.0f);

    ExtractionCamera above;
    XMStoreFloat4x4(&above.view, XMMatrixLookAtLH(XMVectorSet(0, 120, 0, 1), XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0)));
    XMStoreFloat4x4(&above.projection, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 1000.0f));
    above.position = { 0, 120, 0 };

    TransformSystem::Update(scene);
    SceneExtraction extraction;
    BatchQueue batches;
    RenderStatistics stats;
    const auto foliageDraws = [&]
    {
        std::vector<DrawItem> draws;
        FoliageSystem::Update(scene);                                   // (what WorldSystems does each frame)
        extraction.Extract(scene, above, batches, stats);
        for (const DrawItem& d : batches.opaque)
            for (const auto& part : pine)
                if (d.mesh == part.mesh) draws.push_back(d);
        return draws;
    };
    const auto draws = foliageDraws();
    CHECK(draws.size() == 2);                                    // the trunk and the needles ...
    if (draws.size() == 2)
    {
        CHECK(draws[0].instanceCount == count && draws[1].instanceCount == count);
        CHECK(draws[0].firstInstance == draws[1].firstInstance);      // ... of the very same trees
        CHECK(draws[0].firstInstance + count <= batches.instances.size());
    }

    std::vector<ShadowCaster> casters; std::vector<DirectX::BoundingSphere> bounds;
    FoliageSystem::Update(scene);
    extraction.ExtractShadowCasters(scene, casters, bounds, &above);
    size_t trees = 0;
    for (const ShadowCaster& c : casters)
        if (c.mesh == pine[0].mesh.get() || c.mesh == pine[1].mesh.get()) ++trees;
    CHECK(trees == 2u * count);

    t.foliageRules[1].viewDistance = 50.0f;                      // the camera is 120 m up
    CHECK(foliageDraws().empty());
    FoliageSystem::Update(scene);
    extraction.ExtractShadowCasters(scene, casters, bounds, &above);
    CHECK(casters.size() == t.chunks.size());
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestPlantsStayOutOfTheWaterAndAKindCanBeCleared()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);                  // flat at 0
    // water half a metre above the ground over the western half (x < 0)
    Entity water = scene.CreateEntity("Water");
    auto& look = water.Add<MeshRendererComponent>();
    look.mesh = Mesh::CreatePlane(nullptr, 64.0f, 128.0f);
    look.materials = { MaterialFactory::CreateWaterMaterial("water") };
    water.Get<TransformComponent>().position = { -32.0f, 0.5f, 0.0f };

    const auto scatter = [&](FoliageKind kind)
    {
        TerrainEditing::ScatterStroke stroke(scene, ground, kind, Brush(20.0f), false, nullptr);
        for (int i = 0; i < 100; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
        stroke.Finish();
        size_t wet = 0, dry = 0;
        for (const FoliageInstance& i : All(*ground.Get<TerrainComponent>().foliage))
            if (i.kind == kind) ++(i.x < 0.0f ? wet : dry);
        return std::pair<size_t, size_t>(wet, dry);
    };
    const auto pines = scatter(FoliageKind::Pine), rocks = scatter(FoliageKind::Rock);
    CHECK(pines.first == 0 && pines.second > 0);             // nothing that grows under water
    CHECK(rocks.first > 0 && rocks.second > 0);              // rocks lie on a lake bed

    TerrainComponent& t = ground.Get<TerrainComponent>();
    const uint32_t revision = t.settings.revision;
    CHECK(TerrainEditing::ClearFoliage(ground, FoliageKind::Rock));
    CHECK(t.foliage->Count(FoliageKind::Rock) == 0 && t.foliage->Count(FoliageKind::Pine) == pines.second);
    CHECK(t.settings.revision != revision);
    CHECK(TerrainDataStore::Instance().GetFoliage(t.settings.dataId, revision)->Count(FoliageKind::Rock) == rocks.first + rocks.second);   // undo has them
    CHECK(!TerrainEditing::ClearFoliage(ground, FoliageKind::Rock));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// A model of two cubes of 'size', standing well away from the file's origin
static std::shared_ptr<ModelAsset> TwoCubes(float size)
{
    auto asset = std::make_shared<ModelAsset>();
    ModelNode root;
    asset->AddNode(root);
    for (int i = 0; i < 2; ++i)
    {
        ModelNode node;
        node.parent = 0;
        node.position = { 10.0f * size, 5.0f * size + i * size, 0.0f };      // one cube on top of the other
        const uint32_t at = asset->AddNode(node);
        auto mesh = Mesh::CreateCube(nullptr, size);
        mesh->SetMaterial(MaterialFactory::CreateLitMaterial("leaf"));
        asset->AttachMesh(at, asset->AddMesh("cube", mesh));
    }
    return asset;
}

static void TestYourOwnModelIsScattered()
{
    const auto asset = TwoCubes(1.0f);
    const auto model = FoliageModelFrom(*asset, FoliageKind::Rock);
    CHECK(model && model->parts.size() == 2);
    if (!model || model->parts.size() != 2) return;
    CHECK(Near(model->height, 2.0f) && model->fitted == 1.0f);
    // stood on its foot, in its own middle: the lower cube's centre half a metre up
    CHECK(Near(model->parts[0].local._41, 0.0f) && Near(model->parts[0].local._42, 0.5f) && Near(model->parts[1].local._42, 1.5f));
    CHECK(model->radius > 2.0f && model->radius < 2.3f);
    const auto huge = FoliageModelFrom(*TwoCubes(100.0f), FoliageKind::Rock);      // a model in centimetres
    CHECK(huge && huge->fitted < 0.01f && Near(huge->height, 0.75f));
    CHECK(!FoliageModelFrom(ModelAsset(), FoliageKind::Rock));

    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::ScatterStroke stroke(scene, ground, FoliageKind::Rock, Brush(12.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    const uint32_t count = static_cast<uint32_t>(t.foliage->Count());

    ModelAsset nothing;
    CHECK(!TerrainEditing::SetFoliageModel(ground, FoliageKind::Rock, "empty.gltf", &nothing));
    CHECK(t.foliageRules[0].model.empty() && !t.ownModels[0]);
    CHECK(TerrainEditing::SetFoliageModel(ground, FoliageKind::Rock, "cubes.gltf", asset.get()));

    ExtractionCamera above;
    XMStoreFloat4x4(&above.view, XMMatrixLookAtLH(XMVectorSet(0, 60, 0, 1), XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0)));
    XMStoreFloat4x4(&above.projection, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 1000.0f));
    above.position = { 0, 60, 0 };
    TransformSystem::Update(scene);
    SceneExtraction extraction;
    BatchQueue batches;
    RenderStatistics stats;
    FoliageSystem::Update(scene);
    extraction.Extract(scene, above, batches, stats);
    size_t draws = 0;
    for (const DrawItem& d : batches.opaque)
        for (const auto& part : t.ownModels[0]->parts)
            if (d.mesh == part.mesh)
            {
                ++draws;
                CHECK(d.instanceCount == count && d.firstInstance + count <= batches.instances.size());
                for (uint32_t i = 0; i < d.instanceCount; ++i)            // every one above the ground, at its part's height
                    CHECK(batches.instances[d.firstInstance + i].world._42 > 0.2f);
            }
    CHECK(draws == 2);
    std::vector<ShadowCaster> casters; std::vector<DirectX::BoundingSphere> bounds;
    FoliageSystem::Update(scene);
    extraction.ExtractShadowCasters(scene, casters, bounds, &above);
    CHECK(casters.size() == t.chunks.size() + 2u * count);

    CHECK(TerrainEditing::SetFoliageModel(ground, FoliageKind::Rock, "", nullptr));      // and back
    CHECK(!t.ownModels[0] && t.foliageRules[0].model.empty());
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// The scene keeps the model's path, and loading finds it again (in the library here: importing a file needs a GPU).
static void TestYourOwnModelIsSavedWithTheScene()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();
    const std::string file = root + "/models/two_cubes.gltf";
    models.Add(file, TwoCubes(1.0f), 0.0);

    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    EngineAssetBridge bridge(nullptr, models, importer, log, root);
    const std::shared_ptr<ModelAsset> asset = bridge.ResolveModel(file);
    CHECK(asset != nullptr);
    if (!asset) return;
    CHECK(TerrainEditing::SetFoliageModel(ground, FoliageKind::Bush, file, asset.get()));
    ground.Get<TerrainComponent>().foliageRules[2].spacing = 3.0f;

    SceneSnapshot saved;
    CHECK(saved.Take(scene, bridge).ok);
    CHECK(saved.Text().find("two_cubes.gltf") != std::string::npos);
    const auto restored = saved.Restore(scene, bridge);
    CHECK(restored.ok && restored.warnings.empty());
    for (auto [id, t] : scene.Registry().view<TerrainComponent>().each())
    {
        CHECK(t.foliageRules[2].model == file && t.foliageRules[2].spacing == 3.0f);
        CHECK(t.ownModels[2] && !t.ownModels[2]->parts.empty());
    }
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "foliage: the brush fills to the spacing and no further", TestTheBrushFillsToTheSpacingAndNoFurther },
        { "foliage: steep ground gets none",                        TestSteepGroundGetsNone },
        { "foliage: erase takes only the chosen kind",              TestEraseTakesOnlyTheChosenKind },
        { "foliage: a copy shares what neither changed",            TestACopySharesWhatNeitherChanged },
        { "foliage: the terrain file keeps it",                     TestTheTerrainFileKeepsIt },
        { "foliage: a stroke is one version of the terrain",        TestAStrokeIsOneVersionOfTheTerrain },
        { "foliage: what stands on the ground follows it",          TestWhatStandsOnTheGroundFollowsIt },
        { "foliage: the renderer gets instanced draws",             TestTheRendererGetsInstancedDraws },
        { "foliage: water and clearing a kind",                     TestPlantsStayOutOfTheWaterAndAKindCanBeCleared },
        { "foliage: your own model is scattered",                   TestYourOwnModelIsScattered },
        { "foliage: your own model is saved with the scene",        TestYourOwnModelIsSavedWithTheScene },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll foliage tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
