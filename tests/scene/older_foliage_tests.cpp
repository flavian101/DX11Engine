// What is still read of the foliage terrains had before there were Scatters: the plants in a .terrain file, foliage types as files of the
// project (.dxfoliage), and scenes whose terrains name such files. No GPU; a temp project folder.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelLibrary.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/SceneSnapshot.h"
#include "scene/UnloadedAssets.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainData.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static const fs::path kRoot = fs::temp_directory_path() / "dx_older_foliage_tests";

struct Project
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge{ nullptr, models, importer, log, kRoot.generic_string() };

    Project() { fs::remove_all(kRoot); }
    void Write(const std::string& stored, const std::string& text)
    {
        fs::create_directories((kRoot / stored).parent_path());
        std::ofstream(kRoot / stored, std::ios::binary) << text;
    }
};

// as the editor wrote it then
static const char* kRedPine = R"({
  "format": "dxengine.foliage", "version": 1,
  "type": { "name": "Red pine", "shape": "pine",
            "rule": { "spacing": 7.5, "minScale": 0.7, "maxScale": 1.4, "maxSlope": 30, "lean": 0, "underWater": false, "viewDistance": 444, "castsShadows": true },
            "materials": [ null, { "material": 0 } ] },
  "materials": [ { "name": "needles", "shading": "Lit", "diffuse": [0.8, 0.05, 0.05, 1] } ]
})";

static void TestAMapSharesItsTiles()
{
    FoliageMap map;
    CHECK(map.Empty() && map.Add({ 1.0f, 1.0f, 0.0f, 1.0f, 0 }) && map.Add({ 100.0f, 1.0f, 0.0f, 1.0f, 0 }));
    FoliageMap copy = map;
    CHECK(copy.SameAs(map));
    copy.Add({ 2.0f, 2.0f, 0.0f, 1.0f, 2 });
    CHECK(map.Count() == 2 && copy.Count() == 3 && copy.Count(2) == 1 && !copy.SameAs(map));
    CHECK(map.GetTiles().at(FoliageMap::KeyOf(100.0f, 1.0f)) == copy.GetTiles().at(FoliageMap::KeyOf(100.0f, 1.0f)));
    CHECK(map.GetTiles().at(FoliageMap::KeyOf(1.0f, 1.0f)) != copy.GetTiles().at(FoliageMap::KeyOf(1.0f, 1.0f)));
}

static void TestTheTerrainFileKeepsThem()
{
    Heightfield ground(65, 65, 1.0f);
    ground.At(3, 4) = 2.5f;
    Splatmap splat(65, 65, 1.0f);
    FoliageMap map;
    map.Add({ -5.0f, 7.0f, 1.25f, 0.75f, 1 });
    map.Add({ 20.0f, -9.0f, 0.5f, 1.5f, 3 });

    for (const Splatmap* paint : { static_cast<const Splatmap*>(nullptr), static_cast<const Splatmap*>(&splat) })
    {
        const auto bytes = TerrainFile::Write(ground, 7, paint, &map);
        const auto loaded = TerrainFile::Read(bytes);
        CHECK(loaded.ok() && loaded.revision == 7 && loaded.foliage && loaded.foliage->SameAs(map));
        CHECK((loaded.splat != nullptr) == (paint != nullptr));
        CHECK(loaded.ground && std::fabs(loaded.ground->At(3, 4) - 2.5f) < 1e-3f);
        std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 1);
        CHECK(!TerrainFile::Read(cut).ok());
    }
    const FoliageMap none;                                       // no plants: the old format, which old programs read
    CHECK(TerrainFile::Write(ground, 1, nullptr, &none) == TerrainFile::Write(ground, 1));
    CHECK(TerrainFile::Write(ground, 1)[4] == 1);
}

static void TestAFoliageFileIsRead()
{
    Project p;
    const FoliageAsset::Read back = FoliageAsset::FromText(kRedPine, p.bridge, "pine.dxfoliage");
    CHECK(back.ok && back.warnings.empty());
    CHECK(back.type.name == "Red pine" && back.type.shape == "pine" && back.type.rule.spacing == 7.5f && back.type.rule.viewDistance == 444.0f);
    CHECK(back.type.materials.size() == 2 && !back.type.materials[0] && back.type.materials[1]);
    if (back.type.materials.size() == 2 && back.type.materials[1]) CHECK(std::fabs(back.type.materials[1]->GetProperties().diffuseColor.x - 0.8f) < 1e-4f);
    CHECK(back.type.asset.empty());                                         // the caller's to set

    CHECK(!FoliageAsset::FromText("{ \"format\": \"dxengine.scene\", \"version\": 1 }", p.bridge).ok);
    CHECK(!FoliageAsset::FromText("{ \"format\": \"dxengine.foliage\", \"version\": 99, \"type\": {} }", p.bridge).ok);
    CHECK(!FoliageAsset::FromText("{ \"format\": \"dxengine.foliage\", \"version\": 1 }", p.bridge).ok);     // no type
    CHECK(!FoliageAsset::FromText("nonsense", p.bridge).ok);
    const FoliageAsset::Read odd = FoliageAsset::FromText(R"({ "format": "dxengine.foliage", "version": 1, "type": { "name": "Fern", "shape": "cactus" } })", p.bridge);
    CHECK(odd.ok && odd.warnings.size() == 1 && odd.type.shape == "bush" && odd.type.name == "Fern");
}

// Two terrains that are not joined name the same file. Each gets a Scatter with what the file says.
static std::string Naming(const char* file)
{
    std::string text = R"({ "format": "dxengine.scene", "version": 1, "entities": [ )";
    for (int i = 0; i < 2; ++i)
        text += std::string(i ? ", " : "") + R"({ "id": "00000000000000d)" + std::to_string(i + 1) + R"(", "name": ")" + (i ? "south" : "north") + R"(", "transform": { "position": [)" + std::to_string(i * 500)
              + R"(, 0, 0] }, "terrain": { "source": "noise", "columns": 33, "rows": 33, "spacing": 1, "amplitude": 0 }, "foliage": { "types": [ { "name": "Bush", "shape": "bush", "rule": { "spacing": 3 } }, { "asset": ")"
              + file + R"(", "name": "The pine" } ] } })";
    return text + " ] }";
}

static std::vector<ScatterComponent*> Scatters(Scene& scene)
{
    std::vector<ScatterComponent*> all;
    for (auto [id, s] : scene.Registry().view<ScatterComponent>().each()) all.push_back(&s);
    return all;
}

static void TestScenesThatNameOne()
{
    Project p;
    p.Write("assets/foliage/red_pine.dxfoliage", kRedPine);
    Scene scene;
    const auto r = SceneSerializer::Load(Naming("assets/foliage/red_pine.dxfoliage"), scene, p.bridge);
    CHECK(r.ok && r.warnings.empty());
    const auto all = Scatters(scene);
    CHECK(all.size() == 2);
    if (all.size() != 2) return;
    for (const ScatterComponent* s : all)
    {
        CHECK(s->items.size() == 2);
        if (s->items.size() != 2) return;
        const ScatterItem& pine = s->items[1];
        CHECK(pine.name == "Red pine" && pine.spacing == 7.5f && pine.viewDistance == 444.0f && pine.variants[0].shape == "pine");
        CHECK(pine.variants[0].materials.size() == 2 && pine.variants[0].materials[1] && std::fabs(pine.variants[0].materials[1]->GetProperties().diffuseColor.x - 0.8f) < 1e-4f);
    }
    // saved, it needs the file no more
    const auto saved = SceneSerializer::Save(scene, p.bridge);
    CHECK(saved.warnings.empty() && saved.text.find("dxfoliage") == std::string::npos && saved.text.find("Red pine") != std::string::npos);
}

static void TestTheFileIsGone()
{
    Project p;
    Scene scene;
    const auto r = SceneSerializer::Load(Naming("assets/foliage/lost.dxfoliage"), scene, p.bridge);
    CHECK(r.ok);
    bool said = false;
    for (const std::string& w : r.missing) said |= w.find("lost.dxfoliage") != std::string::npos;
    CHECK(said && r.warnings.empty());
    // nothing stands for it: the terrains keep what they said, through saving and undo, and get their plants when the file is there
    CHECK(Scatters(scene).empty() && UnloadedAssets::In(scene).size() == 2);
    SceneSnapshot undo;
    CHECK(undo.Take(scene, p.bridge).ok && undo.Restore(scene, p.bridge).ok);
    const std::string kept = SceneSerializer::Save(scene, p.bridge).text;
    CHECK(kept.find("lost.dxfoliage") != std::string::npos);
    p.Write("assets/foliage/lost.dxfoliage", kRedPine);
    CHECK(SceneSerializer::Load(kept, scene, p.bridge).ok && UnloadedAssets::In(scene).empty() && Scatters(scene).size() == 2);
    for (const ScatterComponent* s : Scatters(scene)) CHECK(s->items.size() == 2 && s->items[1].name == "Red pine" && s->items[1].spacing == 7.5f);
    CHECK(SceneSerializer::Save(scene, p.bridge).text.find("dxfoliage") == std::string::npos);
}

// The ground (and the plants in its file) is away: the kinds of plants wait for it.
static void TestTheGroundIsAway()
{
    Project p;
    const std::string text = R"({ "format": "dxengine.scene", "version": 1, "materials": [ { "name": "needles", "shading": "Lit", "diffuse": [0.8, 0.05, 0.05, 1] } ],
        "entities": [ { "id": "00000000000000d1", "name": "land", "terrain": { "source": "data", "dataId": "00000000000000ab", "columns": 65, "rows": 65, "spacing": 1 },
                        "foliage": { "types": [ { "name": "Pine", "shape": "pine", "rule": { "spacing": 6.5 }, "materials": [ null, { "material": 0 } ] } ] } } ] })";
    Scene scene;
    const auto r = SceneSerializer::Load(text, scene, p.bridge);
    CHECK(r.ok && r.warnings.empty() && !r.missing.empty() && Scatters(scene).empty() && UnloadedAssets::In(scene).size() == 1);
    const std::string kept = SceneSerializer::Save(scene, p.bridge).text;
    Scene second;
    CHECK(SceneSerializer::Load(kept, second, p.bridge).ok && SceneSerializer::Save(second, p.bridge).text == kept);

    FoliageMap map;
    map.Add({ -5.0f, 7.0f, 1.25f, 0.75f, 0 });
    const auto bytes = TerrainFile::Write(Heightfield(65, 65, 1.0f), 0, nullptr, &map);
    p.Write("terrains/00000000000000ab.terrain", std::string(bytes.begin(), bytes.end()));
    Scene back;
    const auto whole = SceneSerializer::Load(kept, back, p.bridge);
    for (const auto& w : whole.missing) std::printf("    %s\n", w.c_str());
    for (const auto& w : whole.warnings) std::printf("    %s\n", w.c_str());
    CHECK(whole.ok && whole.missing.empty() && Scatters(back).size() == 1);
    if (Scatters(back).size() != 1) return;
    const ScatterComponent& s = *Scatters(back)[0];
    CHECK(s.items.size() == 1 && s.items[0].name == "Pine" && s.items[0].spacing == 6.5f && s.items[0].variants[0].materials.size() == 2 && s.items[0].variants[0].materials[1]);
    if (s.items.size() == 1 && s.items[0].variants[0].materials.size() == 2 && s.items[0].variants[0].materials[1])
        CHECK(std::fabs(s.items[0].variants[0].materials[1]->GetProperties().diffuseColor.x - 0.8f) < 1e-4f);
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "a map shares its tiles", TestAMapSharesItsTiles }, { "the terrain file keeps them", TestTheTerrainFileKeepsThem }, { "a foliage file is read", TestAFoliageFileIsRead },
        { "scenes that name one", TestScenesThatNameOne }, { "the file is gone", TestTheFileIsGone },
        { "the ground is away", TestTheGroundIsAway } };
    for (const auto& t : tests) { std::printf("%s\n", t.name); std::fflush(stdout); t.fn(); }
    std::error_code ec;
    fs::remove_all(kRoot, ec);
    std::printf(g_failed ? "%d check(s) FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
