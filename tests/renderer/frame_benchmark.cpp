// ============================================================================
// frame_benchmark: where a frame's time goes in a big outdoor scene, CPU (CpuProfiler) and GPU (GpuProfiler). Not a pass/fail test:
// it prints the two tables, so a change to the renderer can be compared before and after on the same machine.
//
//   frame_benchmark [frames] [terrain samples] [--save <project folder>] [--foliage-prepass] [--terrain-detail <patches>] [--anti-aliasing off|fxaa|temporal] [--render-scale 0.5..1] [--no-ambient-occlusion] [--picture <file.ppm>]       (defaults: 300 frames, 1025 x 1025 samples at 1 m)
//
// --save makes the folder a project (when it is none) and writes the scene there as assets/scenes/benchmark.dxscene, with its ground,
// so the editor can open the same scene and be measured in turn.
//
// The scene: one noise terrain with a Scatter of the four built-in rocks and plants over it, 2000 boxes, 64 point lights, a sun with
// shadows. The camera flies a slow circle over the ground, looking out across it, at 1280 x 720.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand.
// ============================================================================
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "project/Project.h"
#include "camera/Camera.h"
#include "core/CpuProfiler.h"
#include "renderer/Renderer.h"
#include "renderer/Core/GpuTimings.h"
#include "renderer/Core/RenderTypes.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <windows.h>

using namespace DXEngine;

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());   // .../Editor
    std::vector<std::string> args;
    std::string saveTo;
    bool foliagePrepass = false, ambientOcclusion = true;
    AntiAliasing antiAliasing = AntiAliasingSettings().method;
    float renderScale = 1.0f;
    std::string picture;                                     // the last frame, to look at
    float terrainDetail = 4.0f;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string(argv[i]) == "--save" && i + 1 < argc) saveTo = argv[++i];
        else if (std::string(argv[i]) == "--foliage-prepass") foliagePrepass = true;
        else if (std::string(argv[i]) == "--no-ambient-occlusion") ambientOcclusion = false;
        else if (std::string(argv[i]) == "--terrain-detail" && i + 1 < argc) terrainDetail = std::stof(argv[++i]);
        else if (std::string(argv[i]) == "--render-scale" && i + 1 < argc) renderScale = std::stof(argv[++i]);
        else if (std::string(argv[i]) == "--anti-aliasing" && i + 1 < argc) antiAliasing = AntiAliasingFrom(argv[++i], antiAliasing);
        else if (std::string(argv[i]) == "--picture" && i + 1 < argc) picture = argv[++i];
        else args.emplace_back(argv[i]);
    }
    const int frames = args.size() > 0 ? std::max(10, std::atoi(args[0].c_str())) : 300;
    const uint32_t samples = args.size() > 1 ? static_cast<uint32_t>(std::clamp(std::atoi(args[1].c_str()), 65, 1025)) : 1025u;

    constexpr int kWidth = 1280, kHeight = 720;
    HWND window = CreateWindowExA(0, "STATIC", "frame benchmark", WS_OVERLAPPEDWINDOW, 0, 0, kWidth, kHeight, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, kWidth, kHeight)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();
    renderer.SetVSync(false);
    renderer.SetGpuProfilingEnabled(true);
    renderer.SetFoliageDepthPrepass(foliagePrepass);
    renderer.SetTerrainDetail(terrainDetail);
    std::printf("terrain detail: %.1f patches\n", terrainDetail);

    // ---- the scene
    const auto t0 = std::chrono::steady_clock::now();
    Scene scene;
    TerrainSettings settings;
    settings.columns = settings.rows = samples;
    settings.spacing = 1.0f;
    settings.amplitude = 60.0f;
    settings.featureSize = 300.0f;
    Entity terrain = SceneFactory::CreateTerrain(scene, device, "Terrain", settings, MaterialFactory::CreateTerrainMaterial("Terrain"));
    if (!terrain.IsValid()) { std::printf("FAIL: no terrain\n"); return 1; }
    // the four built-in rocks and plants all over it
    Entity cover = scene.CreateEntity("Scatter");
    {
        ScatterComponent& s = cover.Add<ScatterComponent>();
        s.surfaces.push_back(scene.GetUuid(terrain));
        for (const char* shape : FoliageTypes::kShapes) s.AddItem(ScatterComponent::ItemOf(shape));
    }
    TransformSystem::Update(scene);
    std::shared_ptr<const FoliageModels> shapes;
    ScatterSystem::Finish(scene, shapes, device);
    const size_t plants = cover.Runtime<ScatterComponent>().Count();

    const float half = 0.5f * static_cast<float>(samples - 1) * settings.spacing;
    auto boxMaterial = std::make_shared<Material>("Box");
    std::shared_ptr<Mesh> box;
    for (int i = 0; i < 2000; ++i)
    {
        const float x = std::fmod(static_cast<float>(i) * 37.13f, 2.0f * half * 0.8f) - half * 0.8f;
        const float z = std::fmod(static_cast<float>(i) * 91.71f, 2.0f * half * 0.8f) - half * 0.8f;
        Entity e = SceneFactory::CreateCube(scene, device, "Box", 2.0f, boxMaterial);
        float y = 0.0f;
        TerrainQuery::HeightAt(scene, x, z, y);
        e.Get<TransformComponent>().position = { x, y + 1.0f, z };
    }
    for (int i = 0; i < 64; ++i)
    {
        const float a = static_cast<float>(i) * 0.71f, r = 30.0f + static_cast<float>(i) * 6.0f;
        float y = 0.0f;
        TerrainQuery::HeightAt(scene, std::cos(a) * r, std::sin(a) * r, y);
        SceneFactory::CreatePointLight(scene, "Lamp", { std::cos(a) * r, y + 4.0f, std::sin(a) * r }, { 1.0f, 0.8f, 0.6f }, 20.0f, 15.0f);
    }
    Entity sun = SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.4f, -1.0f, 0.3f }, { 1.0f, 0.95f, 0.9f }, 3.0f);
    sun.Get<LightComponent>().castsShadows = true;
    TransformSystem::Update(scene);
    WorldSystems world;
    world.Update(scene, device);
    const double setupSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("scene: %u x %u terrain, %zu plants and rocks, 2000 boxes, 64 lamps, sun (made in %.1f s)\n", samples, samples, plants, setupSeconds);

    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(1.2f, static_cast<float>(kWidth) / kHeight, 0.1f, 3000.0f);
    auto view = renderer.CreateView("benchmark");
    view->SetSize(kWidth, kHeight);
    view->SetAntiAliasing(antiAliasing);
    RenderEnvironment look = renderer.GetEnvironment();
    look.ambientOcclusion.enabled = ambientOcclusion;
    look.antiAliasing.renderScale = renderScale;
    renderer.SetEnvironment(look);

    // ---- the frames
    CpuProfiler::SetEnabled(true);
    double wallMs = 0.0;
    RenderStatistics stats;
    for (int frame = 0; frame < frames + 30; ++frame)       // 30 to warm up (shaders, uploads, the smoothing)
    {
        const auto start = std::chrono::steady_clock::now();
        CpuProfiler::BeginFrame();
        {
            DX_CPU_SCOPE("Frame");
            const float a = static_cast<float>(frame) * 0.004f;
            const float r = half * 0.5f;
            float ground = 0.0f;
            TerrainQuery::HeightAt(scene, std::cos(a) * r, std::sin(a) * r, ground);
            camera->SetPosition({ std::cos(a) * r, ground + 25.0f, std::sin(a) * r });
            camera->SetRotation({ -0.15f, -a, 0.0f });
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            { DX_CPU_SCOPE("Transforms"); TransformSystem::Update(scene); }
            { DX_CPU_SCOPE("World"); world.Update(scene, device); }
            { DX_CPU_SCOPE("Render"); renderer.Render(*view, &scene, camera); }
            { DX_CPU_SCOPE("Present"); renderer.Present(); }
        }
        if (frame >= 30) wallMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        stats = view->GetStats();
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
    }
    CpuProfiler::BeginFrame();

    const double avg = wallMs / frames;
    std::printf("\n%d frames: %.2f ms a frame (%.0f fps)\n", frames, avg, 1000.0 / avg);
    std::printf("draw calls %u, triangles %u, objects %u drawn / %u culled, shadow views %u, shadow draws %u, depth prepass draws %u\n",
                stats.drawCalls, stats.trianglesRendered, stats.objectsSubmitted, stats.objectsCulled, stats.shadowViews,
                stats.shadowCasterDraws, stats.depthPrepassDraws);

    std::printf("\nCPU (main thread, smoothed ms)\n");
    for (const CpuProfiler::Entry& e : CpuProfiler::Frame())
        std::printf("  %*s%-*s %7.2f  x%u\n", e.depth * 2, "", 40 - e.depth * 2, e.name, e.smoothedMs, e.calls);

    const GpuFrameTimings& gpu = renderer.GetGpuTimings();
    std::printf("\nGPU (avg ms)%s\n", gpu.valid ? "" : "  (not measured)");
    if (gpu.valid)
    {
        std::printf("  %-40s %7.2f\n", "Total", gpu.avgTotalMs);
        for (const GpuScopeTiming& s : gpu.scopes) std::printf("  %-40s %7.2f\n", s.name.c_str(), s.avgMs);
    }
    if (std::vector<uint8_t> rgba; !picture.empty() && device->ReadTexture(view->GetTexture(), 0, 0, rgba))
    {
        std::ofstream out(picture, std::ios::binary);
        out << "P6\n" << kWidth << " " << kHeight << "\n255\n";
        for (size_t i = 0; i + 3 < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
    }
    if (!saveTo.empty())
    {
        const std::filesystem::path folder = std::filesystem::absolute(saveTo);
        if (!Project::Open(folder).ok) Project::Create(folder, "Benchmark");
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        EngineAssetBridge bridge(device, models, importer, log, folder.generic_string());
        std::string why;
        for (auto [id, t] : scene.Registry().view<TerrainComponent>().each())
            if (!bridge.SaveTerrainData(t.settings, &why)) std::printf("the ground could not be saved: %s\n", why.c_str());
        const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
        std::filesystem::create_directories(folder / "assets" / "scenes");
        std::ofstream(folder / "assets" / "scenes" / "benchmark.dxscene", std::ios::binary) << saved.text;
        std::printf("\nsaved to %s (%zu warnings)\n", (folder / "assets" / "scenes" / "benchmark.dxscene").generic_string().c_str(), saved.warnings.size());
        for (const std::string& w : saved.warnings) std::printf("  %s\n", w.c_str());
    }
    renderer.Shutdown();
    return 0;
}
