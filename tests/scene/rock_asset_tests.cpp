// Rock files (.dxrock, scene/rock/RockAsset): a rock as a file of the project. The file round trips; a rock as a scattered model stands on
// its foot, a little sunk, with levels of detail; Scatters whose items name the file share one mesh and draw it, a missing file
// gives the built-in rock and keeps the link; a Rock entity linked to a file loads the file's stone, keeps its own copy for undo and when
// the file is gone. No GPU; a temp project folder.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelLibrary.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockAsset.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace DXEngine;
using namespace DirectX;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static const fs::path kRoot = fs::temp_directory_path() / "dx_rock_asset_tests";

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

// A small sculpted slab (detail 4: quick in a Debug build).
static RockComponent Slab(uint32_t seed)
{
    Scene scene;
    Entity e = RockSystem::Create(scene, nullptr, "Slab", seed);
    RockComponent rock = e.Get<RockComponent>();
    rock.shape.detail = 4;
    rock.sculpt.detail = 4;
    rock.sculpt.offsets.assign(Rocks::BallAt(4)->directions.size(), XMFLOAT3{ 0.0f, 0.0f, 0.0f });
    rock.sculpt.offsets[7] = { 0.05f, 0.1f, 0.0f };
    return rock;
}

// A small terrain with a Scatter over it, called 'name': rocks of the file 'stored' and pines.
static Entity MakeScatter(Scene& scene, const char* name, const std::string& stored, float x = 0.0f)
{
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(33, 33, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    ground.Get<TransformComponent>().position.x = x;
    Entity e = scene.CreateEntity(name);
    ScatterComponent& s = e.Add<ScatterComponent>();
    s.surfaces.push_back(scene.GetUuid(ground));
    s.AddItem(ScatterComponent::ItemOf("rock"))->variants[0].model = stored;
    s.AddItem(ScatterComponent::ItemOf("pine"));
    return e;
}

static void TestTheFileRoundTrips()
{
    CHECK(RockAsset::IsRockFile("assets/rocks/a.dxrock") && RockAsset::IsRockFile("B.DXROCK"));
    CHECK(!RockAsset::IsRockFile("a.dxfoliage") && !RockAsset::IsRockFile("rock") && !RockAsset::IsRockFile(""));

    RockComponent rock = Slab(42);
    rock.asset = "not/written.dxrock";
    const std::string text = RockAsset::ToText(rock);
    CHECK(text.find("\"dxengine.rock\"") != std::string::npos && text.find("not/written") == std::string::npos);

    const RockAsset::Read back = RockAsset::FromText(text, "slab.dxrock");
    CHECK(back.ok && back.warnings.empty() && back.error.empty());
    CHECK(back.rock.shape == rock.shape && back.rock.look == rock.look && back.rock.preset == "Slab" && back.rock.asset.empty());
    CHECK(back.rock.sculpt.detail == 4 && !back.rock.sculpt.Empty() && back.rock.sculpt.offsets.size() == rock.sculpt.offsets.size());
    if (back.rock.sculpt.offsets.size() > 7) CHECK(std::fabs(back.rock.sculpt.offsets[7].y - 0.1f) < 1e-3f);

    CHECK(!RockAsset::FromText("{ \"format\": \"dxengine.foliage\", \"version\": 1 }").ok);
    CHECK(!RockAsset::FromText("{ \"format\": \"dxengine.rock\", \"version\": 99, \"rock\": {} }").ok);
    CHECK(!RockAsset::FromText("{ \"format\": \"dxengine.rock\", \"version\": 1 }").ok);       // no rock
    CHECK(!RockAsset::FromText("nonsense").ok);

    Project p;
    fs::remove_all(kRoot);
    CHECK(!RockAsset::Load(p.bridge, "assets/rocks/none.dxrock").ok);
    p.Write("assets/rocks/slab.dxrock", text);
    CHECK(RockAsset::Load(p.bridge, "assets/rocks/slab.dxrock").ok);
}

static void TestAsAFoliageModel()
{
    const RockComponent rock = Slab(5);
    const std::shared_ptr<const FoliageModel> model = RockAsset::FoliageModelOf(rock, nullptr);
    CHECK(model && model->parts.size() == 1 && model->materials.size() == 1);
    if (!model || model->parts.empty()) return;
    const FoliagePart& part = model->parts[0];
    CHECK(part.mesh && part.mesh->GetResource() && part.material && !part.moved);
    CHECK(part.mesh->GetResource()->GetLodCount() > 1);                       // thousands are drawn: coarser levels far off
    const auto& box = part.mesh->GetBoundingBox();
    const float tall = box.max.y - box.min.y;
    CHECK(box.min.y < -0.05f * tall && box.min.y > -0.15f * tall);           // sunk a tenth of its height
    CHECK(std::fabs(model->height - box.max.y) < 0.05f * tall);
    CHECK(model->radius >= 0.4f * std::max(rock.shape.size.x, rock.shape.size.z) && model->radius < 2.0f * rock.shape.size.x + rock.shape.size.y);
}

// Two Scatters place one rock file: the scene names the file, loading gives both the same mesh, and the rocks are drawn with it.
static void TestScattersPlaceARockFile()
{
    fs::remove_all(kRoot);
    Project p;
    const std::string stored = "assets/rocks/slab.dxrock";
    p.Write(stored, RockAsset::ToText(Slab(9)));

    Scene scene;
    MakeScatter(scene, "north", stored);
    MakeScatter(scene, "south", stored, 500.0f);
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, p.bridge);
    CHECK(saved.text.find(stored) != std::string::npos);

    Scene loaded;
    const SceneSerializer::LoadResult result = SceneSerializer::Load(saved.text, loaded, p.bridge);
    CHECK(result.ok && result.warnings.empty());
    for (const std::string& w : result.warnings) std::printf("    warning: %s\n", w.c_str());
    const ScatterComponent& north = loaded.FindByName("north").Get<ScatterComponent>();
    const ScatterComponent& south = loaded.FindByName("south").Get<ScatterComponent>();
    const auto rock = [](const ScatterComponent& s) { return s.items[0].variants[0].loaded; };
    CHECK(rock(north) && rock(north) == rock(south) && !north.items[1].variants[0].loaded);      // one file, one mesh; the pines: their shape
    if (!rock(north)) return;
    const std::shared_ptr<Mesh> mesh = rock(north)->parts[0].mesh;

    // drawn: the rocks, one instanced draw (from above, close)
    ExtractionCamera above;
    XMStoreFloat4x4(&above.view, XMMatrixLookAtLH(XMVectorSet(0, 40, 0, 1), XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0)));
    XMStoreFloat4x4(&above.projection, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 1000.0f));
    above.position = { 0, 40, 0 };
    TransformSystem::Update(loaded);
    ScatterSystem::Finish(loaded);
    CHECK(rock(north) && rock(north)->parts[0].mesh == mesh);           // the system keeps it
    SceneExtraction extraction;
    BatchQueue batches;
    RenderStatistics stats;
    extraction.Extract(loaded, above, batches, stats);
    size_t drawn = 0;
    for (const DrawItem& d : batches.opaque) if (d.mesh == mesh) drawn += d.instanceCount;
    CHECK(drawn > 0 && drawn == loaded.FindByName("north").Runtime<ScatterComponent>().Count(north.items[0].id));

    // the rock was edited and its file written again: every item that places it draws the new one, no other changes
    const std::shared_ptr<const FoliageModel> again = RockAsset::FoliageModelOf(Slab(10), nullptr);
    CHECK(ScatterSystem::ReplaceModel(loaded, stored, again) == 2 && rock(north) == again && rock(south) == again && !north.items[1].variants[0].loaded);
    CHECK(ScatterSystem::ReplaceModel(loaded, "assets/rocks/other.dxrock", again) == 0);
}

// The file is gone: the built-in rock is drawn, it is said, and saving keeps the link (the rocks come back with the file).
static void TestAMissingRockFileKeepsItsPlace()
{
    fs::remove_all(kRoot);
    Project p;
    Scene scene;
    MakeScatter(scene, "scatter", "assets/rocks/lost.dxrock");
    const std::string text = SceneSerializer::Save(scene, p.bridge).text;

    Scene loaded;
    const SceneSerializer::LoadResult result = SceneSerializer::Load(text, loaded, p.bridge);
    CHECK(result.ok);
    bool said = false;
    for (const std::string& w : result.missing) said |= w.find("lost.dxrock") != std::string::npos;
    CHECK(said);
    const ScatterVariant& v = loaded.FindByName("scatter").Get<ScatterComponent>().items[0].variants[0];
    CHECK(v.model == "assets/rocks/lost.dxrock" && !v.loaded);
    CHECK(SceneSerializer::Save(loaded, p.bridge).text.find("lost.dxrock") != std::string::npos);
}

// A Rock entity linked to a file: opening the scene gives the file's stone (changed since), an undo snapshot gives back the entity's own
// copy, and with the file gone the copy is used (and said).
static void TestALinkedRock()
{
    fs::remove_all(kRoot);
    Project p;
    const std::string stored = "assets/rocks/linked.dxrock";
    Scene scene;
    Entity e = RockSystem::Create(scene, nullptr, "Boulder", 3);
    RockComponent& rock = e.Get<RockComponent>();
    rock.asset = stored;
    p.Write(stored, RockAsset::ToText(rock));
    const std::string text = SceneSerializer::Save(scene, p.bridge).text;
    CHECK(text.find(stored) != std::string::npos);

    RockComponent changed = rock;                       // edited in another scene: the file has seed 77 now
    changed.shape.seed = 77;
    changed.preset = "Slab";
    p.Write(stored, RockAsset::ToText(changed));

    Scene opened;
    const SceneSerializer::LoadResult result = SceneSerializer::Load(text, opened, p.bridge);
    CHECK(result.ok && result.warnings.empty());
    for (auto [id, r] : opened.Registry().view<RockComponent>().each())
        CHECK(r.asset == stored && r.shape.seed == 77 && r.preset == "Slab");

    // an undo step (a snapshot) is the scene as it was: its own copy, whatever the file says
    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, p.bridge).ok);
    rock.shape.seed = 5;
    CHECK(snapshot.Restore(scene, p.bridge).ok);
    int rocks = 0;
    for (auto [id, r] : scene.Registry().view<RockComponent>().each())
    {
        ++rocks;
        CHECK(r.asset == stored && r.shape.seed == 3 && r.preset == "Boulder");
    }
    CHECK(rocks == 1);

    fs::remove(kRoot / stored);
    Scene lost;
    const SceneSerializer::LoadResult missing = SceneSerializer::Load(text, lost, p.bridge);
    CHECK(missing.ok);
    bool said = false;
    for (const std::string& w : missing.missing) said |= w.find("linked.dxrock") != std::string::npos;
    CHECK(said);
    for (auto [id, r] : lost.Registry().view<RockComponent>().each()) CHECK(r.asset == stored && r.shape.seed == 3);
    CHECK(RockSystem::Update(lost, nullptr));
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "rock file: round trips",                    TestTheFileRoundTrips },
        { "rock file: as a scattered model",            TestAsAFoliageModel },
        { "rock file: Scatters place it",              TestScattersPlaceARockFile },
        { "rock file: a missing one keeps its place",  TestAMissingRockFileKeepsItsPlace },
        { "rock file: a linked rock",                  TestALinkedRock },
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
