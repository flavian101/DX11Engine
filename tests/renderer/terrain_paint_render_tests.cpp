// ============================================================================
// terrain_paint_render_tests: what the paint brush lays down has to be ON SCREEN, in the picture the renderer draws into
// a texture view (the editor's viewport), not only in the splatmap. A real terrain, a real stroke, a real render, and the
// pixels read back; then the snapshot and restore that Play / Stop do.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
// ============================================================================
#include "assets/EngineAssetBridge.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <windows.h>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    struct Pixel { int r = 0, g = 0, b = 0; };

    // one pixel of the middle row of the view's picture
    Pixel Sample(Renderer& renderer, RenderView& view, uint32_t column)
    {
        std::vector<uint8_t> pixels;
        RHI::ITexture* texture = view.GetTexture();
        if (!texture || !renderer.GetDevice()->ReadTexture(texture, 0, 0, pixels) || pixels.empty()) return {};
        const size_t at = (static_cast<size_t>(texture->GetHeight() / 2) * texture->GetWidth() + column) * 4;
        return { pixels[at], pixels[at + 1], pixels[at + 2] };
    }

    int Difference(const Pixel& a, const Pixel& b) { return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b); }

    void Print(const char* when, const Pixel& p) { std::printf("%-16s %3d %3d %3d\n", when, p.r, p.g, p.b); }
}

int main()
{
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());   // .../Editor

    HWND window = CreateWindowExA(0, "STATIC", "terrain paint test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();

    Scene scene;
    const TerrainSettings settings = TerrainEditing::FlatSettings(129, 129, 1.0f);
    Entity terrain = SceneFactory::CreateTerrain(scene, device, "Terrain", settings, MaterialFactory::CreateTerrainMaterial("Terrain"));
    CHECK(terrain.IsValid());
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.2f, -1.0f, 0.2f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
    TransformSystem::Update(scene);

    // looking down from 40 m: the picture spans about 44 m of ground
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(1.0f, 1.0f, 0.1f, 500.0f);
    camera->SetPosition({ 0.0f, 40.0f, 0.0f });
    camera->SetRotation({ -1.5f, 0.0f, 0.0f });
    camera->GetViewMatrix4X4();      // the renderer reads the cached matrices: bring them up to date, as the camera controller does
    camera->GetProjection4X4();

    auto view = renderer.CreateView("test");
    view->SetSize(128, 128);
    constexpr uint32_t kCentre = 64, kOutside = 20;          // under the brush, and about 15 m from it
    const auto draw = [&](uint32_t column)
    {
        renderer.Render(*view, &scene, camera);
        const Pixel p = Sample(renderer, *view, column);
        renderer.Present();
        return p;
    };

    const Pixel grass = draw(kCentre), grassOutside = draw(kOutside);
    Print("fresh ground", grass);
    CHECK(grass.g > grass.r && grass.g > grass.b);

    TerrainBrush brush;
    brush.radius = 8.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainEditing::PaintStroke stroke(scene, terrain, 3, brush, device);       // sand
    CHECK(stroke.valid());
    for (int i = 0; i < 60; ++i) stroke.Move(0.0f, 0.0f, 1.0f / 60.0f);

    const Pixel during = draw(kCentre);
    Print("while painting", during);
    CHECK(Difference(during, grass) > 40);
    CHECK(during.r > during.g);                                                // sand, not grass
    CHECK(Difference(draw(kOutside), grassOutside) < 8);

    CHECK(stroke.Finish());
    CHECK(Difference(draw(kCentre), during) < 8);

    // a second stroke, away from the first: only its rectangle is uploaded, and it has to land where the brush was; then undo it
    {
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const std::string root = std::filesystem::current_path().generic_string();
        SceneSnapshot before;
        EngineAssetBridge take(device, models, importer, log, root);
        CHECK(before.Take(scene, take).ok);

        TerrainEditing::PaintStroke second(scene, terrain, 4, brush, device);      // snow, about 15 m to one side
        for (int i = 0; i < 60; ++i) second.Move(15.0f, 0.0f, 1.0f / 60.0f);
        CHECK(second.Finish());
        Print("second stroke", draw(kOutside));
        CHECK(Difference(draw(kOutside), grassOutside) > 40);
        CHECK(Difference(draw(kCentre), during) < 8);

        EngineAssetBridge back(device, models, importer, log, root);
        CHECK(before.Restore(scene, back).ok);
        TransformSystem::Update(scene);
        Print("undone", draw(kOutside));
        CHECK(Difference(draw(kOutside), grassOutside) < 8);
        CHECK(Difference(draw(kCentre), during) < 8);
        terrain = Entity();
        for (auto [id, component] : scene.Registry().view<TerrainComponent>().each()) terrain = scene.Wrap(id);
    }

    // F1 and F1 again: the scene is snapshotted for the play session and put back from it
    {
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const std::string root = std::filesystem::current_path().generic_string();
        SceneSnapshot snapshot;
        EngineAssetBridge take(device, models, importer, log, root);
        CHECK(snapshot.Take(scene, take).ok);
        const Pixel playing = draw(kCentre);
        Print("playing", playing);
        CHECK(Difference(playing, during) < 8);

        EngineAssetBridge back(device, models, importer, log, root);
        CHECK(snapshot.Restore(scene, back).ok);
        TransformSystem::Update(scene);
        const Pixel restored = draw(kCentre);
        Print("back to editing", restored);
        CHECK(Difference(restored, during) < 8);
        CHECK(Difference(draw(kOutside), grassOutside) < 8);
    }

    // layer rules go through the same images: snow above a line the whole flat ground is over
    {
        Entity ground;
        for (auto [id, component] : scene.Registry().view<TerrainComponent>().each()) ground = scene.Wrap(id);
        TerrainLayerRule& snow = ground.Get<TerrainComponent>().rules[4];
        snow.enabled = true;
        snow.useMinHeight = true;
        snow.minHeight = -20.0f;
        CHECK(TerrainEditing::ApplyRules(scene, ground, device));
        const Pixel ruled = draw(kOutside);
        Print("rules applied", ruled);
        CHECK(Difference(ruled, grassOutside) > 40);
        CHECK(Difference(draw(kCentre), ruled) < 8);      // what was painted by hand is replaced
    }

    view.reset();
    renderer.Shutdown();
    DestroyWindow(window);
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("terrain_paint_render_tests passed\n");
    return 0;
}
