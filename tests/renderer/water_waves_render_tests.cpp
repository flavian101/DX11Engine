// The waves of water in rendered pictures (Water.ps.hlsl): a sea at its shore and out to the horizon, a lake, a river with rapids.
// And waves with a height (WaterWavesComponent, WaterWaves.vs.hlsl): the surface stands in the picture where WaterWaves::LiftAt says, without a gap.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
//     water_waves_render_tests --look <folder> [place]    pictures of each
//     water_waves_render_tests --cost [place]             what the water of each costs on the graphics card, 1920 x 1080
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/environment/EnvironmentBake.h"
#include "renderer/environment/EnvironmentMap.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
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
#include <fstream>
#include <functional>
#include <vector>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    using Pixels = std::vector<uint8_t>;

    // How high the ground is at (x, z), 256 x 256 m round the middle
    using Ground = float (*)(float x, float z);
    float Bumps(float x, float z) { return 0.35f * std::sin(x * 0.31f + 1.3f * std::sin(z * 0.17f)) + 0.25f * std::sin(z * 0.43f + x * 0.11f); }
    float Shore(float x, float z) { return std::clamp((-z - 8.0f + 5.0f * std::sin(x * 0.06f)) * 0.07f, -14.0f, 4.0f) + 0.4f * Bumps(x, z); }
    float Hollow(float x, float z) { return std::min(std::hypot(x, z) * 0.085f - 5.0f, 3.0f) + Bumps(x, z); }
    // runs down towards +z: calm, a riffle, calm again, rapids, calm
    float Valley(float x, float z)
    {
        const auto step = [](float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
        const float down = 9.0f - (z + 100.0f) * 0.012f - 1.4f * step((z + 40.0f) / 22.0f) - 4.0f * step((z - 25.0f) / 24.0f);
        return down + std::min(std::fabs(x) * 0.10f, 6.0f) + 0.3f * Bumps(x, z);
    }

    struct Place
    {
        const char* name;
        Ground ground;
        WaterKind kind;
        float level;
        XMFLOAT3 eye;                                    // over the water's level (a river: over the ground there)
        float pitch, yaw;
        const char* waves = nullptr;                     // with a height: one of WaveKinds
    };
    constexpr Place kPlaces[] = {
        { "sea shore",  Shore,  WaterKind::Sea,   0.0f, { 0.0f, 2.2f, -13.0f }, -0.20f, 0.5f },
        { "open sea",   Shore,  WaterKind::Sea,   0.0f, { 0.0f, 3.0f, 60.0f },  -0.16f, 0.4f },
        { "sea above",  Shore,  WaterKind::Sea,   0.0f, { 0.0f, 30.0f, -20.0f }, -0.50f, 0.3f },
        { "lake",       Hollow, WaterKind::Lake,  0.0f, { 0.0f, 1.8f, -46.0f }, -0.16f, 0.2f },
        { "river",      Valley, WaterKind::River, 0.0f, { 4.0f, 1.8f, -78.0f }, -0.26f, -0.25f },
        { "riffle",     Valley, WaterKind::River, 0.0f, { 3.5f, 1.7f, -46.0f }, -0.32f, -0.30f },
        { "rapids",     Valley, WaterKind::River, 0.0f, { 4.5f, 1.9f, 22.0f },  -0.32f, -0.45f },
        { "lake breeze",  Hollow, WaterKind::Lake, 0.0f, { 0.0f, 1.8f, -46.0f },  -0.16f, 0.2f, "Lake breeze" },
        { "waves",        Shore,  WaterKind::Sea,  0.0f, { 0.0f, 3.0f, 60.0f },   -0.12f, 0.4f, "Sea" },
        { "waves shore",  Shore,  WaterKind::Sea,  0.0f, { 0.0f, 2.2f, -13.0f },  -0.16f, 0.5f, "Sea" },
        { "swell",        Shore,  WaterKind::Sea,  0.0f, { 0.0f, 4.0f, 90.0f },   -0.12f, 0.4f, "Long swell" },
        { "rough sea",    Shore,  WaterKind::Sea,  0.0f, { 0.0f, 5.0f, 110.0f },  -0.12f, 0.2f, "Rough sea" },
        { "storm",        Shore,  WaterKind::Sea,  0.0f, { 0.0f, 9.0f, 125.0f },  -0.12f, 0.2f, "Storm" },
        { "waves above",  Shore,  WaterKind::Sea,  0.0f, { 0.0f, 45.0f, 20.0f },  -0.45f, 0.3f, "Rough sea" },
    };

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        RenderEnvironment environment;
        WaterBodies bodies;
        WaterWaves waves;
        Entity water;
        int width, height;
        float time = 100.0f;

        Stage(Renderer& r, const Place& place, int w, int h) : renderer(r), width(w), height(h)
        {
            view = r.CreateView("waves");
            view->SetSize(w, h);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0.45f, 0.6f, 0.85f);
            environment.bloom.enabled = false;
            environment.shading.waterMirrorSteps = 8;            // (off by default; a wave must not mirror the bed)
            scene.CreateEntity("nothing");
            SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.35f, -0.45f, -0.8f }, { 1.0f, 0.95f, 0.86f }, 3.0f);
            const auto device = r.GetDevice();
            auto grass = MaterialFactory::CreateLitMaterial("ground");
            grass->SetDiffuseColor(place.kind == WaterKind::Sea ? XMFLOAT4{ 0.52f, 0.44f, 0.30f, 1 } : XMFLOAT4{ 0.20f, 0.24f, 0.10f, 1 });
            grass->SetRoughness(0.95f);
            Entity ground = SceneFactory::CreateTerrain(scene, device, "ground", TerrainEditing::FlatSettings(257, 257, 1.0f), grass);
            TransformSystem::Update(scene);
            TerrainEditing::MakeSculptable(scene, ground);
            Heightfield& field = *ground.Get<TerrainComponent>().heightfield;
            for (uint32_t row = 0; row < field.Rows(); ++row)
                for (uint32_t column = 0; column < field.Columns(); ++column) field.At(column, row) = place.ground(column - 128.0f, row - 128.0f);
            TerrainEditing::Publish(scene, ground, { 0, 0, field.Columns() - 1, field.Rows() - 1 }, device);
            TransformSystem::Update(scene);
            switch (place.kind)
            {
            case WaterKind::Sea:  water = TerrainWater::CreateSea(scene, place.level, 1500.0f, device); break;
            case WaterKind::Lake: water = TerrainWater::CreateLake(scene, 0.0f, 0.0f, place.level, device); break;
            default:
                water = TerrainWater::CreateRiver(scene, { { 0, 0, -115 }, { 3, 0, -60 }, { -2, 0, 0 }, { 2, 0, 60 }, { 0, 0, 115 } }, device);
            }
            TransformSystem::Update(scene);
            if (place.waves)
                for (const WaveKind& kind : WaveKinds())
                    if (std::string(kind.name) == place.waves) water.Add<WaterWavesComponent>().settings = kind.settings;
            bodies.Update(scene, device);
            camera->SetProjectionParams(0.9f, static_cast<float>(w) / h, 0.1f, 2000.0f);
            const float from = place.kind == WaterKind::River ? place.ground(place.eye.x, place.eye.z) : place.level;
            camera->SetPosition({ place.eye.x, from + place.eye.y, place.eye.z });
            camera->SetRotation({ place.pitch, XM_PI + place.yaw, 0 });        // (0 looks towards -z)
        }
        WaterComponent& Look() { return water.Get<WaterComponent>(); }
        void Show()
        {
            renderer.SetEnvironment(environment);
            renderer.SetTime(time);
            TransformSystem::Update(scene);
            bodies.Update(scene, renderer.GetDevice());
            waves.Update(scene, time - waves.Clock());
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
        }
        Pixels Draw()
        {
            Show();
            Pixels p;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p);
            renderer.Present();
            p.resize(static_cast<size_t>(width) * height * 4);
            return p;
        }
        void Save(const std::filesystem::path& file)
        {
            const Pixels p = Draw();
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << width << " " << height << "\n255\n";
            for (size_t i = 0; i < p.size(); i += 4) out.write(reinterpret_cast<const char*>(&p[i]), 3);
        }
    };

    void Sky(Renderer& renderer)
    {
        EnvBake::ProceduralSky sky;
        sky.sunRadiance = 0.0f;
        renderer.SetEnvironmentMap(EnvironmentMap::Bake(*renderer.GetDevice(), EnvBake::MakeProceduralSky(sky, 128), "test sky"));
    }

    int LookAt(Renderer& renderer, const std::filesystem::path& folder, const std::string& only)
    {
        std::filesystem::create_directories(folder);
        for (const Place& place : kPlaces)
        {
            if (!only.empty() && only != place.name) continue;
            Stage s(renderer, place, 1280, 720);
            s.view->SetAntiAliasing(AntiAliasing::Temporal);
            for (int i = 0; i < 24; ++i) { s.time += 1.0f / 60.0f; s.Draw(); }
            s.Save(folder / (std::string(place.name) + ".ppm"));
        }
        return 0;
    }

    int Cost(Renderer& renderer, const std::string& only)
    {
        renderer.SetVSync(false);
        renderer.SetGpuProfilingEnabled(true);
        for (const Place& place : kPlaces)
        {
            if (!only.empty() && only != place.name) continue;
            Stage s(renderer, place, 1920, 1080);
            // In turns with the same water without a height, a few frames each, and the middle of them all: the card changes its speed as it likes.
            WaveSettings settings;
            for (const WaveKind& kind : WaveKinds()) if (place.waves && std::string(kind.name) == place.waves) settings = kind.settings;
            std::vector<float> took[2];
            for (int round = 0; round < (place.waves ? 32 : 16); ++round)
            {
                const bool flat = place.waves && round % 2 == 1;
                if (flat) s.water.Remove<WaterWavesComponent>();
                else if (place.waves) s.water.Has<WaterWavesComponent>() ? s.water.Get<WaterWavesComponent>().settings = settings : s.water.Add<WaterWavesComponent>().settings = settings;
                for (int i = 0; i < 24; ++i)
                {
                    s.time += 1.0f / 60.0f;
                    s.Show();
                    renderer.Present();
                    if (round < 4 || i < 8) continue;                    // (warm, and past the frames that are still on their way)
                    for (const GpuScopeTiming& scope : renderer.GetGpuTimings().scopes) if (scope.name == "transparent") took[flat].push_back(scope.ms);
                }
            }
            const auto middle = [](std::vector<float>& v) { if (v.empty()) return 0.0f; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
            const float with = middle(took[0]);
            std::printf("  %-12s %7.3f ms on the graphics card", place.name, with);
            if (place.waves) { const float without = middle(took[1]); std::printf(", %7.3f without a height: %+.3f", without, with - without); }
            std::printf("\n");
        }
        return 0;
    }

    // the share of the pixels that differ by 'least' or more, 0..1
    float Differ(const Pixels& a, const Pixels& b, int least)
    {
        size_t count = 0;
        for (size_t i = 0; i < a.size(); i += 4)
            count += std::max({ std::abs(a[i] - b[i]), std::abs(a[i + 1] - b[i + 1]), std::abs(a[i + 2] - b[i + 2]) }) >= least;
        return static_cast<float>(count) * 4.0f / static_cast<float>(a.size());
    }
}

namespace
{
    float Flat(float, float) { return -4.0f; }

    // (Close by, as one looks at a crate on it: further away the grid is coarser, water_waves_tests TestDrawnHeight.)
    // Small plates in the air, seen from straight above: what lies 2 cm over the surface looks the same with and without the water, what lies 2 cm under it does not.
    void TestStandsWhereItSays(Renderer& renderer)
    {
        for (const char* kind : { "Lake breeze", "Sea", "Rough sea" })
        {
            constexpr int kSize = 512, kAcross = 9;
            constexpr float kApart = 1.1f, kUp = 12.0f;
            Stage s(renderer, { "plates", Flat, WaterKind::Sea, 0.0f, { 0.0f, kUp, 0.0f }, 0.0f, 0.0f, kind }, kSize, kSize);
            s.camera->SetProjectionParams(0.9f, 1.0f, 0.1f, 100.0f);
            s.view->SetAntiAliasing(AntiAliasing::Off);          // (nothing of the picture before)
            s.camera->SetPosition({ 0.0f, kUp, 0.0f });
            s.camera->SetRotation({ -1.5f, 0.0f, 0.0f });
            auto look = MaterialFactory::CreateUnlitMaterial("plate");
            look->SetDiffuseColor({ 0.4f, 0.1f, 0.05f, 1.0f });
            s.Look().opacity = 1.0f; s.Look().clarity = 0.05f; s.Look().shoreFoam = 0.0f;         // two centimetres of it are to be seen
            std::vector<Entity> plates;
            for (int i = 0; i < kAcross * kAcross; ++i)
            {
                Entity e = SceneFactory::CreateCube(s.scene, renderer.GetDevice(), "plate", 1.0f, look);
                e.Get<TransformComponent>().scale = { 0.16f, 0.002f, 0.16f };
                plates.push_back(e);
            }
            int wrong[2] = {}, asked = 0;
            for (int t = 0; t < 4; ++t)
            {
                s.time += 1.7f;
                s.Show();                                    // the waves at that time
                for (const int over : { 1, 0 })
                {
                    for (int i = 0; i < kAcross * kAcross; ++i)
                    {
                        TransformComponent& at = plates[i].Get<TransformComponent>();
                        at.position.x = (i % kAcross - kAcross / 2) * kApart;
                        at.position.z = (i / kAcross - kAcross / 2) * kApart;
                        at.position.y = WaterWaves::LiftAt(s.water, at.position.x, at.position.z) + (over ? 0.021f : -0.021f);
                        at.MarkDirty();
                    }
                    s.water.Get<MeshRendererComponent>().visible = true;
                    s.Draw();
                    const Pixels with = s.Draw();
                    s.water.Get<MeshRendererComponent>().visible = false;
                    s.Draw();
                    const Pixels without = s.Draw();
                    if (char* to = nullptr; t == 0 && _dupenv_s(&to, nullptr, "PLATES") == 0 && to) { s.Save(std::string(to) + (over ? "/over.ppm" : "/under.ppm")); std::free(to); }
                    const XMFLOAT4X4 view = s.camera->GetViewMatrix4X4(), projection = s.camera->GetProjection4X4();
                    for (Entity plate : plates)
                        {
                            XMFLOAT3 at;
                            XMStoreFloat3(&at, XMVector3TransformCoord(XMLoadFloat3(&plate.Get<TransformComponent>().position), XMLoadFloat4x4(&view) * XMLoadFloat4x4(&projection)));
                            const int px = static_cast<int>((at.x * 0.5f + 0.5f) * kSize), py = static_cast<int>((0.5f - at.y * 0.5f) * kSize);
                            if (px < 0 || py < 0 || px >= kSize || py >= kSize) continue;                   // (off the picture: 'asked' says so)
                            const size_t i = (static_cast<size_t>(py) * kSize + px) * 4;
                            if (without[i] < without[i + 2] + 20) continue;                                 // no plate there: the test is wrong
                            const int off = std::max({ std::abs(with[i] - without[i]), std::abs(with[i + 1] - without[i + 1]), std::abs(with[i + 2] - without[i + 2]) });
                            if (over ? off > 2 : off <= 2)
                            {
                                ++wrong[over];
                                std::printf("  %s, time %.1f, pixel %d %d: (%d %d %d) with the water, (%d %d %d) without\n", over ? "over" : "under", s.time, px, py,
                                            with[i], with[i + 1], with[i + 2], without[i], without[i + 1], without[i + 2]);
                            }
                            ++asked;
                        }
                }
            }
            std::printf("%-12s %d plates: %d of those 2 cm over the water are wet, %d of those 2 cm under it are dry\n", kind, asked, wrong[1], wrong[0]);
            CHECK(asked == 8 * kAcross * kAcross && wrong[0] == 0 && wrong[1] == 0);
        }
    }

    // Glowing ground under water nothing can be seen through: where it shows, there is a gap in the surface.
    void TestNoGaps(Renderer& renderer)
    {
        Stage s(renderer, { "gaps", Flat, WaterKind::Sea, 0.0f, { 0.0f, 6.0f, 0.0f }, -0.35f, 0.0f, "Rough sea" }, 1280, 720);
        auto glow = MaterialFactory::CreateUnlitMaterial("glow");
        glow->SetDiffuseColor({ 1.0f, 0.0f, 0.0f, 1.0f });
        for (auto [id, terrain, renders] : s.scene.Registry().view<TerrainComponent, MeshRendererComponent>().each()) renders.materials = { glow };
        s.Look().opacity = 1.0f; s.Look().clarity = 0.05f; s.Look().shoreFoam = 0.0f; s.Look().whiteWater = 0.0f;
        size_t red = 0, seen = 0;
        for (const float up : { 6.0f, 20.0f, 60.0f })
            for (int i = 0; i < 12; ++i)
            {
                s.camera->SetPosition({ i * 3.7f - 20.0f, up, i * -2.9f });
                s.camera->SetRotation({ -0.25f - 0.05f * (i % 4), XM_PI + i * 0.52f, 0.0f });
                s.time += 0.37f;
                const Pixels p = s.Draw();
                for (size_t k = 0; k < p.size(); k += 4) { red += p[k] > p[k + 2] + 40 && p[k] > p[k + 1] + 40; ++seen; }
            }
        std::printf("gaps: %zu of %zu pixels show the ground\n", red, seen);
        CHECK(red == 0);
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path folder = argc >= 3 ? std::filesystem::absolute(argv[2]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "water waves test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    Sky(renderer);
    if (argc >= 3 && std::string(argv[1]) == "--look") return LookAt(renderer, folder, argc >= 4 ? argv[3] : "");
    if (argc >= 2 && std::string(argv[1]) == "--cost") return Cost(renderer, argc >= 3 ? argv[2] : "");

    // (--moves, --plates, --gaps: one part only)
    for (const Place& place : kPlaces)
    {
        if (argc >= 2 && std::strcmp(argv[1], "--moves") != 0) break;
        Stage s(renderer, place, 640, 360);
        s.view->SetAntiAliasing(AntiAliasing::Off);
        s.Draw();
        const Pixels a = s.Draw();
        s.time += 0.4f;
        const Pixels b = s.Draw();
        const float moves = Differ(a, b, 3);
        // with the clock, and with nothing else. (The dither of the finished picture, Tonemap.ps.hlsl, rounds another way for a few frames now and
        // then, by a step or two in a few pixels: the very same picture comes twice within a few tries.)
        std::vector<Pixels> before{ b };
        bool same = false;
        for (int i = 0; i < 12 && !same; ++i)
        {
            Pixels next = s.Draw();
            same = std::find(before.begin(), before.end(), next) != before.end();
            CHECK(Differ(b, next, 3) == 0.0f);
            before.push_back(std::move(next));
        }
        CHECK(same);
        // no strength, no foam: a mirror that stands still
        s.Look().rippleStrength = 0.0f; s.Look().shoreFoam = 0.0f; s.Look().whiteWater = 0.0f;
        if (place.waves) s.water.Get<WaterWavesComponent>().settings.height = 0.0f;
        s.Draw();
        const Pixels c = s.Draw();
        s.time += 0.4f;
        const float still = Differ(c, s.Draw(), 3);
        std::printf("%-10s %4.1f %% of the picture moves, %.2f %% without strength\n", place.name, moves * 100.0f, still * 100.0f);
        CHECK(moves > 0.03f && still == 0.0f);
        bool odd = false;                                 // (a broken number is black or white in a picture)
        size_t black = 0;
        for (size_t i = 0; i < a.size(); i += 4) black += a[i] + a[i + 1] + a[i + 2] == 0;
        odd = black > 0;
        CHECK(!odd);
    }
    if (argc < 2 || std::strcmp(argv[1], "--plates") == 0) TestStandsWhereItSays(renderer);
    if (argc < 2 || std::strcmp(argv[1], "--gaps") == 0) TestNoGaps(renderer);
    std::printf(fails ? "%d check(s) failed\n" : "all water wave render tests passed\n", fails);
    return fails ? 1 : 0;
}
