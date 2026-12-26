// Bodies of water in a landscape, as somebody meets them: a stream and a river between trees, a lake that mirrors its far bank, falls high and low.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
//     water_bodies_render_tests --look <folder> [place]    a picture of each
//     water_bodies_render_tests --film <folder> <place>    twelve pictures, a tenth of a second apart
//     water_bodies_render_tests --cost [place]             what the water of each costs on the graphics card, 1920 x 1080
//     (--plain as the last one: without the banks in the mirror, as the engine starts)
#include "assets/AssetNames.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/environment/EnvironmentBake.h"
#include "renderer/environment/EnvironmentMap.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageLoader.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/water/TerrainWater.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    using Pixels = std::vector<uint8_t>;

    // ---- the ground, 256 x 256 m round the middle; what runs, runs towards +z
    using Ground = float (*)(float x, float z);
    float Step(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
    float Bumps(float x, float z) { return 0.5f * std::sin(x * 0.13f + 1.3f * std::sin(z * 0.07f)) + 0.35f * std::sin(z * 0.19f + x * 0.05f) + 0.15f * std::sin(x * 0.61f + z * 0.47f); }
    float Sides(float x, float gentle) { return std::min(std::max(std::fabs(x) - 4.0f, 0.0f) * gentle, 16.0f); }
    float Meadow(float x, float z)  { return 6.0f - z * 0.012f - 1.2f * Step((z + 6.0f) / 16.0f) + Sides(x, 0.16f) + 0.6f * Bumps(x, z); }
    float Cliff(float x, float z)   { return 8.0f - z * 0.015f - 11.0f * Step((z + 2.0f + 1.5f * std::sin(x * 0.21f)) / 3.0f) + Sides(x, 0.22f) + 0.7f * Bumps(x, z); }
    float Broad(float x, float z)   { return 6.0f - z * 0.012f - 6.0f * Step((z + 2.0f + 2.5f * std::sin(x * 0.11f)) / 2.5f) + std::min(std::max(std::fabs(x) - 14.0f, 0.0f) * 0.25f, 14.0f) + 0.6f * Bumps(x, z); }
    float Stairs(float x, float z)
    {
        float down = 0.0f;
        for (int i = 0; i < 5; ++i) down += (1.2f + 0.5f * (i % 3)) * Step((z + 22.0f - i * 10.0f + std::sin(i * 2.1f + x * 0.3f)) / 2.0f);
        return 10.0f - z * 0.02f - down + Sides(x, 0.3f) + 0.6f * Bumps(x, z);
    }
    float Hollow(float x, float z)  { return std::min(std::hypot(x, z * 1.2f) * 0.1f - 5.5f, 9.0f) + 1.2f * Bumps(x, z); }

    struct Place
    {
        const char* name;
        Ground ground;
        bool lake;
        float width;                 // of a river
        XMFLOAT3 eye;                // y: over the ground there (a lake: over the water)
        float pitch, yaw;            // yaw 0 looks upstream (-z)
        float pond = -1000.0f;       // a lake at this height as well, where the river ends
    };
    constexpr Place kPlaces[] = {
        { "river bank",    Meadow, false, 9.0f,  { 7.5f, 1.7f, 34.0f },  -0.16f,  0.35f },
        { "river along",   Meadow, false, 9.0f,  { 0.5f, 3.2f, 48.0f },  -0.20f,  0.02f },
        { "river down",    Meadow, false, 9.0f,  { 2.5f, 1.6f, 12.0f },  -0.62f,  0.30f },
        { "stream",        Meadow, false, 3.5f,  { 3.6f, 1.6f, 20.0f },  -0.30f,  0.45f },
        { "fall",          Cliff,  false, 8.0f,  { 3.0f, 2.2f, 27.0f },   0.10f,  0.10f },
        { "fall near",     Cliff,  false, 8.0f,  { 5.0f, 1.8f, 10.5f },   0.16f,  0.55f },
        { "fall side",     Cliff,  false, 8.0f,  { 11.0f, 1.9f, 7.0f },   0.06f,  1.00f },
        { "fall top",      Cliff,  false, 8.0f,  { 4.5f, 1.8f, -11.0f }, -0.25f,  3.55f },
        { "broad fall",    Broad,  false, 24.0f, { 8.0f, 2.0f, 30.0f },   0.02f,  0.25f },
        { "stairs",        Stairs, false, 6.0f,  { 2.5f, 2.6f, 33.0f },   0.02f,  0.10f },
        { "lake",          Hollow, true,  0.0f,  { 0.0f, 1.7f, 40.0f },  -0.07f,  0.10f },
        { "lake down",     Hollow, true,  0.0f,  { 6.0f, 1.7f, 42.0f },  -0.45f,  0.40f },
    };

    // (not among the pictures: the river runs over the cliff and on along the bed of a lake)
    constexpr Place kIntoALake = { "into a lake", Cliff, false, 8.0f, { 3.0f, 5.2f, 34.0f }, -0.02f, 0.10f, -1.5f };

    int mirrorSteps = 8;                 // what water mirrors of its banks (off by default in the engine; 0 with --plain)

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        RenderEnvironment environment;
        WorldSystems world;
        Entity water;
        int width, height;
        float time = 100.0f;

        Stage(Renderer& r, const Place& place, int w, int h, bool plants = true) : renderer(r), width(w), height(h)
        {
            view = r.CreateView("bodies");
            view->SetSize(w, h);
            view->SetAntiAliasing(AntiAliasing::Temporal);
            environment.bloom.enabled = false;
            environment.shading.waterMirrorSteps = mirrorSteps;
            const auto device = r.GetDevice();
            SceneFactory::CreateSky(scene, device, std::array<std::string, 6>{}, 500.0f);
            SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.45f, -0.55f, 0.55f }, { 1.0f, 0.93f, 0.82f }, 3.2f);
            // (an id of its own instead of a random one: what grows on it depends on that, and every run shall have the same trees)
            Entity made = SceneFactory::CreateTerrain(scene, device, "made", TerrainEditing::FlatSettings(257, 257, 1.0f), MaterialFactory::CreateTerrainMaterial("ground"));
            Entity ground = scene.CreateEntityWithUuid("ground", Uuid{ 77 });
            ground.Add<MeshRendererComponent>(MeshRendererComponent(made.Get<MeshRendererComponent>()));
            ground.Add<TerrainComponent>(TerrainComponent(made.Get<TerrainComponent>()));
            scene.DestroyEntity(made);
            TransformSystem::Update(scene);
            TerrainEditing::MakeSculptable(scene, ground);
            Heightfield& field = *ground.Get<TerrainComponent>().heightfield;
            for (uint32_t row = 0; row < field.Rows(); ++row)
                for (uint32_t column = 0; column < field.Columns(); ++column) field.At(column, row) = place.ground(column - 128.0f, row - 128.0f);
            TerrainEditing::Publish(scene, ground, { 0, 0, field.Columns() - 1, field.Rows() - 1 }, device);
            TransformSystem::Update(scene);
            if (place.lake) water = TerrainWater::CreateLake(scene, 0.0f, 0.0f, 0.0f, device);
            else
            {
                water = TerrainWater::CreateRiver(scene, { { 0, 0, -110 }, { 3, 0, -60 }, { 0, 0, -12 }, { 0, 0, 14 }, { -3, 0, 60 }, { 4, 0, 110 } }, device);
                water.Get<RiverComponent>().width = place.width;
                if (place.pond > -999.0f) TerrainWater::CreateLake(scene, 0.0f, 30.0f, place.pond, device);
                TransformSystem::Update(scene);
                WorldSystems::Settle(scene, device);
            }
            TerrainEditing::ApplyBiome(scene, ground, *TerrainBiomes::Find("Temperate"), false, device, [&](const char* path, TextureSlot slot) -> std::shared_ptr<RHI::ITexture>
            { return ImageLoader::LoadForSlot(*device, AssetNames::FromStoredPath(path, std::filesystem::current_path().generic_string()), slot); });
            if (plants)
            {
                Entity cover = scene.CreateEntity("cover");
                ScatterComponent& s = cover.Add<ScatterComponent>();
                s.surfaces.push_back(scene.GetUuid(ground));
                for (const char* shape : { "pine", "bush", "rock", "grass" }) s.AddItem(ScatterComponent::ItemOf(shape));
            }
            TransformSystem::Update(scene);
            world.Update(scene, device);
            std::shared_ptr<const FoliageModels> shapes;
            if (plants) ScatterSystem::Finish(scene, shapes, device);
            camera->SetProjectionParams(1.0f, static_cast<float>(w) / h, 0.1f, 2000.0f);
            // (asked again: digging the river's bed made the ground anew)
            const float from = place.lake ? 0.0f : ground.Get<TerrainComponent>().heightfield->HeightAt(place.eye.x, place.eye.z);
            camera->SetPosition({ place.eye.x, from + place.eye.y, place.eye.z });
            camera->SetRotation({ place.pitch, place.yaw, 0 });
        }
        void Show(float seconds)
        {
            time += seconds;
            renderer.SetEnvironment(environment);
            renderer.SetTime(time);
            TransformSystem::Update(scene);
            world.Update(scene, renderer.GetDevice(), seconds);
            ParticleSystem::Update(scene, seconds);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
        }
        Pixels Draw(float seconds)
        {
            Show(seconds);
            Pixels p;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p);
            renderer.Present();
            p.resize(static_cast<size_t>(width) * height * 4);
            return p;
        }
        void Save(const std::filesystem::path& file, float seconds)
        {
            const Pixels p = Draw(seconds);
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << width << " " << height << "\n255\n";
            for (size_t i = 0; i < p.size(); i += 4) out.write(reinterpret_cast<const char*>(&p[i]), 3);
        }
    };

    int LookAt(Renderer& renderer, const std::filesystem::path& folder, const std::string& only, bool film)
    {
        std::filesystem::create_directories(folder);
        for (const Place& place : kPlaces)
        {
            if (!only.empty() && only != place.name) continue;
            Stage s(renderer, place, 1280, 720);
            for (int i = 0; i < 90; ++i) s.Show(1.0f / 30.0f), renderer.Present();          // (what falls has fallen)
            for (int i = 0; i < 16; ++i) s.Draw(1.0f / 60.0f);
            if (!film) { s.Save(folder / (std::string(place.name) + ".ppm"), 1.0f / 60.0f); continue; }
            for (int i = 0; i < 12; ++i)
            {
                for (int k = 0; k < 5; ++k) s.Draw(1.0f / 60.0f);
                char number[16];
                std::snprintf(number, sizeof number, " %02d.ppm", i);
                s.Save(folder / (std::string(place.name) + number), 1.0f / 60.0f);
            }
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
            std::vector<float> water, whole;
            for (int i = 0; i < 220; ++i)
            {
                s.Show(1.0f / 60.0f);
                renderer.Present();
                if (i < 60) continue;
                float all = 0.0f;
                for (const GpuScopeTiming& scope : renderer.GetGpuTimings().scopes)
                {
                    if (scope.name == "transparent" || scope.name == "particles") all += scope.ms;
                    if (scope.name == "transparent") water.push_back(scope.ms);
                }
                whole.push_back(all);
            }
            const auto at = [](std::vector<float>& v, size_t percent) { if (v.empty()) return 0.0f; const size_t i = v.size() * percent / 100; std::nth_element(v.begin(), v.begin() + i, v.end()); return v[i]; };
            // (the fourth lowest: whatever else draws on the card only ever makes a picture take longer, sometimes most of them)
            std::printf("  %-14s %7.3f ms, %7.3f undisturbed, %7.3f with particles\n", place.name, at(water, 50), at(water, 2), at(whole, 50));
            std::fflush(stdout);
        }
        return 0;
    }
}

namespace
{
    const Place& Named(const std::string& name) { return *std::find_if(std::begin(kPlaces), std::end(kPlaces), [&](const Place& p) { return name == p.name; }); }

    struct Gray
    {
        const Pixels& p; int width;
        float operator()(int x, int y) const { const uint8_t* t = &p[(static_cast<size_t>(y) * width + x) * 4]; return (t[0] + 2.0f * t[1] + t[2]) / 4.0f; }
    };
    struct Part { int x0, y0, x1, y1; };                                        // of a 1280 x 720 picture

    // How much more the picture changes sideways than up and down over 12 pixels: threads that hang from the edge to the pool give 2.5 and more.
    float Threads(const Pixels& p, int width, Part a)
    {
        const Gray g{ p, width };
        float across = 0.0f, along = 0.0f;
        for (int y = a.y0; y < a.y1; y += 2)
            for (int x = a.x0; x < a.x1; x += 2) { across += std::fabs(g(x, y) - g(x + 12, y)); along += std::fabs(g(x, y) - g(x, y + 12)); }
        return across / std::max(along, 1e-3f);
    }
    // How many pixels down 'b' has moved against 'a'.
    int MovedDown(const Pixels& a, const Pixels& b, int width, Part r)
    {
        const Gray ga{ a, width }, gb{ b, width };
        int best = 0;
        float least = 1e30f;
        for (int d = -14; d <= 14; ++d)
        {
            float off = 0.0f;
            for (int y = r.y0; y < r.y1; y += 2)
                for (int x = r.x0; x < r.x1; x += 2) off += std::fabs(ga(x, y) - gb(x, y + d));
            if (off < least) { least = off; best = d; }
        }
        return best;
    }
    float Mean(const Pixels& p, int width, Part a)
    {
        const Gray g{ p, width };
        float sum = 0.0f;
        for (int y = a.y0; y < a.y1; ++y) for (int x = a.x0; x < a.x1; ++x) sum += g(x, y);
        return sum / static_cast<float>((a.x1 - a.x0) * (a.y1 - a.y0));
    }
    float Differs(const Pixels& a, const Pixels& b, int width, Part r)
    {
        const Gray ga{ a, width }, gb{ b, width };
        size_t moved = 0;
        for (int y = r.y0; y < r.y1; ++y) for (int x = r.x0; x < r.x1; ++x) moved += std::fabs(ga(x, y) - gb(x, y)) > 3.0f;
        return static_cast<float>(moved) / static_cast<float>((r.x1 - r.x0) * (r.y1 - r.y0));
    }
    size_t Black(const Pixels& p)
    {
        size_t n = 0;
        for (size_t i = 0; i < p.size(); i += 4) n += p[i] + p[i + 1] + p[i + 2] == 0;
        return n;
    }

    void TestAFallFalls(Renderer& renderer)
    {
        Stage s(renderer, Named("fall"), 1280, 720, false);
        for (int i = 0; i < 24; ++i) s.Draw(1.0f / 60.0f);
        const Part curtain{ 590, 240, 700, 320 }, rock{ 330, 260, 440, 320 }, river{ 560, 480, 1000, 640 };
        const Pixels a = s.Draw(1.0f / 60.0f), b = s.Draw(1.0f / 60.0f);
        const float threads = Threads(a, 1280, curtain);
        const int down = MovedDown(a, b, 1280, curtain);
        std::printf("fall: %.2f times as rough across as along, moves %d pixels down a picture; the river changes in %.0f %%\n", threads, down, 100.0f * Differs(a, b, 1280, river));
        CHECK(threads < 1.8f);
        CHECK(down >= 1 && down <= 9);
        CHECK(Mean(a, 1280, curtain) > Mean(a, 1280, rock) + 25.0f);            // white water before dark rock
        CHECK(Differs(a, b, 1280, rock) < 0.02f);                               // which stands still
        CHECK(Differs(a, b, 1280, river) > 0.03f);
        CHECK(Black(a) == 0);
        // no time, no movement: only the anti-aliasing settles
        for (int i = 0; i < 24; ++i) s.Draw(0.0f);
        const Pixels c = s.Draw(0.0f), d = s.Draw(0.0f);
        CHECK(MovedDown(c, d, 1280, curtain) == 0);
    }

    // The far bank stands on its head in a lake, where it can be seen, and not with the mirror off.
    void TestALakeMirrorsItsBank(Renderer& renderer)
    {
        Stage s(renderer, Named("lake"), 1280, 720, true);
        const auto look = [&](int steps)
        {
            s.environment.shading.waterMirrorSteps = steps;
            for (int i = 0; i < 24; ++i) s.Draw(1.0f / 60.0f);
            return s.Draw(1.0f / 60.0f);
        };
        const Part under{ 440, 338, 840, 352 };
        const Pixels with = look(8), without = look(0);
        std::printf("lake: under the far bank %.0f with its reflection, %.0f without\n", Mean(with, 1280, under), Mean(without, 1280, under));
        CHECK(Mean(with, 1280, under) < Mean(without, 1280, under) - 12.0f);
        CHECK(Differs(with, without, 1280, { 440, 20, 840, 200 }) < 0.01f);      // the sky does not know
        CHECK(Black(with) == 0 && Black(without) == 0);
    }

    // What of a river and its fall is under a lake's surface is not painted over it: before the fall the picture is the lake's. Also with a second river
    // into the same lake, and with a pane that is drawn between the lake and the river (it takes the lake's depth away for itself).
    void TestAFallGoesIntoALake(Renderer& renderer, const std::filesystem::path& folder)
    {
        for (const char* what : { "a river", "two rivers", "a pane between" })
        {
            Stage s(renderer, kIntoALake, 1280, 720, false);
            const auto device = renderer.GetDevice();
            Entity second, pane;
            if (std::string(what) == "two rivers")
            {
                second = TerrainWater::CreateRiver(s.scene, { { 25, 0, -110 }, { 25, 0, -60 }, { 22, 0, -12 }, { 20, 0, 14 }, { 12, 0, 40 }, { 9, 0, 110 } }, device);
                second.Get<RiverComponent>().width = 6.0f;
                TransformSystem::Update(s.scene);
                WorldSystems::Settle(s.scene, device);
            }
            if (std::string(what) == "a pane between")
            {
                auto glass = MaterialFactory::CreateGlassMaterial();
                pane = s.scene.CreateEntity("pane");
                MeshRendererComponent& shows = pane.Add<MeshRendererComponent>();
                shows.mesh = Mesh::CreateCube(device, 3.0f);
                shows.materials = { glass };
                pane.Get<TransformComponent>().position = { 0.0f, 22.0f, -70.0f };
            }
            for (int i = 0; i < 24; ++i) s.Draw(1.0f / 60.0f);
            const Pixels with = s.Draw(1.0f / 60.0f);
            if (!folder.empty()) s.Save(folder / (std::string("into a lake, ") + what + ".ppm"), 1.0f / 60.0f);
            s.water.Get<MeshRendererComponent>().visible = false;
            if (second) second.Get<MeshRendererComponent>().visible = false;
            for (int i = 0; i < 24; ++i) s.Draw(1.0f / 60.0f);
            const Pixels without = s.Draw(1.0f / 60.0f);
            const Part lake{ 520, 480, 800, 680 }, curtain{ 590, 270, 700, 380 };
            const float changed = Differs(with, without, 1280, lake), falls = Differs(with, without, 1280, curtain);
            std::printf("into a lake, %s: %.0f %% of the lake before it changes, %.0f %% of the curtain\n", what, 100.0f * changed, 100.0f * falls);
            CHECK(changed < 0.30f && Mean(with, 1280, lake) < Mean(without, 1280, lake) + 8.0f);
            CHECK(falls > 0.5f);
            CHECK(Black(with) == 0);
        }
    }

    void TestNoBlackAnywhere(Renderer& renderer)
    {
        for (const char* name : { "river down", "fall near", "fall top", "stairs" })
        {
            Stage s(renderer, Named(name), 1280, 720, false);
            for (int i = 0; i < 6; ++i) s.Draw(1.0f / 60.0f);
            const size_t black = Black(s.Draw(1.0f / 60.0f));
            if (black) std::printf("%s: %zu black pixels\n", name, black);
            CHECK(black == 0);
        }
    }
}

static int Run(int argc, char** argv)
{
    if (argc >= 2 && std::string(argv[argc - 1]) == "--plain") { mirrorSteps = 0; --argc; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string what = argc >= 2 ? argv[1] : "";
    const std::filesystem::path folder = argc >= 3 ? std::filesystem::absolute(argv[2]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "water bodies test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    renderer.SetVSync(false);
    EnvBake::ProceduralSky sky;
    sky.sunRadiance = 0.0f;
    renderer.SetEnvironmentMap(EnvironmentMap::Bake(*renderer.GetDevice(), EnvBake::MakeProceduralSky(sky, 128), "test sky"));
    if (what == "--look" || what == "--film") return LookAt(renderer, folder, argc >= 4 ? argv[3] : "", what == "--film");
    if (what == "--cost") return Cost(renderer, argc >= 3 ? argv[2] : "");
    TestAFallFalls(renderer);
    TestALakeMirrorsItsBank(renderer);
    TestAFallGoesIntoALake(renderer, what == "--lake" ? folder : std::filesystem::path());
    TestNoBlackAnywhere(renderer);
    std::printf(fails ? "%d check(s) failed\n" : "all water body render tests passed\n", fails);
    return fails ? 1 : 0;
}

int main(int argc, char** argv)
{
    try { return Run(argc, argv); }
    catch (const std::exception& e) { std::printf("FAIL: threw %s\n", e.what()); return 1; }
}
