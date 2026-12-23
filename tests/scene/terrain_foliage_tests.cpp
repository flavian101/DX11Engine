// Foliage: rocks and plants of a terrain's foliage types (its FoliageComponent), scattered with a brush or filled over the ground by
// their rules. The brush fills to the spacing and no further, keeps off steep ground, a stroke is one version of the terrain's data,
// what stands on the ground follows it when it is sculpted, the .terrain file keeps it, and the renderer is handed one instanced draw
// per model part. One stroke may scatter several types; texture layers taken away or moved take their paint and foliage rules with
// them. No GPU, no window.
#include "assets/EngineAssetBridge.h"
#include "assets/model/ModelAsset.h"
#include "renderer/Systems/SceneExtraction.h"
#include "scene/ComponentRegistry.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/Splatmap.h"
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

// the built-in types, in the order UseFoliage gives them (and older files had them)
constexpr uint16_t kRock = 0, kPine = 1, kBush = 2, kGrass = 3;

static TerrainBrush Brush(float radius, float hardness = 1.0f)
{
    TerrainBrush b; b.radius = radius; b.strength = 1.0f; b.hardness = hardness;
    return b;
}

static Entity MakeFlatTerrain(Scene& scene)
{
    TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);      // 128 m across, centred on the origin
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    TerrainEditing::UseFoliage(ground);                                    // rock, pine, bush, grass
    return ground;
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
    FoliageStroke stroke(kRock, rule, Brush(15.0f), false, 7);
    CHECK(stroke.Move(map, ground, 0.0f, 0.0f, 0.0f));          // a click with no time passed still places one
    CHECK(map.Count() == 1);
    Fill(stroke, map, ground, 0.0f, 0.0f);

    const auto placed = All(map);
    CHECK(placed.size() > 40 && placed.size() == map.Count() && map.Count(kRock) == map.Count());
    bool apart = true, inside = true, sized = true;
    for (size_t i = 0; i < placed.size(); ++i)
    {
        inside = inside && std::hypot(placed[i].x, placed[i].z) <= 15.001f;
        sized = sized && placed[i].scale >= 0.5f && placed[i].scale <= 2.0f && placed[i].type == kRock;
        for (size_t j = i + 1; j < placed.size(); ++j)
            apart = apart && std::hypot(placed[i].x - placed[j].x, placed[i].z - placed[j].z) >= 3.0f - 1e-3f;
    }
    CHECK(apart);
    CHECK(inside);
    CHECK(sized);

    const size_t full = map.Count();                             // going over it again finds next to no room
    Fill(stroke, map, ground, 0.0f, 0.0f);
    CHECK(map.Count() <= full + full / 8);

    FoliageStroke grass(kGrass, rule, Brush(15.0f), false, 8);      // another type has its own spacing
    Fill(grass, map, ground, 0.0f, 0.0f);
    CHECK(map.Count(kGrass) > 40);
}

static void TestSteepGroundGetsNone()
{
    Heightfield ground(129, 129, 1.0f);
    for (uint32_t row = 0; row < 129; ++row)
        for (uint32_t column = 64; column < 129; ++column)
            ground.At(column, row) = static_cast<float>(column - 64) * 2.0f;      // flat west, 63 degrees east
    FoliageMap map;
    FoliageStroke stroke(kPine, FoliageTypes::Builtins()[1].rule, Brush(20.0f), false, 3);
    Fill(stroke, map, ground, 0.0f, 0.0f);
    CHECK(!map.Empty());
    for (const FoliageInstance& i : All(map)) CHECK(i.x <= 1.0f);
}

static void TestEraseTakesOnlyTheChosenType()
{
    const Heightfield ground(129, 129, 1.0f);
    FoliageMap map;
    FoliageRule rule;
    FoliageStroke rocks(kRock, rule, Brush(20.0f), false, 1), bushes(kBush, rule, Brush(20.0f), false, 2);
    Fill(rocks, map, ground, 0.0f, 0.0f);
    Fill(bushes, map, ground, 0.0f, 0.0f);
    const size_t bushCount = map.Count(kBush), rockCount = map.Count(kRock);

    FoliageStroke erase(kRock, rule, Brush(8.0f), true, 0);
    CHECK(erase.Move(map, ground, 0.0f, 0.0f, 0.016f));
    CHECK(map.Count(kBush) == bushCount);
    CHECK(map.Count(kRock) < rockCount);
    for (const FoliageInstance& i : All(map))
        if (i.type == kRock) CHECK(std::hypot(i.x, i.z) > 8.0f);
    CHECK(map.Count() == All(map).size());
    CHECK(!erase.Move(map, ground, 0.0f, 0.0f, 0.016f));        // nothing left there
}

static void TestACopySharesWhatNeitherChanged()
{
    FoliageMap map;
    map.Add({ 1.0f, 1.0f, 0.0f, 1.0f, kRock });
    map.Add({ 100.0f, 1.0f, 0.0f, 1.0f, kRock });
    FoliageMap copy = map;
    CHECK(copy.SameAs(map));
    copy.Add({ 2.0f, 2.0f, 0.0f, 1.0f, kBush });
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
    map.Add({ -5.0f, 7.0f, 1.25f, 0.75f, kPine });
    map.Add({ 20.0f, -9.0f, 0.5f, 1.5f, kGrass });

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

    TerrainEditing::ScatterStroke stroke(scene, ground, kRock, Brush(12.0f), false, nullptr);
    CHECK(stroke.valid() && t.foliage);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    const size_t placed = t.foliage->Count();
    CHECK(placed > 5 && t.settings.revision == 2);
    CHECK(store.GetFoliage(t.settings.dataId, 2) && store.GetFoliage(t.settings.dataId, 2)->Count() == placed);
    CHECK(!store.GetFoliage(t.settings.dataId, 1));              // what undo goes back to: none

    // what undo, redo and loading do: build the terrain again from a version
    const TerrainBuild redo = TerrainBuilder::Build(t.settings, nullptr, nullptr);
    CHECK(redo.ok() && redo.foliage && redo.foliage->SameAs(*t.foliage));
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
    TerrainEditing::ScatterStroke stroke(scene, ground, kPine, Brush(10.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());

    FoliageCache cache;
    const std::vector<FoliageType>& types = ground.Get<FoliageComponent>().types;
    cache.Update(*t.foliage, *t.heightfield, types);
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
    cache.Update(*t.foliage, *t.heightfield, types);
    for (const float y : heights(cache)) CHECK(y > 1.0f);

    // what the world systems do each frame: the sculpt stroke said where the ground moved, and the cache is placed there again
    TerrainEditing::Stroke lower(scene, ground, TerrainTool::Lower, Brush(30.0f), 0, 0, nullptr);
    FoliageSystem::Update(scene);
    const FoliageCache* placed = ground.Get<FoliageComponent>().runtime.cache.get();
    CHECK(placed && heights(*placed).size() == t.foliage->Count());
    const float before = placed && !heights(*placed).empty() ? heights(*placed)[0] : 0.0f;
    for (int i = 0; i < 4; ++i) lower.Move(0.0f, 0.0f, 0.25f);
    lower.Finish();
    CHECK(t.reshaped.size() > 0);
    FoliageSystem::Update(scene);
    CHECK(t.reshaped.empty());
    if (placed && !heights(*placed).empty()) CHECK(heights(*placed)[0] < before - 0.1f);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestTheRendererGetsInstancedDraws()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::ScatterStroke stroke(scene, ground, kPine, Brush(12.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    const uint32_t count = static_cast<uint32_t>(t.foliage->Count());
    FoliageSystem::Update(scene);                                // gives the component its built-in shapes
    const FoliageModels* shapes = ground.Get<FoliageComponent>().runtime.shapes.get();
    CHECK(shapes && shapes->Shape("pine"));
    if (!shapes) return;
    const auto& pine = shapes->Shape("pine")->parts;
    CHECK(pine.size() == 2 && shapes->Shape("pine")->radius > 4.0f);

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
    size_t trees = 0, groups = 0;                                 // a caster is a tile's worth of one part (ShadowCaster::instances)
    for (const ShadowCaster& c : casters)
        if (c.mesh == pine[0].mesh.get() || c.mesh == pine[1].mesh.get()) { trees += c.InstanceCount(); ++groups; CHECK(c.instances != nullptr); }
    CHECK(trees == 2u * count);
    CHECK(groups < trees);

    ground.Get<FoliageComponent>().types[kPine].rule.viewDistance = 50.0f;     // the camera is 120 m up
    CHECK(foliageDraws().empty());
    FoliageSystem::Update(scene);
    extraction.ExtractShadowCasters(scene, casters, bounds, &above);
    CHECK(casters.empty());                                       // (no device: the ground is not on the GPU and casts nothing here)
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestPlantsStayOutOfTheWaterAndATypeCanBeCleared()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);                  // flat at 0
    // water half a metre above the ground over the western half (x < 0)
    Entity water = scene.CreateEntity("Water");
    auto& look = water.Add<MeshRendererComponent>();
    look.mesh = Mesh::CreatePlane(nullptr, 64.0f, 128.0f);
    look.materials = { MaterialFactory::CreateWaterMaterial("water") };
    water.Get<TransformComponent>().position = { -32.0f, 0.5f, 0.0f };

    const auto scatter = [&](uint16_t type)
    {
        TerrainEditing::ScatterStroke stroke(scene, ground, type, Brush(20.0f), false, nullptr);
        for (int i = 0; i < 100; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
        stroke.Finish();
        size_t wet = 0, dry = 0;
        for (const FoliageInstance& i : All(*ground.Get<TerrainComponent>().foliage))
            if (i.type == type) ++(i.x < 0.0f ? wet : dry);
        return std::pair<size_t, size_t>(wet, dry);
    };
    const auto pines = scatter(kPine), rocks = scatter(kRock);
    CHECK(pines.first == 0 && pines.second > 0);             // nothing that grows under water
    CHECK(rocks.first > 0 && rocks.second > 0);              // rocks lie on a lake bed

    TerrainComponent& t = ground.Get<TerrainComponent>();
    const uint32_t revision = t.settings.revision;
    CHECK(TerrainEditing::ClearFoliage(ground, kRock));
    CHECK(t.foliage->Count(kRock) == 0 && t.foliage->Count(kPine) == pines.second);
    CHECK(t.settings.revision != revision);
    CHECK(TerrainDataStore::Instance().GetFoliage(t.settings.dataId, revision)->Count(kRock) == rocks.first + rocks.second);   // undo has them
    CHECK(!TerrainEditing::ClearFoliage(ground, kRock));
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
    const auto model = FoliageModelFrom(*asset, "rock");
    CHECK(model && model->parts.size() == 2);
    if (!model || model->parts.size() != 2) return;
    CHECK(Near(model->height, 2.0f) && model->fitted == 1.0f);
    // stood on its foot, in its own middle: the lower cube's centre half a metre up
    CHECK(Near(model->parts[0].local._41, 0.0f) && Near(model->parts[0].local._42, 0.5f) && Near(model->parts[1].local._42, 1.5f));
    CHECK(model->radius > 2.0f && model->radius < 2.3f);
    const auto huge = FoliageModelFrom(*TwoCubes(100.0f), "rock");      // a model in centimetres
    CHECK(huge && huge->fitted < 0.01f && Near(huge->height, 0.75f));
    CHECK(!FoliageModelFrom(ModelAsset(), "rock"));

    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::ScatterStroke stroke(scene, ground, kRock, Brush(12.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    const uint32_t count = static_cast<uint32_t>(t.foliage->Count());

    ModelAsset nothing;
    CHECK(!TerrainEditing::SetFoliageModel(ground, kRock, "empty.gltf", &nothing));
    const FoliageComponent& f = ground.Get<FoliageComponent>();
    CHECK(f.types[kRock].model.empty() && (f.runtime.models.size() <= kRock || !f.runtime.models[kRock]));
    CHECK(TerrainEditing::SetFoliageModel(ground, kRock, "cubes.gltf", asset.get()));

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
        for (const auto& part : f.runtime.models[kRock]->parts)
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
    size_t instances = 0;
    for (const ShadowCaster& c : casters) instances += c.InstanceCount();
    CHECK(instances == 2u * count);                               // the plants alone (no device: no ground on the GPU)

    CHECK(TerrainEditing::SetFoliageModel(ground, kRock, "", nullptr));      // and back
    CHECK(!f.runtime.models[kRock] && f.types[kRock].model.empty());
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
    CHECK(TerrainEditing::SetFoliageModel(ground, kBush, file, asset.get()));
    ground.Get<FoliageComponent>().types[kBush].rule.spacing = 3.0f;

    SceneSnapshot saved;
    CHECK(saved.Take(scene, bridge).ok);
    CHECK(saved.Text().find("two_cubes.gltf") != std::string::npos);
    const auto restored = saved.Restore(scene, bridge);
    CHECK(restored.ok && restored.warnings.empty());
    for (auto [id, f] : scene.Registry().view<FoliageComponent>().each())
    {
        CHECK(f.types.size() == 4 && f.types[kBush].model == file && f.types[kBush].rule.spacing == 3.0f);
        CHECK(f.runtime.models.size() == 4 && f.runtime.models[kBush] && !f.runtime.models[kBush]->parts.empty());
    }
}

// A type draws its model with materials of its own: an override per material of the model, copy on write, drawn, saved, copied.
static void TestATypeHasMaterialsOfItsOwn()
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
    CHECK(asset && TerrainEditing::SetFoliageModel(ground, kRock, file, asset.get()));
    FoliageComponent& f = ground.Get<FoliageComponent>();
    const FoliageModel* model = f.ModelOf(kRock);
    CHECK(model && model->materials.size() == 2 && model->parts.size() == 2);        // each cube has its own "leaf"
    if (!model || model->materials.size() != 2) return;
    CHECK(model->parts[0].slot == 0 && model->parts[1].slot == 1);

    // the second material, recoloured for this type only: the model's stays as it was
    const float before = model->materials[1]->GetProperties().diffuseColor.x;
    f.types[kRock].materials = { nullptr, MaterialFactory::CreateOverride(model->materials[1]) };
    f.types[kRock].materials[1]->SetDiffuseColor({ 0.9f, 0.1f, 0.1f, 1.0f });
    CHECK(f.MaterialOf(kRock, model->parts[0]) == model->materials[0]);
    CHECK(f.MaterialOf(kRock, model->parts[1]) == f.types[kRock].materials[1]);
    CHECK(model->materials[1]->GetProperties().diffuseColor.x == before);

    // drawn with it
    TerrainEditing::ScatterStroke stroke(scene, ground, kRock, Brush(12.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    ExtractionCamera above;
    XMStoreFloat4x4(&above.view, XMMatrixLookAtLH(XMVectorSet(0, 60, 0, 1), XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0)));
    XMStoreFloat4x4(&above.projection, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 1000.0f));
    above.position = { 0, 60, 0 };
    TransformSystem::Update(scene);
    FoliageSystem::Update(scene);
    SceneExtraction extraction;
    BatchQueue batches;
    RenderStatistics stats;
    extraction.Extract(scene, above, batches, stats);
    bool ownDrawn = false, modelsDrawn = false;
    for (const DrawItem& d : batches.opaque)
    {
        ownDrawn |= d.material == f.types[kRock].materials[1];
        modelsDrawn |= d.material == model->materials[0];
        CHECK(d.material != model->materials[1]);                     // the model's own second material is not drawn any more
    }
    CHECK(ownDrawn && modelsDrawn);

    // a copy (what Duplicate does) gets an override of its own: recolouring one does not recolour the other
    Entity copy = scene.CreateEntity("copy");
    ComponentRegistry::Get().CopyComponents(scene, ground.Id(), scene, copy.Id());
    {
        const auto& mine = f.types[kRock].materials;
        const auto& theirs = copy.Get<FoliageComponent>().types[kRock].materials;
        CHECK(theirs.size() == 2 && !theirs[0] && theirs[1] && theirs[1] != mine[1] && theirs[1]->GetParent() == mine[1]->GetParent());
    }
    scene.DestroyEntity(copy);

    // saved with the scene and back
    SceneSnapshot saved;
    CHECK(saved.Take(scene, bridge).ok);
    CHECK(saved.Text().find("\"materials\"") != std::string::npos);
    CHECK(saved.Restore(scene, bridge).ok);
    Entity back = scene.FindByName("ground");
    CHECK(back.IsValid());
    if (!back.IsValid()) return;
    const FoliageComponent& again = back.Get<FoliageComponent>();
    CHECK(again.types[kRock].materials.size() == 2 && !again.types[kRock].materials[0] && again.types[kRock].materials[1]);
    if (again.types[kRock].materials.size() == 2 && again.types[kRock].materials[1])
        CHECK(Near(again.types[kRock].materials[1]->GetProperties().diffuseColor.x, 0.9f));
    CHECK(again.types[kBush].materials.empty());                       // a type nobody recoloured saves nothing

    // another model: the old one's materials go
    CHECK(TerrainEditing::SetFoliageModel(back, kRock, "", nullptr) && back.Get<FoliageComponent>().types[kRock].materials.empty());
    TerrainDataStore::Instance().Forget(back.Get<TerrainComponent>().settings.dataId);
}

// A terrain has no foliage until it is given some: no brush stroke then. UseFoliage gives the four built-in types, and the list is open.
static void TestTypesAreOpen()
{
    Scene scene;
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "bare", s, MaterialFactory::CreateLitMaterial("grass"));
    CHECK(!ground.Has<FoliageComponent>());
    TerrainEditing::ScatterStroke none(scene, ground, 0, Brush(10.0f), false, nullptr);
    CHECK(!none.valid());

    CHECK(TerrainEditing::UseFoliage(ground) && !TerrainEditing::UseFoliage(ground));
    const FoliageComponent& f = ground.Get<FoliageComponent>();
    CHECK(f.types.size() == 4 && f.types[kRock].shape == "rock" && f.types[kGrass].name == "Grass");
    CHECK(f.types[kRock].rule.underWater && !f.types[kPine].rule.underWater);
    TerrainEditing::ScatterStroke past(scene, ground, 4, Brush(10.0f), false, nullptr);      // no fifth type yet
    CHECK(!past.valid());

    FoliageType fern = FoliageTypes::Builtin("grass");
    fern.name = "Fern";
    fern.rule.spacing = 1.5f;
    CHECK(TerrainEditing::AddFoliageType(ground, fern) == 4);
    CHECK(f.types.size() == 5 && f.types[4].name == "Fern" && f.runtime.models.size() == 5);
    CHECK(TerrainEditing::AddFoliageType(ground, fern) == 5 && f.types[5].name == "Fern 2");     // two of one name are told apart

    // scatter pines and ferns; removing the pine type takes its trees away and the ferns move down one place with their type
    const auto scatter = [&](uint16_t type)
    {
        TerrainEditing::ScatterStroke stroke(scene, ground, type, Brush(15.0f), false, nullptr);
        for (int i = 0; i < 40; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
        stroke.Finish();
    };
    scatter(kPine);
    scatter(4);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    const size_t ferns = t.foliage->Count(4);
    CHECK(t.foliage->Count(kPine) > 0 && ferns > 0);
    const uint32_t revision = t.settings.revision;
    CHECK(TerrainEditing::RemoveFoliageType(ground, kPine));
    CHECK(f.types.size() == 5 && f.types[3].name == "Fern" && f.runtime.models.size() == 5);
    CHECK(t.foliage->Count(3) == ferns && t.foliage->Count(4) == 0 && t.foliage->Count() == ferns);
    CHECK(t.settings.revision != revision);                                      // one undo step
    CHECK(TerrainDataStore::Instance().GetFoliage(t.settings.dataId, revision)->Count(kPine) > 0);
    CHECK(!TerrainEditing::RemoveFoliageType(ground, 9));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// Where a type may stand: its slope, its heights, the paint layer it asks for, never in a hole or off the ground.
static void TestARuleSaysWhereItStands()
{
    Heightfield ground(65, 65, 1.0f);                         // 64 m: west half at 0, east half at 10, a ramp between
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 0; column < 65; ++column)
            ground.At(column, row) = column < 30 ? 0.0f : column > 34 ? 10.0f : (column - 30) * 2.0f;
    FoliageRule rule;
    rule.maxSlope = 30.0f;
    CHECK(FoliageFits(rule, ground, nullptr, -20.0f, 0.0f) && FoliageFits(rule, ground, nullptr, 20.0f, 0.0f));
    CHECK(!FoliageFits(rule, ground, nullptr, 0.0f, 0.0f));              // on the ramp: 63 degrees
    CHECK(!FoliageFits(rule, ground, nullptr, 40.0f, 0.0f));             // off the ground
    rule.useMinHeight = true; rule.minHeight = 5.0f;
    CHECK(!FoliageFits(rule, ground, nullptr, -20.0f, 0.0f) && FoliageFits(rule, ground, nullptr, 20.0f, 0.0f));
    rule.useMinHeight = false; rule.useMaxHeight = true; rule.maxHeight = 5.0f;
    CHECK(FoliageFits(rule, ground, nullptr, -20.0f, 0.0f) && !FoliageFits(rule, ground, nullptr, 20.0f, 0.0f));
    rule.useMaxHeight = false;

    Splatmap paint(65, 65, 1.0f);                                 // layer 2 painted on the north half
    for (uint32_t row = 40; row < 65; ++row)
        for (uint32_t column = 0; column < 65; ++column) paint.Set(column, row, Splatmap::Single(2));
    rule.layer = 2;
    CHECK(FoliageFits(rule, ground, &paint, -20.0f, 20.0f) && !FoliageFits(rule, ground, &paint, -20.0f, -20.0f));
    CHECK(!FoliageFits(rule, ground, nullptr, -20.0f, 20.0f));           // never painted: layer 0 everywhere
    rule.layer = 0;
    CHECK(FoliageFits(rule, ground, nullptr, -20.0f, 20.0f) && !FoliageFits(rule, ground, &paint, -20.0f, 20.0f));
    rule.layer = -1;
    ground.SetHole(10, 32, true);
    CHECK(!FoliageFits(rule, ground, nullptr, -21.5f, 0.5f));
}

// Filling the whole ground (or a part of it) by the rule: what the Game's forest and the Fill button do.
static void TestFillFollowsTheRule()
{
    Heightfield hills(129, 129, 1.5f);                            // 192 m square
    hills.FillNoise(3, 12.0f, 60.0f, 4);
    FoliageRule rule;
    rule.spacing = 5.0f; rule.maxSlope = 25.0f; rule.minScale = 0.8f; rule.maxScale = 1.2f;
    FoliageFill::Options options;
    options.seed = 5; options.edgeMargin = 4.0f;
    FoliageMap map;
    const size_t added = FoliageFill::Fill(map, hills, kPine, rule, options);
    CHECK(added > 200 && added == map.Count() && map.Count(kPine) == added);
    const auto placed = All(map);
    bool ok = true;
    for (size_t i = 0; i < placed.size(); ++i)
    {
        const FoliageInstance& p = placed[i];
        ok = ok && FoliageFits(rule, hills, nullptr, p.x, p.z) && p.scale >= 0.8f && p.scale <= 1.2f;
        ok = ok && std::fabs(p.x) <= hills.Width() * 0.5f - 4.0f + 1e-3f && std::fabs(p.z) <= hills.Depth() * 0.5f - 4.0f + 1e-3f;
        for (size_t j = i + 1; ok && j < placed.size(); ++j)
            ok = std::hypot(p.x - placed[j].x, p.z - placed[j].z) >= 5.0f - 1e-3f;
    }
    CHECK(ok);
    CHECK(FoliageFill::Fill(map, hills, kPine, rule, options) < added / 10);     // full: next to no room left

    FoliageMap same, other;                                       // the same seed gives the same wood, another seed another
    FoliageFill::Fill(same, hills, kPine, rule, options);
    CHECK(All(same) == placed);
    options.seed = 6;
    FoliageFill::Fill(other, hills, kPine, rule, options);
    CHECK(All(other) != placed);

    FoliageMap half;                                              // only in an area
    const FoliageFill::Area west{ -96.0f, -96.0f, 0.0f, 96.0f };
    CHECK(FoliageFill::Fill(half, hills, kPine, rule, options, &west) > 50);
    for (const FoliageInstance& p : All(half)) CHECK(p.x <= 0.0f);

    Heightfield wall(33, 33, 1.0f);                               // cliffs get none
    for (uint32_t r = 0; r < 33; ++r)
        for (uint32_t c = 0; c < 33; ++c) wall.At(c, r) = 3.0f * c;
    FoliageMap none;
    CHECK(FoliageFill::Fill(none, wall, kPine, rule, {}) == 0);
    options.edgeMargin = 50.0f;                                   // a margin wider than the ground: none, and no hang
    CHECK(FoliageFill::Fill(none, Heightfield(11, 11, 1.0f), kPine, rule, options) == 0);
    options.edgeMargin = 1.0f;
    const size_t crowded = FoliageFill::Fill(none, Heightfield(11, 11, 1.0f), kPine, rule, options);
    CHECK(crowded >= 1 && crowded < 10);

    // on a terrain: one version of its data, and plants keep out of the water
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    const uint32_t revision = t.settings.revision;
    const size_t bushes = TerrainEditing::FillFoliage(scene, ground, kBush, 3);
    CHECK(bushes > 100 && t.foliage && t.foliage->Count(kBush) == bushes && t.settings.revision != revision);
    CHECK(TerrainEditing::FillFoliage(scene, ground, 99, 3) == 0);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// The .terrain file keeps each instance's type as a number, as it kept the four kinds before: an older file's rocks are still rocks
// (type 0 is the first built-in type). An instance with a number past what a terrain can have is broken, and left out.
static void TestTheFileKeepsTheTypes()
{
    Heightfield ground(33, 33, 1.0f);
    FoliageMap map;
    map.Add({ 1.0f, 1.0f, 0.0f, 1.0f, kRock });
    map.Add({ 3.0f, 1.0f, 0.0f, 1.0f, kGrass });
    map.Add({ 6.0f, 1.0f, 0.0f, 1.0f, 40 });
    std::vector<uint8_t> bytes = TerrainFile::Write(ground, 3, nullptr, &map);
    const auto loaded = TerrainFile::Read(bytes);
    CHECK(loaded.ok() && loaded.foliage && loaded.foliage->Count(kRock) == 1 && loaded.foliage->Count(kGrass) == 1 && loaded.foliage->Count(40) == 1);

    // the type is the last four bytes of an instance (x, z, yaw, scale, type): make the last one too big
    size_t at = std::string::npos;
    for (size_t i = 0; i + 4 <= bytes.size(); ++i)
        if (bytes[i] == 40 && bytes[i + 1] == 0 && bytes[i + 2] == 0 && bytes[i + 3] == 0) at = i;
    CHECK(at != std::string::npos);
    if (at == std::string::npos) return;
    bytes[at] = static_cast<uint8_t>(FoliageTypes::kMaxTypes);
    const auto broken = TerrainFile::Read(bytes);
    CHECK(broken.ok() && broken.foliage && broken.foliage->Count() == 2 && broken.foliage->Count(kRock) == 1);
}


// One stroke may scatter several types at once (the Foliage mode's checked types): each by its own spacing, all in one version.
static void TestOneStrokeScattersSeveralTypes()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::ScatterStroke stroke(scene, ground, std::vector<uint16_t>{ kRock, kGrass, kGrass, 99 }, Brush(12.0f), false, nullptr);
    CHECK(stroke.valid());
    for (int i = 0; i < 40; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish() && t.settings.revision == 2);
    CHECK(t.foliage->Count(kRock) > 2 && t.foliage->Count(kGrass) > t.foliage->Count(kRock));    // grass stands closer
    CHECK(t.foliage->Count(kPine) == 0 && t.foliage->Count(kBush) == 0);

    TerrainEditing::ScatterStroke erase(scene, ground, std::vector<uint16_t>{ kGrass }, Brush(200.0f), true, nullptr);
    for (int i = 0; i < 5; ++i) erase.Move(0.0f, 0.0f, 0.05f);
    CHECK(erase.Finish() && t.foliage->Count(kGrass) == 0 && t.foliage->Count(kRock) > 2);
    CHECK(!TerrainEditing::ScatterStroke(scene, ground, std::vector<uint16_t>{ 42 }, Brush(5.0f), false, nullptr).valid());
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// Texture layers taken away or put in another order: the paint and the foliage kept to a layer go with them, as one version.
static void TestLayersMoveWithTheirPaint()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(TerrainEditing::UseLayers(scene, ground, nullptr));
    TerrainLayers::Grow(t.layers, 4);
    for (uint32_t i = 0; i < 4; ++i) t.layers[i].name = std::string(1, static_cast<char>('A' + i));
    TerrainEditing::SyncLayers(scene, ground, nullptr);
    TerrainEditing::PaintStroke paint(scene, ground, 2, Brush(10.0f), nullptr);        // C in the middle
    for (int i = 0; i < 20; ++i) paint.Move(0.0f, 0.0f, 0.25f);
    CHECK(paint.Finish());
    const uint32_t mid = 64, edge = 2;
    CHECK(t.splat->Weight(mid, mid, 2) == Splatmap::kOne && t.splat->Weight(edge, edge, 0) == Splatmap::kOne);
    FoliageComponent& f = ground.Get<FoliageComponent>();
    f.types[kGrass].rule.layer = 2;
    f.types[kBush].rule.layer = 1;
    const uint32_t before = t.settings.revision;

    CHECK(TerrainEditing::MoveLayer(scene, ground, 2, 0, nullptr));                     // C A B D
    CHECK(t.layers.size() == 4 && t.layers[0].name == "C" && t.layers[1].name == "A" && t.layers[2].name == "B" && t.layers[3].name == "D");
    CHECK(t.splat->Weight(mid, mid, 0) == Splatmap::kOne && t.splat->Weight(edge, edge, 1) == Splatmap::kOne);
    CHECK(f.types[kGrass].rule.layer == 0 && f.types[kBush].rule.layer == 2);
    CHECK(t.settings.revision == before + 1 && TerrainDataStore::Instance().GetSplat(t.settings.dataId, t.settings.revision));
    CHECK(!TerrainEditing::MoveLayer(scene, ground, 1, 1, nullptr) && !TerrainEditing::MoveLayer(scene, ground, 0, 9, nullptr));

    CHECK(TerrainEditing::RemoveLayer(scene, ground, 0, nullptr));                     // A B D: the middle is A again (the first)
    CHECK(t.layers.size() == 3 && t.layers[0].name == "A" && t.splat->Weight(mid, mid, 0) == Splatmap::kOne);
    CHECK(f.types[kGrass].rule.layer == -1 && f.types[kBush].rule.layer == 1);
    CHECK(TerrainEditing::RemapLayers(scene, ground, { 1, 0, 2 }, nullptr) && t.layers[0].name == "B");
    CHECK(!TerrainEditing::RemapLayers(scene, ground, { 0, 0, 1 }, nullptr) && !TerrainEditing::RemapLayers(scene, ground, { 0, 2, -1 }, nullptr));
    CHECK(TerrainEditing::RemoveLayer(scene, ground, 0, nullptr) && TerrainEditing::RemoveLayer(scene, ground, 0, nullptr));
    CHECK(t.layers.size() == 1 && !TerrainEditing::RemoveLayer(scene, ground, 0, nullptr));       // the last one stays

    // never painted, the first layer moved: the ground keeps showing it
    Scene other;
    Entity bare = MakeFlatTerrain(other);
    TerrainComponent& b = bare.Get<TerrainComponent>();
    TerrainEditing::UseLayers(other, bare, nullptr);
    TerrainLayers::Grow(b.layers, 2);
    b.splat.reset();
    CHECK(TerrainEditing::MoveLayer(other, bare, 0, 1, nullptr) && b.splat && b.splat->Weight(10, 10, 1) == Splatmap::kOne);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
    TerrainDataStore::Instance().Forget(b.settings.dataId);
}
// Undo / leaving the game puts the scene back from text: the plants' matrices already worked out are taken back, and only the tiles
// whose ground differs are placed again (the plants stand on the ground that was put back, not on the one they were placed on).
static void TestUndoTakesBackThePlantsPlaced()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, std::filesystem::current_path().generic_string());

    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    const Uuid id = scene.GetUuid(ground);
    TerrainEditing::ScatterStroke stroke(scene, ground, kPine, Brush(10.0f), false, nullptr);
    for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 0.05f);
    CHECK(stroke.Finish());
    FoliageSystem::Update(scene);
    // (a raw pointer: holding the cache would make it look shared, and a shared cache is never taken over)
    FoliageCache* cache = ground.Get<FoliageComponent>().runtime.cache.get();
    CHECK(cache && !cache->cells.empty());
    if (!cache || cache->cells.empty()) return;
    const XMFLOAT4X4* placed = cache->cells.begin()->second.matrices[kPine].data();
    const auto heights = [&](const FoliageCache& c)
    {
        std::vector<float> out;
        for (const auto& [key, cell] : c.cells)
            for (const auto& m : cell.matrices[kPine]) out.push_back(m._42);
        return out;
    };

    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, bridge).ok);
    CHECK(snapshot.Restore(scene, bridge).ok);
    CHECK(FoliageSystem::KeptCount(scene) == 1);
    FoliageSystem::Update(scene);
    CHECK(FoliageSystem::KeptCount(scene) == 0);
    Entity back = scene.FindByUuid(id);
    const bool taken = back.Get<FoliageComponent>().runtime.cache.get() == cache;
    CHECK(taken);
    if (taken) CHECK(cache->cells.begin()->second.matrices[kPine].data() == placed);       // not worked out again (else 'cache' is gone)

    // the ground raised after the snapshot, the plants with it; put back, they stand on the flat ground again
    TerrainEditing::Stroke raise(scene, back, TerrainTool::Raise, Brush(30.0f), 0, 0, nullptr);
    for (int i = 0; i < 4; ++i) raise.Move(0.0f, 0.0f, 0.25f);
    raise.Finish();
    FoliageSystem::Update(scene);
    float highest = 0.0f;
    for (const float y : heights(*back.Get<FoliageComponent>().runtime.cache)) highest = std::max(highest, y);
    CHECK(highest > 1.0f);
    CHECK(snapshot.Restore(scene, bridge).ok);
    FoliageSystem::Update(scene);
    back = scene.FindByUuid(id);
    const FoliageCache* again = back.Get<FoliageComponent>().runtime.cache.get();
    CHECK(again && heights(*again).size() == back.Get<TerrainComponent>().foliage->Count());
    if (again) for (const float y : heights(*again)) CHECK(Near(y, 0.0f));
    TerrainDataStore::Instance().Forget(back.Get<TerrainComponent>().settings.dataId);
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "foliage: the brush fills to the spacing and no further", TestTheBrushFillsToTheSpacingAndNoFurther },
        { "foliage: steep ground gets none",                        TestSteepGroundGetsNone },
        { "foliage: erase takes only the chosen type",              TestEraseTakesOnlyTheChosenType },
        { "foliage: a copy shares what neither changed",            TestACopySharesWhatNeitherChanged },
        { "foliage: the terrain file keeps it",                     TestTheTerrainFileKeepsIt },
        { "foliage: a stroke is one version of the terrain",        TestAStrokeIsOneVersionOfTheTerrain },
        { "foliage: what stands on the ground follows it",          TestWhatStandsOnTheGroundFollowsIt },
        { "foliage: the renderer gets instanced draws",             TestTheRendererGetsInstancedDraws },
        { "foliage: water and clearing a type",                     TestPlantsStayOutOfTheWaterAndATypeCanBeCleared },
        { "foliage: your own model is scattered",                   TestYourOwnModelIsScattered },
        { "foliage: your own model is saved with the scene",        TestYourOwnModelIsSavedWithTheScene },
        { "foliage: a type has materials of its own",              TestATypeHasMaterialsOfItsOwn },
        { "foliage: the list of types is open",                     TestTypesAreOpen },
        { "foliage: a rule says where it stands",                   TestARuleSaysWhereItStands },
        { "foliage: a fill follows the rule",                       TestFillFollowsTheRule },
        { "foliage: the file keeps the types",                      TestTheFileKeepsTheTypes },
        { "foliage: one stroke scatters several types",             TestOneStrokeScattersSeveralTypes },
        { "layers: taken away or moved, the paint goes with them",  TestLayersMoveWithTheirPaint },
        { "foliage: undo takes back the plants placed",             TestUndoTakesBackThePlantsPlaced },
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
