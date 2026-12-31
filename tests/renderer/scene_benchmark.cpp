// ============================================================================
// scene_benchmark: what the frames of a REAL project's scene cost, CPU and GPU, and what they look like. Not a pass/fail test: it prints the
// numbers and writes the pictures, so a change to the renderer can be compared before and after on the same machine.
//
//   scene_benchmark <project folder> <scene, relative to it> [--camera x y z pitch yaw] [--frames n] [--size w h]
//                   [--anti-aliasing off|fxaa|temporal] [--render-scale 0.5..1] [--pictures <folder>] [--passes] [--only still|turn|walk] [--hide <part of a name>] [--warm-up n]
//                   [--stream]   (only the detail of each picture that is seen: TextureStreaming, as the game does it)
//                   [--no shadows|soft-shadows|filter|ambient-occlusion|bloom|fog|impostors]
//                   [--first-look] [--shaders <folder>]
//
// (A camera as the editor keeps it: a line of <project>/.editor/editor_views.ini.) Three parts from the same place, n frames each: the
// camera stands still, turns, and walks. Every frame is 1/60 s of the scene's time however long it took. How many come before the first part
// depends on the machine, and with them where the sparks and the exposure are: to compare the PICTURES of two versions give both the same
// --warm-up (that many frames, 300 will do); without it the driver gets the time it needs, for comparing TIMES. --hide and --no (as often as wanted) leave something out, to see what it costs. --pictures writes the last frame of each part (.ppm). --passes prints every pass of each part.
//
// --first-look: nothing is waited for; the camera turns once round as soon as the scene is there, and the longest frames are printed: what somebody
// who sees a place for the first time waits for (shaders, above all). --shaders: where the compiled ones are kept (an empty folder: the very first start).
//
// The project is only read. Needs a D3D11 device; run without arguments (as ctest may) it prints SKIPPED and exits 0.
// ============================================================================
#include "game/BuiltinComponents.h"
#include "renderer/ShaderCache.h"
#include "core/LoadProgress.h"
#include "scene/AnimationSystem.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "camera/Camera.h"
#include "core/CpuProfiler.h"
#include "renderer/Core/GpuTimings.h"
#include "renderer/Core/RenderTypes.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "assets/EngineRoot.h"
#include "assets/model/ModelCache.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureStreaming.h"
#include "RHI/D3D11/ShaderBytecodeCache.h"
#include "scene/ParticleSystem.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include "scene/terrain/CliffsComponent.h"
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace DXEngine;

// The one in the middle: a hitch of the system's does not move it.
static double Middle(std::vector<double> v)
{
    if (v.empty()) return 0.0;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

// The quickest: what the work itself takes. A small graphics card at its limit does the same picture in 21 or in 30 ms, from one frame to the
// next; the quickest of sixty is the same in every run, to a hundredth: two versions of a shader are compared by it.
static double Quickest(const std::vector<double>& v)
{
    return v.empty() ? 0.0 : *std::min_element(v.begin(), v.end());
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc < 3) { std::printf("SKIPPED: scene_benchmark <project folder> <scene>\n"); return 0; }
    const std::filesystem::path folder = std::filesystem::absolute(argv[1]);
    const std::string sceneName = argv[2];
    float at[5] = { 0.0f, 10.0f, 20.0f, -0.2f, 0.0f };
    int frames = 150, warmUp = 0, width = 1920, height = 1080;
    std::string pictures, only, shaders;
    bool firstLook = false;
    std::vector<std::string> hide, without;
    bool passes = false;
    AntiAliasing antiAliasing = AntiAliasingSettings().method;
    float renderScale = 1.0f;
    for (int i = 3; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--camera" && i + 5 < argc) for (float& v : at) v = std::stof(argv[++i]);
        else if (a == "--frames" && i + 1 < argc) frames = std::max(20, std::atoi(argv[++i]));
        else if (a == "--size" && i + 2 < argc) { width = std::atoi(argv[++i]); height = std::atoi(argv[++i]); }
        else if (a == "--render-scale" && i + 1 < argc) renderScale = std::stof(argv[++i]);
        else if (a == "--anti-aliasing" && i + 1 < argc) antiAliasing = AntiAliasingFrom(argv[++i], antiAliasing);
        else if (a == "--pictures" && i + 1 < argc) pictures = std::filesystem::absolute(argv[++i]).generic_string();
        else if (a == "--passes") passes = true;
        else if (a == "--first-look") firstLook = true;
        else if (a == "--shaders" && i + 1 < argc) shaders = std::filesystem::absolute(argv[++i]).string();
        else if (a == "--stream") TextureStreaming::SetSettings({ .enabled = true });
        else if (a == "--only" && i + 1 < argc) only = argv[++i];
        else if (a == "--hide" && i + 1 < argc) hide.emplace_back(argv[++i]);
        else if (a == "--warm-up" && i + 1 < argc) warmUp = std::max(1, std::atoi(argv[++i]));
        else if (a == "--no" && i + 1 < argc) without.emplace_back(argv[++i]);
    }
    std::ifstream in(folder / sceneName, std::ios::binary);
    if (!in) { std::printf("FAIL: '%s' cannot be read\n", (folder / sceneName).generic_string().c_str()); return 1; }
    std::ostringstream text;
    text << in.rdbuf();

    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "scene benchmark", WS_OVERLAPPEDWINDOW, 0, 0, 1280, 720, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 1280, 720)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();
    renderer.SetVSync(false);
    renderer.SetGpuProfilingEnabled(true);

    // ---- the scene, as the game opens it (what was compiled and cooked is kept, as the program does it)
    RHI::ShaderBytecodeCache::SetDirectory(!shaders.empty() ? shaders : (EngineRoot::Get() / ".cache" / "shaders").string());
    ModelCache::SetDirectory((folder / ".cache" / "models").string());
    TextureCache::SetDirectory((folder / ".cache" / "textures").string());
    std::filesystem::current_path(folder);                       // (as a program that has the project open: particles name their pictures from there)
    Scene scene;
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const auto shared = ModelLoader::MakeShared();
    const auto reader = [&] { return MakeModelLoaderFunction([device] { return device; }, shared); };
    importer.SetLoadFunction(reader());
    importer.LoadInBackground({ reader(), reader() });
    EngineAssetBridge bridge(device, models, importer, log, folder.generic_string());
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text.str(), scene, bridge);
    importer.LoadInBackground({});
    if (!loaded.ok) { std::printf("FAIL: %s\n", loaded.error.c_str()); return 1; }
    for (const std::string& m : loaded.missing) std::printf("missing: %s\n", m.c_str());

    WorldSystems world;
    EnvironmentSync environment;
    auto camera = std::make_shared<Camera>();
    camera->SetAspectRatio(static_cast<float>(width) / static_cast<float>(height));
    auto view = renderer.CreateView("benchmark");
    view->SetSize(width, height);
    view->SetAntiAliasing(antiAliasing);

    std::vector<uint32_t> hidden;
    for (auto [entity, name] : scene.Registry().view<NameComponent>().each())
        for (const std::string& h : hide)
            if (name.name.find(h) != std::string::npos) { hidden.push_back(static_cast<uint32_t>(entity)); std::printf("without '%s'\n", name.name.c_str()); }
    view->SetHidden(hidden);
    const auto leaveOut = [&]
    {
        if (without.empty() && renderScale == 1.0f) return;
        RenderEnvironment e = renderer.GetEnvironment();
        e.antiAliasing.renderScale = renderScale;
        for (const std::string& w : without)
        {
            if (w == "shadows") e.shadows.enabled = false;
            if (w == "soft-shadows") e.shadows.softenWithDistance = false;
            if (w == "filter") e.shadows.pcfRadius = 0;
            if (w == "ambient-occlusion") e.ambientOcclusion.enabled = false;
            if (w == "bloom") e.bloom.enabled = false;
            if (w == "fog") e.fog.enabled = false;
        }
        renderer.SetEnvironment(e);
    };

    if (std::find(without.begin(), without.end(), "impostors") != without.end()) renderer.SetImpostors(false);

    // The scatters and the pictures of the ground are made on workers: until they are there, frames are not worth measuring.
    int number = 0;
    const auto frame = [&](float turned, float walked)
    {
        constexpr float dt = 1.0f / 60.0f;
        CpuProfiler::BeginFrame();
        DX_CPU_SCOPE("Frame");
        renderer.SetTime(static_cast<float>(++number) * dt);
        const float yaw = at[4] + turned;
        camera->SetPosition({ at[0] + std::sin(at[4]) * walked, at[1], at[2] + std::cos(at[4]) * walked });
        camera->SetRotation({ at[3], yaw, 0.0f });
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        AnimationSystem::Update(scene, dt);
        Environment::DriveCelestialLights(scene);
        TransformSystem::Update(scene);
        { DX_CPU_SCOPE("World"); world.Update(scene, device); }
        ParticleSystem::Update(scene, dt);
        environment.Update(scene, renderer);
        leaveOut();
        { DX_CPU_SCOPE("Render"); renderer.Render(*view, &scene, camera); }
        { DX_CPU_SCOPE("Present"); renderer.Present(); }
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
    };
    CpuProfiler::SetEnabled(true);
    if (firstLook)
    {
        renderer.NeverWaitForShaders();                            // as the programs do it: behind the loading bar until the first frame is there
        LoadProgress::HoldUntilDrawn("the scene");
        constexpr int kRound = 240;
        std::vector<std::pair<double, int>> times;
        const auto counts = [] { const auto s = RHI::ShaderBytecodeCache::GetStats(); return std::pair(s.compiled, s.read); };
        const auto before = counts();
        std::pair<uint32_t, uint32_t> first;
        uint64_t without = 0;
        for (int i = 0; i < kRound; ++i)
        {
            const auto start = std::chrono::steady_clock::now();
            frame(DirectX::XM_2PI * static_cast<float>(i) / kRound, 0.0f);
            LoadProgress::FrameDone();
            without += view->GetStats().shadersAwaited;
            times.push_back({ std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), i });
            if (i == 1) first = counts();
        }
        const auto after = counts();
        std::printf("first look: the first two frames %.0f and %.0f ms (%u shaders compiled, %u read)\n", times[0].first, times[1].first, first.first - before.first, first.second - before.second);
        std::sort(times.begin() + 2, times.end(), std::greater<>());
        std::printf("            then once round (%u compiled, %u read), the longest frames:", after.first - first.first, after.second - first.second);
        for (int i = 2; i < 12; ++i) std::printf(" %.0f", times[i].first);
        std::printf(" ms; the usual one %.1f ms; %llu draws had to do without their shader\n", times[times.size() / 2].first, static_cast<unsigned long long>(without));
        view.reset();
        renderer.Shutdown();
        return 0;
    }
    const auto t0 = std::chrono::steady_clock::now();
    frame(0.0f, 0.0f);
    CliffSystem::Finish(scene, device);              // (a game begins with the rock there too)
    for (int i = 0; i < warmUp; ++i) frame(0.0f, 0.0f);
    for (int i = 0; warmUp == 0 && (i < 60 || std::chrono::steady_clock::now() - t0 < std::chrono::seconds(4)); ++i) frame(0.0f, 0.0f);
    // (a driver starts with a quick version of a new shader and puts a better one in its place when that is ready: wait until it stops
    // getting faster)
    for (double before = 1e9, now = 1e8; warmUp == 0 && now < before * 0.97 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(40);)
    {
        std::vector<double> times;
        for (int i = 0; i < 40; ++i) { frame(0.0f, 0.0f); times.push_back(renderer.GetGpuTimings().totalMs); }
        before = now;
        now = Middle(times);
    }

    const auto memory = [&](const char* when)
    {
        const RHI::IGraphicsDevice::MemoryStats m = device->GetMemoryStats();
        std::printf("%-6s %u textures, %.0f MB; the card: %.0f of %.0f MB\n", when, m.textureCount, m.textureMemory / 1048576.0, m.inUse / 1048576.0, m.budget / 1048576.0);
        if (const TextureStreaming::Stats s = TextureStreaming::GetStats(); TextureStreaming::Enabled())
            std::printf("       streamed: %u pictures, %.0f of %.0f MB, %u in full, %u coarser than wanted, %u on their way; they may take %.0f MB\n", s.pictures, s.held / 1048576.0,
                        s.all / 1048576.0, s.whole, s.tooCoarse, s.loading, s.limit / 1048576.0);
    };
    memory("ready");

    // ---- the three parts
    struct Part { const char* name; float turn, walk; };         // a frame: radians, metres
    std::printf("%-6s %9s %7s %9s %9s   (%d x %d, %d frames each)\n", "", "frame ms", "fps", "GPU ms", "shadow", width, height, frames);
    for (const Part& part : { Part{ "still", 0.0f, 0.0f }, Part{ "turn", 0.012f, 0.0f }, Part{ "walk", 0.0f, 0.08f } })
    {
        if (!only.empty() && only != part.name) continue;
        number = 100000;                                         // (the same instant for every part and run: jitter, water, exposure)
        view->Cut();
        for (int i = 0; i < 15; ++i) frame(0.0f, 0.0f);
        const auto start = std::chrono::steady_clock::now();
        std::vector<std::pair<std::string, std::vector<double>>> gpu;
        std::vector<double> total, cpu;
        for (int i = 1; i <= frames; ++i)
        {
            frame(part.turn * static_cast<float>(i), part.walk * static_cast<float>(i));
            const GpuFrameTimings& t = renderer.GetGpuTimings();
            total.push_back(t.totalMs);
            for (const GpuScopeTiming& s : t.scopes)
            {
                auto it = std::find_if(gpu.begin(), gpu.end(), [&](const auto& g) { return g.first == s.name; });
                if (it == gpu.end()) it = gpu.insert(gpu.end(), { s.name, {} });
                it->second.push_back(s.ms);
            }
            for (const CpuProfiler::Entry& e : CpuProfiler::Frame()) if (std::string(e.name) == "Render") cpu.push_back(e.ms);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
        const auto shadow = std::find_if(gpu.begin(), gpu.end(), [](const auto& g) { return g.first == "shadow"; });
        std::printf("%-6s %9.2f %7.0f %9.2f %9.2f   CPU render %.2f ms, shadow draws %u of %u things\n", part.name, ms, 1000.0 / ms, Middle(total),
                    shadow == gpu.end() ? 0.0 : Middle(shadow->second), Middle(cpu), view->GetStats().shadowCasterDraws, view->GetStats().shadowCasterInstances);
        if (passes)
        {
            for (const auto& [name, times] : gpu) if (Middle(times) >= 0.005) std::printf("         %-28s %7.3f   quickest %7.3f\n", name.c_str(), Middle(times), Quickest(times));
            for (const CpuProfiler::Entry& e : CpuProfiler::Frame()) if (e.smoothedMs >= 0.05) std::printf("         CPU %*s%-24s %7.3f\n", e.depth * 2, "", e.name, e.smoothedMs);
        }
        if (std::vector<uint8_t> rgba; !pictures.empty() && device->ReadTexture(view->GetTexture(), 0, 0, rgba))
        {
            std::filesystem::create_directories(pictures);
            std::ofstream out(std::filesystem::path(pictures) / (std::string(part.name) + ".ppm"), std::ios::binary);
            out << "P6\n" << width << " " << height << "\n255\n";
            std::string rgb;
            rgb.reserve(rgba.size() / 4 * 3);
            for (size_t i = 0; i + 3 < rgba.size(); i += 4) rgb.append(reinterpret_cast<const char*>(&rgba[i]), 3);
            out << rgb;
        }
    }
    view.reset();
    renderer.Shutdown();
    return 0;
}
