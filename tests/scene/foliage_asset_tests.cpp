// Foliage assets (.dxfoliage): a type as a file of the project, and terrains whose types name one (no GPU; a temp project folder).
#include "assets/EngineAssetBridge.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelLibrary.h"
#include "resources/material/Material.h"
#include "scene/ComponentRegistry.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/terrain/TerrainEditing.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

static const fs::path kRoot = fs::temp_directory_path() / "dx_foliage_asset_tests";
constexpr uint32_t kPine = 1;              // the built-in types UseFoliage gives: rock, pine, bush, grass

static Entity MakeTerrain(Scene& scene, const char* name)
{
    TerrainSettings s = TerrainEditing::FlatSettings(33, 33, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, name, s, MaterialFactory::CreateLitMaterial("grass"));
    TerrainEditing::UseFoliage(ground);
    return ground;
}

// A pine with its own rule and a recoloured material of the built-in shape (no model: no file to import).
static FoliageType RedPine()
{
    const auto shapes = CreateFoliageModels(nullptr);
    const FoliageModel* pine = shapes->Shape("pine");
    FoliageType t = FoliageTypes::Builtin("pine");
    t.name = "Red pine";
    t.rule.spacing = 7.5f;
    t.rule.viewDistance = 444.0f;
    t.materials = { nullptr, MaterialFactory::CreateOverride(pine->materials[1]) };
    t.materials[1]->SetDiffuseColor({ 0.8f, 0.05f, 0.05f, 1.0f });
    return t;
}

struct Project
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge{ nullptr, models, importer, log, kRoot.generic_string() };

    void Write(const std::string& stored, const std::string& text)
    {
        fs::create_directories((kRoot / stored).parent_path());
        std::ofstream(kRoot / stored, std::ios::binary) << text;
    }
};

static void TestTheFileRoundTrips()
{
    Project p;
    const FoliageType pine = RedPine();
    const FoliageAsset::Written written = FoliageAsset::ToText(pine, p.bridge);
    CHECK(written.warnings.empty());
    CHECK(written.text.find("\"dxengine.foliage\"") != std::string::npos && written.text.find("\"asset\"") == std::string::npos);

    const FoliageAsset::Read back = FoliageAsset::FromText(written.text, p.bridge, "pine.dxfoliage");
    CHECK(back.ok && back.warnings.empty());
    CHECK(back.type.name == "Red pine" && back.type.shape == "pine" && back.type.rule.spacing == 7.5f && back.type.rule.viewDistance == 444.0f);
    CHECK(back.type.materials.size() == 2 && !back.type.materials[0] && back.type.materials[1]);
    if (back.type.materials.size() == 2 && back.type.materials[1])
        CHECK(Near(back.type.materials[1]->GetProperties().diffuseColor.x, 0.8f));
    CHECK(back.type.asset.empty());                                         // the caller's to set

    CHECK(!FoliageAsset::FromText("{ \"format\": \"dxengine.scene\", \"version\": 1 }", p.bridge).ok);
    CHECK(!FoliageAsset::FromText("{ \"format\": \"dxengine.foliage\", \"version\": 99, \"type\": {} }", p.bridge).ok);
    CHECK(!FoliageAsset::FromText("{ \"format\": \"dxengine.foliage\", \"version\": 1 }", p.bridge).ok);     // no type
    CHECK(!FoliageAsset::FromText("nonsense", p.bridge).ok);
}

// Two terrains name the same file: the scene stores only the name, and loading gives both the file's type with the SAME materials.
static void TestTerrainsShareAnAsset()
{
    fs::remove_all(kRoot);
    Project p;
    const std::string stored = "assets/foliage/red_pine.dxfoliage";
    p.Write(stored, FoliageAsset::ToText(RedPine(), p.bridge).text);

    Scene scene;
    for (const char* name : { "north", "south" })
    {
        Entity ground = MakeTerrain(scene, name);
        FoliageType& t = ground.Get<FoliageComponent>().types[kPine];
        t = RedPine();
        t.asset = stored;
    }
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, p.bridge);
    CHECK(saved.warnings.empty());
    CHECK(saved.text.find(stored) != std::string::npos);
    CHECK(saved.text.find("444") == std::string::npos);                    // the rule is the file's, not the scene's

    Scene loaded;
    const SceneSerializer::LoadResult result = SceneSerializer::Load(saved.text, loaded, p.bridge);
    CHECK(result.ok && result.warnings.empty());
    const FoliageType& north = loaded.FindByName("north").Get<FoliageComponent>().types[kPine];
    const FoliageType& south = loaded.FindByName("south").Get<FoliageComponent>().types[kPine];
    CHECK(north.asset == stored && north.name == "Red pine" && north.rule.viewDistance == 444.0f);
    CHECK(north.materials.size() == 2 && north.materials[1] && north.materials[1] == south.materials[1]);   // one asset, one material
    CHECK(loaded.FindByName("north").Get<FoliageComponent>().types[0].asset.empty());                      // the others stay their own

    // a copy (Duplicate) keeps sharing the asset's materials
    Entity copy = loaded.CreateEntity("copy");
    ComponentRegistry::Get().CopyComponents(loaded, loaded.FindByName("north").Id(), loaded, copy.Id());
    CHECK(copy.Get<FoliageComponent>().types[kPine].materials[1] == north.materials[1]);
}

// The file is gone: a bush stands in, keeps the scene's name for the type and the link, and saving keeps the link.
static void TestAMissingAssetKeepsItsPlace()
{
    fs::remove_all(kRoot);
    Project p;
    Scene scene;
    Entity ground = MakeTerrain(scene, "ground");
    FoliageType& t = ground.Get<FoliageComponent>().types[kPine];
    t.name = "Lost pine";
    t.asset = "assets/foliage/lost.dxfoliage";
    const std::string text = SceneSerializer::Save(scene, p.bridge).text;

    Scene loaded;
    const SceneSerializer::LoadResult result = SceneSerializer::Load(text, loaded, p.bridge);
    CHECK(result.ok);
    bool said = false;
    for (const std::string& w : result.warnings) said |= w.find("lost.dxfoliage") != std::string::npos;
    CHECK(said);
    const FoliageType& back = loaded.FindByName("ground").Get<FoliageComponent>().types[kPine];
    CHECK(back.name == "Lost pine" && back.shape == "bush" && back.asset == "assets/foliage/lost.dxfoliage");
    CHECK(SceneSerializer::Save(loaded, p.bridge).text.find("lost.dxfoliage") != std::string::npos);
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "a foliage asset file round trips",          TestTheFileRoundTrips },
        { "terrains share an asset",                   TestTerrainsShareAnAsset },
        { "a missing asset keeps its place",           TestAMissingAssetKeepsItsPlace },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    std::error_code ec;
    fs::remove_all(kRoot, ec);
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
