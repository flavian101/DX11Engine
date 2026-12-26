// The grid of cells that says which lamps reach a pixel (LightClusterer on the CPU, ClusterIndexOf in the shaders) only saves work: the picture is
// the one that comes out when every pixel asks every lamp. Above all for lamps the camera stands outside the reach of, far down a road.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneCamera.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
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
    HWND window = CreateWindowExA(0, "STATIC", "light grid test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }

    // a road into the distance, a lamp on either side every 9 metres, each reaching 5: no lamp reaches the camera
    Scene scene;
    auto grey = MaterialFactory::CreateLitMaterial("ground");
    grey->SetDiffuseColor({ 0.5f, 0.5f, 0.5f, 1 });
    Entity ground = SceneFactory::CreateCube(scene, renderer.GetDevice(), "ground", 1.0f, grey);
    ground.Get<TransformComponent>().scale = { 60.0f, 1.0f, 400.0f };
    ground.Get<TransformComponent>().position = { 0.0f, -0.5f, 150.0f };
    ground.Get<TransformComponent>().MarkDirty();
    for (int i = 0; i < 24; ++i)
        for (const float side : { -4.0f, 4.0f })
        {
            Entity lamp = scene.CreateEntity("lamp");
            LightComponent light;
            light.type = LightType::Point;
            light.color = side < 0.0f ? XMFLOAT3{ 1.0f, 0.5f, 0.2f } : XMFLOAT3{ 0.2f, 0.6f, 1.0f };
            light.intensity = 30.0f;
            light.range = 5.0f;
            light.castsShadows = false;
            lamp.Add<LightComponent>(light);
            lamp.Get<TransformComponent>().position = { side, 1.5f, 9.0f + 9.0f * i };
            lamp.Get<TransformComponent>().MarkDirty();
        }
    TransformSystem::Update(scene);

    constexpr int kWidth = 640, kHeight = 360;
    auto view = renderer.CreateView("light grid");
    view->SetSize(kWidth, kHeight);
    view->SetAntiAliasing(AntiAliasing::Off);
    auto camera = std::make_shared<Camera>();
    const auto draw = [&](LightCullingMode mode)
    {
        RenderEnvironment e = renderer.GetEnvironment();
        e.lightCulling = mode;
        renderer.SetEnvironment(e);
        Pixels p;
        for (int i = 0; i < 2; ++i) { renderer.Render(*view, &scene, camera); renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p); renderer.Present(); }
        p.resize(static_cast<size_t>(kWidth) * kHeight * 4);
        return p;
    };
    struct Eye { const char* name; XMFLOAT3 at, to; float farPlane; };
    const Eye eyes[] = {
        { "down the road",        { 0, 3.5f, 0 },     { 0, 1, 40 },           500.0f },
        { "the same, seen far",   { 0, 3.5f, 0 },     { 0, 1, 40 },          2000.0f },
        { "from beside it",       { 30, 12, 60 },     { 0, 0, 80 },           500.0f },
        { "from high above",      { 0, 90, 100 },     { 0, 0, 104 },          500.0f },
        { "in among the lamps",   { -3, 1.8f, 52 },   { 0, 1, 70 },           500.0f } };
    for (const Eye& eye : eyes)
    {
        camera->SetProjectionParams(1.05f, static_cast<float>(kWidth) / kHeight, 0.1f, eye.farPlane);
        camera->SetPosition(eye.at);
        XMFLOAT3 along;
        XMStoreFloat3(&along, XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&eye.to), XMLoadFloat3(&eye.at))));
        camera->SetRotation(SceneCamera::RotationLookingAlong(along));
        const Pixels every = draw(LightCullingMode::None), grid = draw(LightCullingMode::Clustered);
        size_t differ = 0, warm = 0;
        for (size_t i = 0; i < every.size(); i += 4)
        {
            // (3: the dither of the finished picture is a step or two)
            differ += std::max({ std::abs(every[i] - grid[i]), std::abs(every[i + 1] - grid[i + 1]), std::abs(every[i + 2] - grid[i + 2]) }) >= 3;
            warm += grid[i] > grid[i + 2] + 25;
        }
        std::printf("  %-22s %zu pixels differ, %zu lit by the warm lamps\n", eye.name, differ, warm);
        CHECK(differ == 0 && warm > 300);
    }
    std::printf(g_failed ? "%d check(s) failed\n" : "all light grid tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
