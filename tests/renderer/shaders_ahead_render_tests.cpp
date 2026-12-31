// Nobody who plays waits for a shader: every one a scene needs is made behind the loading bar, wherever the camera looks first (ShadersAhead), and
// what comes up later is drawn as well as it can be until its own shader is there.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "camera/Camera.h"
#include "core/LoadProgress.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterWaves.h"
#include "scene/water/WaterWavesComponent.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;
using Pixels = std::vector<uint8_t>;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static constexpr int kWidth = 320, kHeight = 200;

// A place with one of everything, all around the camera
struct Place
{
    Renderer& renderer;
    Scene scene;
    std::shared_ptr<Camera> camera = std::make_shared<Camera>();
    std::unique_ptr<RenderView> view;
    Entity walker, hidden;
    WaterBodies bodies;
    WaterWaves waves;
    float time = 0.0f;

    Entity Cube(float turn, const std::shared_ptr<Material>& material)
    {
        Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "cube", 3.0f, material);
        e.Get<TransformComponent>().position = { 12.0f * std::sin(turn), 4.0f, 12.0f * std::cos(turn) };
        return e;
    }

    explicit Place(Renderer& r) : renderer(r)
    {
        const auto device = r.GetDevice();
        view = r.CreateView("ahead");
        view->SetSize(kWidth, kHeight);
        view->SetAntiAliasing(AntiAliasing::Temporal);
        camera->SetProjectionParams(0.9f, static_cast<float>(kWidth) / kHeight, 0.1f, 500.0f);
        camera->SetPosition({ 0, 5, 0 });

        SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.35f, -0.6f, -0.7f }, { 1.0f, 0.95f, 0.86f }, 2.5f).Get<LightComponent>().castsShadows = true;
        SceneFactory::CreateTerrain(scene, device, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateLitMaterial("ground"));
        TerrainWater::CreateSea(scene, 0.5f, 200.0f, device).Add<WaterWavesComponent>().settings = { 0.4f, 20.0f, 70.0f, 0.5f, 0.6f };

        std::vector<uint8_t> texels(16 * 16 * 4, 255);
        for (size_t i = 3; i < texels.size(); i += 8) texels[i] = 0;
        RHI::TextureDesc desc;
        desc.width = desc.height = 16;
        desc.format = RHI::TextureFormat::RGBA8_SRGB;
        desc.initialData = texels.data();
        const std::shared_ptr<RHI::ITexture> picture = device->CreateTexture(desc);

        auto plain = MaterialFactory::CreateLitMaterial("plain"), painted = MaterialFactory::CreateLitMaterial("painted");
        painted->SetTexture(TextureSlot::Diffuse, picture);
        plain->SetTexture(TextureSlot::Specular, picture);             // (without one it would have the shader of the pines)
        auto leaf = MaterialFactory::CreateCutoutMaterial("leaf");
        leaf->SetTexture(TextureSlot::Diffuse, picture);
        auto smoke = MaterialFactory::CreateLitMaterial("smoke");
        smoke->SetDiffuseColor({ 1, 1, 1, 0.5f });
        smoke->SetRenderState(RenderState::Blended());
        auto lamp = MaterialFactory::CreateUnlitMaterial("lamp");
        auto secret = MaterialFactory::CreateUnlitMaterial("secret");
        secret->SetTexture(TextureSlot::Diffuse, picture);
        walker = Cube(XM_PI, plain);                                   // before the camera: it looks towards -z
        Cube(0.0f, painted);
        Cube(1.2f, leaf);
        Cube(2.2f, smoke);
        Cube(-1.2f, lamp);
        hidden = Cube(-2.2f, secret);
        hidden.Get<MeshRendererComponent>().visible = false;
        Entity probe = scene.CreateEntity("probe");
        probe.Add<ReflectionProbeComponent>();

        Entity floor = scene.CreateEntity("floor");                    // with pines on it, behind the camera
        auto& mesh = floor.Add<MeshRendererComponent>();
        mesh.mesh = Mesh::CreatePlane(device, 20.0f, 20.0f);
        mesh.materials = { plain };
        floor.Get<TransformComponent>().position = { 0, 1, 40 };
        ScatterItem item;
        item.spacing = 4.0f;
        item.variants[0].shape = "pine";
        Entity pines = scene.CreateEntity("pines");
        ScatterComponent made;
        made.surfaces = { scene.GetUuid(floor) };
        made.AddItem(item);
        pines.Add<ScatterComponent>(std::move(made));
        TransformSystem::Update(scene);
        std::shared_ptr<const FoliageModels> shapes;
        ScatterSystem::Finish(scene, shapes, device);
        CHECK(pines.Runtime<ScatterComponent>().Count() > 5);
    }

    void Show()
    {
        time += 1.0f / 60.0f;
        TransformSystem::Update(scene);
        bodies.Update(scene, renderer.GetDevice());
        waves.Update(scene, 2.0);
        renderer.SetTime(time);
        renderer.Render(*view, &scene, camera);
        renderer.Present();
        LoadProgress::FrameDone();
    }
    Pixels Picture()
    {
        Pixels p;
        renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p);
        p.resize(static_cast<size_t>(kWidth) * kHeight * 4);
        return p;
    }
    uint32_t Awaited() const { return view->GetStats().shadersAwaited; }
};

static double Differ(const Pixels& a, const Pixels& b)
{
    size_t n = 0;
    for (size_t i = 0; i < a.size(); i += 4) n += std::max({ std::abs(a[i] - b[i]), std::abs(a[i + 1] - b[i + 1]), std::abs(a[i + 2] - b[i + 2]) }) > 8;
    return static_cast<double>(n) / (a.size() / 4);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "shaders ahead test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    renderer.NeverWaitForShaders();
    const std::shared_ptr<ShaderCache> shaders = renderer.GetShaderCache();
    const auto settle = [&](Place& place) { for (int i = 0; i < 6000 && shaders->Making() > 0; ++i) { place.Show(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); } return shaders->Making() == 0; };

    // ---- behind the loading bar: the first picture is whole, and so is every other one, wherever the camera turns
    {
        Place place(renderer);
        LoadProgress::HoldUntilDrawn("the test");
        CHECK(LoadProgress::Holding());
        place.Show();
        CHECK(place.Awaited() == 0);
        const Pixels first = place.Picture();
        place.Show();
        CHECK(!LoadProgress::Holding());
        std::printf("%zu programs were waited for by a draw\n", shaders->GetStats().waitedFor);
        CHECK(shaders->GetStats().waitedFor == 0);                     // all of them were made side by side
        const size_t known = shaders->GetStats().cacheMisses;
        uint32_t without = 0;
        uint32_t things = 0, shadows = 0;
        for (int i = 0; i < 96; ++i)                                   // (twice round)
        {
            place.camera->SetRotation({ i % 2 ? -0.3f : 0.0f, XM_2PI * i / 48, 0 });
            place.walker.Get<TransformComponent>().position.y += 0.05f;                    // (what moves has shaders of its own, for the picture's history)
            place.walker.Get<TransformComponent>().MarkDirty();
            if (i == 48) place.hidden.Get<MeshRendererComponent>().visible = true;       // a door opens
            place.Show();
            without += place.Awaited();
            things = std::max(things, place.view->GetStats().instancesDrawn);
            shadows = std::max(shadows, place.view->GetStats().shadowCasterInstances);
        }
        std::printf("%u things and %u casters at most\n", things, shadows);
        CHECK(things > 15 && shadows > 5);                             // (the pines are among them)
        const size_t later = shaders->GetStats().cacheMisses - known;
        std::printf("behind the loading bar: %zu variants; %u draws without their shader and %zu new variants while it turned round\n", known, without, later);
        CHECK(without == 0);
        CHECK(later == 0 && known > 10);
        CHECK(settle(place));

        // the first picture again, by a renderer that waits for each
        ShaderCacheConfig config = shaders->GetConfig();
        config.compileAside = false;
        shaders->SetConfig(config);
        Place same(renderer);
        same.Show();
        const double off = Differ(first, same.Picture());
        std::printf("the first picture: %.2f %% of its pixels differ from one that was waited for\n", 100 * off);
        CHECK(off < 0.002);
        config.compileAside = true;
        shaders->SetConfig(config);
    }

    // ---- without a loading bar: no frame waits, something is missing at first, and then it is all there
    {
        shaders->ClearCache();
        Place place(renderer);
        double longest = 0;
        int frames = 0, lacking = 0;
        for (; frames < 6000; ++frames)
        {
            const auto start = std::chrono::steady_clock::now();
            place.Show();
            longest = std::max(longest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            lacking += place.Awaited() > 0;
            if (shaders->Making() == 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        place.Show();
        std::printf("without one: %d frames, %d of them lacked something, the longest %.0f ms\n", frames, lacking, longest);
        CHECK(lacking > 0 && place.Awaited() == 0 && shaders->Making() == 0);
        CHECK(longest < 2000.0);                                       // (its shaders one after the other: ten times that. The first frame makes its textures and buffers)

        // ---- a thing gets another look while the game runs: drawn as it was until that is ready, never gone
        place.camera->SetRotation({ 0, 0, 0 });
        place.view->SetAntiAliasing(AntiAliasing::Off);
        place.walker.Get<TransformComponent>().position = { 0, 5, -12 };
        place.walker.Get<TransformComponent>().MarkDirty();
        auto red = MaterialFactory::CreateLitMaterial("red");
        red->SetDiffuseColor({ 0.9f, 0.05f, 0.05f, 1 });
        std::vector<uint8_t> white(4 * 4 * 4, 255);
        RHI::TextureDesc desc;
        desc.width = desc.height = 4;
        desc.format = RHI::TextureFormat::RGBA8_UNORM;
        desc.initialData = white.data();
        place.walker.Get<MeshRendererComponent>().materials = { red };
        place.Show();
        CHECK(place.Awaited() == 0);
        const auto middle = [&] { const Pixels p = place.Picture(); const uint8_t* c = &p[(kHeight / 2 * kWidth + kWidth / 2) * 4]; return c[0] > c[1] + 40; };
        CHECK(middle());
        red->SetTexture(TextureSlot::Emissive, renderer.GetDevice()->CreateTexture(desc));
        int waited = 0;
        bool gone = false;
        do { place.Show(); waited += place.Awaited() > 0; gone |= !middle(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); } while (shaders->Making() > 0 && waited < 6000);
        place.Show();
        CHECK(waited > 0 && !gone && middle() && place.Awaited() == 0);
    }
    for (const ShaderCompileError& error : shaders->GetErrors()) { std::printf("FAIL %s: %s\n", error.file.c_str(), error.message.c_str()); ++g_failed; }
    std::printf(g_failed ? "%d check(s) failed\n" : "all shaders ahead tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
