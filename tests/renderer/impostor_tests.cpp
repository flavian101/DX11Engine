// Things far away drawn as pictures of themselves (renderer/Impostors), without a GPU: the views and how they are mixed, what can be a picture
// and what cannot, which things of a Scatter are drawn as one (SceneExtraction), and the settings in a scene file.
// The pictures themselves: impostor_render_tests.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "renderer/Impostors/ImpostorSystem.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/TerrainEditing.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

static XMFLOAT3 Direction(float turn, float up) { return { std::cos(up) * std::sin(turn), std::sin(up), std::cos(up) * std::cos(turn) }; }
static float Dot(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static void TestViews()
{
    using namespace ImpostorMath;
    float furthest = 1.0f;
    for (float up = 0.0f; up <= XM_PIDIV2; up += 0.07f)
        for (float turn = 0.0f; turn < XM_2PI; turn += 0.05f)
        {
            const XMFLOAT3 d = Direction(turn, up);
            const XMFLOAT2 s = ToSquare(d);
            CHECK(s.x >= -1e-5f && s.x <= 1.00001f && s.y >= -1e-5f && s.y <= 1.00001f);
            CHECK(Dot(FromSquare(s), d) > 0.99999f);
            const Blend b = Around(d);
            CHECK(Near(b.weight[0] + b.weight[1] + b.weight[2], 1.0f));
            for (int i = 0; i < 3; ++i)
            {
                CHECK(b.weight[i] >= 0.0f && b.column[i] < kSide && b.row[i] < kSide);
                if (b.weight[i] > 0.0f) furthest = std::min(furthest, Dot(ViewDirection(b.column[i], b.row[i]), d));
            }
        }
    std::printf("    a picture was taken from no more than %.1f degrees beside where one looks from\n", XMConvertToDegrees(std::acos(furthest)));
    CHECK(furthest > std::cos(XMConvertToRadians(27.0f)));

    // all of the thing is in each of its pictures, and as near as the cylinder says
    Shape shape;
    shape.centre = { 1, 4, -2 }; shape.radius = 1.5f; shape.halfHeight = 4.0f;
    for (uint32_t view = 0; view < kViews; ++view)
    {
        const XMFLOAT3 d = ViewDirection(view % kSide, view / kSide);
        const XMFLOAT4X4 m = ViewMatrix(shape, d);
        float widest = 0.0f, tallest = 0.0f;
        for (float turn = 0.0f; turn < XM_2PI; turn += 0.1f)
            for (const float y : { -4.0f, 4.0f })
            {
                XMFLOAT3 p;
                XMStoreFloat3(&p, XMVector3Transform(XMVectorSet(1.0f + 1.5f * std::sin(turn), 4.0f + y, -2.0f + 1.5f * std::cos(turn), 1.0f), XMLoadFloat4x4(&m)));
                CHECK(std::fabs(p.x) <= 1.0f && std::fabs(p.y) <= 1.0f && p.z >= 0.0f && p.z <= 1.0f);
                widest = std::max(widest, std::fabs(p.x)); tallest = std::max(tallest, std::fabs(p.y));
            }
        CHECK(widest > 0.93f && tallest > 0.93f);                // no room wasted
    }
}

static void TestWhatCanBeOne()
{
    ImpostorPart part;
    part.mesh = Mesh::CreateCube(nullptr, 2.0f);
    const auto suits = [&](auto change)
    {
        part.material = MaterialFactory::CreateLitMaterial("m");
        change(*part.material);
        return ImpostorSystem::Suits(part);
    };
    CHECK(suits([](Material&) {}));
    CHECK(suits([](Material& m) { m.SetLightThrough(0.6f, { 1, 1, 0.4f }); }));
    CHECK(!suits([](Material& m) { m.SetEmissiveColor({ 1, 0.5f, 0, 1 }); m.SetEmissiveIntensity(3.0f); }));
    CHECK(!suits([](Material& m) { m.SetRenderState(RenderState::Blended()); }));
    part.material = MaterialFactory::CreateCutoutMaterial("leaf");
    CHECK(ImpostorSystem::Suits(part));
    part.material = MaterialFactory::CreateUnlitMaterial("sign");
    CHECK(!ImpostorSystem::Suits(part));

    // the cylinder: of the points, not of the box
    part.material = MaterialFactory::CreateLitMaterial("m");
    part.mesh = Mesh::CreateSphere(nullptr, 1.0f, 32);
    XMStoreFloat4x4(&part.local, XMMatrixScaling(2, 3, 2) * XMMatrixTranslation(5, 1, 0));
    const ImpostorMath::Shape s = ImpostorSystem::ShapeOf({ part });
    CHECK(Near(s.centre.x, 5, 0.02f) && Near(s.centre.y, 1, 0.02f) && Near(s.radius, 2, 0.03f) && Near(s.halfHeight, 3, 0.03f));
}

// Pictures that are there when the test says so
struct Pictures : ImpostorSource
{
    Impostor one;
    int wanted = 0;
    bool suits = true;
    const Impostor* Find(const std::vector<ImpostorPart>& parts) override { return suits && !parts.empty() ? &one : nullptr; }
    void Want(const Impostor&) override { ++wanted; }
};

struct Wood
{
    Scene scene;
    Entity ground, scatter;
    ExtractionCamera camera;
    SceneExtraction extraction;
    BatchQueue batches;
    RenderStatistics stats;
    Pictures pictures;

    Wood()
    {
        ground = SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(257, 257, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
        ScatterItem item;
        item.spacing = 4.0f;
        item.viewDistance = 5000.0f;
        item.variants[0].shape = "pine";
        scatter = scene.CreateEntity("Scatter");
        ScatterComponent& s = scatter.Add<ScatterComponent>();
        s.surfaces = { scene.GetUuid(ground) };
        s.AddItem(item);
        TransformSystem::Update(scene);
        ScatterSystem::Finish(scene);
        pictures.one.card = Mesh::CreateQuad(nullptr);
        pictures.one.material = MaterialFactory::CreateLitMaterial("Impostor");
        pictures.one.shape.radius = 8.0f;              // (large, so that they change in the middle of the wood)
        pictures.one.shape.halfHeight = 16.0f;
        extraction.SetImpostors(&pictures);
        camera.position = { 0, 60, -170 };
        XMStoreFloat4x4(&camera.view, XMMatrixLookAtLH(XMLoadFloat3(&camera.position), XMVectorZero(), XMVectorSet(0, 1, 0, 0)));
        XMStoreFloat4x4(&camera.projection, XMMatrixPerspectiveFovLH(1.6f, 1.6f, 0.1f, 5000.0f));
        camera.viewportHeight = 1080.0f;
    }
    ScatterItem& Item() { return scatter.Get<ScatterComponent>().items[0]; }
    const std::vector<FoliagePart>& Parts() { return scatter.Get<ScatterComponent>().runtime.shapes->Shape("pine")->parts; }

    struct Drawn { size_t meshes = 0, between = 0, pictures = 0; float nearest = 1e9f, furthest = 0.0f, furthestMesh = 0.0f; };
    Drawn Draw()
    {
        batches = {}; stats = {};
        extraction.Extract(scene, camera, batches, stats);
        Drawn n;
        const auto away = [&](const XMFLOAT4X4& w) { return std::hypot(w._41 - camera.position.x, w._42 - camera.position.y, w._43 - camera.position.z); };
        for (const DrawItem& d : batches.opaque)
        {
            if (d.impostor)
            {
                CHECK(d.mesh == pictures.one.card && d.noDepthPrepass && !d.givesWay);
                n.pictures += d.instanceCount;
                for (uint32_t i = 0; i < d.instanceCount; ++i)
                {
                    const XMFLOAT4X4& w = batches.instances[d.firstInstance + i].world;
                    CHECK(w._14 > 0.0f && w._14 <= 1.0f);
                    n.nearest = std::min(n.nearest, away(w));
                    n.furthest = std::max(n.furthest, away(w));
                }
            }
            else if (d.mesh == Parts()[0].mesh)
            {
                (d.givesWay ? n.between : n.meshes) += d.instanceCount;
                for (uint32_t i = 0; i < d.instanceCount; ++i)
                {
                    const XMFLOAT4X4& w = batches.instances[d.firstInstance + i].world;
                    CHECK(d.givesWay ? w._14 > 0.0f && w._14 < 1.0f : w._14 == 0.0f);
                    n.furthestMesh = std::max(n.furthestMesh, away(w));
                }
            }
        }
        return n;
    }
};

static void TestWhichOnes()
{
    Wood w;
    const size_t all = w.Draw().meshes;
    CHECK(all > 1000 && w.pictures.wanted == 0);                 // sixty triangles each: as quick as a picture
    ExtractionConfig config = w.extraction.GetConfig();
    config.impostorTriangles = 1;
    w.extraction.SetConfig(config);
    w.Draw();
    CHECK(w.stats.impostorsDrawn == 0);
    CHECK(w.pictures.wanted == 1);                               // asked for, and drawn as meshes until they are there

    w.pictures.one.ready = true;
    Wood::Drawn d = w.Draw();
    // every one is drawn once: as a mesh or as a picture, or as both while it changes
    CHECK(d.meshes + d.pictures == all && d.meshes > 0 && d.pictures > 0 && d.between > 0 && d.between < d.pictures);
    CHECK(w.stats.impostorsDrawn == d.pictures);
    CHECK(d.nearest >= d.furthestMesh * 0.85f);
    const float by = d.furthestMesh;
    std::printf("    %zu trees: %zu meshes, %zu pictures from %.0f m on, %zu of them both\n", all, d.meshes, d.pictures, by, d.between);

    // from twice as near when a pixel of the picture may be twice as large
    config.impostorPixels = 2.0f;
    w.extraction.SetConfig(config);
    d = w.Draw();
    CHECK(d.furthestMesh < by * 0.56f && d.furthestMesh > by * 0.4f);
    config.impostorPixels = 1.0f;
    w.extraction.SetConfig(config);

    // from as far as its item says
    w.Item().impostorFrom = 100.0f;
    d = w.Draw();
    CHECK(d.meshes + d.pictures == all && d.nearest >= 89.9f && d.nearest < 95.0f && d.furthestMesh < 100.0f);
    w.Item().impostorFrom = 100000.0f;
    d = w.Draw();
    CHECK(d.meshes == all && d.pictures == 0 && d.between == 0);

    // never: the item, the renderer, a thing that cannot be one, a view without perspective, a level of detail that is forced
    w.Item().impostorFrom = 0.0f;
    w.Item().impostor = false;
    CHECK(w.Draw().meshes == all);
    w.Item().impostor = true;
    config.impostors = false;
    w.extraction.SetConfig(config);
    CHECK(w.Draw().meshes == all);
    config.impostors = true;
    config.forcedLod = 0;
    w.extraction.SetConfig(config);
    CHECK(w.Draw().meshes == all);
    config.forcedLod = -1;
    w.extraction.SetConfig(config);
    w.pictures.suits = false;
    CHECK(w.Draw().meshes == all);
    w.pictures.suits = true;
    const XMFLOAT4X4 perspective = w.camera.projection;
    XMStoreFloat4x4(&w.camera.projection, XMMatrixOrthographicLH(800, 500, 0.1f, 5000.0f));
    CHECK(w.Draw().pictures == 0);
    w.camera.projection = perspective;
    CHECK(w.Draw().pictures > 0);

    // not worth it: too few of them to save much by
    w.pictures.one.ready = false;
    w.pictures.wanted = 0;
    config.impostorWorth = 100000000;
    w.extraction.SetConfig(config);
    w.Draw();
    CHECK(w.pictures.wanted == 0);
    w.Item().impostorFrom = 50.0f;                               // (who gives a distance wants them)
    w.Draw();
    CHECK(w.pictures.wanted == 1);
}

static void TestSaved()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge{ nullptr, models, importer, log, std::filesystem::current_path().generic_string() };
    Scene scene;
    Entity e = scene.CreateEntity("Scatter");
    e.Add<ScatterComponent>().AddItem(ScatterItem{});
    const std::string before = SceneSerializer::Save(scene, bridge).text;
    CHECK(before.find("farPictures") == std::string::npos);      // (nothing about it in a scene that says nothing about it)
    ScatterItem& item = e.Get<ScatterComponent>().items[0];
    item.impostor = false;
    item.impostorFrom = 75.0f;
    const std::string text = SceneSerializer::Save(scene, bridge).text;
    Scene other;
    CHECK(SceneSerializer::Load(text, other, bridge).ok);
    int found = 0;
    for (auto [entity, s] : other.Registry().view<ScatterComponent>().each())
    {
        ++found;
        CHECK(s.items.size() == 1 && !s.items[0].impostor && Near(s.items[0].impostorFrom, 75.0f));
    }
    CHECK(found == 1);
}

int main()
{
    UseBuiltinComponents();
    std::printf("views\n");           TestViews();
    std::printf("what can be one\n"); TestWhatCanBeOne();
    std::printf("which ones\n");      TestWhichOnes();
    std::printf("saved\n");           TestSaved();
    std::printf(g_failed ? "%d FAILED\n" : "impostor tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
