// ============================================================================
// shading_tests: how surfaces are lit, drawn and read back.
//   - a light on a flat wall: the highlight and the diffuse light are what the formula says, for every roughness, metal and not, straight and flat
//   - under an evenly bright sky nothing is brighter than the sky, and white metal is exactly as bright
//   - reflectance 0, clear coat, light through a leaf (its own shadow does not stop it, somebody else's does)
//   - the sun's shadows are sharp near what throws them and soften with the distance, and no wall shadows itself
//
// shading_tests --look <folder> [<model> ...]: a row of spheres from smooth to rough (stone above, metal below) and each model, under a
// sky and a sun, as pictures (.ppm).
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "assets/model/ModelLoader.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "renderer/Environment/EnvironmentBake.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSetup.h"
#include "resources/texture/ImageLoader.h"
#include "resources/mesh/Mesh.h"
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
        std::vector<uint8_t> rgba;
        const uint8_t* At(int x, int y) const { return &rgba[(static_cast<size_t>(y) * kSize + x) * 4]; }
        // back to linear light (the display encoding is the exact sRGB curve)
        float Linear(int x, int y, int channel = 1) const
        {
            const float v = At(x, y)[channel] / 255.0f;
            return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        void Save(const std::filesystem::path& file) const
        {
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << kSize << " " << kSize << "\n255\n";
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
        explicit Stage(Renderer& r) : renderer(r)
        {
            view = r.CreateView("shading");
            view->SetSize(kSize, kSize);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0.0f, 0.0f, 0.0f);
            camera->SetProjectionParams(0.8f, 1.0f, 0.1f, 200.0f);
            camera->SetPosition({ 0, 0, 6 });                       // looking down -z
            camera->SetRotation({ 0, 0, 0 });
            environment.ambientIntensity = 0.0f;                    // the measured pictures: one light and nothing else
            environment.toneMapper = ToneMapper::Linear;
            environment.bloom.enabled = false;
            environment.ambientOcclusion.enabled = false;
        }
        Entity Add(const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& look, XMFLOAT3 at = { 0, 0, 0 })
        {
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Thing", 1.0f, look);
            e.Get<MeshRendererComponent>().mesh = mesh;
            e.Get<TransformComponent>().position = at;
            return e;
        }
        Picture Draw()
        {
            renderer.SetEnvironment(environment);
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
            Picture p;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p.rgba);
            renderer.Present();
            p.rgba.resize(static_cast<size_t>(kSize) * kSize * 4);
            return p;
        }
    };

    std::shared_ptr<Material> Plain(const char* name, float grey, float metallic, float roughness)
    {
        auto m = MaterialFactory::CreateLitMaterial(name);
        m->SetDiffuseColor({ grey, grey, grey, 1 });
        m->SetMetallic(metallic);
        m->SetRoughness(roughness);
        return m;
    }

    // ---------------------------------------------------------------- pictures to look at
    const XMFLOAT3 kSunTravels{ -0.45f, -0.75f, -0.5f };

    void Outdoors(Stage& s, float yaw = 0.0f)
    {
        s.environment = RenderEnvironment{};
        s.view->SetAntiAliasing(AntiAliasing::Temporal);
        s.view->SetClearColor(0.35f, 0.5f, 0.75f);
        const float c = std::cos(yaw), n = std::sin(yaw);
        const XMFLOAT3 travels{ kSunTravels.x * c + kSunTravels.z * n, kSunTravels.y, kSunTravels.z * c - kSunTravels.x * n };
        Entity sun = SceneFactory::CreateDirectionalLight(s.scene, "Sun", travels, { 1.0f, 0.95f, 0.86f }, 3.0f);
        sun.Get<LightComponent>().castsShadows = true;
    }

    Picture Settled(Stage& s)
    {
        for (int i = 0; i < 12; ++i) s.Draw();                      // the temporal anti-aliasing gathers its samples
        return s.Draw();
    }

    int LookAt(Renderer& renderer, const std::filesystem::path& folder, const std::vector<std::string>& models)
    {
        std::filesystem::create_directories(folder);
        EnvBake::ProceduralSky sky;
        sky.sunRadiance = 0.0f;                                     // the light is the sun
        renderer.SetEnvironmentMap(EnvironmentMap::Bake(*renderer.GetDevice(), EnvBake::MakeProceduralSky(sky, 128), "test sky"));
        {
            Stage s(renderer);
            Outdoors(s);
            const auto ball = Mesh::CreateSphere(renderer.GetDevice(), 0.42f, 64);
            const float rough[5] = { 0.05f, 0.15f, 0.25f, 0.45f, 0.8f };
            for (int i = 0; i < 5; ++i)
            {
                const float x = 2.0f - i;                           // +x is on the left of the picture
                s.Add(ball, Plain("stone", 0.25f, 0.0f, rough[i]), { x, 0.9f, 0 });
                s.Add(ball, Plain("metal", 0.75f, 1.0f, rough[i]), { x, -0.1f, 0 });
                auto paint = Plain("paint", 0.5f, 0.0f, rough[i]);
                paint->SetDiffuseColor({ 0.45f, 0.03f, 0.02f, 1 });
                s.Add(ball, paint, { x, -1.1f, 0 });
            }
            Settled(s).Save(folder / "spheres.ppm");
        }
        {
            // the layers: reflectance 0, 1 and 2, paint without and with a clear coat, and paper with a lamp's light from behind
            Stage s(renderer);
            Outdoors(s);
            const auto ball = Mesh::CreateSphere(renderer.GetDevice(), 0.6f, 64);
            for (int i = 0; i < 3; ++i)
            {
                auto m = Plain("reflectance", 0.05f, 0.0f, 0.2f);
                m->SetSpecularLevel(static_cast<float>(i));
                s.Add(ball, m, { 1.4f - 1.4f * i, 1.4f, 0 });
                auto paint = Plain("paint", 0.5f, 0.0f, 0.55f);
                paint->SetDiffuseColor({ 0.35f, 0.02f, 0.02f, 1 });
                paint->SetClearCoat(0.5f * i, 0.05f);
                s.Add(ball, paint, { 1.4f - 1.4f * i, 0.0f, 0 });
                auto metal = Plain("metal paint", 0.5f, 0.9f, 0.45f);
                metal->SetDiffuseColor({ 0.05f, 0.15f, 0.5f, 1 });
                metal->SetClearCoat(0.5f * i, 0.05f);
                s.Add(ball, metal, { 1.4f - 1.4f * i, -1.4f, 0 });
            }
            Settled(s).Save(folder / "layers.ppm");
        }
        for (const float angle : { 0.53f, 4.0f })                       // a pole and a fence from near by, on ground that runs far off
            for (const bool soften : { false, true })
            {
                Stage s(renderer);
                Outdoors(s);
                for (auto [e, light] : s.scene.Registry().view<LightComponent>().each()) light.sourceAngleDegrees = angle;
                s.environment.shadows.softenWithDistance = soften;
                const auto grey = Plain("grey", 0.4f, 0.0f, 0.9f);
                s.Add(Mesh::CreatePlane(renderer.GetDevice(), 200, 200), grey, { 0, -1.5f, 0 });
                const auto box = Mesh::CreateCube(renderer.GetDevice(), 1.0f);
                const auto post = [&](XMFLOAT3 at, XMFLOAT3 size) { s.Add(box, grey, at).Get<TransformComponent>().scale = size; };
                post({ 2.0f, 2.5f, -2.0f }, { 0.25f, 8.0f, 0.25f });
                for (int i = 0; i < 60; ++i) post({ 3.0f, -0.5f, -4.0f - 1.0f * i }, { 0.2f, 2.0f, 0.2f });
                s.camera->SetPosition({ 0, 1.2f, 6 });
                s.camera->SetRotation({ -0.25f, 0, 0 });
                Settled(s).Save(folder / ("shadow_" + std::to_string(static_cast<int>(angle)) + (soften ? "_soft.ppm" : "_same.ppm")));
            }
        ModelLoader loader(renderer.GetDevice());
        for (const std::string& model : models)
        {
            const auto asset = loader.LoadModel(model);
            if (!asset) { std::printf("%s could not be loaded\n", model.c_str()); return 1; }
            const std::string name = std::filesystem::path(model).stem().string();
            for (const bool against : { false, true })              // the sun behind the camera, and behind the model
            {
                Stage s(renderer);
                Outdoors(s, against ? XM_PI : 0.0f);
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
                    if (against) continue;
                    for (size_t i = 0; i < r.mesh->GetDrawnSubmeshCount(); ++i)
                        if (const auto m = i < r.materials.size() && r.materials[i] ? r.materials[i] : r.mesh->GetMaterial(i))
                            std::printf("  %s / %s: metallic %.2f, roughness %.2f\n", name.c_str(), m->GetName().c_str(), m->GetProperties().metallic, m->GetProperties().roughness);
                }
                // 10 m tall, whatever its units are: shadows reach 100 m
                const float k = 10.0f / std::max({ all.Extents.x * 2, all.Extents.y * 2, all.Extents.z * 2, 1e-4f });
                Entity root = s.scene.CreateEntity("Sized");
                root.Get<TransformComponent>().scale = { k, k, k };
                for (auto [e, t] : s.scene.Registry().view<TransformComponent>().each())
                {
                    Entity one = s.scene.Wrap(e);
                    if (one.Id() != root.Id() && !s.scene.GetParent(one).IsValid() && !one.Has<LightComponent>()) s.scene.SetParent(one, root);
                }
                auto ground = Plain("ground", 0.3f, 0.0f, 0.95f);
                s.Add(Mesh::CreatePlane(renderer.GetDevice(), 80, 80), ground, { all.Center.x * k, (all.Center.y - all.Extents.y) * k, all.Center.z * k });
                const float radius = k * std::sqrt(all.Extents.x * all.Extents.x + all.Extents.y * all.Extents.y + all.Extents.z * all.Extents.z);
                s.camera->SetProjectionParams(0.8f, 1.0f, 0.1f, 200.0f);
                s.camera->SetPosition({ all.Center.x * k, all.Center.y * k + radius * 0.45f, all.Center.z * k + radius * 2.1f });
                s.camera->SetRotation({ -0.21f, 0.0f, 0.0f });
                Settled(s).Save(folder / (name + (against ? "_against.ppm" : ".ppm")));
            }
        }
        return 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const bool look = argc >= 3 && std::string(argv[1]) == "--look";
    const std::filesystem::path folder = look ? std::filesystem::absolute(argv[2]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "shading test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    if (look) return LookAt(renderer, folder, std::vector<std::string>(argv + 3, argv + argc));

    const auto device = renderer.GetDevice();
    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;
    if (SUCCEEDED(static_cast<ID3D11Device*>(device->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said)))) { said->SetMessageCountLimit(100000); said->ClearStoredMessages(); }
    constexpr int mid = kSize / 2;
    const auto wall = Mesh::CreateQuad(device, 3.0f, 3.0f);
    const auto light = [](Stage& s, XMFLOAT3 travels, float strength, float angle = 0.0f)
    {
        Entity e = SceneFactory::CreateDirectionalLight(s.scene, "Sun", travels, { 1, 1, 1 }, strength);
        e.Get<LightComponent>().sourceAngleDegrees = angle;
        e.Get<LightComponent>().castsShadows = false;
        return e;
    };

    // ---------------- one light on a wall, against the formula
    {
        const std::vector<float> table = EnvBake::IntegrateBrdfLut(64, 256);
        for (const float rough : { 0.1f, 0.2f, 0.3f, 0.6f, 1.0f })
            for (const float metal : { 0.0f, 0.5f, 1.0f })
                for (const float slant : { 0.0f, 0.5f, 1.2f })          // of the light, from straight on
                {
                    const float grey = 0.5f, nl = std::cos(slant), alpha = rough * rough, f0 = 0.04f + (grey - 0.04f) * metal;
                    const float half = std::cos(slant * 0.5f), fresnel = f0 + (1.0f - f0) * std::pow(1.0f - half, 5.0f);
                    const size_t at = (static_cast<size_t>(rough * 64 - 0.001f) * 64 + 63) * 2;
                    const float back = 1.0f + f0 * (1.0f / (table[at] + table[at + 1]) - 1.0f);
                    const float shine = EnvBake::DistributionGGX(half, alpha) * EnvBake::VisibilitySmith(1.0f, nl, alpha) * fresnel * back;
                    const float expected = (shine + (1.0f - fresnel) * grey * (1.0f - metal) / XM_PI) * nl;
                    if (expected < 1e-4f) continue;
                    Stage s(renderer);
                    s.Add(wall, Plain("wall", grey, metal, rough));
                    light(s, { std::sin(slant), 0.0f, -std::cos(slant) }, 0.5f / expected);         // so that 0.5 comes out
                    const float got = s.Draw().Linear(mid, mid);
                    if (std::fabs(got - 0.5f) > 0.03f) std::printf("  roughness %.2f, metal %.1f, light from %.1f: %.3f, not 0.5\n", rough, metal, slant, got);
                    CHECK(std::fabs(got - 0.5f) <= 0.03f);
                }
    }

    // ---------------- one image with occlusion, roughness and metallic, in any order: the same wall as with the numbers
    {
        const auto image = [&](uint8_t r, uint8_t g, uint8_t b, uint8_t a)
        {
            const std::vector<uint8_t> pixels{ r, g, b, a };
            return ImageLoader::CreateTexture2DFromRGBA8(*device, pixels.data(), 1, 1, "data", TextureColorSpace::Linear);
        };
        const uint8_t ao = 255, rough = 128, metal = 200, smooth = 255 - rough;
        const auto drawn = [&](const std::shared_ptr<Material>& m) { Stage s(renderer); s.Add(wall, m); light(s, { 0.3f, 0.0f, -0.95f }, 1.0f); return s.Draw().Linear(mid, mid); };
        const float numbers = drawn(Plain("numbers", 0.5f, metal / 255.0f, rough / 255.0f));
        const std::shared_ptr<RHI::ITexture> images[] = { image(ao, rough, metal, 255), image(rough, metal, ao, 255), image(metal, rough, ao, 255), image(17, rough, metal, 255),
                                                          image(metal, ao, 17, smooth), image(metal, 17, 17, smooth) };
        const std::vector<PackedLayout>& layouts = PackedLayouts::All();
        CHECK(layouts.size() == std::size(images));
        for (size_t i = 0; i < layouts.size(); ++i)
        {
            auto m = Plain("packed", 0.5f, 1.0f, 1.0f);
            m->SetTexture(TextureSlot::Specular, images[i]);
            MaterialSetup::UseLayout(*m, layouts[i]);
            const float got = drawn(m);
            if (std::fabs(got - numbers) > 0.01f) std::printf("  %s: %.3f, not %.3f\n", layouts[i].name, got, numbers);
            CHECK(std::fabs(got - numbers) <= 0.01f);
        }
        auto gloss = Plain("gloss", 0.5f, metal / 255.0f, 1.0f);                   // a glossiness map of its own
        gloss->SetTexture(TextureSlot::Roughness, image(smooth, 0, 0, 255));
        gloss->SetSmoothness(TextureSlot::Roughness, true);
        CHECK(std::fabs(drawn(gloss) - numbers) <= 0.01f);
    }

    // ---------------- a material that is made to glow is bright without a light, in its own colour
    {
        const auto dark = [&](const std::shared_ptr<Material>& m) { Stage s(renderer); s.Add(wall, m); return s.Draw(); };
        const auto green = Plain("green", 0.5f, 0.0f, 0.5f);
        green->SetDiffuseColor({ 0.0f, 0.25f, 0.0f, 1 });
        CHECK(dark(green).Linear(mid, mid) < 0.01f);
        MaterialSetup::SetGlow(*green, true);                                      // lit, and glows as well
        const Picture lit = dark(green);
        CHECK(lit.Linear(mid, mid) > 0.6f && lit.Linear(mid, mid, 0) < 0.05f);
        MaterialSetup::SetGlow(*green, false);
        MaterialSetup::UseShading(*green, ShadingModel::Emissive);                 // the same material, with the other shader
        const Picture glows = dark(green);
        CHECK(glows.Linear(mid, mid) > 0.6f && glows.Linear(mid, mid, 0) < 0.05f);
        MaterialSetup::UseShading(*green, ShadingModel::Unlit);
        MaterialSetup::SetGlow(*green, false);
        const float plain = dark(green).Linear(mid, mid);
        CHECK(plain > 0.2f && plain < 0.3f);                                       // its colour as it is
    }

    // ---------------- an evenly bright sky
    {
        EnvBake::CubeImage even = EnvBake::MakeCube(16, EnvBake::MipCountFor(16));
        std::fill(even.data.begin(), even.data.end(), 1.0f);
        renderer.SetEnvironmentMap(EnvironmentMap::Bake(*device, even, "even"));
        const auto ball = Mesh::CreateSphere(device, 1.5f, 64);
        const auto range = [&](const std::shared_ptr<Material>& m)
        {
            Stage s(renderer);
            s.environment.iblIntensity = 0.5f;                                                 // (white would be cut off at 1)
            s.Add(ball, m);
            const Picture p = s.Draw();
            float low = 9.0f, high = 0.0f;
            for (int y = mid - 140; y <= mid + 140; y += 4)
                for (int x = mid - 140; x <= mid + 140; x += 4)
                    if ((x - mid) * (x - mid) + (y - mid) * (y - mid) < 140 * 140) { low = std::min(low, p.Linear(x, y)); high = std::max(high, p.Linear(x, y)); }
            return std::pair<float, float>(low * 2.0f, high * 2.0f);
        };
        for (const float rough : { 0.05f, 0.4f, 1.0f })
        {
            const auto metal = range(Plain("white metal", 1.0f, 1.0f, rough));
            const auto stone = range(Plain("white stone", 1.0f, 0.0f, rough));
            CHECK(metal.first > 0.95f && metal.second < 1.03f && stone.first > 0.93f && stone.second < 1.03f);
            for (const float grey : { 0.3f, 1.0f })
            {
                auto coated = Plain("coated", grey, 1.0f, rough);
                coated->SetClearCoat(1.0f, 0.1f);
                auto leaf = Plain("leaf", grey, 0.0f, rough);
                leaf->SetLightThrough(1.0f, { 1, 1, 1 });
                CHECK(range(coated).second < 1.03f && range(leaf).second < 1.03f);
            }
        }
        auto mirrorless = Plain("black", 0.0f, 0.0f, 0.1f);
        CHECK(range(mirrorless).second > 0.03f);
        mirrorless->SetSpecularLevel(0.0f);
        CHECK(range(mirrorless).second < 0.002f);                                              // none in the middle, none at the rim
        renderer.SetEnvironmentMap(nullptr);
    }

    // ---------------- a clear coat over something matte and black: a small, bright highlight, and nothing of it without
    {
        const auto shine = [&](float coat)
        {
            Stage s(renderer);
            auto m = Plain("paint", 0.0f, 0.0f, 0.9f);
            m->SetSpecularLevel(0.0f);
            m->SetClearCoat(coat, 0.3f);
            s.Add(wall, m);
            light(s, { 0, 0, -1 }, 1.0f);
            return s.Draw().Linear(mid, mid);
        };
        const float full = 0.04f * EnvBake::DistributionGGX(1.0f, 0.09f) * 0.25f;
        CHECK(shine(0.0f) < 0.001f && std::fabs(shine(1.0f) - full) < 0.02f && std::fabs(shine(0.5f) - full * 0.5f) < 0.02f);
    }

    // ---------------- light through a leaf, the sun behind it
    {
        const auto behind = [&](float through, bool shadows, bool somebody, float metal = 0.0f)
        {
            Stage s(renderer);
            auto m = Plain("leaf", 0.4f, metal, 0.9f);
            m->SetCullMode(RHI::CullMode::None);
            m->SetLightThrough(through, { 1.0f, 0.5f, 0.0f });
            s.Add(wall, m);
            if (somebody) s.Add(Mesh::CreateCube(device, 1.0f), m, { 0, 0, -3 });
            light(s, { 0, 0, 1 }, 2.0f).Get<LightComponent>().castsShadows = shadows;
            const Picture p = s.Draw();
            return XMFLOAT3{ p.Linear(mid, mid, 0), p.Linear(mid, mid, 1), p.Linear(mid, mid, 2) };
        };
        const float full = 0.4f * 2.0f / XM_PI;
        CHECK(behind(0.0f, false, false).x < 0.001f);
        for (const bool shadows : { false, true })
        {
            const XMFLOAT3 c = behind(1.0f, shadows, false);
            CHECK(std::fabs(c.x - full) < 0.01f && std::fabs(c.y - full * 0.5f) < 0.01f && c.z < 0.002f);
        }
        CHECK(behind(1.0f, true, true).x < 0.002f);
        CHECK(std::fabs(behind(1.0f, false, false, 0.5f).x - full * 0.5f) < 0.01f);              // half metal: half of it, not a quarter
    }

    // ---------------- the edge of a shadow, near and far: something beside the picture throws it on a wall, its edge down the middle
    {
        const auto edge = [&](float off, float angle, bool soften, float& litLow)
        {
            Stage s(renderer);
            s.environment.shadows.softenWithDistance = soften;
            s.Add(Mesh::CreateQuad(device, 12.0f, 12.0f), Plain("wall", 0.5f, 0.0f, 1.0f));
            const auto box = Mesh::CreateCube(device, 1.0f);
            Entity e = s.Add(box, Plain("box", 0.5f, 0.0f, 1.0f), { -0.5f * off - 2.0f, 0.0f, off });
            e.Get<TransformComponent>().scale = { 4.0f, 12.0f, 0.02f };
            light(s, { 0.5f, 0.0f, -1.0f }, 3.0f, angle).Get<LightComponent>().castsShadows = true;
            const Picture p = s.Draw();
            litLow = 9.0f;
            int between = 0;
            float full = 0.0f;
            for (int x = 20; x < 80; ++x) { full = std::max({ full, p.Linear(x, mid), p.Linear(kSize - 1 - x, mid) }); }
            const bool litLeft = p.Linear(40, mid) > full * 0.5f;                              // whichever side +x is on
            for (int y = mid - 60; y <= mid + 60; y += 6)
                for (int x = 0; x < kSize; ++x)
                {
                    const float v = p.Linear(x, y) / full;
                    between += v > 0.1f && v < 0.9f;
                    if (std::abs(x - mid) > 60 && (x < mid) == litLeft) litLow = std::min(litLow, v);
                }
            if (litLow < 0.96f) { std::printf("  lit on the %s, full %.3f:", litLeft ? "left" : "right", full); for (int x = 5; x < kSize; x += 30) std::printf(" %.2f", p.Linear(x, mid) / full); std::printf("\n"); }
            return between / 21.0f;                                                              // pixels across, on average
        };
        float lit[4];
        const float nearby = edge(0.3f, 4.0f, true, lit[0]), far_off = edge(3.0f, 4.0f, true, lit[1]);
        const float same = edge(3.0f, 4.0f, false, lit[2]), point = edge(3.0f, 0.0f, true, lit[3]);
        std::printf("a shadow's edge: %.1f pixels near by, %.1f far off; %.1f without softening, %.1f from a point\n", nearby, far_off, same, point);
        CHECK(far_off > nearby * 2.5f && far_off > same * 2.5f && std::fabs(point - same) < 0.5f);
        for (const float v : lit) CHECK(v > 0.96f);                                                // the wall is never in its own shadow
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

    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("shading tests passed\n");
    return 0;
}
