// The render graph on a graphics card: every setting a picture can have is drawn without a pass being in the wrong place or using what it did not
// name; textures between passes are shared by the views, let go of when nobody needs them, and do not pile up while a panel is resized; a picture
// for the light (a reflection probe) is not tone mapped.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "camera/Camera.h"
#include "core/Log.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "ui/ScreenDrawList.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>
#include <sstream>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "render graph test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    renderer.SetVSync(false);
    const auto device = renderer.GetDevice();

    // one of each thing that has a pass of its own or needs a copy of the picture: shadows, glass, water, particles, something that moves, a sky
    Scene scene;
    Entity dome = SceneFactory::CreateSky(scene, device, {});
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.3f, -0.8f, -0.6f }, { 1, 1, 1 }, 3.0f).Get<LightComponent>().castsShadows = true;
    const auto box = [&](XMFLOAT3 at, XMFLOAT3 size, std::shared_ptr<Material> material)
    {
        Entity e = SceneFactory::CreateCube(scene, device, "Box", 1.0f, material);
        e.Get<TransformComponent>().position = at;
        e.Get<TransformComponent>().scale = size;
        return e;
    };
    box({ 0, -1.5f, 0 }, { 20, 0.2f, 20 }, MaterialFactory::CreateLitMaterial("floor"));
    Entity moving = box({ 0.6f, 0.3f, -1.5f }, { 0.9f, 0.9f, 0.9f }, MaterialFactory::CreateLitMaterial("moving"));
    box({ 0.9f, -0.2f, 0.8f }, { 0.8f, 0.8f, 0.2f }, MaterialFactory::CreateGlassMaterial());
    Entity water = scene.CreateEntity("water");
    water.Add<MeshRendererComponent>().mesh = Mesh::CreatePlane(device, 6, 6);
    water.Get<MeshRendererComponent>().materials = { MaterialFactory::CreateWaterMaterial() };
    water.Get<TransformComponent>().position = { 0, -1.0f, 1.0f };
    scene.CreateEntity("particles").Add<ParticleEmitterComponent>().settings.spawnRate = 30;
    TransformSystem::Update(scene);
    for (int i = 0; i < 60; ++i) ParticleSystem::Update(scene, 1.0f / 60);

    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(1.0f, 1.6f, 0.1f, 200.0f);
    camera->SetPosition({ 0, 0.9f, 6 });
    SceneEnvironment sky;
    sky.sky = SceneEnvironment::Sky::Procedural;
    const Environment::BuiltSky built = Environment::BuildSky(sky, 32);
    EnvironmentQuality quality;
    quality.specularSize = 16;
    quality.sampleCount = 8;
    renderer.SetEnvironmentMap(EnvironmentMap::Upload(*device, EnvironmentMap::Prepare(built.cube, quality, &*built.painted), "sky"));
    RenderEnvironment bare;
    Environment::ApplyLighting(sky, bare);
    bare.depthPrepass = bare.ambientOcclusion.enabled = bare.bloom.enabled = bare.autoExposure.enabled = false;
    bare.antiAliasing.method = AntiAliasing::Off;
    bare.cloudScale = 1;
    RenderEnvironment rich = bare;
    rich.depthPrepass = rich.ambientOcclusion.enabled = rich.bloom.enabled = rich.autoExposure.enabled = true;
    rich.bloom.intensity = 0.2f;
    rich.cloudScale = 4;

    auto one = renderer.CreateView("one"), two = renderer.CreateView("two"), light = renderer.CreateView("light");
    one->SetSize(320, 200);
    two->SetSize(320, 200);
    light->SetSize(64, 64);
    light->SetForLight(true);
    float time = 0.0f;
    const auto frame = [&](std::initializer_list<RenderView*> views)
    {
        renderer.SetTime(time += 1.0f / 60);
        moving.Get<TransformComponent>().position.x = std::sin(time * 9.0f);
        moving.Get<TransformComponent>().MarkDirty();
        TransformSystem::Update(scene);
        camera->GetViewMatrix4X4(); camera->GetProjection4X4();
        for (RenderView* view : views) renderer.Render(*view, &scene, camera);
        renderer.Present();
    };
    const auto frames = [&](int n, std::initializer_list<RenderView*> views) { for (int i = 0; i < n; ++i) frame(views); };
    const auto textures = [&] { return device->GetMemoryStats().textureCount; };
    const auto has = [&](const char* words) { return renderer.GetDebugInfo().find(words) != std::string::npos; };
    const auto drawnOver = [&](bool on)
    {
        if (!on) { one->SetLines({}); one->SetHighlights({}); one->SetScreen(nullptr); one->SetCover({}); return; }
        DrawnLines lines{ std::make_shared<const std::vector<XMFLOAT3>>(std::vector<XMFLOAT3>{ { -1, 0, 0 }, { 1, 0, 0 } }), {}, { 0, 1, 0, 1 } };
        XMStoreFloat4x4(&lines.world, XMMatrixIdentity());
        one->SetLines({ lines });
        one->SetHighlights({ { static_cast<uint32_t>(moving.Id()), HighlightStyle::Selected } });
        auto screen = std::make_shared<ScreenDrawList>();
        ScreenDraw draw;
        draw.x1 = draw.y1 = 40;
        screen->draws.push_back(draw);
        one->SetScreen(screen);
        ScreenCover cover;
        cover.amount = 0.2f;
        one->SetCover(cover);
    };

    // ---- every way to draw: nobody in the wrong place, nobody uses what they did not name, everybody runs at some time
    const uint64_t before = Log::LastSequence();
    std::set<std::string> ran;
    const auto note = [&]
    {
        std::istringstream words(renderer.GetDebugInfo());
        for (std::string line; std::getline(words, line);)
            if (line.rfind("  ", 0) == 0 && line.find(": left out") == std::string::npos && line.find(": nothing to do") == std::string::npos) ran.insert(line.substr(2, line.find(':') - 2));
    };
    for (const bool over : { false, true })
        for (const AntiAliasing method : { AntiAliasing::Off, AntiAliasing::Fxaa, AntiAliasing::Temporal })
            for (const float scale : { 1.0f, 0.67f })
                for (const bool much : { false, true })
                    for (const bool wire : { false, true })
                    {
                        drawnOver(over);
                        RenderEnvironment env = much ? rich : bare;
                        env.antiAliasing.method = method;
                        env.antiAliasing.renderScale = scale;
                        renderer.SetEnvironment(env);
                        renderer.EnableWireframe(wire);
                        frame({ one.get(), light.get() });
                        frame({ light.get(), one.get() });
                        note();
                    }
    renderer.EnableWireframe(false);
    for (const LogMessage& m : Log::Since(before)) if (m.level == LogLevel::Error) { std::printf("  %s: %s\n", m.category.c_str(), m.text.c_str()); ++fails; }
    for (const char* pass : { "shadow", "clear", "depth prepass", "clouds", "background", "opaque", "ambient occlusion", "motion", "transparent", "particles", "exposure",
                              "temporal anti-aliasing", "bloom", "tonemap", "fxaa", "picture depth", "screen", "lines", "selection outline", "cover" })
        if (!ran.count(pass)) { std::printf("FAIL: '%s' never ran\n", pass); ++fails; }

    // ---- a picture for the light ends where the light is finished
    drawnOver(false);
    renderer.SetEnvironment(rich);
    frame({ one.get() });
    CHECK(has("tonemap: reads") && has("bloom: reads"));
    frame({ light.get() });
    CHECK(has("tonemap: left out, nobody looks") && has("opaque: reads shadow atlas; changes scene color"));
    // ... and where no sky is in view nobody draws its clouds
    dome.Get<MeshRendererComponent>().visible = false;
    frame({ one.get() });
    CHECK(has("clouds: left out, nobody looks") && has("background: nothing to do"));
    dome.Get<MeshRendererComponent>().visible = true;

    // ---- what the textures between passes cost: the same for two views as for one, nothing once they are not needed
    frames(8, { one.get() });
    frames(8, { one.get(), two.get() });                        // (the second has textures of its own: its picture, the scene, what it remembers)
    renderer.SetEnvironment(bare);
    frames(8, { one.get(), two.get() });
    const auto few = textures();
    renderer.SetEnvironment(rich);
    frames(8, { one.get() });
    const auto forOne = textures();
    frames(8, { one.get(), two.get() });
    const auto forTwo = textures();
    std::printf("textures: %u with everything off, %u for one view with everything on, %u for two\n", few, forOne, forTwo);
    CHECK(forOne > few + 10);                                   // the glow's levels, three for the occlusion ...
    CHECK(forTwo <= forOne + 3);                                // (the second view's own exposure)
    renderer.SetEnvironment(bare);
    frames(8, { one.get(), two.get() });
    CHECK(textures() <= few + 6);                               // (what the exposure remembers stays with the view)

    // ---- somebody drags the edge of a panel
    renderer.SetEnvironment(rich);
    frames(8, { one.get() });
    const auto still = textures();
    uint32_t most = 0;
    for (int i = 0; i < 60; ++i) { one->SetSize(320 + i, 200); frame({ one.get() }); most = std::max<uint32_t>(most, textures()); }
    frames(8, { one.get() });
    std::printf("textures: %u before a panel is resized, at most %u meanwhile, %u afterwards\n", still, most, textures());
    CHECK(most < still * 6 && textures() <= still);

    one.reset(); two.reset(); light.reset();
    renderer.Shutdown();
    DestroyWindow(window);
    std::printf(fails ? "%d check(s) FAILED\n" : "render_graph_gpu_tests: all checks passed\n", fails);
    return fails ? 1 : 0;
}
