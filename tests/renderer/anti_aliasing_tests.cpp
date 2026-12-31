// Anti-aliasing, measured: a scene of slanted edges, poles thinner than a pixel, a cut-out and a skinned ball is drawn eight times as big and
// scaled down, which is what its picture should be. Off, FXAA and temporal anti-aliasing are compared with that: standing still, while the
// camera moves, while things move. And what must NOT happen: a still picture that trembles, a trail behind what moves, an old picture
// showing through after a cut, an editor's outline that shakes.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. 'anti_aliasing_tests <folder>' also writes the pictures there.
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "renderer/ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/texture/ImageLoader.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr int kSize = 160, kFine = 8;
    std::filesystem::path g_folder;

    struct Picture
    {
        int size = kSize;
        std::vector<uint8_t> rgba;
        const uint8_t* At(int x, int y) const { return &rgba[(static_cast<size_t>(y) * size + x) * 4]; }
    };

    void Save(const Picture& p, const std::string& name)
    {
        if (g_folder.empty()) return;
        std::ofstream out(g_folder / (name + ".ppm"), std::ios::binary);
        out << "P6\n" << p.size << " " << p.size << "\n255\n";
        for (size_t i = 0; i < p.rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&p.rgba[i]), 3);
    }

    // Root mean square difference, 0..255, over the pixels 'where' picks (all without it)
    double Error(const Picture& a, const Picture& b, const std::function<bool(int, int)>& where = {})
    {
        double sum = 0.0;
        size_t n = 0;
        for (int y = 0; y < a.size; ++y)
            for (int x = 0; x < a.size; ++x)
            {
                if (where && !where(x, y)) continue;
                for (int k = 0; k < 3; ++k) { const double d = double(a.At(x, y)[k]) - b.At(x, y)[k]; sum += d * d; ++n; }
            }
        return n ? std::sqrt(sum / n) : 0.0;
    }

    // Averages what the screen SHINES, not the numbers: eight by eight fine pixels seen from afar are one coarse one.
    Picture Smaller(const Picture& big)
    {
        double shines[256];
        for (int i = 0; i < 256; ++i) shines[i] = std::pow(i / 255.0, 2.2);
        Picture p;
        p.rgba.resize(kSize * kSize * 4);
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x)
                for (int k = 0; k < 4; ++k)
                {
                    double sum = 0.0;
                    for (int dy = 0; dy < kFine; ++dy) for (int dx = 0; dx < kFine; ++dx) sum += shines[big.At(x * kFine + dx, y * kFine + dy)[k]];
                    p.rgba[(y * kSize + x) * 4 + k] = static_cast<uint8_t>(std::pow(sum / (kFine * kFine), 1.0 / 2.2) * 255.0 + 0.5);
                }
        return p;
    }

    std::shared_ptr<Mesh> SkinnedBall(const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        std::unique_ptr<MeshResource> plain(MeshResource::CreateSphere("plain", 0.5f, 24));
        const VertexData& from = *plain->GetVertexData();
        auto to = std::make_unique<VertexData>(VertexLayout::CreateSkinned());
        to->Resize(from.GetVertexCount());
        for (size_t i = 0; i < from.GetVertexCount(); ++i)
        {
            const XMFLOAT3 p = from.GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position);
            to->SetAttribute(i, RHI::VertexAttributeType::Position, p);
            to->SetAttribute(i, RHI::VertexAttributeType::Normal, from.GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Normal));
            to->SetAttribute(i, RHI::VertexAttributeType::BlendIndices, XMINT4(0, 1, 0, 0));
            to->SetAttribute(i, RHI::VertexAttributeType::BlendWeights, XMFLOAT4(0.5f, 0.5f, 0, 0));
        }
        auto resource = std::make_shared<MeshResource>("character");
        resource->SetVertexData(std::move(to));
        resource->SetIndexData(std::make_unique<IndexData>(*plain->GetIndexData()));
        return std::make_shared<Mesh>(resource, device);
    }

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view, fine;
        Entity cube, leaf, ball, sun;

        explicit Stage(Renderer& r) : renderer(r)
        {
            const auto device = r.GetDevice();
            sun = SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.3f, -0.8f, -0.6f }, { 1, 1, 1 }, 3.0f);
            const auto colour = [](const char* name, float red, float green, float blue)
            {
                auto m = MaterialFactory::CreateLitMaterial(name);
                m->SetDiffuseColor({ red, green, blue, 1.0f });
                return m;
            };
            auto dark = colour("dark", 0.05f, 0.05f, 0.06f), red = colour("red", 0.8f, 0.15f, 0.1f), pale = colour("pale", 0.8f, 0.8f, 0.75f);
            const auto box = [&](XMFLOAT3 at, XMFLOAT3 scale, float roll, std::shared_ptr<Material> look)
            {
                Entity e = SceneFactory::CreateCube(scene, device, "Box", 1.0f, look);
                auto& t = e.Get<TransformComponent>();
                t.position = at; t.scale = scale; t.SetEulerDegrees(0, 0, roll);
                return e;
            };
            box({ 0, 0, -8 }, { 40, 40, 0.1f }, 0, pale);
            for (int i = 0; i < 9; ++i) box({ -2.2f + i * 0.28f, 1.3f, 0 }, { 0.022f, 1.6f, 0.022f }, 3.0f + i * 4.0f, dark);      // about half a pixel wide
            cube = box({ 1.0f, -0.9f, 0 }, { 1.1f, 1.1f, 1.1f }, 27, red);

            // a fence: bars that are only in its picture
            std::vector<uint8_t> pixels(32 * 32 * 4);
            for (int y = 0; y < 32; ++y) for (int x = 0; x < 32; ++x)
            {
                uint8_t* p = &pixels[(y * 32 + x) * 4];
                p[0] = 40; p[1] = 130; p[2] = 40; p[3] = (x / 4) % 2 ? 255 : 0;
            }
            auto cut = MaterialFactory::CreateCutoutMaterial("fence");
            cut->SetTexture(TextureSlot::Diffuse, ImageLoader::CreateTexture2DFromRGBA8(*device, pixels.data(), 32, 32, "fence", TextureColorSpace::SRGB));
            leaf = scene.CreateEntity("Fence");
            auto& lr = leaf.Add<MeshRendererComponent>();
            lr.mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("leaf", 1.0f)), device);
            lr.materials = { cut };
            leaf.Get<TransformComponent>().position = { -1.2f, -1.0f, 0.5f };
            leaf.Get<TransformComponent>().scale = { 1.2f, 1.2f, 0.01f };
            leaf.Get<TransformComponent>().SetEulerDegrees(0, 0, 12);

            ball = scene.CreateEntity("Ball");
            auto& br = ball.Add<MeshRendererComponent>();
            br.mesh = SkinnedBall(device);
            br.materials = { colour("ball", 0.1f, 0.3f, 0.8f) };
            ball.Add<SkinnedMeshComponent>();
            ball.Add<AnimatorComponent>();
            ball.Get<TransformComponent>().position = { 1.4f, 1.3f, 0 };
            Pose(0.0f);

            camera->SetProjectionParams(0.7f, 1.0f, 0.1f, 100.0f);
            Look(0.0f);
            view = renderer.CreateView("aa");
            view->SetSize(kSize, kSize);
            fine = renderer.CreateView("fine");
            fine->SetSize(kSize * kFine, kSize * kFine);
            fine->SetAntiAliasing(AntiAliasing::Off);
        }

        void Look(float x) { camera->SetPosition({ x, 0.1f, 7.0f }); camera->SetRotation({ 0, 0, 0 }); }
        void Pose(float x)      // two bones, half the weight each: the ball stands between them
        {
            XMFLOAT4X4 a, b;
            XMStoreFloat4x4(&a, XMMatrixTranspose(XMMatrixTranslation(2.0f * x, 0, 0)));
            XMStoreFloat4x4(&b, XMMatrixIdentity());
            ball.Runtime<AnimatorComponent>().boneMatrices = { a, b };
        }
        Picture Draw(RenderView& v)
        {
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(v, &scene, camera);
            Picture p;
            p.size = &v == fine.get() ? kSize * kFine : kSize;
            renderer.GetDevice()->ReadTexture(v.GetTexture(), 0, 0, p.rgba);
            renderer.Present();
            if (p.rgba.size() < static_cast<size_t>(p.size) * p.size * 4) p.rgba.assign(static_cast<size_t>(p.size) * p.size * 4, 0);
            return p;
        }
        Picture Draw() { return Draw(*view); }
        Picture Draw(int times) { Picture p; for (int i = 0; i < times; ++i) p = Draw(); return p; }
        Picture True() { return Smaller(Draw(*fine)); }
        void Use(AntiAliasing method) { view->SetAntiAliasing(AntiAliasing::Off); Draw(); view->SetAntiAliasing(method); }      // from scratch
    };
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) g_folder = std::filesystem::absolute(argv[1]);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "anti-aliasing test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;                // the debug layer's messages (Debug only)
    if (SUCCEEDED(static_cast<ID3D11Device*>(renderer.GetDevice()->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said)))) { said->SetMessageCountLimit(100000); said->ClearStoredMessages(); }
    {
        Stage s(renderer);
        CHECK(renderer.GetEnvironment().antiAliasing.method == AntiAliasing::Temporal);      // what a game gets without asking

        // ---- standing still
        const Picture best = s.True();
        s.Use(AntiAliasing::Off);
        const Picture off = s.Draw();
        s.Use(AntiAliasing::Fxaa);
        const Picture fxaa = s.Draw();
        s.Use(AntiAliasing::Temporal);
        const Picture first = s.Draw();
        const Picture temporal = s.Draw(40);
        Save(best, "still_true"); Save(off, "still_off"); Save(fxaa, "still_fxaa"); Save(temporal, "still_temporal");
        const double eOff = Error(off, best), eFxaa = Error(fxaa, best), eTemporal = Error(temporal, best);
        std::printf("still:  off %.2f, fxaa %.2f, temporal %.2f\n", eOff, eFxaa, eTemporal);
        CHECK(Error(first, off) < 1.0);                          // the first picture is the plain one: no jitter, nothing before it
        CHECK(eFxaa < eOff * 0.95 && eTemporal < eOff * 0.55);

        // it stands still: from picture to picture, over the whole round of the jitter
        double tremble = 0.0;
        int most = 0;
        Picture last = temporal;
        for (int i = 0; i < 16; ++i)
        {
            const Picture next = s.Draw();
            tremble = std::max(tremble, Error(next, last));
            for (size_t k = 0; k < next.rgba.size(); ++k) most = std::max(most, std::abs(next.rgba[k] - last.rgba[k]));
            last = next;
        }
        std::printf("tremble: %.2f on average, %d at most\n", tremble, most);
        CHECK(tremble < 1.6);

        // ---- the camera goes sideways, a third of a pixel to several a picture
        for (const float step : { 0.01f, 0.05f, 0.2f })
        {
            const auto walk = [&](AntiAliasing method)
            {
                s.Look(-step * 12);
                s.Use(method);
                Picture p;
                for (int i = 0; i <= 24; ++i) { s.Look(-step * 12 + step * i * 0.5f); p = s.Draw(); }
                return p;
            };
            const Picture movedOff = walk(AntiAliasing::Off), movedTemporal = walk(AntiAliasing::Temporal), movedBest = s.True();
            const double a = Error(movedOff, movedBest), b = Error(movedTemporal, movedBest);
            std::printf("camera %.3f m a picture:  off %.2f, temporal %.2f\n", step * 0.5f, a, b);
            CHECK(b < a * 0.85);
            if (step == 0.05f) { Save(movedBest, "camera_true"); Save(movedOff, "camera_off"); Save(movedTemporal, "camera_temporal"); }
        }
        s.Look(0.0f);

        // ---- things move: each kind by itself (its matrix, a cut-out, a pose)
        const auto cubeAt = s.cube.Get<TransformComponent>().position, leafAt = s.leaf.Get<TransformComponent>().position;
        const std::pair<const char*, std::function<void(float)>> movers[] = {
            { "cube",  [&](float x) { s.cube.Get<TransformComponent>().position = { cubeAt.x + x, cubeAt.y, cubeAt.z }; } },
            { "fence", [&](float x) { s.leaf.Get<TransformComponent>().position = { leafAt.x + x, leafAt.y, leafAt.z }; } },
            { "pose",  [&](float x) { s.Pose(x); } },
        };
        for (const auto& [name, move] : movers)
        {
            move(-0.6f);
            const Picture there = s.True();
            const auto travel = [&](AntiAliasing method)
            {
                move(-0.6f);
                s.Use(method);
                s.Draw(12);
                Picture p;
                for (int i = 1; i <= 16; ++i) { move(-0.6f + 0.0375f * i); p = s.Draw(); }
                return p;
            };
            const Picture movedOff = travel(AntiAliasing::Off), movedTemporal = travel(AntiAliasing::Temporal), here = s.True();
            // around the thing (where it is or was), and only what it uncovered
            const auto differs = [&](const Picture& a, const Picture& b, int x, int y) { int d = 0; for (int k = 0; k < 3; ++k) d = std::max(d, std::abs(a.At(x, y)[k] - b.At(x, y)[k])); return d > 12; };
            const auto touched = [&](int x, int y) { return differs(there, here, x, y); };
            const double a = Error(movedOff, here, touched), b = Error(movedTemporal, here, touched);
            std::printf("%s moves:  off %.2f, temporal %.2f\n", name, a, b);
            CHECK(b < a);
            Save(here, std::string(name) + "_true"); Save(movedOff, std::string(name) + "_off"); Save(movedTemporal, std::string(name) + "_temporal");
            move(0.0f);
        }

        // ---- the scene drawn smaller than the picture, which is made of several of them
        for (const float scale : { 0.75f, 0.67f, 0.5f })
        {
            RenderEnvironment smaller = renderer.GetEnvironment();
            const RenderEnvironment full = smaller;
            smaller.antiAliasing.renderScale = scale;
            renderer.SetEnvironment(smaller);
            const std::string name = "scale" + std::to_string(static_cast<int>(scale * 100));
            s.Use(AntiAliasing::Temporal);
            const Picture blurred = s.Draw();                       // one small scene, blended
            CHECK(s.view->GetHdrTexture()->GetWidth() == ScaledSide(kSize, scale) && s.view->GetTexture()->GetWidth() == kSize);
            const Picture made = s.Draw(80);
            double trembles = 0.0;
            Picture lastOne = made;
            for (int i = 0; i < 32; ++i) { const Picture next = s.Draw(); trembles = std::max(trembles, Error(next, lastOne)); lastOne = next; }
            const double one = Error(blurred, best), many = Error(made, best);
            std::printf("%s still: one scene %.2f, many %.2f (off %.2f, temporal %.2f), tremble %.2f\n", name.c_str(), one, many, eOff, eTemporal, trembles);
            Save(blurred, name + "_first"); Save(made, name + "_still");
            CHECK(many < one * 0.75 && many < eOff && trembles < 2.5);

            for (const float step : { 0.01f, 0.05f, 0.2f })
            {
                s.Look(-step * 12);
                s.Use(AntiAliasing::Temporal);
                Picture p;
                for (int i = 0; i <= 24; ++i) { s.Look(-step * 12 + step * i * 0.5f); p = s.Draw(); }
                const Picture movedBest = s.True();
                s.Use(AntiAliasing::Temporal);
                const double moved = Error(p, movedBest), alone = Error(s.Draw(), movedBest);
                std::printf("%s camera %.3f m a picture: %.2f (one scene %.2f)\n", name.c_str(), step * 0.5f, moved, alone);
                Save(p, name + "_camera" + std::to_string(static_cast<int>(step * 100)));
                CHECK(moved < alone);
            }
            s.Look(0.0f);
            {   // the light changes and nothing moves: it must not linger
                s.Use(AntiAliasing::Temporal);
                s.Draw(60);
                auto& sun = s.sun.Get<LightComponent>();
                const float strong = sun.intensity;
                sun.intensity = strong * 0.4f;
                const Picture dark = s.True();
                const Picture at0 = s.Draw(), at8 = s.Draw(8);
                std::printf("%s light: %.2f at once, %.2f after 8 more\n", name.c_str(), Error(at0, dark), Error(at8, dark));
                CHECK(Error(at8, dark) < one * 1.1);
                sun.intensity = strong;
            }
            for (const auto& [mover, move] : movers)
            {
                move(-0.6f);
                const Picture there = s.True();
                s.Use(AntiAliasing::Temporal);
                s.Draw(40);
                Picture p;
                for (int i = 1; i <= 16; ++i) { move(-0.6f + 0.0375f * i); p = s.Draw(); }
                const Picture here = s.True();
                s.Use(AntiAliasing::Temporal);
                const Picture alone = s.Draw();
                const auto touched = [&](int x, int y) { int d = 0; for (int k = 0; k < 3; ++k) d = std::max(d, std::abs(there.At(x, y)[k] - here.At(x, y)[k])); return d > 12; };
                move(50.0f);
                const Picture without = s.True();
                const auto left = [&](int x, int y)                  // it was here and is well away from here now
                {
                    if (!touched(x, y)) return false;
                    for (int v = std::max(y - 2, 0); v <= std::min(y + 2, kSize - 1); ++v) for (int u = std::max(x - 2, 0); u <= std::min(x + 2, kSize - 1); ++u)
                        for (int k = 0; k < 3; ++k) if (std::abs(here.At(u, v)[k] - without.At(u, v)[k]) > 6) return false;
                    return true;
                };
                const double a = Error(alone, here, touched), b = Error(p, here, touched), behind = Error(p, here, left);
                std::printf("%s %s moves: %.2f (one scene %.2f), left behind %.2f\n", name.c_str(), mover, b, a, behind);
                Save(p, name + "_" + mover);
                CHECK(b < a * 1.45 && behind < 4.0);
                move(0.0f);
            }
            renderer.SetEnvironment(full);
        }

        // ---- a spark flies through a still picture, a pixel or three each time. It is thin and has no motion of its own: it must not be kept like
        // a wire, nor leave a trail
        for (const float scale : { 1.0f, 0.67f, 0.5f }) for (const float speed : { 1.0f, 3.0f })
            for (const Particles::ParticleBlend blend : { Particles::ParticleBlend::Additive, Particles::ParticleBlend::Alpha })
            {
                RenderEnvironment environment = renderer.GetEnvironment();
                const RenderEnvironment full = environment;
                environment.antiAliasing.renderScale = scale;
                renderer.SetEnvironment(environment);
                s.Use(AntiAliasing::Temporal);
                const Picture empty = s.Draw(60);
                Entity spark = s.scene.CreateEntity("Spark");
                spark.Get<TransformComponent>().position = { -1.6f, 0.25f, 1.0f };
                TransformSystem::Update(s.scene);
                auto& emitter = spark.Add<ParticleEmitterComponent>();
                emitter.settings.spawnRate = 0.0f;
                emitter.settings.lifetimeMin = emitter.settings.lifetimeMax = 100.0f;
                emitter.settings.startVelocity = { speed * 2.0f, 0, 0 };
                emitter.settings.gravity = { 0, 0, 0 };
                emitter.settings.colorOverLife = Particles::Gradient::Constant({ 0.0f, 6.0f, 0.0f });
                emitter.settings.render.blend = blend;
                emitter.settings.render.size = 0.12f;
                spark.Runtime<ParticleEmitterComponent>().Emit(1);
                Picture p;
                const int steps = speed > 2.0f ? 24 : 60;
                for (int i = 0; i < steps; ++i) { ParticleSystem::Update(s.scene, 1.0f / 60.0f); p = s.Draw(); }
                const Picture here = s.True();
                s.scene.DestroyEntity(spark);
                int middle = -1, strongest = 0, seen = 0, behind = 0;
                const Picture without = s.True();
                const auto differs = [&](const Picture& a, const Picture& b, int x, int y) { int d = 0; for (int k = 0; k < 3; ++k) d = std::max(d, std::abs(a.At(x, y)[k] - b.At(x, y)[k])); return d; };
                for (int y = 0; y < kSize; ++y) for (int x = 0; x < kSize; ++x) if (const int d = differs(here, without, x, y); d > strongest) { strongest = d; middle = x; }
                for (int y = 69; y < 80; ++y) for (int x = 0; x < kSize; ++x) if (const int d = differs(p, empty, x, y); d > 16) { if (std::abs(x - middle) <= 5) ++seen; else ++behind; }
                std::printf("spark (%s) at %.2f, %.0f m/s: %d pixels, %d left behind\n", blend == Particles::ParticleBlend::Alpha ? "alpha" : "added", scale, speed * 2.0f, seen, behind);
                Save(p, "spark_" + std::to_string(static_cast<int>(scale * 100)) + (speed > 2.0f ? "_fast" : "_slow") + (blend == Particles::ParticleBlend::Alpha ? "_alpha" : "_added"));
                CHECK(strongest > 30 && seen > 0 && behind <= 3);
                renderer.SetEnvironment(full);
        }

        // ---- a cut: the first picture from the new place is a plain one, nothing of the old one in it
        s.Use(AntiAliasing::Temporal);
        s.Draw(10);
        s.camera->SetRotation({ 0, 1.2f, 0 });
        const Picture cut = s.Draw();
        s.Use(AntiAliasing::Off);
        CHECK(Error(cut, s.Draw()) < 1.0);
        s.Look(0.0f);

        // ---- another size in between, and back
        s.Use(AntiAliasing::Temporal);
        s.Draw(3);
        s.view->SetSize(kSize / 2, kSize / 2);
        s.renderer.Render(*s.view, &s.scene, s.camera);
        s.view->SetSize(kSize, kSize);
        CHECK(Error(s.Draw(), off) < 1.0);

        // ---- the outline of a selection stays where it is, and lines do; what is hidden behind something (a wall before half the cube) is the
        // same as without the jitter
        Entity wall = SceneFactory::CreateCube(s.scene, renderer.GetDevice(), "Wall", 1.0f, s.cube.Get<MeshRendererComponent>().materials[0]);
        wall.Get<TransformComponent>().position = { cubeAt.x + 0.9f, cubeAt.y, 1.5f };
        wall.Get<TransformComponent>().scale = { 1.2f, 2.4f, 0.1f };
        for (const auto& [lines, scale] : { std::pair{ false, 1.0f }, { true, 1.0f }, { false, 0.67f }, { true, 0.67f }, { false, 0.5f }, { true, 0.5f } })
        {
            RenderEnvironment environment = renderer.GetEnvironment();
            environment.antiAliasing.renderScale = scale;
            renderer.SetEnvironment(environment);
            s.view->SetLines({});
            s.view->SetHighlights(lines ? std::vector<Highlight>{} : std::vector<Highlight>{ { static_cast<uint32_t>(s.cube.Id()), HighlightStyle::Primary } });
            if (lines)
            {
                DrawnLines l{ std::make_shared<const std::vector<XMFLOAT3>>(std::vector<XMFLOAT3>{ { -0.5f, 0.5f, 0.5f }, { 0.5f, -0.5f, 0.5f }, { -0.5f, 0, 0.5f }, { 0.5f, 0, 0.5f } }), {}, { 1, 0, 1, 1 } };
                l.world = s.cube.Get<TransformComponent>().world;
                s.view->SetLines({ l });
            }
            s.Use(AntiAliasing::Off);
            const Picture plain = s.Draw();
            s.Use(AntiAliasing::Temporal);
            s.Draw(20);
            // where the drawing over the picture is: strongly coloured pixels
            const auto over = [&](const Picture& p, int x, int y) { const uint8_t* c = p.At(x, y); return lines ? (c[0] > 200 && c[1] < 60 && c[2] > 200) : (c[0] > 200 && c[1] > 120 && c[1] < 190 && c[2] < 70); };
            const Picture before = s.Draw();
            Save(plain, lines ? "lines_off" : "outline_off"); Save(before, lines ? "lines_temporal" : "outline_temporal");
            int count = 0, changed = 0, other = 0;
            for (int y = 0; y < kSize; ++y) for (int x = 0; x < kSize; ++x) other += over(before, x, y) != over(plain, x, y);
            for (int i = 0; i < 8; ++i)
            {
                const Picture next = s.Draw();
                for (int y = 0; y < kSize; ++y) for (int x = 0; x < kSize; ++x) { count += over(before, x, y); changed += over(before, x, y) != over(next, x, y); }
            }
            Save(before, std::string(lines ? "lines_" : "outline_") + std::to_string(static_cast<int>(scale * 100)));
            std::printf("%s at %.2f: %d pixels, %d came or went, %d not as without anti-aliasing\n", lines ? "lines" : "outline", scale, count / 8, changed, other);
            CHECK(count / 8 > 30 && changed * (scale < 1.0f ? 20 : 50) <= count && other * (scale < 1.0f ? 5 : 10) <= count / 8);      // (a small scene's depth is coarser)
        }
        { RenderEnvironment environment = renderer.GetEnvironment(); environment.antiAliasing.renderScale = 1.0f; renderer.SetEnvironment(environment); }
        s.view->SetHighlights({});
        s.view->SetLines({});
        s.scene.DestroyEntity(wall);

        // ---- a wireframe is drawn without the jitter
        renderer.EnableWireframe(true);
        s.Use(AntiAliasing::Temporal);
        const Picture wire = s.Draw(3);
        CHECK(Error(s.Draw(), wire) < 1.0);
        renderer.EnableWireframe(false);

        // ---- every program that draws motion compiles (a skinned cut-out has no model above)
        const auto device = renderer.GetDevice();
        VertexLayout skinned = VertexLayout::CreateSkinned();
        for (const Entity& e : { s.cube, s.leaf, s.ball })
        {
            const auto& renderer3 = Entity(e).Get<MeshRendererComponent>();
            for (const Material* cutout : { static_cast<const Material*>(nullptr), static_cast<const Material*>(s.leaf.Get<MeshRendererComponent>().materials[0].get()) })
                CHECK(renderer.GetShaderCache()->GetMotionShader(renderer3.mesh->GetResource()->GetVertexData()->GetLayout(), cutout) != nullptr);
        }
        CHECK(renderer.GetShaderCache()->GetMotionShader(skinned, s.leaf.Get<MeshRendererComponent>().materials[0].get()) != nullptr);
        for (const auto& error : renderer.GetShaderCache()->GetErrors()) { std::printf("shader error: %s\n", error.message.c_str()); ++fails; }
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
        std::printf("the debug layer: %d warnings\n", warnings);
        CHECK(warnings == 0);
    }
    renderer.Shutdown();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
