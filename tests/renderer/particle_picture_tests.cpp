// Particles as they are in the picture: soft where they go into something solid, lit by the sun, the sky and lamps and dark in a shadow, with a
// ribbon behind them. And without any of it, as they always were. Needs a D3D11 device; where none can be created it prints SKIPPED and exits 0.
//     particle_picture_tests --look <folder>    pictures of smoke, embers and sparks at dusk, with and without
#include "camera/Camera.h"
#include "particles/ParticleDemoEffects.h"
#include "renderer/Renderer.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/Scene.h"
#include "scene/SceneCamera.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;
using Pixels = std::vector<uint8_t>;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

namespace
{
    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        int width, height;

        Stage(Renderer& r, int w, int h, XMFLOAT3 eye, XMFLOAT3 to, AntiAliasing aa = AntiAliasing::Off) : renderer(r), width(w), height(h)
        {
            view = r.CreateView("particles");
            view->SetSize(w, h);
            view->SetAntiAliasing(aa);
            camera->SetProjectionParams(1.0f, static_cast<float>(w) / h, 0.1f, 200.0f);
            camera->SetPosition(eye);
            XMFLOAT3 along;
            XMStoreFloat3(&along, XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&to), XMLoadFloat3(&eye))));
            camera->SetRotation(SceneCamera::RotationLookingAlong(along));
        }
        Entity Block(XMFLOAT3 at, XMFLOAT3 size, XMFLOAT3 color)
        {
            auto material = MaterialFactory::CreateLitMaterial("block");
            material->SetDiffuseColor({ color.x, color.y, color.z, 1 });
            material->SetRoughness(1.0f);
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "block", 1.0f, material);
            e.Get<TransformComponent>().position = at;
            e.Get<TransformComponent>().scale = size;
            e.Get<TransformComponent>().MarkDirty();
            return e;
        }
        Entity Lamp(XMFLOAT3 at, XMFLOAT3 color, float intensity, float range, bool shadows)
        {
            Entity e = SceneFactory::CreatePointLight(scene, "lamp", at, color, intensity, range);
            e.Get<LightComponent>().castsShadows = shadows;
            return e;
        }
        Entity Effect(XMFLOAT3 at, const Particles::EmitterSettings& settings)
        {
            Entity e = scene.CreateEntity("effect");
            e.Get<TransformComponent>().position = at;
            e.Get<TransformComponent>().MarkDirty();
            e.Add<ParticleEmitterComponent>().settings = settings;
            return e;
        }
        void Run(float seconds) { TransformSystem::Update(scene); for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) ParticleSystem::Update(scene, 1.0f / 60.0f); }
        Pixels Draw(int frames = 2)
        {
            TransformSystem::Update(scene);
            Pixels p;
            for (int i = 0; i < frames; ++i)
            {
                camera->GetViewMatrix4X4(); camera->GetProjection4X4();
                renderer.Render(*view, &scene, camera);
                if (i + 1 == frames) renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p);
                renderer.Present();
            }
            p.resize(static_cast<size_t>(width) * height * 4);
            return p;
        }
    };

    // One big still puff
    Particles::EmitterSettings Puff(float size)
    {
        Particles::EmitterSettings s;
        s.spawnRate = 0.0f; s.bursts = { { 0.0f, 1 } }; s.lifetimeMin = s.lifetimeMax = 1000.0f;
        s.startVelocity = { 0, 0, 0 }; s.velocityJitter = { 0, 0, 0 }; s.gravity = { 0, 0, 0 };
        s.sizeOverLife.keys = { { 0, 1 }, { 1, 1 } };
        s.alphaOverLife.keys = { { 0, 1 }, { 1, 1 } };
        s.colorOverLife.keys = { { 0, { 0.6f, 0.6f, 0.6f } }, { 1, { 0.6f, 0.6f, 0.6f } } };
        s.render.blend = Particles::ParticleBlend::Alpha;
        s.render.size = size;
        return s;
    }
    const uint8_t* At(const Pixels& p, int width, int x, int y) { return &p[(static_cast<size_t>(y) * width + x) * 4]; }
    float Grey(const Pixels& p, int width, int x, int y) { const uint8_t* t = At(p, width, x, y); return (t[0] + t[1] + t[2]) / 3.0f; }
    float Grey(const Pixels& p, int width, int x0, int y0, int x1, int y1)
    {
        float sum = 0.0f;
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) sum += Grey(p, width, x, y);
        return sum / static_cast<float>((x1 - x0) * (y1 - y0));
    }
    void Save(const std::filesystem::path& file, const Pixels& p, int w, int h)
    {
        std::ofstream out(file, std::ios::binary);
        out << "P6\n" << w << " " << h << "\n255\n";
        for (size_t i = 0; i < p.size(); i += 4) out.write(reinterpret_cast<const char*>(&p[i]), 3);
    }

    constexpr int kW = 320, kH = 240;

    // A puff half in the floor: the line where the floor cuts it off is the largest step in the middle column; soft, there is none.
    void TestSoftEdges(Renderer& renderer)
    {
        Stage s(renderer, kW, kH, { 0, 1.5f, -4 }, { 0, 0.2f, 0 });
        s.Block({ 0, -0.5f, 0 }, { 30, 1, 30 }, { 0.02f, 0.02f, 0.02f });
        Entity puff = s.Effect({ 0, 0.3f, 0 }, Puff(2.5f));
        const auto step = [&](float softness)
        {
            puff.Get<ParticleEmitterComponent>().settings.render.softness = softness;
            puff.Get<ParticleEmitterComponent>().MarkChanged();
            s.Run(0.05f);
            const Pixels p = s.Draw();
            float most = 0.0f;
            for (int y = 1; y < kH; ++y) most = std::max(most, std::fabs(Grey(p, kW, kW / 2, y) - Grey(p, kW, kW / 2, y - 1)));
            return most;
        };
        const float hard = step(0.0f), soft = step(0.8f);
        std::printf("  the largest step from pixel to pixel: %.1f cut off, %.1f soft\n", hard, soft);
        CHECK(hard > 40.0f && soft < hard * 0.2f);
    }

    void TestLit(Renderer& renderer)
    {
        Stage s(renderer, kW, kH, { 0, 1, -5 }, { 0, 1, 0 });
        Particles::EmitterSettings settings = Puff(2.0f);
        Entity puff = s.Effect({ 0, 1, 0 }, settings);
        const auto draw = [&](float lighting)
        {
            puff.Get<ParticleEmitterComponent>().settings.render.lighting = lighting;
            puff.Get<ParticleEmitterComponent>().MarkChanged();
            s.Run(0.05f);
            return s.Draw();
        };
        const auto middle = [&](const Pixels& p) { return Grey(p, kW, kW / 2 - 8, kH / 2 - 8, kW / 2 + 8, kH / 2 + 8); };
        const float itself = middle(draw(0.0f)), night = middle(draw(1.0f)), half = middle(draw(0.5f));
        std::printf("  no light at all: %.0f as it was, %.0f lit, %.0f halfway\n", itself, night, half);
        CHECK(itself > 100.0f && night < 25.0f && half > night + 20.0f && half < itself - 10.0f);

        // a red lamp on its left: red, and more on that side
        Entity lamp = s.Lamp({ -2.0f, 1, 0 }, { 1.0f, 0.1f, 0.1f }, 12.0f, 8.0f, true);
        const Pixels red = draw(1.0f);
        const uint8_t* m = At(red, kW, kW / 2, kH / 2);
        CHECK(m[0] > 60 && m[0] > m[1] * 2);
        const float left = Grey(red, kW, kW / 2 - 24, kH / 2 - 4, kW / 2 - 16, kH / 2 + 4), right = Grey(red, kW, kW / 2 + 16, kH / 2 - 4, kW / 2 + 24, kH / 2 + 4);
        std::printf("  a lamp on the left: %.0f there, %.0f on the other side\n", left, right);
        CHECK(left > right * 1.25f);
        CHECK(std::fabs(middle(draw(0.0f)) - itself) < 1.0f);           // what shines by itself does not care

        // a wall between them
        const float open = middle(red);
        Entity wall = s.Block({ -1.4f, 1, 0 }, { 0.1f, 3, 3 }, { 0, 0, 0 });
        const float behind = middle(draw(1.0f));
        std::printf("  in the lamp's light %.0f, behind a wall %.0f\n", open, behind);
        CHECK(behind < open * 0.5f);
        s.scene.DestroyEntity(wall);
        s.scene.DestroyEntity(lamp);

        // the sun, and its shadow
        Entity sun = SceneFactory::CreateDirectionalLight(s.scene, "Sun", { 0, -1, 0.2f }, { 1, 1, 1 }, 3.0f);
        sun.Get<LightComponent>().castsShadows = true;
        const Pixels day = draw(1.0f);
        const float up = Grey(day, kW, kW / 2 - 4, kH / 2 - 24, kW / 2 + 4, kH / 2 - 16), down = Grey(day, kW, kW / 2 - 4, kH / 2 + 16, kW / 2 + 4, kH / 2 + 24);
        s.Block({ 0, 4, 0 }, { 6, 0.2f, 6 }, { 0.5f, 0.5f, 0.5f });
        const float roof = middle(draw(1.0f));
        std::printf("  sun: %.0f above, %.0f below, %.0f under a roof\n", up, down, roof);
        CHECK(up > down * 1.1f && middle(day) > 60.0f && roof < middle(day) * 0.5f);
    }

    void TestTrail(Renderer& renderer)
    {
        Stage s(renderer, kW, kH, { 0, 0, -6 }, { 0, 0, 0 });
        Particles::EmitterSettings settings = Puff(0.3f);
        settings.startVelocity = { 2.0f, 0, 0 };
        settings.render.blend = Particles::ParticleBlend::Additive;
        settings.colorOverLife.keys = { { 0, { 2, 2, 2 } }, { 1, { 2, 2, 2 } } };
        const auto lit = [&](float seconds, int& from, int& to)
        {
            s.scene.Clear();
            settings.trail.seconds = seconds;
            settings.trail.width = 0.6f;
            s.Effect({ -1.5f, 0, 0 }, settings);
            s.Run(1.0f);
            const Pixels p = s.Draw();
            from = kW; to = -1;
            for (int x = 0; x < kW; ++x) if (Grey(p, kW, x, kH / 2) > 20.0f) { from = std::min(from, x); to = std::max(to, x); }
        };
        int a0, a1, b0, b1;
        lit(0.0f, a0, a1);
        lit(0.8f, b0, b1);
        std::printf("  bright from %d to %d alone, from %d to %d with a ribbon of 1.6 m\n", a0, a1, b0, b1);
        CHECK(a1 - a0 < 20 && std::abs(b1 - a1) <= 2 && b1 - b0 > 45);
    }

    int LookAt(Renderer& renderer, const std::filesystem::path& folder)
    {
        std::filesystem::create_directories(folder);
        for (const bool now : { false, true })
        {
            constexpr int w = 1280, h = 720;
            Stage s(renderer, w, h, { 0, 1.7f, -7 }, { 0, 1.2f, 0 }, AntiAliasing::Fxaa);
            SceneFactory::CreateDirectionalLight(s.scene, "Moon", { 0.4f, -0.6f, 0.5f }, { 0.5f, 0.6f, 1.0f }, 0.5f).Get<LightComponent>().castsShadows = true;
            s.Block({ 0, -0.5f, 0 }, { 40, 1, 40 }, { 0.25f, 0.22f, 0.18f });
            s.Block({ 0, 1.5f, 3 }, { 12, 3, 0.4f }, { 0.35f, 0.33f, 0.3f });
            s.Block({ -3.4f, 0.5f, 0.4f }, { 1, 1, 1 }, { 0.35f, 0.33f, 0.3f });
            s.Lamp({ 0, 0.7f, 0 }, { 1.0f, 0.5f, 0.2f }, 14.0f, 9.0f, true);
            const auto plain = [&](Particles::EmitterSettings e) { if (!now) { e.render.softness = e.render.lighting = 0.0f; e.ground.on = false; e.trail.seconds = 0.0f; } return e; };
            s.Effect({ 0, 0.1f, 0 }, plain(Particles::CampfireEffect()));
            Particles::EmitterSettings smoke = Particles::SmokeEffect();
            smoke.render.lighting = 1.0f;
            s.Effect({ -3.4f, 0.9f, 0.4f }, plain(smoke));
            s.Effect({ 3.4f, 0.1f, 2.2f }, plain(smoke));
            Particles::EmitterSettings embers;
            embers.spawnRate = 60.0f; embers.maxParticles = 400;
            embers.lifetimeMin = 1.0f; embers.lifetimeMax = 2.5f;
            embers.startVelocity = { 0, 3.5f, 0 }; embers.velocityJitter = { 1.6f, 1.0f, 1.6f }; embers.gravity = { 0, -5.0f, 0 };
            embers.render.size = 0.05f; embers.render.blend = Particles::ParticleBlend::Additive;
            embers.colorOverLife.keys = { { 0, { 12, 5, 1 } }, { 1, { 3, 0.4f, 0.05f } } };
            embers.alphaOverLife.keys = { { 0, 1 }, { 0.8f, 1 }, { 1, 0 } };
            embers.trail.seconds = 0.15f; embers.trail.width = 0.5f;
            embers.ground.on = true;                       // (no game and no terrain here: the floor is said)
            Entity sparks = s.Effect({ 0, 0.4f, 0 }, plain(embers));
            sparks.Get<ParticleEmitterComponent>().runtime.solid = [](const Particles::Float3& from, const Particles::Float3& to, Particles::SolidPlane& hit)
            { if (from.y < 0.0f || to.y >= 0.0f) return false; hit.point = { from.x, 0, from.z }; hit.normal = { 0, 1, 0 }; return true; };
            s.Run(6.0f);
            Save(folder / (now ? "with.ppm" : "without.ppm"), s.Draw(4), w, h);
            if (!now) continue;
            // the ones of the Add menu, by day
            SceneFactory::CreateDirectionalLight(s.scene, "Sun", { -0.4f, -0.6f, 0.5f }, { 1.0f, 0.95f, 0.85f }, 2.0f).Get<LightComponent>().castsShadows = true;
            for (const auto& [name, settings, at] : { std::tuple{ "embers", Particles::EmbersEffect(), XMFLOAT3{ 1.5f, 0.3f, -2 } }, std::tuple{ "mist", Particles::MistEffect(), XMFLOAT3{ 0, 0.4f, 0 } },
                                                      std::tuple{ "rain", Particles::RainEffect(), XMFLOAT3{ 0, 6, 0 } } })
            {
                Entity e = s.Effect(at, settings);
                e.Get<ParticleEmitterComponent>().runtime.solid = sparks.Get<ParticleEmitterComponent>().runtime.solid;
                s.Run(12.0f);
                Save(folder / (std::string(name) + ".ppm"), s.Draw(4), w, h);
                s.scene.DestroyEntity(e);
            }
        }
        return 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path look = argc > 2 && std::string(argv[1]) == "--look" ? std::filesystem::absolute(argv[2]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "particle pictures", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    RenderEnvironment e = renderer.GetEnvironment();
    e.bloom.enabled = !look.empty();
    e.ambientIntensity = look.empty() ? 0.0f : 0.05f;
    renderer.SetEnvironment(e);
    if (!look.empty()) return LookAt(renderer, look);
    TestSoftEdges(renderer);
    TestLit(renderer);
    TestTrail(renderer);
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
