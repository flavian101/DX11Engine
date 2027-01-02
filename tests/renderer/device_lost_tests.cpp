// ============================================================================
// device_lost_tests: the graphics card is taken away from a running engine, as when its driver is updated or hangs, and everything comes back.
//   - the device alone: every kind of buffer and texture has what the CPU put into it, also what was written or made while there was no device,
//     and on loading threads in the middle of it; what its maker makes again says so; queries, fences and copies keep nobody waiting
//   - pictures: a landscape with painted, sculpted and holed ground, its layers' images, a sea with waves, a sky, pictures from files and
//     from memory, particles, a reflection probe, a game's screen; a forest drawn as pictures of itself. The same before and after
//   - at any moment of a frame; no new device for a while; another window size meanwhile; again and again
//   - nobody keeps anything of the old device
//
// The card is really taken away: see RemovableDevice.h.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. device_lost_tests --look <folder>: the pictures.
// ============================================================================
#include "../RemovableDevice.h"
#include "camera/Camera.h"
#include "core/JobSystem.h"
#include "particles/ParticleDemoEffects.h"
#include "renderer/Environment/EnvironmentBake.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "RHI/D3D11/D3D11Buffer.h"
#include "RHI/D3D11/D3D11Device.h"
#include "RHI/D3D11/D3D11Pipeline.h"
#include "RHI/D3D11/D3D11Shader.h"
#include "RHI/D3D11/ShaderBytecodeCache.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureStreaming.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/water/TerrainWater.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenDrawList.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

using namespace DXEngine;
using namespace DirectX;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    void TakeAway(RHI::D3D11Device& device)          // really, or as if
    {
        g_Devices.removable = false;
        if (!g_Devices.below) { device.AssumeLost(); return; }
        g_Devices.below->RemoveDevice();
        CHECK(FAILED(device.GetD3D11Device()->GetDeviceRemovedReason()));
    }
    unsigned long Holders(IUnknown* o) { o->AddRef(); return o->Release(); }

    HWND Window(const char* name) { return CreateWindowExA(0, "STATIC", name, WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr); }

    std::vector<uint8_t> Noise(size_t n, uint32_t seed)
    {
        std::vector<uint8_t> v(n);
        uint32_t x = seed * 2654435761u + 1;
        for (uint8_t& b : v) { x = x * 1664525u + 1013904223u; b = uint8_t(x >> 24); }
        return v;
    }
    std::vector<uint8_t> Read(RHI::D3D11Device& device, RHI::ITexture* t, uint32_t mip = 0, uint32_t slice = 0)
    {
        std::vector<uint8_t> v;
        device.ReadTexture(t, mip, slice, v);
        return v;
    }
    std::vector<uint8_t> Read(RHI::D3D11Device& device, RHI::IBuffer* b)       // whatever it is made for
    {
        ID3D11Buffer* source = static_cast<RHI::D3D11Buffer*>(b)->GetD3D11Buffer();
        if (!source) return {};
        D3D11_BUFFER_DESC d;
        source->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = d.MiscFlags = 0;
        d.StructureByteStride = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> copy;
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(device.GetD3D11Device()->CreateBuffer(&d, nullptr, &copy))) return {};
        device.GetD3D11Context()->CopyResource(copy.Get(), source);
        if (FAILED(device.GetD3D11Context()->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
        std::vector<uint8_t> v(static_cast<const uint8_t*>(m.pData), static_cast<const uint8_t*>(m.pData) + d.ByteWidth);
        device.GetD3D11Context()->Unmap(copy.Get(), 0);
        return v;
    }
    bool Starts(const std::vector<uint8_t>& a, const std::vector<uint8_t>& with) { return !with.empty() && a.size() >= with.size() && std::memcmp(a.data(), with.data(), with.size()) == 0; }
}

// ---- the device alone. False: there is none here
static bool DeviceAlone()
{
    using namespace RHI;
    for (const bool removable : { true, false })
    {
        g_Devices = {};
        g_Devices.removable = removable;
        D3D11Device device;
        if (!device.Initialize(Window("device lost test"), 320, 240)) { CHECK(!removable); return false; }
        CHECK(!device.IsLost() && g_Devices.made == 1 && (g_Devices.below != nullptr) == removable);

        struct Expect { std::string what; std::function<bool()> there; };
        std::vector<Expect> expect;
        std::vector<std::shared_ptr<void>> keep;
        const auto buffer = [&](const char* what, BufferType type, BufferUsage usage, uint32_t size, uint32_t stride, const void* data, bool refills = false)
        {
            BufferDesc d;
            d.type = type; d.usage = usage; d.size = size; d.stride = stride; d.initialData = data; d.debugName = what; d.makerRefills = refills;
            auto b = device.CreateBuffer(d);
            keep.push_back(b);
            return b;
        };
        const auto texture = [&](const char* what, std::function<void(TextureDesc&)> set, const void* data)
        {
            TextureDesc d;
            d.width = 16; d.height = 8; d.initialData = data; d.debugName = what;
            set(d);
            auto t = device.CreateTexture(d);
            keep.push_back(t);
            return t;
        };
        const auto fill = [&](const std::string& when, uint32_t seed)            // some of everything
        {
            const auto data = Noise(4096, seed);
            auto vertices = buffer("vertices", BufferType::Vertex, BufferUsage::Static, 1200, 12, data.data());
            expect.push_back({ when + ": vertices", [=, &device] { return Read(device, vertices.get()) == std::vector<uint8_t>(data.begin(), data.begin() + 1200); } });
            auto parts = buffer("structured", BufferType::Storage, BufferUsage::Dynamic, 1600, 16, data.data());
            expect.push_back({ when + ": structured", [=, &device] { return Starts(Read(device, parts.get()), { data.begin(), data.begin() + 1600 }); } });
            auto constants = buffer("constants", BufferType::Uniform, BufferUsage::Dynamic, 100, 0, nullptr);
            CHECK(constants->Update(data.data() + 7, 100));
            expect.push_back({ when + ": constants, written once", [=, &device] { return Starts(Read(device, constants.get()), { data.begin() + 7, data.begin() + 107 }) && !constants->ContentsLost(); } });
            auto fixed = buffer("constants it was made with", BufferType::Uniform, BufferUsage::Dynamic, 52, 0, data.data() + 3);
            expect.push_back({ when + ": constants it was made with", [=, &device] { return Starts(Read(device, fixed.get()), { data.begin() + 3, data.begin() + 55 }); } });
            auto refilled = buffer("its maker makes it", BufferType::Vertex, BufferUsage::Static, 1200, 12, data.data(), true);
            expect.push_back({ when + ": a buffer its maker makes again", [=] { return refilled->ContentsLost(); } });

            auto plain = texture("plain", [](TextureDesc&) {}, data.data());
            expect.push_back({ when + ": a picture", [=, &device] { return Read(device, plain.get()) == std::vector<uint8_t>(data.begin(), data.begin() + 16 * 8 * 4); } });
            auto levels = texture("levels of an array", [](TextureDesc& d) { d.type = TextureType::Texture2DArray; d.arraySize = 3; d.mipLevels = 3; }, data.data());
            const size_t slice = (16 * 8 + 8 * 4 + 4 * 2) * 4;
            expect.push_back({ when + ": an array's last level", [=, &device] { return Read(device, levels.get(), 2, 2) == std::vector<uint8_t>(data.begin() + 3 * slice - 32, data.begin() + 3 * slice); } });
            auto written = texture("written later", [](TextureDesc& d) { d.type = TextureType::Texture2DArray; d.arraySize = 2; d.mipLevels = 2; d.format = TextureFormat::R16_FLOAT; }, nullptr);
            CHECK(written->Update(data.data() + 11, 1, 1) && written->Update(data.data() + 50, 0, 0));
            CHECK(written->UpdateRegion(data.data() + 900, 3, 2, 5, 4));
            auto patched = std::vector<uint8_t>(data.begin() + 50, data.begin() + 50 + 16 * 8 * 2);
            for (int y = 0; y < 4; ++y) std::memcpy(&patched[((y + 2) * 16 + 3) * 2], &data[900 + y * 10], 10);
            expect.push_back({ when + ": a texture written later", [=, &device] { return Read(device, written.get()) == patched && !written->ContentsLost()
                                                                  && Read(device, written.get(), 1, 1) == std::vector<uint8_t>(data.begin() + 11, data.begin() + 11 + 8 * 4 * 2); } });
            auto cube = texture("cube", [](TextureDesc& d) { d.type = TextureType::TextureCube; d.width = d.height = 4; d.format = TextureFormat::RGBA16_FLOAT; }, nullptr);
            CHECK(cube->Update(data.data() + 128, 0, 5));
            expect.push_back({ when + ": a cube's last side", [=, &device] { return Read(device, cube.get(), 0, 5) == std::vector<uint8_t>(data.begin() + 128, data.begin() + 256); } });
            auto packed = texture("packed", [](TextureDesc& d) { d.width = d.height = 16; d.format = TextureFormat::BC7_UNORM; d.mipLevels = 5; }, data.data());
            auto volume = texture("volume", [](TextureDesc& d) { d.type = TextureType::Texture3D; d.width = d.height = d.depth = 8; d.format = TextureFormat::R8_UNORM; d.mipLevels = 2; }, data.data());
            expect.push_back({ when + ": a compressed one and a volume", [=] { return !packed->ContentsLost() && packed->GetNativeHandle() && !volume->ContentsLost() && volume->GetNativeHandle(); } });
            auto target = texture("target", [](TextureDesc& d) { d.isRenderTarget = true; }, nullptr);
            expect.push_back({ when + ": what is drawn into", [=] { return target->ContentsLost() && target->GetNativeHandle(); } });
            auto file = texture("its maker makes it", [](TextureDesc& d) { d.makerRefills = true; }, data.data());
            expect.push_back({ when + ": a picture its maker makes again", [=, &device] {
                if (!file->ContentsLost()) return false;
                TextureDesc d;
                d.width = 32; d.height = 4; d.initialData = data.data() + 64; d.makerRefills = true;
                return file->TakeLevels(*device.CreateTexture(d)) && !file->ContentsLost() && file->GetWidth() == 32 && Read(device, file.get()) == std::vector<uint8_t>(data.begin() + 64, data.begin() + 64 + 512); } });
            ShaderDesc program;
            program.debugName = "a shader";
            program.stage = ShaderStage::Vertex;
            program.sourceCode = "float4 main(float3 p : POSITION) : SV_Position { return float4(p, 1) * " + std::to_string(seed) + "; }";
            auto vs = device.CreateShader(program);
            program.stage = ShaderStage::Pixel;
            program.sourceCode = "float4 main() : SV_Target { return " + std::to_string(seed) + "; }";
            auto ps = device.CreateShader(program);
            PipelineDesc drawn;
            drawn.vertexShader = vs.get();
            drawn.pixelShader = ps.get();
            drawn.inputLayout = { VertexAttribute(VertexAttributeType::Position, DataFormat::Float3, "POSITION") };
            auto pipeline = device.CreatePipeline(drawn);
            CHECK(vs->IsValid() && ps->IsValid() && pipeline->IsValid());
            expect.push_back({ when + ": shaders and a pipeline", [=] {
                const auto* p = static_cast<D3D11Pipeline*>(pipeline.get());
                return static_cast<D3D11Shader*>(vs.get())->GetD3D11Shader() && static_cast<D3D11Shader*>(ps.get())->GetD3D11Shader() && p->IsValid() && p->GetInputLayout() && p->GetRasterizerState() && p->GetBlendState() && p->GetDepthStencilState(); } });
            SamplerDesc s;
            auto sampler = device.CreateSampler(s);
            keep.push_back(sampler);
            expect.push_back({ when + ": a sampler", [=] { return sampler && sampler->IsValid(); } });
        };
        fill("before", 1);
        QueryDesc queryDesc;
        auto query = device.CreateQuery(queryDesc);
        auto readback = device.CreateTextureReadback();
        readback->Request(static_cast<ITexture*>(device.GetBackBuffer()));
        CHECK(query && readback);

        ID3D11Device* old = device.GetD3D11Device();
        old->AddRef();
        TakeAway(device);
        {
            PresentSaysAllIsWell quiet;
            device.Present();
        }
        CHECK(device.IsLost());
        fill("while there was none", 2);                                           // does not throw
        device.Present();
        device.Resize(400, 300);
        g_Devices.refuse = 2;
        CHECK(!device.Renew() && device.IsLost());
        CHECK(!device.Renew() && device.IsLost());
        fill("between two tries", 3);

        // loading threads go on meanwhile
        std::atomic<bool> stop{ false };
        struct Made { std::shared_ptr<ITexture> t; std::vector<uint8_t> is; };
        std::vector<Made> made[4];
        std::atomic<int> threw{ 0 };
        std::atomic<bool> renewing{ false };
        std::vector<std::thread> threads;
        for (int i = 0; i < 4; ++i)
            threads.emplace_back([&, i]
            {
                for (uint32_t n = 0; !stop; ++n)
                {
                    TextureDesc d;
                    d.width = d.height = 16;
                    const auto data = Noise(1024, n * 4 + i);
                    d.initialData = data.data();
                    const bool now = renewing;
                    try { auto t = device.CreateTexture(d); if (now || renewing || n % 64 == 0) made[i].push_back({ t, data }); }
                    catch (const std::exception&) { ++threw; }
                }
            });
        for (int round = 0; round < 3; ++round)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            renewing = true;
            Sleep(2);
            CHECK(device.Renew() && !device.IsLost());
            renewing = false;
            if (round == 2) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            TakeAway(device);
            device.Present();
            CHECK(device.IsLost());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        stop = true;
        for (auto& t : threads) t.join();
        size_t many = 0, wrong = 0;
        for (auto& list : made) for (auto& m : list) { ++many; wrong += m.t->ContentsLost() || Read(device, m.t.get()) != m.is; }
        std::printf("made on loading threads meanwhile: %zu, wrong %zu, threw %d\n", many, wrong, threw.load());
        CHECK(many > 100 && wrong == 0 && threw == 0);

        for (const Expect& e : expect) if (!e.there()) { std::printf("FAIL (%s) %s\n", removable ? "taken away" : "as if", e.what.c_str()); ++fails; }
        CHECK(device.GetBackBuffer() && device.GetBackBuffer()->GetWidth() == 400 && device.GetBackBuffer()->GetHeight() == 300 && device.GetDepthBuffer());
        CHECK(query->IsValid() && query->IsReady());                                // (nobody waits for what was measured on the old one)
        std::vector<uint8_t> pixels;
        for (int i = 0; i < 200 && pixels.empty(); ++i) { readback->Request(device.GetBackBuffer()); device.Present(); readback->Latest(pixels); Sleep(1); }
        CHECK(pixels.size() == 400u * 300u * 4u);
        device.Present();
        CHECK(!device.IsLost());
        const unsigned long holders = Holders(old);
        std::printf("holders of the first device: %lu (this test)\n", holders);
        CHECK(holders == 1);
        old->Release();
    }
    return true;
}

// ---- pictures
namespace
{
    constexpr int kWidth = 480, kHeight = 320;
    fs::path g_Look;

    std::string WritePicture(const fs::path& path, int size, const std::function<XMINT3(int, int)>& pixel)
    {
        std::vector<uint8_t> file(18, 0);
        file[2] = 2;
        file[12] = file[14] = uint8_t(size & 0xff);
        file[13] = file[15] = uint8_t(size >> 8);
        file[16] = 32; file[17] = 0x28;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) { const XMINT3 c = pixel(x, y); file.insert(file.end(), { uint8_t(c.z), uint8_t(c.y), uint8_t(c.x), 255 }); }
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
        return path.generic_string();
    }
    using Pixels = std::vector<uint8_t>;
    void Save(const Pixels& p, const std::string& name)
    {
        if (g_Look.empty() || p.size() != size_t(kWidth) * kHeight * 4) return;
        std::ofstream out(g_Look / (name + ".ppm"), std::ios::binary);
        out << "P6\n" << kWidth << " " << kHeight << "\n255\n";
        for (size_t i = 0; i < p.size(); i += 4) out.write(reinterpret_cast<const char*>(&p[i]), 3);
    }
    // Pixels that differ by more than the dither does (one step, another way each time)
    int Different(const Pixels& a, const Pixels& b)
    {
        if (a.empty() || a.size() != b.size()) return -1;
        int n = 0;
        for (size_t i = 0; i < a.size(); i += 4) n += std::abs(a[i] - b[i]) > 2 || std::abs(a[i + 1] - b[i + 1]) > 2 || std::abs(a[i + 2] - b[i + 2]) > 2;
        return n;
    }

    struct World                                     // a bit of everything the engine draws
    {
        Renderer& renderer;
        std::shared_ptr<RHI::IGraphicsDevice> device;
        Scene scene, forest, hud;
        WorldSystems systems, forestSystems;
        Entity terrain, wall, sign, scatter;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        struct Place { const char* name; Scene* scene; XMFLOAT3 eye; float pitch, yaw; };
        std::vector<Place> places;

        World(Renderer& r, const fs::path& folder) : renderer(r), device(r.GetDevice())
        {
            view = r.CreateView("device lost");
            view->SetSize(kWidth, kHeight);
            view->SetAntiAliasing(AntiAliasing::Off);
            camera->SetProjectionParams(0.9f, float(kWidth) / kHeight, 0.1f, 3000.0f);
            SceneEnvironment day;
            day.sky = SceneEnvironment::Sky::Procedural;
            Environment::SetTimeOfDay(day, 15.0f);
            const Environment::BuiltSky built = Environment::BuildSky(day, 64);
            EnvironmentQuality quality;
            quality.specularSize = 32;
            quality.sampleCount = 16;
            r.SetEnvironmentMap(EnvironmentMap::Upload(*device, EnvironmentMap::Prepare(built.cube, quality, &*built.painted), "sky"));
            RenderEnvironment e;
            Environment::ApplyLighting(day, e);
            e.autoExposure.enabled = false;
            r.SetEnvironment(e);
            SceneFactory::CreateSky(scene, device, {});

            // the ground: an image on its first layer, sand painted, a hill raised, a hole
            const auto bricks = [](int x, int y) { const int v = ((x >> 4) ^ (y >> 4)) & 1; return XMINT3{ v ? 200 : 60, 90 + (x * 7 + y * 3) % 60, 40 }; };
            const auto tiles = [](int x, int y) { const int v = ((x >> 7) ^ (y >> 7)) & 1, fine = ((x ^ y) & 4) * 12; return XMINT3{ v ? 200 : 40, 60 + fine, v ? 40 : 200 }; };
            const std::string layer = WritePicture(folder / "layer.tga", 256, bricks), picture = WritePicture(folder / "picture.tga", 1024, tiles);
            SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.35f, -0.6f, -0.6f }, { 1.0f, 0.95f, 0.86f }, 3.0f).Get<LightComponent>().castsShadows = true;
            TerrainSettings flat = TerrainEditing::FlatSettings(129, 129, 1.0f);
            terrain = SceneFactory::CreateTerrain(scene, device, "Ground", flat, MaterialFactory::CreateTerrainMaterial("Ground"));
            TransformSystem::Update(scene);
            TerrainComponent& t = terrain.Get<TerrainComponent>();
            t.layers[0].albedo = ImageLoader::LoadForSlot(*device, layer, TerrainAlbedoSlot(0));
            t.layers[0].tile = 6.0f;
            TerrainLayers::SyncMaterial(t.layers, *terrain.Get<MeshRendererComponent>().materials[0]);
            TerrainBrush brush;
            brush.radius = 7.0f; brush.strength = 1.0f; brush.hardness = 0.7f;
            {
                TerrainEditing::PaintStroke paint(scene, terrain, 3, brush, device);
                for (int i = 0; i < 40; ++i) paint.Move(-9.0f, 6.0f, 1.0f / 30.0f);
                paint.Finish();
                TerrainEditing::Stroke hill(scene, terrain, TerrainTool::Raise, brush, 10.0f, 12.0f, device);
                for (int i = 0; i < 40; ++i) hill.Move(10.0f, 12.0f, 1.0f / 30.0f);
                hill.Finish();
                brush.radius = 3.0f;
                TerrainEditing::HoleStroke hole(scene, terrain, brush, false, device);
                hole.Move(0.0f, 14.0f);
                CHECK(hole.Finish());
            }
            TerrainWater::CreateSea(scene, -1.0f, 600.0f, device);

            // a picture from a file (streamed), one from memory, a mesh that is changed after it was made
            const auto stands = [&](const char* name, XMFLOAT3 at, std::shared_ptr<Material> look)
            {
                Entity c = SceneFactory::CreateCube(scene, device, name, 2.0f, look);
                c.Get<TransformComponent>().position = at;
                return c;
            };
            auto look = MaterialFactory::CreateLitMaterial("picture");
            look->SetTexture(TextureSlot::Diffuse, ImageLoader::LoadForSlot(*device, picture, TextureSlot::Diffuse, true, true));
            wall = stands("Wall", { -4, 2, 2 }, look);
            const auto dots = Noise(32 * 32 * 4, 9);
            auto memory = MaterialFactory::CreateLitMaterial("memory");
            memory->SetTexture(TextureSlot::Diffuse, ImageLoader::CreateTexture2DFromRGBA8(*device, dots.data(), 32, 32, "dots", TextureColorSpace::SRGB));
            sign = stands("Sign", { 0, 2, 2 }, memory);
            auto red = MaterialFactory::CreateLitMaterial("red");
            red->SetMetallic(1.0f);
            red->SetRoughness(0.1f);
            Entity ball = stands("Ball", { 4, 2, 2 }, red);
            ball.Get<MeshRendererComponent>().mesh = Mesh::CreateSphere(device, 1.3f, 32);

            Entity fire = scene.CreateEntity("Fire");
            fire.Get<TransformComponent>().position = { -2, 1, 0 };
            fire.Add<ParticleEmitterComponent>().settings = Particles::CampfireEffect();
            Entity probe = scene.CreateEntity("Probe");
            probe.Get<TransformComponent>().position = { 2, 3, 0 };                    // the ball reflects what is round it, not only the sky
            ReflectionProbeComponent p;
            p.size = { 30, 12, 30 };
            probe.Add<ReflectionProbeComponent>(p);
            TransformSystem::Update(scene);
            for (int i = 0; i < 60; ++i) ParticleSystem::Update(scene, 1.0f / 60.0f);

            const auto rect = [&](XMFLOAT2 at, XMFLOAT2 size) { Entity h = hud.CreateEntity("rect"); ScreenRectComponent s; s.anchor = s.pivot = { 0, 0 }; s.offset = at; s.size = size; h.Add<ScreenRectComponent>(s); return h; };
            rect({ 40, 40 }, { 300, 200 }).Add<ScreenImageComponent>().picture = picture;
            ScreenTextComponent words;
            words.text = "Back again"; words.size = 120;
            rect({ 400, 40 }, { 1200, 200 }).Add<ScreenTextComponent>(words);
            view->SetScreen(std::make_shared<ScreenDrawList>(ScreenDrawing::Build(hud, kWidth, kHeight, { .playing = false })));

            // rocks far away: pictures of themselves
            SceneFactory::CreateDirectionalLight(forest, "Sun", { -0.55f, -0.6f, -0.5f }, { 1, 1, 1 }, 2.0f);
            Entity plane = forest.CreateEntity("Plane");
            auto& mesh = plane.Add<MeshRendererComponent>();
            mesh.mesh = Mesh::CreatePlane(device, 120.0f, 120.0f);
            mesh.materials = { MaterialFactory::CreateLitMaterial("plane") };
            ScatterItem item;
            item.spacing = 9.0f;
            item.viewDistance = 5000.0f;
            auto model = std::make_shared<FoliageModel>();
            FoliagePart part;
            part.mesh = Mesh::CreateSphere(device, 2.0f, 24);
            part.material = MaterialFactory::CreateLitMaterial("rock");
            part.material->SetDiffuseColor({ 0.8f, 0.2f, 0.1f, 1 });
            XMStoreFloat4x4(&part.local, XMMatrixTranslation(0, 2, 0));
            part.moved = true;
            model->parts.push_back(part);
            IndexMaterials(*model);
            model->radius = 4.0f;
            model->height = 4.0f;
            item.variants[0].shape = "ball";
            item.variants[0].loaded = model;
            scatter = forest.CreateEntity("Scatter");
            ScatterComponent made;
            made.surfaces = { forest.GetUuid(plane) };
            made.AddItem(item);
            scatter.Add<ScatterComponent>(std::move(made));
            TransformSystem::Update(forest);
            std::shared_ptr<const FoliageModels> shapes;
            ScatterSystem::Finish(forest, shapes, device);

            places = {
                { "things",  &scene,  { 0.0f, 4.0f, -7.0f }, -0.20f, XM_PI },
                { "ground",  &scene,  { 0.0f, 26.0f, 8.0f }, -1.5f,  XM_PI },
                { "sea",     &scene,  { 0.0f, 9.0f, 50.0f }, -0.15f, XM_PI + 0.3f },
                { "forest",  &forest, { 0.0f, 40.0f, -170.0f }, -0.2f, XM_PI },
            };
        }
        void Show(const Place& p)
        {
            renderer.SetTime(20.0f);
            (p.scene == &scene ? systems : forestSystems).Update(*p.scene, device);
            TransformSystem::Update(*p.scene);
            camera->SetPosition(p.eye);
            camera->SetRotation({ p.pitch, p.yaw, 0 });
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, p.scene, camera);
        }
        // All places, once everything in them is there
        std::vector<Pixels> Draw()
        {
            std::vector<Pixels> all;
            for (const Place& p : places)
            {
                TextureStreaming::Expect();
                const auto start = std::chrono::steady_clock::now();
                int quiet = 0;
                while (quiet < 20 && std::chrono::steady_clock::now() - start < std::chrono::seconds(45))
                {
                    Show(p);
                    renderer.Present();
                    const bool ready = TextureStreaming::Settled() && (p.scene != &forest || view->GetStats().impostorsDrawn > 0);
                    quiet = ready ? quiet + 1 : 0;
                }
                if (quiet < 20)
                {
                    std::printf("FAIL %s: not all of it came (pictures %d, impostors %u)\n", p.name, TextureStreaming::Settled(), view->GetStats().impostorsDrawn);
                    ++fails;
                }
                if (p.scene == &scene) CHECK(renderer.CaptureReflectionProbes(scene));           // (those that are wanted)
                Show(p);
                Pixels rgba;
                device->ReadTexture(view->GetTexture(), 0, 0, rgba);
                renderer.Present();
                all.push_back(std::move(rgba));
            }
            return all;
        }
        void Same(const std::vector<Pixels>& before, const std::vector<Pixels>& after, const char* when)
        {
            for (size_t i = 0; i < places.size(); ++i)
            {
                const int n = Different(before[i], after[i]);
                std::printf("%-28s %-8s %d pixels of %d are different\n", when, places[i].name, n, kWidth * kHeight);
                if (n < 0 || n > kWidth * kHeight / 2000) { std::printf("FAIL %s, %s\n", when, places[i].name); ++fails; }
                Save(after[i], std::string(places[i].name) + " " + when);
            }
        }
    };
}

static void Pictures()
{
    g_Devices = {};
    const fs::path folder = fs::temp_directory_path() / ("device_lost_" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(folder);
    TextureCache::SetDirectory((folder / "cache").generic_string());
    {
        Renderer renderer;
        CHECK(renderer.Init(Window("device lost pictures"), 320, 240));
        renderer.SetVSync(false);
        World w(renderer, folder);
        auto& device = static_cast<RHI::D3D11Device&>(*renderer.GetDevice());
        CHECK(renderer.KeepDevice() && g_Devices.made == 1);

        const std::vector<Pixels> before = w.Draw();
        for (size_t i = 0; i < before.size(); ++i) Save(before[i], std::string(w.places[i].name) + " before");
        w.Same(before, w.Draw(), "drawn twice");                                  // (what the comparison is worth)
        for (size_t i = 0; i < before.size(); ++i)
            for (size_t k = 0; k < i; ++k) CHECK(Different(before[i], before[k]) > kWidth * kHeight / 4);

        const auto back = [&](const char* when)
        {
            CHECK(renderer.DeviceLost());
            const auto start = std::chrono::steady_clock::now();
            CHECK(renderer.KeepDevice() && !renderer.DeviceLost());
            std::printf("back after %.2f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
            w.Same(before, w.Draw(), when);
        };

        // The next one can be taken away again. Windows gives out the dead one as long as anybody has it, and a thread that is at a shader has it until it
        // is through: seconds, on a busy computer. So this asks again until there is one, as Application does. Returns how often it asked.
        const auto another = [&]
        {
            g_Devices.removable = false;                                          // (the first lets go of the dead one)
            device.AssumeLost();
            CHECK(renderer.KeepDevice());
            g_Devices.removable = true;
            device.AssumeLost();
            int asked = 1;
            for (; !renderer.KeepDevice() && asked < 600; ++asked) Sleep(100);
            CHECK(!renderer.DeviceLost() && g_Devices.below != nullptr);
            return asked;
        };

        // between two frames
        TakeAway(device);
        renderer.Present();
        back("between two frames");

        // nobody has anything of the old one, once the one after it is there (the device itself keeps the last one that long)
        ID3D11Device* old = device.GetD3D11Device();
        old->AddRef();
        device.AssumeLost();
        back("as if");
        another();

        // in the middle of a frame
        w.Show(w.places[0]);
        TakeAway(device);
        for (const World::Place& p : w.places) w.Show(p);
        renderer.Present();
        CHECK(renderer.DeviceLost());
        back("in the middle of a frame");
        const unsigned long holders = Holders(old);
        std::printf("holders of an old device: %lu (this test)\n", holders);
        CHECK(holders == 1);
        old->Release();

        another();

        // none for a while: frames go by, the window is changed, things are made, drawn into and changed
        TakeAway(device);
        renderer.Present();
        g_Devices.refuse = 3;
        for (int i = 0; i < 3; ++i)
        {
            CHECK(!renderer.KeepDevice() && renderer.DeviceLost());
            for (const World::Place& p : w.places) w.Show(p);
            renderer.Present();
        }
        renderer.OnWindowResize(500, 400);
        TerrainBrush brush;
        brush.radius = 7.0f; brush.strength = 1.0f; brush.hardness = 0.7f;
        {
            TerrainEditing::PaintStroke paint(w.scene, w.terrain, 2, brush, w.device);
            for (int i = 0; i < 40; ++i) paint.Move(-9.0f, -4.0f, 1.0f / 30.0f);
            paint.Finish();
        }
        w.sign.Get<MeshRendererComponent>().mesh = Mesh::CreateSphere(w.device, 1.5f, 24);
        w.sign.Get<MeshRendererComponent>().materials[0]->SetDiffuseColor({ 0.1f, 1.0f, 0.1f, 1.0f });
        // a loading thread made its picture while there was none, and says so only afterwards
        PreparedImage image = ImageLoader::PrepareTexture2D((folder / "picture.tga").generic_string(), TextureColorSpace::SRGB, true);
        const std::shared_ptr<RHI::ITexture> late = ImageLoader::CreateLevels(*w.device, image);
        CHECK(late && late->ContentsLost());
        CHECK(renderer.KeepDevice());
        TextureStreaming::Add(late, image);
        CHECK(device.GetBackBuffer()->GetWidth() == 500 && device.GetBackBuffer()->GetHeight() == 400);
        const std::vector<Pixels> changed = w.Draw();
        CHECK(!late->ContentsLost());
        for (size_t i = 0; i < changed.size(); ++i) Save(changed[i], std::string(w.places[i].name) + " changed meanwhile");
        CHECK(Different(before[0], changed[0]) > 500 && Different(before[1], changed[1]) > 500);      // what was done meanwhile shows
        CHECK(Different(before[3], changed[3]) < kWidth * kHeight / 2000);

        // ... and stays when it happens once more, while pictures are on their way
        another();
        TextureStreaming::Expect();
        w.Show(w.places[1]);
        TakeAway(device);
        renderer.Present();
        CHECK(renderer.KeepDevice());
        w.Same(changed, w.Draw(), "and again");

        // somebody has the dead one for a while yet: there is none until they let go of it, and then there is
        {
            another();
            ID3D11Device* dead = device.GetD3D11Device();
            dead->AddRef();
            TakeAway(device);
            renderer.Present();
            CHECK(renderer.KeepDevice());
            std::thread busy([dead] { Sleep(1500); dead->Release(); });
            const int asked = another();
            busy.join();
            std::printf("asked %d times while somebody had the dead one\n", asked);
            CHECK(asked > 1);
            w.Same(changed, w.Draw(), "once it was let go of");
        }

        // again and again, a frame or none in between: nothing is lost and nothing piles up
        const size_t textures = RHI::D3D11Texture::LiveBytes();
        for (int i = 0; i < 5; ++i)
        {
            another();
            TakeAway(device);
            renderer.Present();
            CHECK(renderer.KeepDevice());
            if (i & 1) { w.Show(w.places[0]); renderer.Present(); }
        }
        w.Same(changed, w.Draw(), "five times");
        std::printf("textures: %zu KB, then %zu KB\n", textures / 1024, RHI::D3D11Texture::LiveBytes() / 1024);
        CHECK(RHI::D3D11Texture::LiveBytes() < textures + textures / 20);
    }
    std::error_code ec;
    fs::remove_all(folder, ec);
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 3 && std::strcmp(argv[1], "--look") == 0) { g_Look = fs::absolute(argv[2]); fs::create_directories(g_Look); }
    fs::current_path(fs::path(SHADER_DIR).parent_path().parent_path().parent_path());
    RHI::D3D11Device::SetMaker(MakeRemovableDevice);
    RHI::ShaderBytecodeCache::SetDirectory((fs::temp_directory_path() / "dxengine_device_lost_shaders").generic_string());      // (a minute, the first time)
    try
    {
        if (!DeviceAlone()) { std::printf("SKIPPED: no device that can be taken away\n"); return fails ? 1 : 0; }
        Pictures();
    }
    catch (const std::exception& e) { std::printf("FAIL thrown: %s\n", e.what()); ++fails; }       // (a lost device is no exception)
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
