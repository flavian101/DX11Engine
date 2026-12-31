// ============================================================================
// reflection_probe_tests: Reflection probes, their pictures taken and read back through what they light.
//   - the six pictures lie as a cube's do; a probe's box follows its entity, turned and scaled
//   - in a room of six colours a mirror shows the right wall at the right place (the box's walls, or endlessly far); a rough one and a matte
//     one get what the CPU's exact sums say
//   - no sky light in a closed room, and its lamp's light comes back from the walls; outside of the box nothing changes, bit for bit
//   - the smaller box and the higher priority win; what moves by itself is not in the pictures
//   - one picture a frame, taken again after a change; kept over a reload of the scene, and when more probes come than there was room for
//   - the debug layer of D3D11 has nothing to say
//
// reflection_probe_tests --look <folder>: a room, with and without, as pictures (.ppm).
// reflection_probe_tests --cost: what probes cost a full screen at 1920 x 1080, and what taking the pictures costs.
// Needs a D3D11 device. Where none can be created only the sums are checked.
// ============================================================================
#include "camera/Camera.h"
#include "core/BusyWork.h"
#include "renderer/ConstantBufferTypes.h"
#include "renderer/Core/GpuProfiler.h"
#include "renderer/Environment/EnvironmentBake.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "renderer/Systems/ReflectionProbeSystem.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr int kSize = 256;
    constexpr int mid = kSize / 2;

    struct Light                                     // a view's linear light
    {
        int width = 0, height = 0;
        std::vector<uint8_t> bytes;
        XMFLOAT3 operator()(int x, int y) const
        {
            const uint16_t* t = reinterpret_cast<const uint16_t*>(bytes.data()) + (static_cast<size_t>(y) * width + x) * 4;
            return { EnvBake::HalfToFloat(t[0]), EnvBake::HalfToFloat(t[1]), EnvBake::HalfToFloat(t[2]) };
        }
    };
    bool Near(const XMFLOAT3& a, const XMFLOAT3& b, float tolerance)
    {
        const bool near_ = std::fabs(a.x - b.x) <= tolerance && std::fabs(a.y - b.y) <= tolerance && std::fabs(a.z - b.z) <= tolerance;
        if (!near_) std::printf("  (%.3f %.3f %.3f) is not (%.3f %.3f %.3f)\n", a.x, a.y, a.z, b.x, b.y, b.z);
        return near_;
    }

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        RenderEnvironment environment;
        int width, height;
        explicit Stage(Renderer& r, int w = kSize, int h = kSize) : renderer(r), width(w), height(h)
        {
            view = r.CreateView("probe test");
            view->SetSize(w, h);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0.0f, 0.0f, 0.0f);
            camera->SetProjectionParams(0.8f, static_cast<float>(w) / h, 0.1f, 200.0f);
            camera->SetPosition({ 0, 0, 4 });
            environment.ambientIntensity = 0.0f;
            environment.toneMapper = ToneMapper::Linear;
            environment.bloom.enabled = false;
            environment.ambientOcclusion.enabled = false;
        }
        Entity Add(const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& look, XMFLOAT3 at = { 0, 0, 0 }, XMFLOAT3 scale = { 1, 1, 1 }, XMFLOAT3 turn = { 0, 0, 0 })
        {
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Thing", 1.0f, look);
            e.Get<MeshRendererComponent>().mesh = mesh;
            TransformComponent& t = e.Get<TransformComponent>();
            t.position = at;
            t.scale = scale;
            XMStoreFloat4(&t.rotation, XMQuaternionRotationRollPitchYaw(turn.x, turn.y, turn.z));
            return e;
        }
        Entity Probe(XMFLOAT3 at, XMFLOAT3 size)
        {
            Entity e = scene.CreateEntity("Probe");
            e.Get<TransformComponent>().position = at;
            ReflectionProbeComponent p;
            p.size = size;
            e.Add<ReflectionProbeComponent>(p);
            return e;
        }
        void Ready() { renderer.SetEnvironment(environment); TransformSystem::Update(scene); }
        bool Capture() { Ready(); return renderer.CaptureReflectionProbes(scene); }
        void Show() { Ready(); renderer.Render(*view, &scene, camera); }
        Light Draw()
        {
            Show();
            Light l;
            l.width = width; l.height = height;
            renderer.GetDevice()->ReadTexture(view->GetHdrTexture(), 0, 0, l.bytes);
            renderer.Present();
            l.bytes.resize(static_cast<size_t>(width) * height * 8);
            return l;
        }
        void Save(const std::filesystem::path& file)
        {
            for (int i = 0; i < 12; ++i) { Show(); renderer.Present(); }
            std::vector<uint8_t> rgba;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, rgba);
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << width << " " << height << "\n255\n";
            for (size_t i = 0; i + 3 < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
        }
    };

    std::shared_ptr<Material> Glow(XMFLOAT3 c)
    {
        auto m = MaterialFactory::CreateUnlitMaterial("glow");
        m->SetDiffuseColor({ c.x, c.y, c.z, 1.0f });
        return m;
    }
    std::shared_ptr<Material> Mirror(float roughness)
    {
        auto m = MaterialFactory::CreateLitMaterial("mirror");
        m->SetDiffuseColor({ 1, 1, 1, 1 });
        m->SetMetallic(1.0f);
        m->SetRoughness(roughness);
        return m;
    }
    std::shared_ptr<Material> Matte(float grey)
    {
        auto m = MaterialFactory::CreateLitMaterial("matte");
        m->SetDiffuseColor({ grey, grey, grey, 1 });
        m->SetRoughness(1.0f);
        m->SetSpecularLevel(0.0f);
        return m;
    }

    // +x red, -x green, +y blue, -y yellow, -z cyan, and +z magenta where x > 1, else white. In linear light.
    const XMFLOAT3 kWall[7] = { { 0.8f, 0.0f, 0.0f }, { 0.0f, 0.6f, 0.0f }, { 0.0f, 0.0f, 0.9f }, { 0.5f, 0.5f, 0.0f }, { 0.0f, 0.4f, 0.4f }, { 0.7f, 0.0f, 0.7f }, { 0.9f, 0.9f, 0.9f } };
    constexpr float kX = 5.0f, kY = 3.0f, kZ = 5.0f;       // half the room

    void Room(Stage& s, const std::shared_ptr<Mesh>& cube, bool white = false)
    {
        const auto wall = [&](int which, XMFLOAT3 at, XMFLOAT3 size) { s.Add(cube, Glow(white ? XMFLOAT3{ 1, 1, 1 } : kWall[which]), at, size); };
        wall(0, { kX + 0.5f, 0, 0 }, { 1, 2 * kY, 2 * kZ });
        wall(1, { -kX - 0.5f, 0, 0 }, { 1, 2 * kY, 2 * kZ });
        wall(2, { 0, kY + 0.5f, 0 }, { 2 * kX, 1, 2 * kZ });
        wall(3, { 0, -kY - 0.5f, 0 }, { 2 * kX, 1, 2 * kZ });
        wall(4, { 0, 0, -kZ - 0.5f }, { 2 * kX, 2 * kY, 1 });
        wall(5, { 3.0f, 0, kZ + 0.5f }, { 4, 2 * kY, 1 });
        wall(6, { -2.0f, 0, kZ + 0.5f }, { 6, 2 * kY, 1 });
    }

    // The wall a look from the middle of the room ends at.
    XMFLOAT3 WallAt(const EnvBake::Vec3& d, const XMFLOAT3& from = { 0, 0, 0 })
    {
        const auto run = [](float half, float at, float way) { return (half - (way > 0 ? at : -at)) / std::max(std::fabs(way), 1e-6f); };
        const float runs[3] = { run(kX, from.x, d.x), run(kY, from.y, d.y), run(kZ, from.z, d.z) };
        if (runs[0] <= runs[1] && runs[0] <= runs[2]) return kWall[d.x > 0 ? 0 : 1];
        if (runs[1] <= runs[2])                       return kWall[d.y > 0 ? 2 : 3];
        return kWall[d.z < 0 ? 4 : from.x + d.x * runs[2] > 1.0f ? 5 : 6];
    }
    // What a surface this rough mirrors of it, seen head on along +z: by sheer numbers.
    XMFLOAT3 MirroredExactly(float roughness)
    {
        constexpr uint32_t kMany = 200000;
        double sum[4] = {};
        for (uint32_t i = 0; i < kMany; ++i)
        {
            const EnvBake::Vec3 xi = EnvBake::Hammersley(i, kMany);
            const EnvBake::Vec3 h = EnvBake::ImportanceSampleGGX(xi.x, xi.y, roughness * roughness, { 0, 0, 1 });
            const EnvBake::Vec3 l(2 * h.z * h.x, 2 * h.z * h.y, 2 * h.z * h.z - 1);
            if (l.z <= 0) continue;
            const XMFLOAT3 c = WallAt(l);
            sum[0] += c.x * l.z; sum[1] += c.y * l.z; sum[2] += c.z * l.z; sum[3] += l.z;
        }
        return { float(sum[0] / sum[3]), float(sum[1] / sum[3]), float(sum[2] / sum[3]) };
    }
    // As a cube of pictures.
    EnvBake::CubeImage RoomByHand(int size)
    {
        EnvBake::CubeImage cube = EnvBake::MakeCube(size, 8);
        for (int face = 0; face < 6; ++face)
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                {
                    const XMFLOAT3 c = WallAt(EnvBake::FaceTexelDirection(face, (x + 0.5f) / size, (y + 0.5f) / size));
                    float* t = cube.Texel(face, 0, x, y);
                    t[0] = c.x; t[1] = c.y; t[2] = c.z;
                }
        EnvBake::BuildMips(cube);
        return cube;
    }

    std::shared_ptr<EnvironmentMap> Sky(RHI::IGraphicsDevice& device)
    {
        EnvironmentQuality quality;
        quality.skySize = 64; quality.specularSize = 64; quality.sampleCount = 32;
        return EnvironmentMap::Bake(device, EnvBake::MakeProceduralSky({}, 64), "test sky", quality);
    }

    void TestTheSums()
    {
        // every side lies as D3D wants it
        Camera camera;
        for (int face = 0; face < 6; ++face)
        {
            ReflectionProbeSystem::AimAt(camera, face, { 1, 2, 3 }, 100.0f);
            const XMMATRIX m = camera.GetViewMatrix() * camera.GetProjectionMatrix();
            for (const XMFLOAT2 uv : { XMFLOAT2{ 0.5f, 0.5f }, XMFLOAT2{ 0.1f, 0.2f }, XMFLOAT2{ 0.9f, 0.3f }, XMFLOAT2{ 0.3f, 0.95f } })
            {
                const EnvBake::Vec3 d = EnvBake::FaceTexelDirection(face, uv.x, uv.y);
                XMFLOAT4 p;
                XMStoreFloat4(&p, XMVector4Transform(XMVectorSet(1 + d.x * 4, 2 + d.y * 4, 3 + d.z * 4, 1), m));
                CHECK(p.w > 0.0f);
                CHECK(std::fabs(p.x / p.w - (uv.x * 2 - 1)) < 1e-4f && std::fabs(p.y / p.w - (1 - uv.y * 2)) < 1e-4f);
            }
        }

        // a box, turned a quarter round y and twice as large along its own x
        ReflectionProbeComponent probe;
        probe.offset = { 1, 0, 0 };
        probe.size = { 4, 6, 8 };
        probe.blendDistance = 0.5f;
        XMFLOAT4X4 world;
        XMStoreFloat4x4(&world, XMMatrixScaling(2, 1, 1) * XMMatrixRotationY(XM_PIDIV2) * XMMatrixTranslation(10, 20, 30));
        ReflectionProbeGPU g;
        CHECK(ReflectionProbeSystem::Pack(probe, world, 3, g));
        CHECK(Near({ g.axisX.x, g.axisX.y, g.axisX.z }, { 0, 0, -1 }, 1e-5f) && std::fabs(g.axisX.w - 4) < 1e-4f && std::fabs(g.axisY.w - 3) < 1e-4f && std::fabs(g.axisZ.w - 4) < 1e-4f);
        CHECK(Near({ g.centre.x, g.centre.y, g.centre.z }, { 10, 20, 28 }, 1e-4f) && std::fabs(g.centre.w - 2) < 1e-5f);
        CHECK(Near({ g.takenFrom.x, g.takenFrom.y, g.takenFrom.z }, { -2, 0, 0 }, 1e-4f) && g.takenFrom.w == 1.0f && g.what.x == 3.0f);
        probe.size.y = 0.0f;
        CHECK(!ReflectionProbeSystem::Pack(probe, world, 0, g));

        // what moves by itself, with what hangs on it
        Scene scene;
        Entity fan = scene.CreateEntity("Fan"), blade = scene.CreateEntity("Blade", fan), door = scene.CreateEntity("Door"), lift = scene.CreateEntity("Lift"), chair = scene.CreateEntity("Chair");
        fan.Add<RotatorComponent>();
        door.Add<MoverComponent>().trigger = Uuid{ 7 };
        lift.Add<MoverComponent>();
        (void)chair;
        const std::vector<uint32_t> moving = ReflectionProbeSystem::WhatMoves(scene);
        const std::set<uint32_t> wanted = { static_cast<uint32_t>(fan.Id()), static_cast<uint32_t>(blade.Id()), static_cast<uint32_t>(lift.Id()) };
        CHECK(std::set<uint32_t>(moving.begin(), moving.end()) == wanted && moving.size() == 3);
    }
}

namespace
{
    std::shared_ptr<RHI::ITexture> Tiles(RHI::IGraphicsDevice& device, int tiles, const std::array<uint8_t, 3>& a, const std::array<uint8_t, 3>& b)
    {
        constexpr int size = 512;
        std::vector<uint8_t> px;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                const auto& c = ((x * tiles / size) + (y * tiles / size)) % 2 ? a : b;
                px.insert(px.end(), { c[0], c[1], c[2], 255 });
            }
        PreparedImage image = ImageLoader::PrepareFromRGBA8(std::move(px), size, size, "tiles" + std::to_string(tiles) + std::to_string(a[0]), TextureColorSpace::SRGB);
        return ImageLoader::CreatePrepared(device, image);
    }

    // A room of 8 x 4 x 8 metres on the ground, with a window to the left (+x), a red wall to the right and a green one behind it all.
    void House(Stage& s)
    {
        const auto device = s.renderer.GetDevice();
        s.environment = RenderEnvironment{};
        s.environment.bloom.enabled = false;
        s.view->SetAntiAliasing(AntiAliasing::Temporal);
        Entity sun = SceneFactory::CreateDirectionalLight(s.scene, "Sun", { -0.75f, -0.55f, -0.2f }, { 1.0f, 0.95f, 0.86f }, 3.0f);
        sun.Get<LightComponent>().castsShadows = true;
        const auto cube = Mesh::CreateCube(device, 1.0f);
        const auto ball = Mesh::CreateSphere(device, 0.6f, 64);
        const auto paint = [](XMFLOAT3 c, float roughness, float metal = 0.0f)
        {
            auto m = MaterialFactory::CreateLitMaterial("paint");
            m->SetDiffuseColor({ c.x, c.y, c.z, 1 }); m->SetRoughness(roughness); m->SetMetallic(metal);
            return m;
        };
        const auto white = paint({ 0.8f, 0.78f, 0.74f }, 0.9f), red = paint({ 0.7f, 0.12f, 0.08f }, 0.9f), green = paint({ 0.15f, 0.45f, 0.15f }, 0.9f);
        auto wood = paint({ 1, 1, 1 }, 0.18f);
        wood->SetTexture(TextureSlot::Diffuse, Tiles(*device, 8, { 150, 105, 65 }, { 105, 70, 42 }));
        s.Add(cube, wood, { 0, -0.1f, 0 }, { 8, 0.2f, 8 });
        s.Add(cube, paint({ 0.25f, 0.4f, 0.15f }, 0.95f), { 0, -0.3f, 0 }, { 200, 0.2f, 200 });
        s.Add(cube, white, { 0, 4.1f, 0 }, { 8.4f, 0.2f, 8.4f });
        s.Add(cube, red, { -4.1f, 2, 0 }, { 0.2f, 4, 8.4f });
        s.Add(cube, green, { 0, 2, -4.1f }, { 8, 4, 0.2f });
        s.Add(cube, white, { 0, 2, 4.1f }, { 8, 4, 0.2f });
        s.Add(cube, white, { 4.1f, 0.5f, 0 }, { 0.2f, 1, 8.4f });                   // round the window
        s.Add(cube, white, { 4.1f, 3.5f, 0 }, { 0.2f, 1, 8.4f });
        s.Add(cube, white, { 4.1f, 2, -3 }, { 0.2f, 2, 2.4f });
        s.Add(cube, white, { 4.1f, 2, 3 }, { 0.2f, 2, 2.4f });
        s.Add(ball, paint({ 0.95f, 0.95f, 0.95f }, 0.03f, 1), { 2.1f, 0.6f, -1.2f });
        s.Add(ball, paint({ 1.0f, 0.72f, 0.3f }, 0.35f, 1), { 0.7f, 0.6f, -1.2f });
        auto glass = paint({ 1, 1, 1 }, 0.0f);
        glass->SetTransmission(1.0f); glass->SetRefraction(1.5f, 0.8f);
        s.Add(ball, glass, { -0.7f, 0.6f, -1.2f });
        auto car = paint({ 0.02f, 0.03f, 0.08f }, 0.4f);
        car->SetClearCoat(1.0f, 0.03f);
        s.Add(cube, car, { -2.2f, 0.6f, -1.4f }, { 1.2f, 1.2f, 1.2f }, { 0, 0.5f, 0 });
        SceneFactory::CreatePointLight(s.scene, "Lamp", { -2.0f, 3.2f, -2.5f }, { 1.0f, 0.8f, 0.55f }, 6.0f, 10.0f);
        s.Add(ball, Glow({ 40, 32, 22 }), { -2.0f, 3.2f, -2.5f }, { 0.1f, 0.1f, 0.1f });
        s.camera->SetPosition({ 0, 1.7f, 3.7f });
        s.camera->SetRotation({ -0.16f, 0, 0 });
    }

    int LookAt(Renderer& renderer, const std::filesystem::path& folder)
    {
        std::filesystem::create_directories(folder);
        EnvBake::ProceduralSky sky;
        sky.sunRadiance = 0.0f;
        renderer.SetEnvironmentMap(EnvironmentMap::Bake(*renderer.GetDevice(), EnvBake::MakeProceduralSky(sky, 128), "test sky"));
        Stage s(renderer, 1280, 720);
        House(s);
        s.camera->SetProjectionParams(1.1f, 1280.0f / 720.0f, 0.1f, 300.0f);
        s.Save(folder / "house_without.ppm");
        s.Probe({ 0, 1.8f, 1.0f }, { 8, 4, 8 }).Get<ReflectionProbeComponent>().offset = { 0, 0.2f, -1.0f };
        if (!s.Capture()) return 1;
        s.Save(folder / "house_with.ppm");
        s.camera->SetPosition({ 14, 3, 9 });                                        // from outside, through the window
        s.camera->SetRotation({ -0.1f, 1.0f, 0 });
        s.Save(folder / "house_outside.ppm");
        return 0;
    }

    int Cost(Renderer& renderer)
    {
        renderer.SetVSync(false);
        renderer.SetGpuProfilingEnabled(true);
        renderer.SetEnvironmentMap(Sky(*renderer.GetDevice()));
        const auto print = [&](const char* what)
        {
            std::printf("%s\n", what);
            for (const GpuScopeTiming& scope : renderer.GetGpuTimings().scopes)
                if (scope.avgMs > 0.02f) std::printf("    %-34s %7.3f ms\n", scope.name.c_str(), scope.avgMs);
        };
        for (const int probes : { 0, 1, 8 })
        {
            Stage s(renderer, 1920, 1080);
            House(s);
            for (int i = 0; i < probes; ++i) s.Probe({ 0, 1.8f, 0 }, { 8, 4, 8 }).Get<ReflectionProbeComponent>().intensity = i == 0 ? 1.0f : 0.5f;
            if (probes) s.Capture();
            for (int i = 0; i < 250; ++i) { s.Show(); renderer.Present(); }
            print((std::to_string(probes) + " probes, 1920 x 1080").c_str());
        }
        // one that goes on for ever: one small picture a frame after the main one
        for (const bool always : { false, true })
        {
            Stage s(renderer, 1920, 1080);
            House(s);
            Entity probe = s.Probe({ 0, 1.8f, 0 }, { 8, 4, 8 });
            probe.Get<ReflectionProbeComponent>().update = always ? ProbeUpdate::Always : ProbeUpdate::WhenChanged;
            s.Capture();
            float time = 1.0f;
            const auto run = [&](int frames)
            {
                const auto from = std::chrono::steady_clock::now();
                for (int i = 0; i < frames; ++i)
                {
                    renderer.SetTime(time += 0.016f);
                    s.Ready();
                    renderer.BeginScene(s.camera);
                    renderer.Submit(s.scene);
                    renderer.EndScene();
                    renderer.Present();
                }
                return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count() / frames;
            };
            run(100);
            const double frame = run(400);
            print(always ? "taken always" : "taken once");
            std::printf("    a whole frame: %.3f ms\n", frame);
        }
        return 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TestTheSums();
    const std::filesystem::path folder = argc >= 3 ? std::filesystem::absolute(argv[2]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "probe test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return fails != 0; }
    if (argc >= 3 && std::string(argv[1]) == "--look") return LookAt(renderer, folder);
    if (argc >= 2 && std::string(argv[1]) == "--cost") return Cost(renderer);
    const auto device = renderer.GetDevice();
    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;
    if (SUCCEEDED(static_cast<ID3D11Device*>(device->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said))))
    {
        said->SetMessageCountLimit(100000);
        said->ClearStoredMessages();
    }
    else std::printf("no debug layer: its messages are not checked\n");

    const auto cube = Mesh::CreateCube(device, 1.0f);
    const auto pane = Mesh::CreateQuad(device, 3.0f, 3.0f);
    const XMFLOAT3 whole{ 2 * kX, 2 * kY, 2 * kZ };
    // where (x, z) of the world is in the picture, on the row in the middle: +x is to the left
    const auto px = [](float x, float z) { return mid - static_cast<int>(std::lround(x / (4.0f - z) / std::tan(0.4f) * mid)); };

    // ---- while the shaders of the walls are still being made nothing is taken: such a picture would stay, with holes in it. (First: they are not there yet.)
    {
        Stage s(renderer);
        Room(s, cube);
        // Walls whose shader takes long: that of a lit surface, which glows. And one the view does not need as well: its own has the ambient occlusion.
        for (const auto [id, renderer_] : s.scene.Registry().view<MeshRendererComponent>().each())
        {
            const XMFLOAT4 colour = renderer_.materials[0]->GetProperties().diffuseColor;
            auto lit = Matte(0.0f);
            lit->SetEmissiveColor(colour);
            lit->SetEmissiveIntensity(1.0f);
            renderer_.materials[0] = lit;
        }
        s.environment.ambientOcclusion.enabled = true;
        s.Add(pane, Mirror(0.0f), { 0, 0, -2 });
        Entity probe = s.Probe({ 0, 0, 0 }, whole);
        const auto aside = [&](bool on) { ShaderCacheConfig c = renderer.GetShaderCache()->GetConfig(); c.compileAside = on; renderer.GetShaderCache()->SetConfig(c); };
        aside(true);
        int frames = 0, whileMaking = 0;
        for (; frames < 6000 && renderer.GetReflectionProbeState(s.scene.GetUuid(probe)) != ReflectionProbeState::Ready; ++frames)
        {
            s.Ready();
            renderer.BeginScene(s.camera);
            renderer.Submit(s.scene);
            renderer.EndScene();
            renderer.Present();
            whileMaking += renderer.GetShaderCache()->Making() > 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        aside(false);
        s.environment.ambientOcclusion.enabled = false;
        std::printf("a probe whose shaders are made aside: ready after %d frames, %d of them before the shaders were\n", frames, whileMaking);
        CHECK(renderer.GetReflectionProbeState(s.scene.GetUuid(probe)) == ReflectionProbeState::Ready && whileMaking > 0);
        const Light l = s.Draw();
        CHECK(Near(l(px(0.4615f + 0.25f, -2), mid), kWall[5], 0.08f) && Near(l(px(-1.0f, -2), mid), kWall[6], 0.05f));
    }

    // ---- which wall, and where on it. The mirror is at z = -2, the eye at z = 4: what it shows at x is on the wall behind the eye at x + x * 7 / 6,
    // so the edge at 1 shows at 0.4615. From the middle of the room and endlessly far away it would be at x / 6 * 5 = 1: 1.2.
    for (const bool projected : { true, false })
    {
        Stage s(renderer);
        Room(s, cube);
        s.Add(pane, Mirror(0.0f), { 0, 0, -2 });
        Entity probe = s.Probe({ 0, 0, 0 }, whole);
        probe.Get<ReflectionProbeComponent>().boxProjection = projected;
        CHECK(s.Capture());
        CHECK(renderer.GetReflectionProbeState(s.scene.GetUuid(probe)) == ReflectionProbeState::Ready && renderer.PendingReflectionProbes() == 0);
        const Light l = s.Draw();
        const float edge = projected ? 0.4615f : 1.2f;
        CHECK(Near(l(px(edge + 0.25f, -2), mid), kWall[5], 0.08f));
        CHECK(Near(l(px(edge - 0.25f, -2), mid), kWall[6], 0.08f));
        CHECK(Near(l(px(-1.0f, -2), mid), kWall[6], 0.05f));
    }
    {
        // turned to every wall: 45 degrees to the side, up, down
        const struct { XMFLOAT3 turn; int wall; } kLooks[] = { { { 0, XM_PIDIV4, 0 }, 0 }, { { 0, -XM_PIDIV4, 0 }, 1 }, { { -XM_PIDIV4, 0, 0 }, 2 }, { { XM_PIDIV4, 0, 0 }, 3 } };
        for (const auto& look : kLooks)
        {
            Stage s(renderer);
            Room(s, cube);
            s.Add(pane, Mirror(0.0f), { 0, 0, 0 }, { 1, 1, 1 }, look.turn);
            s.Probe({ 0, 0, 0 }, whole);
            CHECK(s.Capture());
            CHECK(Near(s.Draw()(mid, mid), kWall[look.wall], 0.05f));
        }
    }

    // ---- the whole room turned every way, its pictures taken from a corner: a mirror facing anywhere shows what a ray finds
    {
        Stage s(renderer);
        Entity root = s.scene.CreateEntity("Room");
        Room(s, cube);
        std::vector<Entity> walls;
        for (const entt::entity id : s.scene.Registry().view<MeshRendererComponent>()) walls.push_back(s.scene.Wrap(id));
        const XMVECTOR turned = XMQuaternionRotationRollPitchYaw(0.3f, 0.5f, 0.2f);
        XMStoreFloat4(&root.Get<TransformComponent>().rotation, turned);
        const XMFLOAT3 corner{ 2.5f, -1.2f, -2.0f };
        Entity probe = s.Probe(corner, whole);
        probe.Get<ReflectionProbeComponent>().offset = { -corner.x, -corner.y, -corner.z };
        walls.push_back(probe);
        for (Entity w : walls)
        {
            const TransformComponent t = w.Get<TransformComponent>();
            s.scene.SetParent(w, root);
            w.Get<TransformComponent>().position = t.position;
            w.Get<TransformComponent>().rotation = t.rotation;
            w.Get<TransformComponent>().scale = t.scale;
            w.Get<TransformComponent>().MarkDirty();
        }
        CHECK(s.Capture());
        const XMFLOAT3 at{ 0.4f, -0.3f, -0.5f };
        s.camera->SetPosition({ at.x, at.y, at.z + 3.0f });
        Entity mirror = s.Add(pane, Mirror(0.0f), at, { 0.2f, 0.2f, 0.2f });
        XMFLOAT3 inRoom;
        XMStoreFloat3(&inRoom, XMVector3InverseRotate(XMLoadFloat3(&at), turned));
        int looked = 0;
        std::set<float> seenWalls;
        for (float pitch = -1.1f; pitch < 1.2f; pitch += 0.27f)
            for (float yaw = -1.1f; yaw < 1.2f; yaw += 0.27f)
            {
                const XMVECTOR q = XMQuaternionRotationRollPitchYaw(pitch, yaw, 0);
                const XMVECTOR n = XMVector3Rotate(XMVectorSet(0, 0, 1, 0), q);
                if (XMVectorGetZ(n) < 0.35f) continue;
                XMFLOAT3 d;
                XMStoreFloat3(&d, XMVector3InverseRotate(XMVector3Reflect(XMVectorSet(0, 0, -1, 0), n), turned));
                const XMFLOAT3 wall = WallAt(EnvBake::Vec3(d.x, d.y, d.z), inRoom);
                bool edge = false;                                           // (near one it is a mix of two)
                for (int k = 0; k < 6; ++k)
                {
                    float o[3] = {}; o[k / 2] = k % 2 ? 0.04f : -0.04f;
                    const XMFLOAT3 beside = WallAt(EnvBake::Vec3(d.x + o[0], d.y + o[1], d.z + o[2]), inRoom);
                    edge |= std::memcmp(&beside, &wall, sizeof wall) != 0;
                }
                if (edge) continue;
                XMStoreFloat4(&mirror.Get<TransformComponent>().rotation, q);
                mirror.Get<TransformComponent>().MarkDirty();
                CHECK(Near(s.Draw()(mid, mid), wall, 0.06f));
                seenWalls.insert(wall.x + 10 * wall.y + 100 * wall.z);
                ++looked;
            }
        std::printf("%d looks into a mirror in a turned room, %d of its 7 walls\n", looked, static_cast<int>(seenWalls.size()));
        CHECK(looked > 25 && seenWalls.size() >= 5);
    }

    // ---- blurred and summed up as the CPU does it exactly. (What a surface makes of a light of 1 from everywhere is measured first.)
    {
        const EnvBake::SH9 sh = EnvBake::ProjectSH9(RoomByHand(128));
        const auto at = [&](const std::shared_ptr<Material>& look, bool white, XMFLOAT3 turn, bool behind = false)
        {
            Stage s(renderer);
            Room(s, cube, white);
            Entity thing = s.Add(pane, look, { 0, 0, 0 }, { 0.1f, 0.1f, 0.1f }, turn);     // small: its own black back is no part of the room
            if (behind) { s.camera->SetPosition({ 0, 0, -4 }); s.camera->SetRotation({ 0, XM_PI, 0 }); }
            Entity probe = s.Probe({ 0, 0, 0 }, whole);
            probe.Get<ReflectionProbeComponent>().boxProjection = false;
            thing.Get<MeshRendererComponent>().visible = false;
            CHECK(s.Capture());
            thing.Get<MeshRendererComponent>().visible = true;
            return s.Draw()(mid, mid);
        };
        for (const int mip : { 1, 2, 3, 4, 6 })
        {
            const float roughness = static_cast<float>(mip) / (ReflectionProbeSystem::kMips - 1);
            const float whole_ = at(Mirror(roughness), true, { 0, 0, 0 }).x;
            CHECK(whole_ > 0.9f && whole_ < 1.02f);
            const XMFLOAT3 got = at(Mirror(roughness), false, { 0, 0, 0 });
            const bool right = Near({ got.x / whole_, got.y / whole_, got.z / whole_ }, MirroredExactly(roughness), 0.02f);
            if (!right) std::printf("  mip %d\n", mip);
            CHECK(right);
        }
        const auto matte = Matte(1.0f);
        const float all = at(matte, true, { 0, 0, 0 }).x;
        CHECK(all > 0.97f && all < 1.02f);
        const struct { XMFLOAT3 turn; EnvBake::Vec3 normal; bool behind; } kFacing[] = {
            { { 0, 0, 0 }, { 0, 0, 1 }, false }, { { 0, XM_PI, 0 }, { 0, 0, -1 }, true }, { { 0, XM_PIDIV4, 0 }, { 0.7071f, 0, 0.7071f }, false }, { { 0, -1.2f, 0 }, { -0.932f, 0, 0.3624f }, false },
            { { -1.2f, 0, 0 }, { 0, 0.932f, 0.3624f }, false }, { { 1.2f, 0, 0 }, { 0, -0.932f, 0.3624f }, false } };
        for (const auto& f : kFacing)
        {
            const EnvBake::Vec3 exact = EnvBake::EvalDiffuseSH(sh, f.normal);
            const XMFLOAT3 got = at(matte, false, f.turn, f.behind);
            CHECK(Near({ got.x / all, got.y / all, got.z / all }, { exact.x, exact.y, exact.z }, 0.02f));
        }
    }

    // ---- a closed room of white walls under a bright sky
    {
        const auto closed = [&](Stage& s)
        {
            const auto paint = Matte(0.7f);
            s.Add(cube, paint, { kX + 0.5f, 0, 0 }, { 1, 2 * kY, 2 * kZ });
            s.Add(cube, paint, { -kX - 0.5f, 0, 0 }, { 1, 2 * kY, 2 * kZ });
            s.Add(cube, paint, { 0, kY + 0.5f, 0 }, { 2 * kX + 2, 1, 2 * kZ + 2 });
            s.Add(cube, paint, { 0, -kY - 0.5f, 0 }, { 2 * kX + 2, 1, 2 * kZ + 2 });
            s.Add(cube, paint, { 0, 0, -kZ - 0.5f }, { 2 * kX + 2, 2 * kY, 1 });
            s.Add(cube, paint, { 0, 0, kZ + 0.5f }, { 2 * kX + 2, 2 * kY, 1 });
        };
        const auto inside = [&](bool sky, bool probe, bool lamp)
        {
            Stage s(renderer);
            renderer.SetEnvironmentMap(sky ? Sky(*device) : nullptr);
            closed(s);
            if (lamp) SceneFactory::CreatePointLight(s.scene, "Lamp", { 0, -1, 0 }, { 1, 1, 1 }, 10.0f, 30.0f).Add<ParticleEmitterComponent>();      // (a torch: only its particles are left out)
            if (probe) { s.Probe({ 0, 0, 0 }, whole); CHECK(s.Capture()); }
            const Light l = s.Draw();
            renderer.SetEnvironmentMap(nullptr);
            return l(mid, mid).x;
        };
        CHECK(inside(true, false, false) > 0.05f);                          // the sky's light goes through walls ...
        CHECK(inside(true, true, false) < 0.002f);                          // ... and here it does not
        const float direct = inside(false, false, true), bounced = inside(false, true, true), underSky = inside(true, true, true);
        CHECK(direct > 0.01f && bounced > direct * 1.15f && bounced < direct * 6.0f);
        CHECK(std::fabs(underSky - bounced) < bounced * 0.02f);
        std::printf("a lamp in a closed room: %.3f on the wall by itself, %.3f with what the walls send back\n", direct, bounced);

        // "always", and shown brighter than it is: its own pictures light it again and again, and it stays as bright as it was
        {
            Stage s(renderer);
            closed(s);
            SceneFactory::CreatePointLight(s.scene, "Lamp", { 0, -1, 0 }, { 1, 1, 1 }, 10.0f, 30.0f);
            Entity probe = s.Probe({ 0, 0, 0 }, whole);
            probe.Get<ReflectionProbeComponent>().update = ProbeUpdate::Always;
            probe.Get<ReflectionProbeComponent>().intensity = 3.0f;
            float time = 500.0f, first = 0.0f, last = 0.0f;
            for (int i = 0; i < 400; ++i)
            {
                renderer.SetTime(time += 0.02f);
                s.Ready();
                renderer.BeginScene(s.camera);
                renderer.Submit(s.scene);
                renderer.EndScene();
                renderer.Present();
                if (i == 200) first = s.Draw()(mid, mid).x;
            }
            last = s.Draw()(mid, mid).x;
            CHECK(first > bounced && last < first * 1.05f && last < 3.0f);
        }

        // two rooms side by side, open to each other: whichever is taken first, it sees the other one as it is in the end
        for (const float first : { -5.0f, 5.0f })
        {
            Stage s(renderer);
            const auto paint = Matte(0.8f);
            s.Add(cube, paint, { 0, 0, -3.5f }, { 21, 7, 1 });
            s.Add(cube, paint, { 0, 3.5f, 0 }, { 21, 1, 7 });
            s.Add(cube, paint, { 0, -3.5f, 0 }, { 21, 1, 7 });
            s.Add(cube, paint, { 0, 0, 4.5f }, { 21, 7, 1 });
            s.Add(cube, paint, { 10.5f, 0, 0 }, { 1, 7, 9 });
            s.Add(cube, paint, { -10.5f, 0, 0 }, { 1, 7, 9 });
            s.Add(cube, Glow({ 2, 2, 2 }), { 5, 2.9f, 0 }, { 6, 0.1f, 5 });              // it lights its room through the pictures alone
            Entity mirror = s.Add(pane, Mirror(0.0f), { -5, 0, -2 }, { 0.3f, 0.3f, 0.3f }, { 0, 0.6f, 0 });      // it shows the far wall of the other room
            mirror.Add<RotatorComponent>();
            for (const float x : { first, -first }) s.Probe({ x, 0, 0 }, { 10, 6, 8 });
            s.camera->SetPosition({ -5, 0, 3.5f });
            CHECK(s.Capture());
            const float once = s.Draw()(mid, mid).x;
            renderer.RequestReflectionProbes();
            CHECK(s.Capture());
            const float twice = s.Draw()(mid, mid).x;
            std::printf("a room beside another one: %.3f, taken again %.3f\n", once, twice);
            CHECK(once > 0.05f && std::fabs(once - twice) < 0.15f * twice);
        }

        // from outside the house is lit as it was: its walls turn their backs to the box
        const auto outside = [&](bool probe)
        {
            Stage s(renderer);
            renderer.SetEnvironmentMap(Sky(*device));
            closed(s);
            s.camera->SetPosition({ 0, 0, 20 });
            if (probe) { s.Probe({ 0, 0, 0 }, whole).Get<ReflectionProbeComponent>().blendDistance = 5.0f; CHECK(s.Capture()); }      // (far past the walls)
            const Light l = s.Draw();
            renderer.SetEnvironmentMap(nullptr);
            return l;
        };
        const Light with = outside(true), without = outside(false);
        CHECK(with.bytes == without.bytes);
    }

    // ---- out of the box, and how it fades; the order
    {
        Stage s(renderer);
        s.environment.ambientColor = { 1, 1, 1 };
        s.environment.ambientIntensity = 0.5f;                              // the flat light there is elsewhere
        Room(s, cube);
        Entity mirror = s.Add(pane, Mirror(0.0f), { 0, 0, 0 });
        Entity big = s.Probe({ 0, 0, 0 }, whole);
        const auto reflected = [&] { return s.Draw()(mid + 20, mid); };
        const auto shape = [&](Entity e, XMFLOAT3 offset, XMFLOAT3 size, float blend) { auto& p = e.Get<ReflectionProbeComponent>(); p.offset = offset; p.size = size; p.blendDistance = blend; };
        const float none = reflected().y;
        CHECK(s.Capture());
        const XMFLOAT3 white = reflected();
        CHECK(Near(white, kWall[6], 0.05f));
        big.Get<ReflectionProbeComponent>().boxProjection = false;
        shape(big, { 0, 0, -3 }, { 10, 6, 4 }, 0.5f);                        // it ends a metre behind the mirror
        CHECK(std::fabs(reflected().y - none) < 0.002f);
        shape(big, { 0, 0, -3 }, { 10, 6, 5 }, 1.0f);                        // half a metre: but the mirror turns its back to it
        CHECK(std::fabs(reflected().y - none) < 0.002f);
        shape(big, { 0, 0, 3 }, { 10, 6, 5 }, 1.0f);                         // half a metre before it, a metre to fade
        CHECK(std::fabs(reflected().y - 0.5f * (white.y + none)) < 0.02f);
        shape(big, { 0, 0, 0 }, whole, 1.0f);

        // a small one inside, black: a cupboard
        Entity box = s.Add(cube, Glow({ 0, 0, 0.3f }), { 0, 2, -3 }, { 1, 1, 1 });
        Entity small_ = s.Probe({ 0, 2, -1 }, { 2, 2, 2 });
        (void)box;
        small_.Get<ReflectionProbeComponent>().boxProjection = false;
        small_.Get<ReflectionProbeComponent>().offset = { 0, -2, 1 };        // round the mirror's middle
        small_.Get<ReflectionProbeComponent>().intensity = 0.5f;
        CHECK(s.Capture());
        CHECK(Near(reflected(), { white.x * 0.5f, white.y * 0.5f, white.z * 0.5f }, 0.03f));     // the smaller one, at half
        big.Get<ReflectionProbeComponent>().priority = 1;
        CHECK(Near(reflected(), white, 0.01f));                              // unless the other counts more
        (void)mirror;
    }

    // ---- the glint of a lamp on something polished is there for one eye, not a lamp itself: the pictures have its light and not the spot
    {
        Stage s(renderer);
        const auto device_ = renderer.GetDevice();
        const auto wall = Matte(0.5f);
        s.Add(cube, wall, { 0, 0, -3 }, { 20, 20, 0.1f });
        s.Add(Mesh::CreateSphere(device_, 0.5f, 64), Mirror(0.05f), { 0, 0, 2 });
        s.camera->SetPosition({ 0, 0, 0 });
        SceneFactory::CreateDirectionalLight(s.scene, "Sun", { 0, 0, 1 }, { 1, 1, 1 }, 3.0f);        // from behind the probe, onto the ball
        Entity mirror = s.Add(pane, Mirror(0.0f), { 0, 0, -2 }, { 0.4f, 0.4f, 0.4f });
        Entity probe = s.Probe({ 0, 0, 0 }, { 4, 4, 8 });
        probe.Get<ReflectionProbeComponent>().boxProjection = false;
        CHECK(s.Capture());
        const Light l = s.Draw();
        float most = 0.0f;
        for (int y = 0; y < kSize; ++y) for (int x = 0; x < kSize; ++x) most = std::max(most, l(x, y).x);
        CHECK(most > 0.05f && most < 5.0f);                                  // (the glint itself is over 1000)
        std::printf("a glint of the sun, reflected: %.2f\n", most);
        (void)mirror;
    }

    // ---- what moves is not in the pictures
    {
        Stage s(renderer);
        Room(s, cube, true);
        s.Add(pane, Mirror(0.0f), { 0, 0, -2 });
        Entity ball = s.Add(cube, Glow({ 1, 0, 0 }), { 0, 0, 3 }, { 9, 5, 0.2f });      // (behind the eye: at z = 4 it looks away from it, so put the eye before it)
        s.camera->SetPosition({ 0, 0, 2 });
        s.Probe({ 0, 0, 0 }, whole);
        CHECK(s.Capture());
        CHECK(s.Draw()(mid, mid).y < 0.05f);
        ball.Add<RotatorComponent>();
        renderer.RequestReflectionProbes();
        CHECK(s.Capture());
        CHECK(s.Draw()(mid, mid).y > 0.9f);
    }

    // ---- as time goes on: a few pictures a frame until it has something, then one; again when asked, moved, or another sky came
    {
        Stage s(renderer);
        Room(s, cube, true);
        s.Add(pane, Mirror(0.0f), { 0, 0, -2 });
        Entity probe = s.Probe({ 0, 0, 0 }, whole);
        const Uuid id = s.scene.GetUuid(probe);
        float time = 100.0f;
        const auto frame = [&]
        {
            renderer.SetTime(time += 0.02f);
            s.Ready();
            renderer.BeginScene(s.camera);
            renderer.Submit(s.scene);
            renderer.EndScene();
            renderer.Present();
        };
        const auto untilReady = [&](int most) { int n = 0; do { frame(); ++n; } while (renderer.GetReflectionProbeState(id) != ReflectionProbeState::Ready && n < most); return n; };
        CHECK(untilReady(100) == 6);                                         // 3 rounds of 6, 3 a frame
        frame();
        CHECK(renderer.PendingReflectionProbes() == 0);
        const XMFLOAT3 shown = s.Draw()(mid, mid);
        CHECK(shown.x > 0.9f);
        renderer.RequestReflectionProbes();
        frame();
        CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Waiting);       // until nothing more changes
        CHECK(Near(s.Draw()(mid, mid), shown, 0.001f));                      // meanwhile what there was
        const int again = untilReady(200);
        CHECK(again > 18 + 10 && again < 18 + 20);                           // 0.3 s, then one a frame
        probe.Get<TransformComponent>().position = { 0.5f, 0, 0 };
        frame();
        CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Waiting);
        untilReady(200);

        // the scene is read again, as undo and Stop do it
        s.scene.Clear();
        Room(s, cube, true);
        s.Add(pane, Mirror(0.0f), { 0, 0, -2 });
        Entity back = s.scene.CreateEntityWithUuid("Probe", id);
        back.Get<TransformComponent>().position = { 0.5f, 0, 0 };
        ReflectionProbeComponent p;
        p.size = whole;
        back.Add<ReflectionProbeComponent>(p);
        frame();
        CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Ready);
        CHECK(Near(s.Draw()(mid, mid), shown, 0.05f));

        // more probes than there was room for: the first keeps its picture though it is not taken again
        std::vector<Entity> more;
        for (int i = 0; i < 40; ++i) more.push_back(s.Probe({ 100.0f + 10 * i, 0, 0 }, { 2, 2, 2 }));
        frame();
        CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Ready);
        CHECK(Near(s.Draw()(mid, mid), shown, 0.05f));
        int tooMany = 0;
        for (Entity e : more) tooMany += renderer.GetReflectionProbeState(s.scene.GetUuid(e)) == ReflectionProbeState::TooMany;
        CHECK(tooMany == 41 - static_cast<int>(ReflectionProbeSystem::kMaxProbes));

        // one that goes on for ever sees a wall change without being asked
        for (Entity e : more) s.scene.DestroyEntity(e);
        back.Get<ReflectionProbeComponent>().update = ProbeUpdate::Always;
        for (auto [e, r] : s.scene.Registry().view<MeshRendererComponent>().each())
            if (r.mesh == cube) for (auto& m : r.materials) if (m) m->SetDiffuseColor({ 0, 1, 0, 1 });
        for (int i = 0; i < 40; ++i) frame();
        CHECK(Near(s.Draw()(mid, mid), { 0, 1, 0 }, 0.1f));
        back.Remove<ReflectionProbeComponent>();
        frame();
        CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Unknown);

        // the hour goes by: one new sky after another, and always one more being made. What has pictures waits a while, but not for ever, and
        // each has its turn
        {
            back.Add<ReflectionProbeComponent>(p);
            Entity other = s.Probe({ 0, 0, -60 }, { 2, 2, 2 });
            for (int i = 0; i < 40; ++i) frame();
            const auto paintAll = [&](XMFLOAT4 c)
            {
                for (auto [e, r] : s.scene.Registry().view<MeshRendererComponent>().each())
                    if (r.mesh == cube) for (auto& m : r.materials) if (m) m->SetDiffuseColor(c);
            };
            CHECK(renderer.PendingReflectionProbes() == 0);
            paintAll({ 1, 0, 0, 1 });
            const std::shared_ptr<EnvironmentMap> skies[2] = { Sky(*device), Sky(*device) };
            {
                const auto making = BusyWork::Start("another sky");
                for (int i = 0; i < 100; ++i) { renderer.SetEnvironmentMap(skies[i / 5 % 2]); frame(); }
                CHECK(Near(s.Draw()(mid, mid), { 0, 1, 0 }, 0.1f));              // still waiting
                time += 9.0f;
                for (int i = 0; i < 100; ++i) { renderer.SetEnvironmentMap(skies[i / 5 % 2]); frame(); }
                CHECK(Near(s.Draw()(mid, mid), { 1, 0, 0 }, 0.1f));
            }
            renderer.SetEnvironmentMap(nullptr);
            for (int i = 0; i < 80; ++i) frame();
            CHECK(renderer.PendingReflectionProbes() == 0);
            s.scene.DestroyEntity(other);
            paintAll({ 0, 1, 0, 1 });
            back.Remove<ReflectionProbeComponent>();
            frame();
        }

        // a place that was dark in another one's pictures because it had none itself, and is gone before it got any: they are taken again
        {
            back.Add<ReflectionProbeComponent>(p);
            Entity other = s.Probe({ 0, 0, -60 }, { 2, 2, 2 });
            for (int i = 0; i < 20 && renderer.GetReflectionProbeState(id) != ReflectionProbeState::Ready; ++i) frame();
            CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Ready && renderer.PendingReflectionProbes() == 1);
            s.scene.DestroyEntity(other);
            frame();
            CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Waiting && renderer.PendingReflectionProbes() == 1);
            for (int i = 0; i < 50; ++i) frame();
            CHECK(renderer.PendingReflectionProbes() == 0);

            // each scene waits for its own models: what an earlier one waited does not count
            back.Remove<ReflectionProbeComponent>();
            const auto loading = BusyWork::Start("a model");
            for (const float later : { 0.0f, 60.0f })
            {
                frame();
                time += later;
                back.Add<ReflectionProbeComponent>(p);
                for (int i = 0; i < 20; ++i) frame();
                CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Waiting);
                back.Remove<ReflectionProbeComponent>();
            }
            frame();
        }

        // one that is carried about has pictures all the same, and with "always" new ones as it goes
        for (const ProbeUpdate update : { ProbeUpdate::WhenChanged, ProbeUpdate::Always })
        {
            back.Add<ReflectionProbeComponent>(p).update = update;
            for (int i = 0; i < 12; ++i) { back.Get<TransformComponent>().position.x = 0.01f * i; back.Get<TransformComponent>().MarkDirty(); frame(); }
            CHECK(Near(s.Draw()(mid, mid), { 0, 1, 0 }, 0.1f));
            if (update == ProbeUpdate::WhenChanged) { back.Remove<ReflectionProbeComponent>(); frame(); continue; }
            for (auto [e, r] : s.scene.Registry().view<MeshRendererComponent>().each())
                if (r.mesh == cube) for (auto& m : r.materials) if (m) m->SetDiffuseColor({ 0, 0, 1, 1 });
            for (int i = 0; i < 60; ++i) { back.Get<TransformComponent>().position.x = 0.12f + 0.01f * i; back.Get<TransformComponent>().MarkDirty(); frame(); }
            CHECK(Near(s.Draw()(mid, mid), { 0, 0, 1 }, 0.1f));
            // and it leaves a turn for another one, though it is nearer
            Entity other = s.Probe({ 0, 0, -60 }, { 2, 2, 2 });
            for (int i = 0; i < 12; ++i) frame();
            CHECK(renderer.GetReflectionProbeState(s.scene.GetUuid(other)) == ReflectionProbeState::Ready);
            renderer.RequestReflectionProbes();
            for (int i = 0; i < 80; ++i) { back.Get<TransformComponent>().position.x = 0.01f * i; back.Get<TransformComponent>().MarkDirty(); frame(); }
            CHECK(renderer.GetReflectionProbeState(s.scene.GetUuid(other)) == ReflectionProbeState::Ready);
        }
        back.Remove<ReflectionProbeComponent>();
        frame();
        CHECK(renderer.GetReflectionProbeState(id) == ReflectionProbeState::Unknown);
    }

    if (said)
    {
        std::set<std::string> lines;
        for (UINT64 i = 0; i < said->GetNumStoredMessages(); ++i)
        {
            SIZE_T length = 0;
            if (FAILED(said->GetMessage(i, nullptr, &length)) || !length) continue;
            std::vector<uint8_t> memory(length);
            D3D11_MESSAGE* message = reinterpret_cast<D3D11_MESSAGE*>(memory.data());
            if (SUCCEEDED(said->GetMessage(i, message, &length)) && message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING) lines.insert(message->pDescription);
        }
        for (const std::string& line : lines) std::printf("D3D11: %s\n", line.c_str());
        CHECK(lines.empty());
    }
    std::printf(fails ? "%d FAILURES\n" : "all reflection probe tests passed\n", fails);
    return fails != 0;
}
