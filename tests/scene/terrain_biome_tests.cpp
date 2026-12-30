// Biome presets: a named set of layers (colours, tile sizes, images) and their rules, put on a terrain in one step. Hand painting is kept
// unless it is asked to go, and everything is saved with the scene. No GPU.
#include "assets/AssetNames.h"
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/EngineRoot.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/terrain/Heightfield.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainStitch.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static const TerrainBiome& Biome(const char* name) { return *TerrainBiomes::Find(name); }

static Entity MakeTerrain(Scene& scene, std::shared_ptr<Material> material = MaterialFactory::CreateTerrainMaterial("ground"))
{
    return SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), std::move(material));
}

// From x = -64: a hollow 12 m deep, flat ground at 0, a 45 degree cliff up 40 m, a plateau on top. Kept as the terrain's first version.
static void ShapeIntoSteps(Scene& scene, Entity terrain)
{
    CHECK(TerrainEditing::MakeSculptable(scene, terrain));
    TerrainComponent& t = terrain.Get<TerrainComponent>();
    Heightfield& ground = *t.heightfield;
    for (uint32_t row = 0; row < ground.Rows(); ++row)
        for (uint32_t column = 0; column < ground.Columns(); ++column)
        {
            const float x = ground.SampleX(column);
            ground.At(column, row) = x < -32.0f ? -12.0f : x < 0.0f ? 0.0f : x < 40.0f ? x : 40.0f;
        }
    TerrainDataStore::Instance().Put(t.settings.dataId, t.settings.revision, ground, t.splat.get(), t.foliage.get());
}

static uint32_t Column(float x) { return static_cast<uint32_t>(x + 64.0f); }

static const Material& MaterialOf(Entity e) { return *e.Get<MeshRendererComponent>().materials[0]; }

static bool Is(const DirectX::XMFLOAT4& c, float r, float g, float b) { return c.x == r && c.y == g && c.z == b; }

static bool HasColoursOf(const Material& m, const TerrainBiome& biome)
{
    for (uint32_t i = 0; i < TerrainBiome::kLayers; ++i)
        if (!Is(m.GetProperties().terrainColor[i], biome.layers[i].r, biome.layers[i].g, biome.layers[i].b)) return false;
    return true;
}

static void Paint(Scene& scene, Entity terrain, uint32_t layer)
{
    TerrainBrush brush; brush.radius = 5.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainEditing::PaintStroke stroke(scene, terrain, layer, brush, nullptr);
    for (int i = 0; i < 8; ++i) stroke.Move(-16.0f, 0.0f, 0.25f);
    CHECK(stroke.Finish());
}

static void TestThePresets()
{
    std::set<std::string> names;
    for (const TerrainBiome& biome : TerrainBiomes::All())
    {
        CHECK(names.insert(biome.name).second && biome.hint && biome.hint[0]);
        CHECK(TerrainBiomes::Find(biome.name) == &biome);
        for (const TerrainBiomeLayer& layer : biome.layers)
        {
            CHECK(layer.name && layer.name[0]);
            CHECK(layer.r >= 0.0f && layer.r <= 1.0f && layer.g >= 0.0f && layer.g <= 1.0f && layer.b >= 0.0f && layer.b <= 1.0f);
            CHECK(layer.tile >= 0.1f);
            // an image a preset names is one of the engine's own ("engine:content/..."), and the engine has it (without it the layer would
            // quietly be its flat colour, in every project)
            for (const char* name : { layer.albedo, layer.normal })
                if (name)
                {
                    CHECK(AssetNames::IsEngineName(name));
                    CHECK(std::filesystem::exists(AssetNames::FromStoredPath(name, "")));
                }
        }
        const TerrainLayerRules rules = TerrainBiomes::Rules(biome, -5.0f, 60.0f);
        CHECK(!rules[0].enabled && !rules[1].enabled);                      // the ground itself, and the one kept for painting
        CHECK(rules[2].enabled && rules[2].minSlope > 0.0f);                // cliffs
        CHECK(rules[3].enabled && rules[3].useMaxHeight);                   // low ground
        CHECK(rules[4].enabled && rules[4].useMinHeight);                   // high ground
    }
    CHECK(names.count("Temperate") && names.count("Desert") && names.count("Snowfield") && names.count("Swamp") && names.count("Volcanic"));

    // Temperate is the engine's own layer order: the same rules as "Suggest rock, sand and snow", the same colours as a fresh terrain
    const float ranges[][2] = { { 0.0f, 0.0f }, { -5.0f, 60.0f }, { 2.0f, 8.0f } };
    for (const auto& r : ranges) CHECK(TerrainBiomes::Rules(Biome("Temperate"), r[0], r[1]) == TerrainRules::Suggested(r[0], r[1]));
    CHECK(HasColoursOf(*MaterialFactory::CreateTerrainMaterial("fresh"), Biome("Temperate")));

    CHECK(!TerrainBiomes::Find("") && !TerrainBiomes::Find("Moon"));
    // a preset's layers: its names, colours and tile sizes, and its rules
    const std::vector<TerrainLayer> desert = TerrainBiomes::Layers(Biome("Desert"), -5.0f, 60.0f);
    CHECK(desert.size() == TerrainBiome::kLayers && desert[0].name == "Sand" && desert[2].name == "Sandstone");
    CHECK(desert[2].tile == Biome("Desert").layers[2].tile && desert[1].color.x == Biome("Desert").layers[1].r);
    CHECK(TerrainLayers::RulesOf(desert) == TerrainBiomes::Rules(Biome("Desert"), -5.0f, 60.0f));
    CHECK(!desert[0].albedo && !desert[0].normal);                    // images are loaded by whoever applies the preset
}

static void TestApplyingPutsOnTheLayersAndTheRules()
{
    Scene scene;
    Entity ground = MakeTerrain(scene, MaterialFactory::CreateLitMaterial("plain"));      // not a layer material yet
    ShapeIntoSteps(scene, ground);
    TerrainComponent& t = ground.Get<TerrainComponent>();

    const TerrainBiome& swamp = Biome("Swamp");
    std::vector<std::string> asked;
    const TerrainEditing::TextureLoader none = [&](const char* path, TextureSlot slot) -> std::shared_ptr<RHI::ITexture>
    {
        asked.push_back(path);
        CHECK(slot == TerrainAlbedoSlot(0));
        return nullptr;                                            // as if the file were not there
    };
    CHECK(TerrainEditing::ApplyBiome(scene, ground, swamp, false, nullptr, none));
    CHECK(asked.size() == 1 && asked[0] == swamp.layers[0].albedo);

    const Material& m = MaterialOf(ground);
    CHECK(m.GetShadingModel() == ShadingModel::Terrain && t.biome == "Swamp");
    CHECK(HasColoursOf(m, swamp));
    CHECK(Is(m.GetProperties().terrainColor[6], TerrainLayers::Default(6).r, TerrainLayers::Default(6).g, TerrainLayers::Default(6).b));
    CHECK(m.GetProperties().terrainTileA.x == swamp.layers[0].tile && m.GetProperties().terrainTileB.x == swamp.layers[4].tile);
    CHECK(TerrainLayers::RulesOf(t.layers) == TerrainBiomes::Rules(swamp, -12.0f, 40.0f));
    CHECK(t.layers.size() == TerrainBiome::kLayers && t.layers[3].name == swamp.layers[3].name);     // the layers are data on the terrain

    // the paint is the rules': mud in the hollow and on the low flat, rock on the cliff, dry grass on top
    CHECK(t.paintFromRules && t.splat);
    CHECK(t.splat->Weight(Column(-48), 64, 3) == Splatmap::kOne);
    CHECK(t.splat->Weight(Column(-16), 64, 3) == Splatmap::kOne);
    CHECK(t.splat->Weight(Column(10), 64, 2) == Splatmap::kOne);
    CHECK(t.splat->Weight(Column(52), 64, 4) == Splatmap::kOne);

    // the same preset again changes nothing that is versioned
    const uint32_t revision = t.settings.revision;
    CHECK(TerrainEditing::ApplyBiome(scene, ground, swamp, false, nullptr));
    CHECK(t.settings.revision == revision);
    TerrainDataStore::Instance().Forget(t.settings.dataId);

    Entity plain = scene.CreateEntity("plain");
    CHECK(!TerrainEditing::ApplyBiome(scene, plain, swamp, false, nullptr));
    CHECK(!TerrainEditing::ApplyBiome(scene, Entity{}, swamp, false, nullptr));
}

static void TestHandPaintStaysUnlessAskedToGo()
{
    Scene scene;
    Entity ground = MakeTerrain(scene);
    ShapeIntoSteps(scene, ground);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    Paint(scene, ground, 1);                                       // a patch on the flat ground
    const Splatmap painted = *t.splat;
    const uint32_t revision = t.settings.revision;

    CHECK(TerrainEditing::ApplyBiome(scene, ground, Biome("Desert"), false, nullptr));
    CHECK(t.biome == "Desert" && HasColoursOf(MaterialOf(ground), Biome("Desert")));       // the layers are the new ones,
    CHECK(TerrainLayers::AnyRule(t.layers));                                                     // and the rules,
    CHECK(t.splat->SameAs(painted) && t.settings.revision == revision);                    // but the paint was not touched
    CHECK(!t.paintFromRules && !TerrainEditing::PaintFollowsRules(t));

    CHECK(TerrainEditing::ApplyBiome(scene, ground, Biome("Snowfield"), true, nullptr));
    CHECK(t.paintFromRules && t.settings.revision == revision + 1);                        // one new version, not several
    CHECK(t.splat->Weight(Column(-16), 64, 0) == Splatmap::kOne);                          // the patch is gone
    CHECK(t.splat->Weight(Column(10), 64, 2) == Splatmap::kOne);
    const auto before = TerrainDataStore::Instance().GetSplat(t.settings.dataId, revision);
    CHECK(before && before->SameAs(painted));                                              // where Ctrl+Z goes back to
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// The editor's undo is a snapshot of the scene per step: the one taken before a preset brings everything back, and what is taken after it
// is saved and loaded like that.
static void TestOneStepBackAndSaved()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();

    Scene scene;
    Entity ground = MakeTerrain(scene);
    ShapeIntoSteps(scene, ground);
    Paint(scene, ground, 1);
    const Splatmap painted = *ground.Get<TerrainComponent>().splat;

    SceneSnapshot before;
    {
        EngineAssetBridge bridge(nullptr, models, importer, log, root);
        CHECK(before.Take(scene, bridge).ok);
        CHECK(before.Text().find("\"biome\"") == std::string::npos);             // no preset: the file looks as it always did
        CHECK(before.Text().find("terrainColor") == std::string::npos);
    }

    CHECK(TerrainEditing::ApplyBiome(scene, ground, Biome("Volcanic"), true, nullptr));
    ground.Get<TerrainComponent>().layers[1].color = { 0.5f, 0.25f, 0.125f };                   // and edited afterwards
    TerrainEditing::SyncLayers(scene, ground);
    const Splatmap volcanic = *ground.Get<TerrainComponent>().splat;

    SceneSnapshot after;
    {
        EngineAssetBridge bridge(nullptr, models, importer, log, root);
        CHECK(after.Take(scene, bridge).ok);
    }

    const auto only = [&]() -> Entity
    {
        Entity found;
        for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each()) found = scene.Wrap(id);
        return found;
    };

    {
        EngineAssetBridge bridge(nullptr, models, importer, log, root);
        CHECK(before.Restore(scene, bridge).ok);
        Entity e = only();
        const TerrainComponent& t = e.Get<TerrainComponent>();
        CHECK(t.biome.empty() && TerrainLayers::RulesOf(t.layers) == TerrainLayerRules{});
        CHECK(HasColoursOf(MaterialOf(e), Biome("Temperate")));
        CHECK(t.splat && t.splat->SameAs(painted) && !t.paintFromRules);
    }
    {
        EngineAssetBridge bridge(nullptr, models, importer, log, root);
        const auto restored = after.Restore(scene, bridge);
        CHECK(restored.ok && restored.warnings.empty());
        Entity e = only();
        const TerrainComponent& t = e.Get<TerrainComponent>();
        const MaterialProperties& p = MaterialOf(e).GetProperties();
        CHECK(t.biome == "Volcanic" && t.paintFromRules);
        CHECK(TerrainLayers::RulesOf(t.layers) == TerrainBiomes::Rules(Biome("Volcanic"), -12.0f, 40.0f));
        CHECK(Is(p.terrainColor[0], 0.075f, 0.068f, 0.065f) && Is(p.terrainColor[1], 0.5f, 0.25f, 0.125f));
        CHECK(p.terrainTileA.z == Biome("Volcanic").layers[2].tile);
        CHECK(t.splat && t.splat->SameAs(volcanic));
        TerrainDataStore::Instance().Forget(t.settings.dataId);
    }
}

static void TestOtherTerrains()
{
    // two terrains sharing one material: a preset on one does not restyle the other
    Scene scene;
    auto shared = MaterialFactory::CreateTerrainMaterial("shared");
    Entity first = MakeTerrain(scene, shared);
    Entity second = MakeTerrain(scene, shared);
    second.Get<TransformComponent>().position = { 1000.0f, 0.0f, 0.0f };
    TransformSystem::Update(scene);
    CHECK(TerrainEditing::ApplyBiome(scene, first, Biome("Desert"), false, nullptr));
    CHECK(HasColoursOf(MaterialOf(first), Biome("Desert")));
    CHECK(HasColoursOf(MaterialOf(second), Biome("Temperate")) && second.Get<TerrainComponent>().biome.empty());

    // a terrain added beside one is the same place: same preset, same colours
    Entity added = TerrainStitch::AddNeighbour(scene, first, TerrainStitch::Side::East, 8.0f, nullptr);
    CHECK(added.IsValid());
    if (!added.IsValid()) return;
    CHECK(added.Get<TerrainComponent>().biome == "Desert");
    CHECK(HasColoursOf(MaterialOf(added), Biome("Desert")));
}

static void TestJoinedTerrainsShareTheirBands()
{
    // a flat terrain beside one with a hill: on their own they would get different heights for sand and snow
    Scene scene;
    Entity first = MakeTerrain(scene);
    ShapeIntoSteps(scene, first);
    TransformSystem::Update(scene);
    Entity flat = MakeTerrain(scene);
    flat.Get<TransformComponent>().position = { 128.0f, 0.0f, 0.0f };
    TransformSystem::Update(scene);
    CHECK(TerrainStitch::Connected(scene, flat).size() == 2);

    float lowest = 0.0f, highest = 0.0f;
    TerrainEditing::HeightRange(scene, flat, lowest, highest);
    CHECK(lowest == -12.0f && highest == 40.0f);
    CHECK(TerrainEditing::ApplyBiome(scene, first, Biome("Temperate"), false, nullptr));
    CHECK(TerrainEditing::ApplyBiome(scene, flat, Biome("Temperate"), false, nullptr));
    CHECK(TerrainLayers::RulesOf(flat.Get<TerrainComponent>().layers) == TerrainLayers::RulesOf(first.Get<TerrainComponent>().layers));
}

int main()
{
    UseBuiltinComponents();
#ifdef DX_ENGINE_ROOT
    EngineRoot::Set(DX_ENGINE_ROOT);                         // the engine's source folder: it has assets/shaders and assets/content
#endif
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "biomes: the presets",                        TestThePresets },
        { "biomes: layers and rules in one call",       TestApplyingPutsOnTheLayersAndTheRules },
        { "biomes: hand paint stays unless asked",      TestHandPaintStaysUnlessAskedToGo },
        { "biomes: one step back, and saved",           TestOneStepBackAndSaved },
        { "biomes: shared materials and neighbours",    TestOtherTerrains },
        { "biomes: joined terrains share their bands",   TestJoinedTerrainsShareTheirBands },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll terrain biome tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
