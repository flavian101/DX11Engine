// ============================================================================
// glass_tests: glass and water drawn and read back.
//   - what lies behind clear glass shows through it unchanged but for what the glass reflects; a pane bends nothing, a filled ball turns the
//     picture round; rough glass blurs; coloured glass takes its colour on with the way through it; metal is never glass
//   - what stands before a glass is not seen in it; of two glasses one shows the other; the depth afterwards is that of the solid things
//   - water shows its bed, moved by the ripples, and takes red away first; a thing under water is drawn before it, one above after it
//   - the fog between is counted once; the debug layer of D3D11 has nothing to say
//
// glass_tests --look <folder> [<model>]: kinds of glass, a lake and the model as pictures (.ppm).
// glass_tests --cost: what a full glass, clear and rough, and a full sea cost at 1920 x 1080.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "assets/model/ModelLoader.h"
#include "camera/Camera.h"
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
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <DirectXCollision.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <algorithm>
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
    constexpr int kSize = 512;

    struct Picture
    {
        int width = kSize, height = kSize;
        std::vector<uint8_t> rgba;
        const uint8_t* At(int x, int y) const { return &rgba[(static_cast<size_t>(y) * width + x) * 4]; }
        int operator()(int x, int y, int channel) const { return At(x, y)[channel]; }
        float Linear(int x, int y, int channel) const
        {
            const float v = At(x, y)[channel] / 255.0f;
            return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        void Save(const std::filesystem::path& file) const
        {
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << width << " " << height << "\n255\n";
            for (size_t i = 0; i < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
        }
    };

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        RenderEnvironment environment;
        int width = kSize, height = kSize;
        explicit Stage(Renderer& r, int w = kSize, int h = kSize) : renderer(r), width(w), height(h)
        {
            view = r.CreateView("glass");
            view->SetSize(w, h);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0.0f, 0.0f, 0.0f);
            camera->SetProjectionParams(0.8f, static_cast<float>(w) / h, 0.1f, 200.0f);
            camera->SetPosition({ 0, 0, 6 });                       // looking down -z: +x is to the right of ... see Right()
            camera->SetRotation({ 0, 0, 0 });
            environment.ambientIntensity = 0.0f;                    // the measured pictures: nothing but things that glow
            environment.toneMapper = ToneMapper::Linear;
            environment.bloom.enabled = false;
            environment.ambientOcclusion.enabled = false;
        }
        Entity Add(const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& look, XMFLOAT3 at = { 0, 0, 0 }, XMFLOAT3 scale = { 1, 1, 1 })
        {
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Thing", 1.0f, look);
            e.Get<MeshRendererComponent>().mesh = mesh;
            e.Get<TransformComponent>().position = at;
            e.Get<TransformComponent>().scale = scale;
            return e;
        }
        void Show()
        {
            renderer.SetEnvironment(environment);
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
        }
        Picture Draw()
        {
            Show();
            Picture p;
            p.width = width; p.height = height;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p.rgba);
            renderer.Present();
            p.rgba.resize(static_cast<size_t>(width) * height * 4);
            return p;
        }
    };

    // glows evenly and is lit by nothing
    std::shared_ptr<Material> Glow(float r, float g, float b, std::shared_ptr<RHI::ITexture> picture = nullptr)
    {
        auto m = MaterialFactory::CreateUnlitMaterial("glow");
        m->SetDiffuseColor({ r, g, b, 1.0f });
        if (picture) m->SetTexture(TextureSlot::Diffuse, std::move(picture));
        return m;
    }

    std::shared_ptr<Material> Glass(float thickness, float roughness = 0.0f)
    {
        auto m = MaterialFactory::CreateGlassMaterial();
        m->SetRoughness(roughness);
        m->SetRefraction(1.5f, thickness);
        m->SetSpecularLevel(0.0f);                                  // reflects nothing: what is measured is what comes through
        return m;
    }

    std::shared_ptr<RHI::ITexture> Tiles(RHI::IGraphicsDevice& device, int tiles, const uint8_t a[3], const uint8_t b[3])
    {
        constexpr int size = 512;
        std::vector<uint8_t> px;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                const uint8_t* c = ((x * tiles / size) + (y * tiles / size)) % 2 ? a : b;
                px.insert(px.end(), { c[0], c[1], c[2], 255 });
            }
        PreparedImage image = ImageLoader::PrepareFromRGBA8(std::move(px), size, size, "tiles" + std::to_string(tiles) + std::to_string(a[0]), TextureColorSpace::SRGB);
        return ImageLoader::CreatePrepared(device, image);
    }

    void Outdoors(Stage& s)
    {
        s.environment = RenderEnvironment{};
        s.view->SetAntiAliasing(AntiAliasing::Temporal);
        s.view->SetClearColor(0.45f, 0.6f, 0.85f);
        Entity sun = SceneFactory::CreateDirectionalLight(s.scene, "Sun", { -0.45f, -0.75f, -0.5f }, { 1.0f, 0.95f, 0.86f }, 3.0f);
        sun.Get<LightComponent>().castsShadows = true;
    }

    Picture Settled(Stage& s)
    {
        for (int i = 0; i < 12; ++i) s.Draw();
        return s.Draw();
    }

    // A lake over a tiled bed that gets deeper away from the shore, with posts and a ball in it.
    void Lake(Stage& s, const std::shared_ptr<RHI::ITexture>& tiles)
    {
        const auto device = s.renderer.GetDevice();
        auto bed = MaterialFactory::CreateLitMaterial("bed");
        bed->SetDiffuseColor({ 1, 1, 1, 1 });
        bed->SetRoughness(0.9f);
        bed->SetTexture(TextureSlot::Diffuse, tiles);
        Entity ground = s.Add(Mesh::CreatePlane(device, 30.0f, 30.0f), bed, { 0, -1.3f, -8.0f });
        XMStoreFloat4(&ground.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(-0.13f, 0, 0));
        s.Add(Mesh::CreatePlane(device, 60.0f, 60.0f), MaterialFactory::CreateWaterMaterial(), { 0, 0, -8.0f });
        auto post = MaterialFactory::CreateLitMaterial("post");
        post->SetDiffuseColor({ 0.55f, 0.1f, 0.05f, 1 });
        for (int i = 0; i < 4; ++i) s.Add(Mesh::CreateCube(device, 1.0f), post, { -3.0f + 2.0f * i, 0.0f, 1.0f - 2.5f * i }, { 0.25f, 3.0f, 0.25f });
        s.camera->SetPosition({ 0, 2.6f, 9.0f });
        s.camera->SetRotation({ -0.30f, 0, 0 });
    }

    int Cost(Renderer& renderer)
    {
        renderer.SetVSync(false);
        renderer.SetGpuProfilingEnabled(true);
        const uint8_t light[3] = { 225, 215, 195 }, dark[3] = { 90, 70, 60 };
        const auto tiles = Tiles(*renderer.GetDevice(), 16, light, dark);
        for (const char* what : { "nothing", "clear glass", "rough glass", "eight rough glasses", "a lake" })
        {
            const std::string kind = what;
            Stage s(renderer, 1920, 1080);
            if (kind == "a lake") Lake(s, tiles);
            else s.Add(Mesh::CreateQuad(renderer.GetDevice(), 20.0f, 20.0f), Glow(1, 1, 1, tiles), { 0, 0, -4 });
            const auto pane = Mesh::CreateQuad(renderer.GetDevice(), 12.0f, 6.0f);
            if (kind == "clear glass" || kind == "rough glass") s.Add(pane, Glass(0.2f, kind == "rough glass" ? 0.4f : 0.0f), { 0, 0, 1 });
            if (kind == "eight rough glasses") for (int i = 0; i < 8; ++i) s.Add(pane, Glass(0.2f, 0.4f), { 0, 0, 2.0f - 0.4f * i });
            for (int i = 0; i < 250; ++i) { s.Show(); renderer.Present(); }
            for (const GpuScopeTiming& scope : renderer.GetGpuTimings().scopes)
                if (scope.name.find("transparent") != std::string::npos) std::printf("  %-22s %-28s %7.3f ms\n", what, scope.name.c_str(), scope.avgMs);
        }
        return 0;
    }

    int LookAt(Renderer& renderer, const std::filesystem::path& folder, const std::string& model)
    {
        std::filesystem::create_directories(folder);
        const auto device = renderer.GetDevice();
        EnvBake::ProceduralSky sky;
        sky.sunRadiance = 0.0f;
        renderer.SetEnvironmentMap(EnvironmentMap::Bake(*device, EnvBake::MakeProceduralSky(sky, 128), "test sky"));
        const uint8_t light[3] = { 225, 215, 195 }, dark[3] = { 90, 70, 60 }, blue[3] = { 60, 90, 130 };
        const auto floorTiles = Tiles(*device, 16, light, dark), wallTiles = Tiles(*device, 10, light, blue);
        {
            Stage s(renderer, 1280, 640);
            Outdoors(s);
            auto floor = MaterialFactory::CreateLitMaterial("floor");
            floor->SetDiffuseColor({ 1, 1, 1, 1 }); floor->SetRoughness(0.8f); floor->SetTexture(TextureSlot::Diffuse, floorTiles);
            auto wall = MaterialFactory::CreateOverride(floor);
            wall->SetTexture(TextureSlot::Diffuse, wallTiles);
            s.Add(Mesh::CreatePlane(device, 16.0f, 16.0f), floor, { 0, -0.6f, 0 });
            s.Add(Mesh::CreateCube(device, 1.0f), wall, { 0, 2.0f, -4.0f }, { 16.0f, 5.2f, 0.1f });
            const auto ball = Mesh::CreateSphere(device, 0.6f, 64);
            const auto cube = Mesh::CreateCube(device, 1.0f);
            const auto put = [&](int i, const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& m, XMFLOAT3 scale = { 1, 1, 1 })
            {
                return s.Add(mesh, m, { 3.75f - 1.5f * (i % 6), i < 6 ? 0.0f : 1.6f, 0.0f }, scale);
            };
            const auto clear = [&](float thickness, float rough) { auto m = Glass(thickness, rough); m->SetSpecularLevel(1.0f); return m; };
            put(0, ball, clear(0.0f, 0.0f));                                        // a bulb
            put(1, ball, clear(0.8f, 0.0f));                                        // a filled ball
            put(2, ball, clear(0.8f, 0.2f));
            put(3, ball, clear(0.8f, 0.5f));
            auto green = clear(0.8f, 0.0f); green->SetAbsorption(0.4f, { 0.1f, 0.6f, 0.3f });
            put(4, ball, green);
            auto diamond = clear(0.8f, 0.0f); diamond->SetRefraction(2.4f, 0.8f); diamond->SetSpecularLevel(4.0f);
            put(5, ball, diamond);
            put(6, cube, clear(1.0f, 0.0f), { 1.2f, 1.2f, 0.05f });                 // a window
            put(7, cube, clear(1.0f, 0.3f), { 1.2f, 1.2f, 0.05f });                 // a frosted one
            auto stained = clear(0.0f, 0.0f); stained->SetDiffuseColor({ 0.9f, 0.15f, 0.1f, 1 });
            put(8, cube, stained, { 1.2f, 1.2f, 0.05f });
            put(9, cube, clear(0.7f, 0.0f));
            // a glass with a drink in it: the one inside is drawn first
            Entity outer = put(10, ball, clear(0.0f, 0.0f));
            auto drink = clear(0.5f, 0.0f); drink->SetAbsorption(0.3f, { 0.9f, 0.35f, 0.05f });
            s.Add(ball, drink, { outer.Get<TransformComponent>().position.x, 1.5f, 0 }, { 0.75f, 0.6f, 0.75f });
            // glass behind glass
            put(11, ball, clear(0.8f, 0.0f));
            s.Add(cube, clear(1.0f, 0.0f), { 3.75f - 1.5f * 5, 1.6f, 1.2f }, { 0.8f, 0.8f, 0.05f });
            s.camera->SetPosition({ 0, 1.0f, 8.0f });
            s.camera->SetRotation({ -0.03f, 0, 0 });
            Settled(s).Save(folder / "glass.ppm");
        }
        {
            Stage s(renderer, 1280, 640);
            Outdoors(s);
            Lake(s, floorTiles);
            Settled(s).Save(folder / "lake.ppm");
            s.camera->SetPosition({ 0, 1.2f, 6.0f });
            s.camera->SetRotation({ -0.45f, 0, 0 });
            Settled(s).Save(folder / "lake_near.ppm");
        }
        if (model.empty()) return 0;
        ModelLoader loader(device);
        const auto asset = loader.LoadModel(model);
        if (!asset) { std::printf("%s could not be loaded\n", model.c_str()); return 1; }
        Stage s(renderer, 900, 900);
        Outdoors(s);
        SceneFactory::Instantiate(s.scene, asset, "Model");
        TransformSystem::Update(s.scene);
        DirectX::BoundingBox all; bool any = false;
        for (auto [e, t, r] : s.scene.Registry().view<TransformComponent, MeshRendererComponent>().each())
        {
            const auto local = r.mesh->GetBoundingBox();
            DirectX::BoundingBox box;
            DirectX::BoundingBox::CreateFromPoints(box, XMLoadFloat3(&local.min), XMLoadFloat3(&local.max));
            box.Transform(box, XMLoadFloat4x4(&t.world));
            if (any) DirectX::BoundingBox::CreateMerged(all, all, box); else all = box;
            any = true;
            for (size_t i = 0; i < r.mesh->GetDrawnSubmeshCount(); ++i)
                if (const auto m = i < r.materials.size() && r.materials[i] ? r.materials[i] : r.mesh->GetMaterial(i))
                    std::printf("  %s: glass %.2f thickness %.2f rough %.2f alpha %.2f blend %d\n", m->GetName().c_str(), m->GetProperties().transmission,
                                m->GetProperties().thickness, m->GetRoughness(), m->GetProperties().alpha, static_cast<int>(m->GetBlendMode()));
        }
        const float radius = std::sqrt(all.Extents.x * all.Extents.x + all.Extents.y * all.Extents.y + all.Extents.z * all.Extents.z);
        s.camera->SetProjectionParams(0.8f, 1.0f, radius * 0.01f, radius * 20.0f);
        s.camera->SetPosition({ all.Center.x, all.Center.y + radius * 1.0f, all.Center.z + radius * 1.6f });
        s.camera->SetRotation({ -0.55f, 0, 0 });
        Settled(s).Save(folder / "model.ppm");
        s.camera->SetPosition({ all.Center.x, all.Center.y + radius * 0.35f, all.Center.z + radius * 0.75f });
        s.camera->SetRotation({ -0.65f, 0, 0 });
        Settled(s).Save(folder / "model_near.ppm");
        return 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path folder = argc >= 3 ? std::filesystem::absolute(argv[2]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "glass test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    if (argc >= 3 && std::string(argv[1]) == "--look") return LookAt(renderer, folder, argc >= 4 ? argv[3] : "");
    if (argc >= 2 && std::string(argv[1]) == "--cost") return Cost(renderer);
    const auto device = renderer.GetDevice();

    // what the debug layer says from here on (a Release build has none)
    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;
    if (SUCCEEDED(static_cast<ID3D11Device*>(device->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said))))
    {
        said->SetMessageCountLimit(100000);
        said->ClearStoredMessages();
    }
    else std::printf("no debug layer: its messages are not checked\n");

    constexpr int mid = kSize / 2;
    const auto ball = Mesh::CreateSphere(device, 1.0f, 64);
    const auto cube = Mesh::CreateCube(device, 1.0f);
    const auto pane = Mesh::CreateQuad(device, 3.0f, 3.0f);
    // a wall that glows, red on the left of the picture (+x) and green on the right
    const auto wall = [&](Stage& s)
    {
        s.Add(cube, Glow(0.8f, 0.05f, 0.05f), { 5.0f, 0, -4 }, { 10, 20, 0.1f });
        s.Add(cube, Glow(0.05f, 0.8f, 0.05f), { -5.0f, 0, -4 }, { 10, 20, 0.1f });
    };
    // where a place in the world is in the picture
    const auto px = [&](float x, float z) { return mid - static_cast<int>(x / (6.0f - z) / std::tan(0.4f) * mid); };
    const auto differ = [](const Picture& a, const Picture& b, int x0 = 0, int x1 = kSize)
    {
        int most = 0;
        for (int y = 0; y < a.height; ++y) for (int x = x0; x < x1; ++x) for (int c = 0; c < 3; ++c) most = std::max(most, std::abs(a(x, y, c) - b(x, y, c)));
        return most;
    };
    Picture bare;
    { Stage s(renderer); wall(s); bare = s.Draw(); }
    CHECK(bare(mid - 60, mid, 0) > 200 && bare(mid + 60, mid, 1) > 200 && bare(mid + 60, mid, 0) < 80);

    // ---- a pane that reflects nothing is not there at all, through fog as well; one filled with glass bends the edge away at a slant
    for (const bool fog : { false, true })
    {
        Stage s(renderer);
        s.environment.fog.enabled = fog;
        s.environment.fog.density = 0.08f;
        s.environment.fog.start = 0.0f;
        s.environment.fog.skyColor = false;
        wall(s);
        const Picture without = s.Draw();
        CHECK(fog == (differ(without, bare) > 20));
        s.Add(pane, Glass(0.0f), { 0, 0, 2 });
        const int most = differ(s.Draw(), without);
        std::printf("a clear pane, fog %d: at most %d of 255 off\n", fog, most);
        CHECK(most <= 1);
    }
    // ---- far away in the fog, glass that lets no light through is as foggy as a black wall
    {
        Stage s(renderer);
        s.environment.fog.enabled = true;
        s.environment.fog.density = 0.3f;
        s.environment.fog.start = 0.0f;
        s.environment.fog.skyColor = false;
        wall(s);
        Entity thing = s.Add(pane, Glow(0, 0, 0), { 0, 0, 2 });
        const Picture black = s.Draw();
        auto dark = Glass(1.0f);
        dark->SetAbsorption(0.01f, { 0, 0, 0 });
        thing.Get<MeshRendererComponent>().materials[0] = dark;
        CHECK(black(mid - 60, mid, 0) > 60 && differ(s.Draw(), black) <= 1);
    }
    // ---- half of it is reflected or scattered: a surface that is half glass is half of what is behind it
    {
        Stage s(renderer);
        wall(s);
        auto half = Glass(0.0f);
        half->SetTransmission(0.5f);
        s.Add(pane, half, { 0, 0, 2 });
        const Picture p = s.Draw();
        CHECK(std::abs(p.Linear(mid - 60, mid, 0) - 0.5f * bare.Linear(mid - 60, mid, 0)) < 0.02f);
        // ... and so is one that is blended by half as well as black
        half->SetTransmission(1.0f);
        half->SetDiffuseColor({ 0, 0, 0, 1 });
        half->SetAlpha(0.5f);
        half->SetRenderState(RenderState::Blended());
        CHECK(!half->HasSolidPart());
        CHECK(std::abs(s.Draw().Linear(mid - 60, mid, 0) - 0.5f * bare.Linear(mid - 60, mid, 0)) < 0.02f);
        // metal is never glass (a black pixel is 0, or 1 where the dither of the finished picture lifts it: one in eight)
        half->SetRenderState(RenderState::Opaque());
        half->SetDiffuseColor({ 1, 1, 1, 1 });
        half->SetMetallic(1.0f);
        CHECK(s.Draw()(mid - 60, mid, 0) <= 1);
    }
    // ---- a picture says where it is glass
    {
        Stage s(renderer);
        wall(s);
        auto partly = Glass(0.0f);
        const uint8_t white[3] = { 255, 255, 255 }, black[3] = { 0, 0, 0 };
        partly->SetTexture(TextureSlot::Transmission, Tiles(*device, 2, white, black));
        partly->SetDiffuseColor({ 1, 1, 1, 1 });
        s.Add(pane, partly, { 0, 0, 2 });
        const Picture p = s.Draw();
        const int a = p(mid - 60, mid - 60, 0), b = p(mid - 60, mid + 60, 0);
        CHECK(std::min(a, b) <= 1 && std::abs(std::max(a, b) - bare(mid - 60, mid, 0)) <= 2);       // (the dither: a step at each of the two places)
    }

    // ---- a filled ball: the left of it shows what is on the right. What stands before it is not seen in it
    {
        Stage s(renderer);
        wall(s);
        s.Add(ball, Glass(3.0f));
        const Picture p = s.Draw();
        const int left = px(0.8f, 0.6f), right = px(-0.8f, 0.6f);
        CHECK(bare(left, mid, 0) > 200 && p(left, mid, 1) > 200 && p(left, mid, 0) < 80);
        CHECK(bare(right, mid, 1) > 200 && p(right, mid, 0) > 200 && p(right, mid, 1) < 80);
        CHECK(differ(p, bare, 0, px(1.1f, 0.0f)) <= 1);                      // beside it: nothing
        s.Add(cube, Glow(0.05f, 0.05f, 1.0f), { -0.11f, 0, 3 }, { 0.14f, 4, 0.05f });
        const Picture q = s.Draw();
        CHECK(q(px(-0.11f, 3.0f), mid, 2) > 240);                             // the post is there
        int blue = 0;
        for (int x = left - 30; x < px(-0.02f, 3.0f) - 4; ++x) blue = std::max(blue, q(x, mid, 2));
        CHECK(blue < 90);
    }

    // ---- rough glass blurs the edge, the rougher the wider
    {
        float before = 0.0f;
        for (const float rough : { 0.0f, 0.3f, 0.6f })
        {
            Stage s(renderer);
            wall(s);
            s.Add(pane, Glass(0.0f, rough), { 0, 0, 2 });
            const Picture p = s.Draw();
            const float other = p.Linear(mid - 4, mid, 1) / p.Linear(mid - 4, mid, 0);        // green in the red half
            std::printf("roughness %.2f: %.3f of the other colour 4 pixels from the edge\n", rough, other);
            CHECK(rough == 0.0f ? other < 0.01f + bare.Linear(mid - 4, mid, 1) / bare.Linear(mid - 4, mid, 0) : other > before + 0.05f);
            before = other;
        }
    }

    // ---- coloured inside: by the way through, which follows the size of the thing across the surface
    for (const float size : { 1.0f, 2.0f })
    {
        Stage s(renderer);
        wall(s);
        auto tinted = Glass(1.0f);
        tinted->SetAbsorption(0.1f, { 0.5f, 1.0f, 1.0f });
        s.Add(cube, tinted, { 0, 0, 2 }, { 1.5f, 1.5f, 0.1f * size });
        const float left = s.Draw().Linear(mid - 60, mid, 0) / bare.Linear(mid - 60, mid, 0);
        CHECK(std::abs(left - std::pow(0.5f, size)) < 0.03f);
    }

    // ---- glass behind glass, and glass in glass, in whatever order they were made
    for (const bool turned : { false, true })
    {
        Stage s(renderer);
        wall(s);
        auto a = Glass(0.0f), b = Glass(0.0f);
        a->SetDiffuseColor({ 0.5f, 1, 1, 1 });
        b->SetDiffuseColor({ 0.6f, 1, 1, 1 });
        s.Add(pane, turned ? a : b, { 0, 0, turned ? 2.0f : 1.0f });
        s.Add(pane, turned ? b : a, { 0, 0, turned ? 1.0f : 2.0f });
        CHECK(std::abs(s.Draw().Linear(mid - 60, mid, 0) / bare.Linear(mid - 60, mid, 0) - 0.3f) < 0.03f);

        Stage t(renderer);
        wall(t);
        const XMFLOAT3 inner{ 0.6f, 0.6f, 0.6f };
        if (turned) t.Add(ball, b, { 0, 0, -0.2f }, inner);
        t.Add(ball, a);
        if (!turned) t.Add(ball, b, { 0, 0, -0.2f }, inner);
        CHECK(std::abs(t.Draw().Linear(mid - 20, mid, 0) / bare.Linear(mid - 20, mid, 0) - 0.3f) < 0.03f);
    }

    // ---- the depth afterwards is that of the solid things: a line behind the glass is still drawn
    {
        Stage s(renderer);
        s.Add(pane, Glass(0.0f), { 0, 0, 2 });
        DrawnLines line;
        line.points = std::make_shared<const std::vector<XMFLOAT3>>(std::vector<XMFLOAT3>{ { -2, 0, 0 }, { 2, 0, 0 } });
        XMStoreFloat4x4(&line.world, XMMatrixIdentity());
        s.view->SetLines({ line });
        const Picture p = s.Draw();
        int most = 0;
        for (int y = mid - 3; y <= mid + 3; ++y) most = std::max(most, p(mid, y, 0));
        CHECK(most > 200);                                                    // (what is behind something solid is only faint)
    }

    // ---- water: still water leaves its bed where it is and takes red first; ripples move it; what is under it is drawn under it
    {
        Stage s(renderer);
        s.camera->SetPosition({ 0, 4, 0 });
        s.camera->SetRotation({ -1.2f, 0, 0 });
        const uint8_t white[3] = { 200, 200, 200 }, black[3] = { 20, 20, 20 };
        s.Add(Mesh::CreatePlane(device, 40.0f, 40.0f), Glow(1, 1, 1, Tiles(*device, 40, white, black)), { 0, -0.8f, 0 });
        const Picture dry = s.Draw();
        auto water = MaterialFactory::CreateWaterMaterial();
        water->SetNormalScale(0.0f);
        water->SetDetailTextureScale({ 6.0f, 0.0f });
        Entity lake = s.Add(Mesh::CreatePlane(device, 40.0f, 40.0f), water, { 0, 0, -3 });
        const Picture still = s.Draw();
        const auto edges = [&](const Picture& p, const Picture& q)            // how many pixels are light in one and dark in the other
        {
            int n = 0;
            for (int y = 40; y < kSize - 40; ++y) for (int x = 40; x < kSize - 40; ++x) n += (p(x, y, 1) > 105) != (q(x, y, 1) > 80);
            return n;
        };
        const int moved0 = edges(dry, still);
        water->SetNormalScale(1.5f);
        const int moved1 = edges(dry, s.Draw());
        std::printf("the bed: %d pixels off under still water, %d under ripples\n", moved0, moved1);
        CHECK(moved0 < 2500 && moved1 > 3 * moved0 + 1000);
        water->SetNormalScale(0.0f);
        int x = mid, y = mid;
        while (y < kSize - 5 && dry(x, y, 0) < 190) ++y;
        std::printf("a light tile, dry %d %d %d, under water %d %d %d\n", dry(x, y, 0), dry(x, y, 1), dry(x, y, 2), still(x, y, 0), still(x, y, 1), still(x, y, 2));
        CHECK(still(x, y, 0) < still(x, y, 1) && still(x, y, 0) < still(x, y, 2) - 10 && still(x, y, 0) > 60);

        // a red, half see-through thing under it, nearer to the eye than the middle of the lake, and then over it
        auto red = MaterialFactory::CreateUnlitMaterial("red");
        red->SetDiffuseColor({ 1, 0, 0, 1 });
        red->SetAlpha(0.6f);
        red->SetRenderState(RenderState::Blended());
        Entity thing = s.Add(Mesh::CreatePlane(device, 1.0f, 1.0f), red, { 0, -0.3f, -1.5f });
        const Picture under = s.Draw();
        thing.Get<TransformComponent>().position.y = 0.3f;
        const Picture over = s.Draw();
        CHECK(under(mid, mid, 0) > still(mid, mid, 0) + 25 && over(mid, mid, 0) > under(mid, mid, 0) + 10);
        // one half see-through thing, standing in the water with its middle above it: its lower half is still there
        thing.Get<MeshRendererComponent>().mesh = cube;
        thing.Get<TransformComponent>().position = { 0, 0.4f, -1.5f };
        thing.Get<TransformComponent>().scale = { 1.0f, 1.8f, 0.05f };
        const Picture stands = s.Draw();
        int lowest = 0;
        for (int row = 0; row < kSize; ++row) if (stands(mid, row, 0) > still(mid, row, 0) + 20) lowest = row;
        lake.Get<MeshRendererComponent>().visible = false;
        const Picture whole = s.Draw();
        int end = 0;
        for (int row = 0; row < kSize; ++row) if (whole(mid, row, 0) > dry(mid, row, 0) + 20 || whole(mid, row, 1) + 20 < dry(mid, row, 1)) end = row;
        lake.Get<MeshRendererComponent>().visible = true;
        std::printf("it reaches down to row %d in water, %d without\n", lowest, end);
        CHECK(end > 0 && lowest >= end - 6);
    }

    // ---- the same without perspective: still water shows its bed where it is, all over the picture (darker by the way through it: 200 and 20 are 144 and 11)
    {
        Stage s(renderer);
        s.camera->SetOrthographic(true, 20.0f);
        s.camera->SetPosition({ 0, 20, 0 });
        s.camera->SetRotation({ -1.3f, 0, 0 });
        const uint8_t white[3] = { 200, 200, 200 }, black[3] = { 20, 20, 20 };
        s.Add(Mesh::CreatePlane(device, 60.0f, 60.0f), Glow(1, 1, 1, Tiles(*device, 30, white, black)), { 0, -4.0f, 0 });
        const Picture dry = s.Draw();
        auto water = MaterialFactory::CreateWaterMaterial();
        water->SetNormalScale(0.0f);
        water->SetDetailTextureScale({ 40.0f, 0.0f });
        s.Add(Mesh::CreatePlane(device, 60.0f, 60.0f), water);
        const Picture still = s.Draw();
        int off = 0;
        for (int y = 0; y < kSize; ++y) for (int x = 0; x < kSize; ++x) off += (dry(x, y, 2) > 105) != (still(x, y, 2) > 75);
        std::printf("without perspective: %d pixels off\n", off);
        CHECK(off < 2500);
    }

    // ---- everything at once for the debug layer, in every kind of anti-aliasing
    {
        Stage s(renderer);
        const uint8_t light[3] = { 225, 215, 195 }, dark[3] = { 90, 70, 60 };
        Lake(s, Tiles(*device, 16, light, dark));
        s.environment.ambientOcclusion.enabled = true;
        s.environment.bloom.enabled = true;
        for (int i = 0; i < 7; ++i) s.Add(ball, Glass(0.5f, 0.1f * i), { 0.4f * i - 1, 1.0f, 0.5f * i }, { 0.4f, 0.4f, 0.4f });
        Entity marked = s.Add(cube, Glass(1.0f), { 0, 0.5f, 3 });
        s.view->SetHighlights({ Highlight{ static_cast<uint32_t>(marked.Id()), HighlightStyle::Selected } });
        for (const auto method : { AntiAliasing::Off, AntiAliasing::Temporal, AntiAliasing::Fxaa }) { s.view->SetAntiAliasing(method); s.Draw(); s.Draw(); }
        s.view->SetSize(300, 200);
        s.Show();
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
    std::printf("glass tests passed\n");
    return 0;
}
