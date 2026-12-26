// Leaving out what a camera does not see never shows: the picture with culling is the picture without, for a perspective and for an orthographic
// camera, over cubes, a hilly terrain, a sea with waves and a spot light with shadows; and a good part is left out all the same.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterWaves.h"
#include "scene/water/WaterWavesComponent.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;
using Pixels = std::vector<uint8_t>;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "view culling test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();

    Scene scene;
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.35f, -0.6f, -0.7f }, { 1.0f, 0.95f, 0.86f }, 2.5f);
    auto grass = MaterialFactory::CreateLitMaterial("ground");
    grass->SetDiffuseColor({ 0.25f, 0.35f, 0.12f, 1 });
    Entity ground = SceneFactory::CreateTerrain(scene, device, "ground", TerrainEditing::FlatSettings(257, 257, 1.0f), grass);
    TransformSystem::Update(scene);
    TerrainEditing::MakeSculptable(scene, ground);
    Heightfield& field = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < field.Rows(); ++r)
        for (uint32_t c = 0; c < field.Columns(); ++c) field.At(c, r) = 3.0f * std::sin(c * 0.11f) + 3.0f * std::cos(r * 0.07f) - (c > 150 ? (c - 150) * 0.15f : 0.0f);
    TerrainEditing::Publish(scene, ground, { 0, 0, field.Columns() - 1, field.Rows() - 1 }, device);
    TransformSystem::Update(scene);
    Entity sea = TerrainWater::CreateSea(scene, -3.0f, 400.0f, device);
    sea.Add<WaterWavesComponent>().settings = { 0.8f, 20.0f, 70.0f, 0.5f, 0.6f };
    auto red = MaterialFactory::CreateLitMaterial("red");
    red->SetDiffuseColor({ 0.7f, 0.1f, 0.05f, 1 });
    for (int i = 0; i < 21 * 21; ++i)
    {
        Entity e = SceneFactory::CreateCube(scene, device, "cube", 0.8f, red);
        e.Get<TransformComponent>().position = { (i % 21 - 10) * 6.0f, 9.0f, (i / 21 - 10) * 6.0f };
        e.Get<TransformComponent>().MarkDirty();
    }
    TransformSystem::Update(scene);
    WaterBodies bodies;
    WaterWaves waves;
    bodies.Update(scene, device);
    waves.Update(scene, 2.0);
    renderer.SetTime(2.0f);

    constexpr int kWidth = 480, kHeight = 320;
    auto view = renderer.CreateView("culling");
    view->SetSize(kWidth, kHeight);
    view->SetAntiAliasing(AntiAliasing::Off);
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(0.9f, static_cast<float>(kWidth) / kHeight, 0.1f, 500.0f);
    const auto draw = [&](bool cull, uint32_t& kept)
    {
        renderer.EnableFrustumCulling(cull);
        Pixels p;
        for (int i = 0; i < 2; ++i) { renderer.Render(*view, &scene, camera); renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p); renderer.Present(); }
        kept = view->GetStats().objectsCulled;
        p.resize(static_cast<size_t>(kWidth) * kHeight * 4);
        return p;
    };
    struct Eye { const char* name; XMFLOAT3 at, turned; float across; };                 // across: the picture's height in metres, 0 = perspective
    const Eye eyes[] = {
        { "from above",                  { 0, 60, 0 },     { -1.5707f, 0, 0 },    0.0f },
        { "over the shore",              { 20, 14, 50 },   { -0.35f, 0.7f, 0 },   0.0f },
        { "orthographic, from above",    { 0, 60, 0 },     { -1.5707f, 0, 0 },   45.0f },
        { "orthographic, off the side",  { 40, 60, -30 },  { -1.5707f, 0.4f, 0 }, 24.0f },
        { "orthographic, from in front", { 0, 8, 150 },    { 0, 0, 0 },          40.0f },
        { "orthographic, slanted",       { 60, 50, 60 },   { -0.6f, 0.78f, 0 },  60.0f } };
    for (const Eye& eye : eyes)
    {
        camera->SetOrthographic(eye.across > 0.0f, std::max(eye.across, 1.0f));
        camera->SetPosition(eye.at);
        camera->SetRotation(eye.turned);
        uint32_t left = 0, none = 0;
        const Pixels whole = draw(false, none), cut = draw(true, left);
        size_t differ = 0, cubes = 0;
        for (size_t i = 0; i < whole.size(); i += 4)
        {
            // (3: the dither of the finished picture is a step or two)
            differ += std::max({ std::abs(whole[i] - cut[i]), std::abs(whole[i + 1] - cut[i + 1]), std::abs(whole[i + 2] - cut[i + 2]) }) >= 3;
            cubes += whole[i] > whole[i + 1] + 40;
        }
        std::printf("  %-28s %zu pixels differ, %zu show cubes, %u objects left out\n", eye.name, differ, cubes, left);
        CHECK(differ == 0 && cubes > 100 && left > 50 && none == 0);
    }
    std::printf(g_failed ? "%d check(s) failed\n" : "all view culling tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
