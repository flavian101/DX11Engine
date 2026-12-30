// ============================================================================
// water_ripples_render_tests: rings on water, drawn and read back (WaterRipplesComponent, RippleGpu, Water.ps.hlsl).
//   - they are in the picture where they are in the world, and follow the window as it moves
//   - water without the component, with it but at rest, and with it after the rings are gone is the same picture, bit for bit
//   - two waters each show their own; nothing is uploaded while nothing moves; the debug layer of D3D11 has nothing to say
//
// water_ripples_render_tests --look <folder>: somebody walking through a lake, a crate falling in, rain, as pictures (.ppm).
// water_ripples_render_tests --cost: what the water of a full picture costs without and with rings, and their upload, at 1920 x 1080.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "camera/Camera.h"
#include "game/WaterRipples.h"
#include "renderer/Renderer.h"
#include "renderer/Core/GpuProfiler.h"
#include "renderer/Core/RenderView.h"
#include "renderer/Environment/EnvironmentBake.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "scene/Components.h"
#include "scene/GameRuntime.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "renderer/Systems/RippleGpu.h"
#include "scene/water/WaterRipplesComponent.h"
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <vector>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    using Pixels = std::vector<uint8_t>;

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        GameRuntime game;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        RenderEnvironment environment;
        int width, height;
        Entity eye;                                      // whom the window follows

        Stage(Renderer& r, int w, int h) : renderer(r), width(w), height(h)
        {
            view = r.CreateView("ripples");
            view->SetSize(w, h);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0.45f, 0.6f, 0.85f);
            environment.bloom.enabled = false;
            game.Add(GameSystems::MakeWaterRipplesSystem());
            eye = scene.CreateEntity("eye");
            eye.Add<CameraComponent>().primary = true;
        }
        Entity Add(const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& look, XMFLOAT3 at, XMFLOAT3 scale = { 1, 1, 1 })
        {
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Thing", 1.0f, look);
            e.Get<MeshRendererComponent>().mesh = mesh;
            e.Get<TransformComponent>().position = at;
            e.Get<TransformComponent>().scale = scale;
            return e;
        }
        // 'waves': the small ones the water has by itself. They move with the clock: none in what is compared.
        Entity Water(float size, XMFLOAT3 at, float waves = 0.0f)
        {
            auto look = MaterialFactory::CreateWaterMaterial();
            look->SetNormalScale(waves);
            if (waves == 0.0f) look->SetDetailTextureScale({ 60.0f, 0.0f });           // clear, no foam
            Entity e = Add(Mesh::CreatePlane(renderer.GetDevice(), size, size), look, at);
            e.Add<WaterComponent>();
            return e;
        }
        void Frame() { TransformSystem::Update(scene); game.Update(scene, 1.0f / 60.0f); TransformSystem::Update(scene); }
        void Show()
        {
            renderer.SetEnvironment(environment);
            TransformSystem::Update(scene);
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

    void Sun(Stage& s)
    {
        s.scene.CreateEntity("nothing");
        SceneFactory::CreateDirectionalLight(s.scene, "Sun", { -0.45f, -0.55f, -0.6f }, { 1.0f, 0.95f, 0.86f }, 3.0f);
    }

    void Bed(Stage& s, float depth)
    {
        auto bed = MaterialFactory::CreateLitMaterial("bed");
        bed->SetDiffuseColor({ 0.35f, 0.3f, 0.2f, 1 });
        bed->SetRoughness(0.9f);
        s.Add(Mesh::CreatePlane(s.renderer.GetDevice(), 120.0f, 120.0f), bed, { 0, -depth, 0 });
    }

    // A bed of small tiles that glows, under clear water: a ring bends what is seen of it
    void Tiles(Stage& s, float depth)
    {
        constexpr int size = 512;
        std::vector<uint8_t> px;
        for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) { const uint8_t v = (x / 4 + y / 4) % 2 ? 200 : 30; px.insert(px.end(), { v, v, v, 255 }); }
        PreparedImage image = ImageLoader::PrepareFromRGBA8(std::move(px), size, size, "ripple tiles", TextureColorSpace::SRGB);
        auto look = MaterialFactory::CreateUnlitMaterial("tiles");
        look->SetDiffuseColor({ 1, 1, 1, 1 });
        look->SetTexture(TextureSlot::Diffuse, ImageLoader::CreatePrepared(*s.renderer.GetDevice(), image));
        s.Add(Mesh::CreatePlane(s.renderer.GetDevice(), 24.0f, 24.0f), look, { 0, -depth, 0 });
    }

    Entity Boat(Stage& s, XMFLOAT3 at, float radius = 0.4f)
    {
        Entity e = s.scene.CreateEntity("boat");
        e.Get<TransformComponent>().position = at;
        e.Add<WaterDisturberComponent>().radius = radius;
        return e;
    }

    int LookAt(Renderer& renderer, const std::filesystem::path& folder)
    {
        std::filesystem::create_directories(folder);
        EnvBake::ProceduralSky sky;
        sky.sunRadiance = 0.0f;
        renderer.SetEnvironmentMap(EnvironmentMap::Bake(*renderer.GetDevice(), EnvBake::MakeProceduralSky(sky, 128), "test sky"));
        for (const char* what : { "walk", "splash", "rain", "none" })
        {
            const std::string kind = what;
            Stage s(renderer, 1280, 720);
            Sun(s);
            Bed(s, 1.6f);
            Entity water = s.Water(120.0f, { 0, 0, 0 }, 0.6f);
            if (kind != "none") water.Add<WaterRipplesComponent>().rain = kind == "rain" ? 1.5f : 0.0f;
            auto red = MaterialFactory::CreateLitMaterial("red");
            red->SetDiffuseColor({ 0.6f, 0.1f, 0.05f, 1 });
            Entity body = s.scene.CreateEntity("somebody");
            body.Get<TransformComponent>().position = { 5, -1.2f, 0 };
            if (kind == "walk") { body.Add<CharacterControllerComponent>(); body.Add<MeshRendererComponent>().mesh = Mesh::CreateCube(renderer.GetDevice(), 0.5f); body.Get<MeshRendererComponent>().materials = { red }; }
            s.camera->SetProjectionParams(0.9f, 1280.0f / 720.0f, 0.1f, 300.0f);
            s.camera->SetPosition({ 0, 2.6f, 7.0f });
            s.camera->SetRotation({ -0.33f, 0, 0 });
            s.view->SetAntiAliasing(AntiAliasing::Temporal);
            TransformSystem::Update(s.scene);
            s.game.Start(s.scene);
            Entity boat = kind == "splash" ? Boat(s, { 0, 3.0f, 0 }) : Entity();
            for (int i = 0; i < 120; ++i)
            {
                if (kind == "walk") { auto& p = body.Get<TransformComponent>().position; p.x -= 3.0f / 60.0f; }
                if (kind == "splash" && i > 40) { auto& p = boat.Get<TransformComponent>().position; p.y = 3.0f - 4.9f * std::pow((i - 40) / 60.0f, 2.0f) * 2.0f; }
                s.Frame();
                if (i > 65) s.Draw();
                if (kind == "splash" && i == 88) s.Save(folder / "splash early.ppm");
            }
            s.Save(folder / (kind + ".ppm"));
        }
        return 0;
    }

    int Cost(Renderer& renderer)
    {
        renderer.SetVSync(false);
        renderer.SetGpuProfilingEnabled(true);
        for (const char* what : { "without", "at rest", "with rings", "without" })
        {
            const std::string kind = what;
            Stage s(renderer, 1920, 1080);
            Sun(s);
            Bed(s, 1.6f);
            Entity water = s.Water(120.0f, { 0, 0, 0 }, 1.0f);
            if (kind != "without") water.Add<WaterRipplesComponent>();
            Entity boat = Boat(s, { 0, 0, 0 });
            s.camera->SetProjectionParams(0.9f, 16.0f / 9.0f, 0.1f, 300.0f);
            s.camera->SetPosition({ 0, 5.0f, 9.0f });
            s.camera->SetRotation({ -0.75f, 0, 0 });
            TransformSystem::Update(s.scene);
            s.game.Start(s.scene);
            double game = 0.0;
            for (int i = 0; i < 300; ++i)
            {
                if (kind == "with rings") boat.Get<TransformComponent>().position = { 4.0f * std::sin(i * 0.03f), 0, 4.0f * std::cos(i * 0.03f) };
                const auto t = std::chrono::steady_clock::now();
                s.Frame();
                game += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
                s.Show();
                renderer.Present();
            }
            for (const GpuScopeTiming& scope : renderer.GetGpuTimings().scopes)
                if (scope.name.find("transparent") != std::string::npos) std::printf("  %-12s %-26s %7.3f ms on the graphics card, game %6.3f ms\n", what, scope.name.c_str(), scope.avgMs, game / 300.0);
        }
        return 0;
    }

    // The dither of the finished picture (Tonemap.ps.hlsl) rounds another way for a few frames now and then, by a step or two in a few pixels,
    // whatever is drawn. So: a picture that comes twice in a row, and the very same one again within a few tries.
    Pixels Steady(Stage& s)
    {
        Pixels last = s.Draw();
        for (int i = 0; i < 12; ++i)
        {
            Pixels next = s.Draw();
            if (next == last) break;
            last = std::move(next);
        }
        return last;
    }
    bool Same(Stage& s, const Pixels& plain)
    {
        for (int i = 0; i < 12; ++i) if (s.Draw() == plain) return true;
        return false;
    }

    // how many pixels differ, and where their middle is
    struct Off { int count = 0; float x = 0, y = 0; int left = 1 << 30, right = -1; };
    Off Differ(const Pixels& a, const Pixels& b, int width, int least = 1)
    {
        Off o;
        double x = 0, y = 0;
        for (size_t i = 0; i < a.size(); i += 4)
        {
            const int d = std::max({ std::abs(a[i] - b[i]), std::abs(a[i + 1] - b[i + 1]), std::abs(a[i + 2] - b[i + 2]) });
            if (d < least) continue;
            const int px = static_cast<int>((i / 4) % width), py = static_cast<int>((i / 4) / width);
            ++o.count; x += px; y += py;
            o.left = std::min(o.left, px); o.right = std::max(o.right, px);
        }
        if (o.count) { o.x = static_cast<float>(x / o.count); o.y = static_cast<float>(y / o.count); }
        return o;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path folder = argc >= 3 ? std::filesystem::absolute(argv[2]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "water ripples test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    if (argc >= 3 && std::string(argv[1]) == "--look") return LookAt(renderer, folder);
    if (argc >= 2 && std::string(argv[1]) == "--cost") return Cost(renderer);

    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;
    if (SUCCEEDED(static_cast<ID3D11Device*>(renderer.GetDevice()->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said))))
    {
        said->SetMessageCountLimit(100000);
        said->ClearStoredMessages();
    }
    else std::printf("no debug layer: its messages are not checked\n");

    // looking straight down on 16 x 16 m of level water, 32 pixels a metre
    constexpr int kSize = 512;
    const auto above = [&](Stage& s)
    {
        s.camera->SetOrthographic(true, 16.0f);
        s.camera->SetProjectionParams(0.8f, 1.0f, 0.1f, 100.0f);
        s.camera->SetPosition({ 0, 20, 0 });
        s.camera->SetRotation({ -1.5f, 0, 0 });
    };
    // where a place of the water is in the picture
    const auto pixel = [&](Stage& s, float x, float z)
    {
        XMFLOAT4X4 v = s.camera->GetViewMatrix4X4(), p = s.camera->GetProjection4X4();
        XMFLOAT3 at;
        XMStoreFloat3(&at, XMVector3TransformCoord(XMVectorSet(x, 0, z, 1), XMLoadFloat4x4(&v) * XMLoadFloat4x4(&p)));
        return XMFLOAT2{ (at.x * 0.5f + 0.5f) * kSize, (0.5f - at.y * 0.5f) * kSize };
    };
    {
        Stage s(renderer, kSize, kSize);
        above(s);
        Sun(s);
        Tiles(s, 3.0f);
        Entity water = s.Water(60.0f, { 0, 0, 0 });
        const Pixels plain = Steady(s);
        CHECK(Same(s, plain));                          // (nothing in it moves by itself)
        water.Add<WaterRipplesComponent>();
        CHECK(Same(s, plain));                          // not running: another shader, the same picture
        const RippleDraw* draw = water.Get<WaterRipplesComponent>().runtime.draw.get();
        CHECK(draw && draw->uploads == 1);

        s.game.Start(s.scene);
        Entity boat = Boat(s, { 3.0f, 0, -2.0f });
        for (int i = 0; i < 10; ++i) s.Frame();
        CHECK(Same(s, plain));                          // stands still
        draw = water.Get<WaterRipplesComponent>().runtime.draw.get();
        const uint32_t uploads = draw->uploads;
        s.Draw();
        CHECK(draw->uploads == uploads);

        // out of the water, and in again: a ring round the place where it is
        boat.Get<TransformComponent>().position.y = 5.0f;
        for (int i = 0; i < 45; ++i) s.Frame();
        const Pixels ring = s.Draw();
        const Off off = Differ(plain, ring, kSize, 2);
        const XMFLOAT2 at = pixel(s, 3.0f, -2.0f);
        std::printf("a ring: %d pixels differ, their middle at %.0f, %.0f; it is at %.0f, %.0f\n", off.count, off.x, off.y, at.x, at.y);
        CHECK(off.count > 1000 && std::fabs(off.x - at.x) < 12.0f && std::fabs(off.y - at.y) < 12.0f);
        CHECK(off.right - off.left > 48 && off.right - off.left < 160);             // 0.75 s at 1.6 m a second, each way
        CHECK(draw->uploads > uploads && draw->slopes->GetWidth() == 256);
        // the window moved: the ring stays where it was
        s.eye.Get<TransformComponent>().position = { 4, 0, -4 };              // (the ring is not where the window fades out, before and after)
        TransformSystem::Update(s.scene);
        s.game.Update(s.scene, 0.0f);
        s.view->SetSize(kSize, kSize);
        const Off moved = Differ(plain, s.Draw(), kSize, 2);
        CHECK(std::abs(moved.count - off.count) < off.count / 5 && std::fabs(moved.x - off.x) < 3.0f && std::fabs(moved.y - off.y) < 3.0f);

        // it runs out, and nothing is left of it; nor when the game ends in the middle of one
        for (int i = 0; i < 1200; ++i) s.Frame();
        CHECK(Same(s, plain));
        boat.Get<TransformComponent>().position.y = 0.0f;
        for (int i = 0; i < 20; ++i) s.Frame();
        CHECK(Differ(plain, s.Draw(), kSize, 2).count > 200);
        s.game.Stop(s.scene);
        CHECK(Same(s, plain));
        water.Remove<WaterRipplesComponent>();
        CHECK(Same(s, plain));
    }
    // two waters beside each other, one of them without: each its own
    {
        Stage s(renderer, kSize, kSize);
        above(s);
        Sun(s);
        Tiles(s, 3.0f);
        Entity one = s.Water(8.0f, { -4, 0, 0 }), two = s.Water(8.0f, { 4, 0, 0 });
        const Pixels plain = Steady(s);
        one.Add<WaterRipplesComponent>();
        s.game.Start(s.scene);
        Entity a = Boat(s, { -4, 0, 0 }), b = Boat(s, { 4, 0, 0 });
        const auto splash = [&]
        {
            for (int i = 0; i < 5; ++i) s.Frame();
            a.Get<TransformComponent>().position.y = b.Get<TransformComponent>().position.y = 4.0f;
            for (int i = 0; i < 30; ++i) s.Frame();
            a.Get<TransformComponent>().position.y = b.Get<TransformComponent>().position.y = 0.0f;
            return s.Draw();
        };
        const float middle = pixel(s, 0, 0).x, left = pixel(s, -4, 0).x;
        const Off only = Differ(plain, splash(), kSize, 2);
        CHECK(only.count > 300 && std::fabs(only.x - left) < 20.0f && (left < middle ? only.right < middle + 2 : only.left > middle - 2));
        two.Add<WaterRipplesComponent>();
        const Off both = Differ(plain, splash(), kSize, 2);
        std::printf("two waters: %d pixels at %.0f (%d to %d) of one, %d at %.0f of both; the middle is at %.0f\n", only.count, only.x, only.left, only.right, both.count, both.x, middle);
        CHECK(both.count > only.count * 3 / 2 && both.left < middle - 60.0f && both.right > middle + 60.0f);      // (in one the first splash is still under way)
    }

    if (said)
    {
        std::set<int> seen;
        const UINT64 count = said->GetNumStoredMessages();
        for (UINT64 i = 0; i < count; ++i)
        {
            SIZE_T size = 0;
            said->GetMessage(i, nullptr, &size);
            std::vector<uint8_t> bytes(size);
            auto* message = reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
            if (FAILED(said->GetMessage(i, message, &size)) || message->Severity > D3D11_MESSAGE_SEVERITY_WARNING) continue;
            ++fails;
            if (seen.insert(message->ID).second) std::printf("FAIL the debug layer: %s\n", message->pDescription);
        }
        std::printf("the debug layer: %zu different warnings\n", seen.size());
    }
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("water ripples render tests passed\n");
    return 0;
}
