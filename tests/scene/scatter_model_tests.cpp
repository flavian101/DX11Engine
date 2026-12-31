// An item of a Scatter drawn with a model file: the model stands on its foot, one in other units is brought to size, every part is one
// instanced draw, materials of the item's own are drawn, and a saved scene finds the file again. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelAsset.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

// Two cubes of 'size', one on the other, well away from the file's origin
static std::shared_ptr<ModelAsset> TwoCubes(float size)
{
    auto asset = std::make_shared<ModelAsset>();
    ModelNode root;
    asset->AddNode(root);
    for (int i = 0; i < 2; ++i)
    {
        ModelNode node;
        node.parent = 0;
        node.position = { 10.0f * size, 5.0f * size + i * size, 0.0f };
        const uint32_t at = asset->AddNode(node);
        auto mesh = Mesh::CreateCube(nullptr, size);
        mesh->SetMaterial(MaterialFactory::CreateLitMaterial("leaf"));
        asset->AttachMesh(at, asset->AddMesh("cube", mesh));
    }
    return asset;
}

static void TestAModelStandsOnItsFoot()
{
    const auto model = FoliageModelFrom(*TwoCubes(1.0f), "rock");
    CHECK(model && model->parts.size() == 2);
    if (!model || model->parts.size() != 2) return;
    CHECK(Near(model->height, 2.0f) && model->fitted == 1.0f);
    // in its own middle: the lower cube's centre half a metre up
    CHECK(Near(model->parts[0].local._41, 0.0f) && Near(model->parts[0].local._42, 0.5f) && Near(model->parts[1].local._42, 1.5f));
    CHECK(model->radius > 2.0f && model->radius < 2.3f);
    const auto huge = FoliageModelFrom(*TwoCubes(100.0f), "rock");      // a model in centimetres
    CHECK(huge && huge->fitted < 0.01f && Near(huge->height, 0.75f));
    CHECK(!FoliageModelFrom(ModelAsset(), "rock"));
}

static void TestDrawnAndSaved()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string(), file = root + "/models/two_cubes.gltf";
    models.Add(file, TwoCubes(1.0f), 0.0);
    EngineAssetBridge bridge(nullptr, models, importer, log, root);
    const std::shared_ptr<ModelAsset> asset = bridge.ResolveModel(file);
    CHECK(asset != nullptr);
    if (!asset) return;

    Scene scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    Entity scatter = scene.CreateEntity("scatter");
    const Uuid id = scene.GetUuid(scatter);
    {
        ScatterComponent& s = scatter.Add<ScatterComponent>();
        s.surfaces.push_back(scene.GetUuid(ground));
        ScatterItem item;
        item.spacing = 5.0f;
        item.variants[0].model = file;
        item.variants[0].loaded = FoliageModelFrom(*asset, "rock");
        CHECK(item.variants[0].loaded && item.variants[0].loaded->materials.size() == 2);
        item.variants[0].materials = { nullptr, MaterialFactory::CreateOverride(item.variants[0].loaded->materials[1]) };      // the upper cube, recoloured here only
        item.variants[0].materials[1]->SetDiffuseColor({ 0.9f, 0.1f, 0.1f, 1.0f });
        s.AddItem(item);
    }
    ExtractionCamera above;
    XMStoreFloat4x4(&above.view, XMMatrixLookAtLH(XMVectorSet(0, 60, 0, 1), XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0)));
    XMStoreFloat4x4(&above.projection, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 1000.0f));
    above.position = { 0, 60, 0 };

    const auto drawn = [&]
    {
        TransformSystem::Update(scene);
        ScatterSystem::Finish(scene);
        const ScatterComponent& s = scene.FindByUuid(id).Get<ScatterComponent>();
        const ScatterVariant& v = s.items[0].variants[0];
        CHECK(scene.FindByUuid(id).Runtime<ScatterComponent>().Count() > 50 && v.loaded && v.loaded->parts.size() == 2);
        if (!v.loaded) return;
        SceneExtraction extraction;
        BatchQueue batches;
        RenderStatistics stats;
        extraction.Extract(scene, above, batches, stats);
        size_t shown[2] = {};
        for (const DrawItem& d : batches.opaque)
            for (size_t p = 0; p < 2; ++p)
            {
                if (d.mesh != v.loaded->parts[p].mesh) continue;
                shown[p] += d.instanceCount;
                CHECK(d.material == (p == 0 ? v.loaded->materials[0] : v.materials[1]));
                for (uint32_t i = 0; i < d.instanceCount; ++i) CHECK(batches.instances[d.firstInstance + i].world._42 > 0.2f);       // above the ground, at its part's height
            }
        CHECK(shown[0] == scene.FindByUuid(id).Runtime<ScatterComponent>().Count() && shown[1] == scene.FindByUuid(id).Runtime<ScatterComponent>().Count());
        std::vector<ShadowCaster> casters;
        std::vector<DirectX::BoundingSphere> bounds;
        extraction.ExtractShadowCasters(scene, casters, bounds, &above);
        size_t instances = 0;
        for (const ShadowCaster& c : casters) instances += c.InstanceCount();
        CHECK(instances == 2 * scene.FindByUuid(id).Runtime<ScatterComponent>().Count());
    };
    drawn();

    SceneSnapshot saved;
    CHECK(saved.Take(scene, bridge).ok && saved.Text().find("two_cubes.gltf") != std::string::npos);
    const auto restored = saved.Restore(scene, bridge);
    CHECK(restored.ok && restored.warnings.empty());
    drawn();
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = { { "a model stands on its foot", TestAModelStandsOnItsFoot }, { "drawn and saved", TestDrawnAndSaved } };
    for (const auto& t : tests) { std::printf("%s\n", t.name); std::fflush(stdout); t.fn(); }
    std::printf(g_failed ? "%d check(s) FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
