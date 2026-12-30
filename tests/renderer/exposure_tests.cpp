// ============================================================================
// exposure_tests: automatic exposure, drawn and measured.
//   - a room comes out equally bright however strong its light is, glow, smoothing and sharpening included
//   - off, or with nothing to make up, the picture is the one without it, to the last bit
//   - what the shader measures and does over time is what auto_exposure_tests' arithmetic says
//   - a cut, another scene and the sky's arrival do not have to be got used to; a view may keep an exposure of its own
//
// exposure_tests --look <folder> <project folder> <scene, inside it> [<hour> ...]: the scene through its first camera at those hours, without
// and with it, as pictures (.ppm), and what was measured. exposure_tests --cost: what it takes, at 1920 x 1080.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "camera/Camera.h"
#include "renderer/Core/AutoExposure.h"
#include "renderer/Core/RenderView.h"
#include "renderer/Environment/EnvironmentBake.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneCamera.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include <DirectXPackedVector.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    int g_width = 480, g_height = 270;                  // 15 x 15 pixels to a cell of the small picture
    float g_time = 0.0f;

    struct Picture
    {
        std::vector<uint8_t> rgba;
        float Mean() const                              // of the light (the pictures here have the linear tone mapper)
        {
            double sum = 0;
            for (size_t i = 0; i < rgba.size(); i += 4)
            {
                const double v = rgba[i + 1] / 255.0;                        // (the display encoding is the exact sRGB curve)
                sum += v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            }
            return static_cast<float>(sum / (rgba.size() / 4));
        }
        void Save(const std::filesystem::path& file) const
        {
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << g_width << " " << g_height << "\n255\n";
            for (size_t i = 0; i < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
        }
    };
    // (0 or 1 for the same thing drawn twice: while the graphics card is busy, a rounding here and there falls the other way)
    int Most(const Picture& a, const Picture& b)
    {
        int most = 0;
        for (size_t i = 0; i < a.rgba.size(); ++i) most = std::max(most, std::abs(a.rgba[i] - b.rgba[i]));
        return most;
    }

    // Boxes before a wall, lit from all around only: twice the light is exactly twice the picture
    struct Room
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        RenderEnvironment environment;
        explicit Room(Renderer& r) : renderer(r)
        {
            view = r.CreateView("exposure");
            view->SetSize(g_width, g_height);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0, 0, 0);
            camera->SetProjectionParams(0.8f, static_cast<float>(g_width) / g_height, 0.1f, 200.0f);
            camera->SetPosition({ 0, 0, 6 });
            environment.ambientColor = { 1, 1, 1 };
            environment.toneMapper = ToneMapper::Linear;
            environment.bloom.enabled = false;
            environment.ambientOcclusion.enabled = false;
            environment.autoExposure.enabled = true;
            environment.autoExposure.strength = 1.0f;
            environment.autoExposure.brighten = environment.autoExposure.darken = 12.0f;
            Box({ 0, 0, -3 }, { 40, 40, 1 }, 0.2f);
            Box({ -1.2f, 0.4f, 0 }, { 1, 1, 1 }, 0.8f);
            Box({ 1.4f, -0.5f, 0 }, { 0.6f, 1.6f, 0.6f }, 0.04f);
        }
        void Box(XMFLOAT3 at, XMFLOAT3 size, float grey)
        {
            auto m = MaterialFactory::CreateLitMaterial("grey");
            m->SetDiffuseColor({ grey, grey, grey, 1 });
            m->SetRoughness(1.0f);
            m->SetSpecularLevel(0.0f);
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Box", 1.0f, m);
            e.Get<TransformComponent>().position = at;
            e.Get<TransformComponent>().scale = size;
        }
        Picture Draw(float light, float seconds = 0.0f)
        {
            environment.ambientIntensity = light;
            renderer.SetEnvironment(environment);
            renderer.SetTime(g_time += seconds);
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
            Picture p;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p.rgba);
            renderer.Present();
            return p;
        }
        // what the last picture did: read back without waiting, so it may take a moment (the pictures asked for in between change nothing)
        ExposureReading Reading(float light)
        {
            for (int i = 0; i < 8; ++i) { Draw(light); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
            const auto reading = view->GetAutoExposure();
            CHECK(reading.has_value());
            return reading.value_or(ExposureReading{});
        }
        // the small picture, from every pixel of the scene
        std::vector<float> Cells()
        {
            std::vector<uint8_t> raw;
            renderer.GetDevice()->ReadTexture(view->GetHdrTexture(), 0, 0, raw);
            const auto* half = reinterpret_cast<const PackedVector::HALF*>(raw.data());
            std::vector<float> cells(static_cast<size_t>(AutoExposure::kCellsX) * AutoExposure::kCellsY);
            const int w = g_width / AutoExposure::kCellsX, h = g_height / AutoExposure::kCellsY;
            for (int y = 0; y < AutoExposure::kCellsY * h; ++y)
                for (int x = 0; x < AutoExposure::kCellsX * w; ++x)
                {
                    const auto* p = half + (static_cast<size_t>(y) * g_width + x) * 4;
                    const float luminance = 0.2126f * PackedVector::XMConvertHalfToFloat(p[0]) + 0.7152f * PackedVector::XMConvertHalfToFloat(p[1]) + 0.0722f * PackedVector::XMConvertHalfToFloat(p[2]);
                    cells[static_cast<size_t>(y / h) * AutoExposure::kCellsX + x / w] += std::log2(std::max(luminance, 1e-6f)) / (w * h);
                }
            return cells;
        }
    };

    int LookAt(Renderer& renderer, const std::filesystem::path& folder, const std::string& project, const std::string& sceneFile, std::vector<float> hours)
    {
        std::filesystem::create_directories(folder);
        std::filesystem::current_path(project);
        const auto device = renderer.GetDevice();
        std::ostringstream text;
        text << std::ifstream(sceneFile, std::ios::binary).rdbuf();
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const auto shared = ModelLoader::MakeShared();
        const auto reader = [&] { return MakeModelLoaderFunction([device] { return device; }, shared); };
        importer.SetLoadFunction(reader());
        importer.LoadInBackground({ reader(), reader() });
        EngineAssetBridge bridge(device, models, importer, log, std::filesystem::current_path().generic_string());
        Scene scene;
        const auto loaded = SceneSerializer::Load(text.str(), scene, bridge);
        importer.LoadInBackground({});
        if (!loaded.ok) { std::printf("%s\n", loaded.error.c_str()); return 1; }

        auto camera = std::make_shared<Camera>();
        camera->SetProjectionParams(1.0f, static_cast<float>(g_width) / g_height, 0.1f, 2000.0f);
        WorldSystems world;
        EnvironmentSync sync;
        TransformSystem::Update(scene);
        for (auto [e, t, c] : scene.Registry().view<TransformComponent, CameraComponent>().each()) { SceneCamera::Apply(scene.Wrap(e), *camera); break; }
        if (hours.empty()) hours = { 12.0f, 17.6f, 19.0f, 23.0f };
        for (const float hour : hours)
        {
            SceneEnvironment look = scene.GetEnvironment();
            if (!look.dayNight) Environment::EnsureCelestialLights(scene);
            Environment::SetTimeOfDay(look, hour);
            for (const bool on : { false, true })
            {
                look.autoExposure.enabled = on;
                scene.SetEnvironment(look);
                Environment::DriveCelestialLights(scene);
                auto view = renderer.CreateView("look");
                view->SetSize(g_width, g_height);
                view->SetClearColor(0.0013f, 0.0025f, 0.0066f);
                Picture p;
                for (int i = 0; i < 400; ++i)
                {
                    sync.Update(scene, renderer);
                    if (sync.IsBuilding()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
                    TransformSystem::Update(scene);
                    world.Update(scene, device);
                    camera->GetViewMatrix4X4();
                    camera->GetProjection4X4();
                    renderer.SetTime(g_time += 1.0f / 60.0f);
                    renderer.Render(*view, &scene, camera);
                    renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p.rgba);
                    renderer.Present();
                    static int drawn = 0;
                    if (++drawn % 12 == 0) break;                     // the smoothing gathers its samples
                }
                const std::string name = std::filesystem::path(sceneFile).stem().string() + "_" + std::to_string(static_cast<int>(hour * 10)) + (on ? "_auto" : "_fixed");
                p.Save(folder / (name + ".ppm"));
                if (const auto r = view->GetAutoExposure()) std::printf("%s: measured %.2f (%.3f), %+.2f stops\n", name.c_str(), r->light, std::exp2(r->light), r->stops);
            }
        }
        return 0;
    }

    int Cost(Renderer& renderer)
    {
        g_width = 1920; g_height = 1080;
        renderer.SetVSync(false);
        renderer.SetGpuProfilingEnabled(true);
        Room room(renderer);
        for (int i = 0; i < 400; ++i)
        {
            renderer.SetTime(g_time += 0.016f);
            room.environment.ambientIntensity = 1.0f;
            renderer.SetEnvironment(room.environment);
            TransformSystem::Update(room.scene);
            room.camera->GetViewMatrix4X4();
            room.camera->GetProjection4X4();
            renderer.Render(*room.view, &room.scene, room.camera);
            renderer.Present();
        }
        const GpuFrameTimings& gpu = renderer.GetGpuTimings();
        for (const GpuScopeTiming& s : gpu.scopes) std::printf("  %-28s %7.3f ms\n", s.name.c_str(), s.avgMs);
        return 0;
    }
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::vector<std::string> args(argv + 1, argv + argc);
    const bool look = args.size() >= 4 && args[0] == "--look", cost = !args.empty() && args[0] == "--cost";
    const std::filesystem::path folder = look ? std::filesystem::absolute(args[1]) : std::filesystem::path();
    const std::string project = look ? std::filesystem::absolute(args[2]).string() : std::string();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "exposure test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    if (look)
    {
        std::vector<float> hours;
        for (size_t i = 4; i < args.size(); ++i) hours.push_back(std::stof(args[i]));
        g_width = 960; g_height = 540;
        return LookAt(renderer, folder, project, args[3], hours);
    }
    if (cost) return Cost(renderer);

    const auto device = renderer.GetDevice();
    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;
    if (SUCCEEDED(static_cast<ID3D11Device*>(device->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said)))) { said->SetMessageCountLimit(100000); said->ClearStoredMessages(); }

    // ---- the same picture in any light. Also with the passes that work in exposed light: a glow with a threshold, temporal anti-aliasing
    for (const bool everything : { false, true })
    {
        Room room(renderer);
        if (everything)
        {
            room.environment.bloom = { true, 0.3f, 0.3f, 0.8f };
            room.environment.antiAliasing.sharpness = 1.0f;
            room.view->SetAntiAliasing(AntiAliasing::Temporal);
        }
        const auto settled = [&](float light)
        {
            room.view->SetSize(g_width + 8, g_height); room.Draw(light);         // another size: the smoothing starts over
            room.view->SetSize(g_width, g_height);
            Picture p;
            for (int i = 0; i < (everything ? 9 : 1); ++i) p = room.Draw(light, 100.0f);
            return p;
        };
        const Picture usual = settled(1.0f);
        std::printf("%s: average %.3f;", everything ? "with glow and smoothing" : "plain", usual.Mean());
        CHECK(usual.Mean() > 0.1f && usual.Mean() < 0.3f);
        for (const float light : { 0.02f, 0.3f, 16.0f })
        {
            const int off = Most(settled(light), usual);
            std::printf(" %g times the light: %d of 255 off;", light, off);
            CHECK(off <= 3);
        }
        std::printf("\n");
    }

    // ---- off is off
    {
        Room room(renderer);
        room.environment.bloom.enabled = true;
        room.environment.autoExposure.enabled = false;
        const Picture without = room.Draw(0.5f);
        CHECK(!room.view->GetAutoExposure());
        room.environment.autoExposure.enabled = true;
        room.environment.autoExposure.strength = 0.0f;
        CHECK(Most(room.Draw(0.5f), without) <= 1);
        room.environment.autoExposure.strength = 1.0f;
        CHECK(Most(room.Draw(0.5f, 100.0f), without) > 5);
        room.view->SetFixedExposure(0.0f);                                       // this view alone does not take part
        CHECK(Most(room.Draw(0.5f), without) <= 1 && !room.view->GetAutoExposure());
        room.view->SetFixedExposure(std::nullopt);
        // what is set by hand comes on top: one stop more is twice the light
        room.environment.bloom.enabled = false;
        room.environment.exposureEV = -1.0f;
        const float darker = room.Draw(0.5f).Mean();
        room.environment.exposureEV = 0.0f;
        CHECK(std::fabs(room.Draw(0.5f).Mean() / darker - 2.0f) < 0.05f);
    }

    // ---- the shader measures what the arithmetic says, whatever is ignored
    for (const bool middle : { false, true })
        for (const float ignore : { 0.0f, 0.1f, 0.4f })
        {
            Room room(renderer);
            room.environment.autoExposure.middle = middle;
            room.environment.autoExposure.ignoreDarkest = room.environment.autoExposure.ignoreBrightest = ignore;
            const ExposureReading got = room.Reading(0.4f);
            const ExposureConstants c = AutoExposure::MakeConstants(room.environment.autoExposure, 0.0f, false);
            const float light = AutoExposure::MeasuredLight(room.Cells(), c);
            if (std::fabs(got.light - light) > 0.05f || std::fabs(got.stops - AutoExposure::WantedStops(light, c)) > 0.05f)
                std::printf("middle %d, ignoring %.1f: light %.3f, should %.3f; stops %.3f\n", middle, ignore, got.light, light, got.stops);
            CHECK(std::fabs(got.light - light) < 0.05f && std::fabs(got.stops - AutoExposure::WantedStops(light, c)) < 0.05f);
        }

    // ---- over time: the light goes on and off, and the eye follows as the arithmetic does
    {
        Room room(renderer);
        room.environment.autoExposure.brighten = 2.0f;
        float stops = room.Reading(0.4f).stops;
        const float before = stops;
        double worst = 0;
        for (const float light : { 6.0f, 0.01f })
        {
            room.Draw(light);                                                    // (no time has passed: nothing changes yet)
            const ExposureReading now = room.Reading(light);
            CHECK(std::fabs(now.stops - stops) < 0.03f);
            stops = now.stops;
            for (int i = 0; i < 5; ++i)
            {
                const ExposureConstants c = AutoExposure::MakeConstants(room.environment.autoExposure, 0.1f, true);
                stops = AutoExposure::AdaptedStops(stops, AutoExposure::WantedStops(now.light, c), c);
                room.Draw(light, 0.1f);
            }
            const float got = room.Reading(light).stops;
            std::printf("%s light: %.2f stops half a second later, should %.2f\n", light > 1 ? "in bright" : "in dim", got, stops);
            worst = std::max(worst, static_cast<double>(std::fabs(got - stops)));
        }
        CHECK(worst < 0.03 && before != stops);

        // a cut to another place is not something to get used to; nor is a small step
        const float used = room.Reading(6.0f).stops;
        room.camera->SetPosition({ 0, 0, 6.2f });
        CHECK(std::fabs(room.Reading(6.0f).stops - used) < 1e-4f);
        room.camera->SetPosition({ 0, 0, 80 });
        ExposureReading there = room.Reading(6.0f);
        const ExposureConstants c = AutoExposure::MakeConstants(room.environment.autoExposure, 0, false);
        CHECK(std::fabs(there.stops - AutoExposure::WantedStops(there.light, c)) < 1e-3f && std::fabs(there.stops - used) > 0.5f);

        // a near one is not to be seen from outside: whoever does it says so. The same for another scene in the same Scene, another camera
        const auto isUsedTo = [&](float light)
        {
            const ExposureReading r = room.Reading(light);
            return std::fabs(r.stops - AutoExposure::WantedStops(r.light, c)) < 1e-3f;
        };
        room.camera->SetPosition({ 0, 0, 6 });                                // (a far jump: there at once)
        CHECK(isUsedTo(6.0f) && !isUsedTo(0.4f));
        room.camera->Cut();
        CHECK(isUsedTo(0.4f) && !isUsedTo(6.0f));
        renderer.CutViews();
        CHECK(isUsedTo(6.0f) && !isUsedTo(0.4f));
        renderer.RestartExposure();
        CHECK(isUsedTo(0.4f) && !isUsedTo(6.0f));
        renderer.CutViews();
        CHECK(isUsedTo(6.0f));
        room.camera = std::make_shared<Camera>(*room.camera);
        CHECK(isUsedTo(0.4f) && !isUsedTo(6.0f));

        // a view that was not drawn for a minute is used to the light when it comes back: time went on
        renderer.SetTime(g_time += 60.0f);
        auto other = renderer.CreateView("other");
        other->SetSize(64, 64);
        renderer.Render(*other, &room.scene, room.camera);
        renderer.Present();
        CHECK(isUsedTo(6.0f));

        // nor is the sky's first appearance (it is baked while the scene is already drawn)
        room.Draw(0.01f);
        EnvBake::ProceduralSky sky;
        renderer.SetEnvironmentMap(EnvironmentMap::Bake(*device, EnvBake::MakeProceduralSky(sky, 32), "sky"));
        there = room.Reading(0.01f);
        CHECK(std::fabs(there.stops - AutoExposure::WantedStops(there.light, c)) < 1e-3f);
        renderer.SetEnvironmentMap(nullptr);
    }

    // ---- a glaring edge that moves, darkened: the temporal filter overshoots there, and no pixel may turn black. (More than a half float holds
    // becomes infinite, and so black, on some graphics cards; others store the largest number, and there this cannot fail.)
    {
        Room room(renderer);
        room.view->SetAntiAliasing(AntiAliasing::Temporal);
        room.environment.antiAliasing.sharpness = 0.0f;                       // (sharpening draws a dark line around it)
        room.environment.autoExposure.enabled = false;
        room.environment.exposureEV = -2.0f;
        auto lamp = MaterialFactory::CreateUnlitMaterial("lamp");
        lamp->SetDiffuseColor({ 1, 1, 1, 1 });
        lamp->SetEmissiveColor({ 1, 1, 1, 1 });
        lamp->SetEmissiveIntensity(4000.0f);
        Entity e = SceneFactory::CreateCube(room.scene, device, "Lamp", 1.0f, lamp);
        e.Get<TransformComponent>().position = { 0, 0, 1 };
        int dark = 0;
        for (int i = 0; i < 30; ++i)
        {
            room.camera->SetPosition({ 0.0037f * i, 0.0021f * i, 6 });
            const Picture p = room.Draw(1.0f, 0.016f);
            for (int y = g_height / 2 - 45; y < g_height / 2 + 45; ++y)           // the lamp, about 70 pixels wide, and the grey wall around it
                for (int x = g_width / 2 - 45; x < g_width / 2 + 45; ++x) dark += p.rgba[(static_cast<size_t>(y) * g_width + x) * 4 + 1] < 4;
        }
        if (dark) std::printf("%d black pixels at a glaring edge\n", dark);
        CHECK(dark == 0);
    }

    // ---- a light that is no number does not blind the picture, now or later
    {
        Room room(renderer);
        room.Draw(std::numeric_limits<float>::quiet_NaN());
        room.Draw(0.4f, 100.0f);
        const ExposureReading after = room.Reading(0.4f);
        CHECK(std::isfinite(after.stops) && std::isfinite(after.light) && room.Draw(0.4f).Mean() > 0.1f);
    }

    if (said)
    {
        int warnings = 0;
        for (UINT64 i = 0; i < said->GetNumStoredMessages(); ++i)
        {
            SIZE_T size = 0;
            said->GetMessage(i, nullptr, &size);
            std::vector<uint8_t> bytes(size);
            auto* message = reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
            if (FAILED(said->GetMessage(i, message, &size)) || message->Severity > D3D11_MESSAGE_SEVERITY_WARNING) continue;
            if (warnings++ < 5) std::printf("FAIL the debug layer: %s\n", message->pDescription);
        }
        CHECK(warnings == 0);
    }
    for (const auto& error : renderer.GetShaderCache()->GetErrors()) { std::printf("shader error: %s\n", error.message.c_str()); ++fails; }
    renderer.Shutdown();
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("exposure tests passed\n");
    return 0;
}
