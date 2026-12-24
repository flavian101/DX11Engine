// Ambient occlusion, measured. In a scene that is lit ONLY from all around, evenly, a picture shows how much of the sky every surface sees. For a
// floor before a long wall that is known exactly, so the pass is compared with the answer and not with a taste. And what must not happen: an open
// floor that darkens itself, a wall far behind a pole that darkens, the sun's light or something unlit or seen through that is dimmed, a still
// picture that trembles.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. 'ambient_occlusion_tests <folder>' also writes the pictures there.
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/ConstantBufferTypes.h"
#include "renderer/Core/RenderView.h"
#include "renderer/Passes/AmbientOcclusionPass.h"
#include "renderer/ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr int kWidth = 480, kHeight = 360;
    std::filesystem::path g_folder;

    struct Picture
    {
        std::vector<uint8_t> rgba;
        const uint8_t* At(int x, int y) const { return &rgba[(static_cast<size_t>(y) * kWidth + x) * 4]; }
        // the light, 0 .. 1 (the pictures here are drawn with the linear tone mapper)
        double Light(int x, int y) const { return std::pow(At(x, y)[1] / 255.0, 2.2); }
        // ... averaged over a few pixels
        double Around(int x, int y, int r = 2) const
        {
            double sum = 0;
            for (int dy = -r; dy <= r; ++dy) for (int dx = -r; dx <= r; ++dx) sum += Light(x + dx, y + dy);
            return sum / ((2 * r + 1) * (2 * r + 1));
        }
    };
    void Save(const Picture& p, const std::string& name)
    {
        if (g_folder.empty()) return;
        std::ofstream out(g_folder / (name + ".ppm"), std::ios::binary);
        out << "P6\n" << kWidth << " " << kHeight << "\n255\n";
        for (size_t i = 0; i < p.rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&p.rgba[i]), 3);
    }
    // (0 or 1 for the same thing drawn twice: while the graphics card is busy, a rounding here and there falls the other way)
    int Most(const Picture& a, const Picture& b)
    {
        int most = 0;
        for (size_t i = 0; i < a.rgba.size(); ++i) most = std::max(most, std::abs(a.rgba[i] - b.rgba[i]));
        return most;
    }

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        explicit Stage(Renderer& r) : renderer(r)
        {
            view = r.CreateView("ao");
            view->SetSize(kWidth, kHeight);
            view->SetAntiAliasing(AntiAliasing::Off);
            camera->SetProjectionParams(0.8f, static_cast<float>(kWidth) / kHeight, 0.1f, 200.0f);
        }
        Entity Box(XMFLOAT3 at, XMFLOAT3 size, std::shared_ptr<Material> look = nullptr)
        {
            if (!look) { look = MaterialFactory::CreateLitMaterial("white"); look->SetDiffuseColor({ 0.8f, 0.8f, 0.8f, 1.0f }); look->SetRoughness(1.0f); }
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Box", 1.0f, look);
            e.Get<TransformComponent>().position = at;
            e.Get<TransformComponent>().scale = size;
            return e;
        }
        void Look(XMFLOAT3 at, float pitch) { camera->SetPosition(at); camera->SetRotation({ pitch, XM_PI, 0 }); }
        // evenly lit from all around, nothing else
        void Settings(bool on, float radius = 1.0f, float ambient = 0.9f)
        {
            RenderEnvironment e;
            e.ambientColor = { 1, 1, 1 };
            e.ambientIntensity = ambient;
            e.toneMapper = ToneMapper::Linear;
            e.bloom.enabled = false;
            e.shadows.enabled = false;
            e.ambientOcclusion.enabled = on;
            e.ambientOcclusion.radius = radius;
            renderer.SetEnvironment(e);
        }
        Picture Draw()
        {
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
            Picture p;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p.rgba);
            renderer.Present();
            p.rgba.resize(static_cast<size_t>(kWidth) * kHeight * 4);
            return p;
        }
        // where a point of the world is in the picture
        std::pair<int, int> Pixel(XMFLOAT3 point)
        {
            XMFLOAT3 s;
            XMStoreFloat3(&s, XMVector3TransformCoord(XMLoadFloat3(&point), camera->GetViewMatrix() * camera->GetProjectionMatrix()));
            return { static_cast<int>((s.x * 0.5f + 0.5f) * kWidth), static_cast<int>((0.5f - s.y * 0.5f) * kHeight) };
        }
        // how much of the sky a point sees, by the two pictures
        double Seen(const Picture& with, const Picture& without, XMFLOAT3 point)
        {
            const auto [x, y] = Pixel(point);
            if (x < 3 || y < 3 || x >= kWidth - 3 || y >= kHeight - 3) return -1.0;
            return with.Around(x, y) / std::max(without.Around(x, y), 1e-6);
        }
    };

    void TestConstants()
    {
        XMFLOAT4X4 p;
        XMStoreFloat4x4(&p, XMMatrixPerspectiveFovLH(1.0f, 1.5f, 0.1f, 500.0f));
        const SceneAmbientOcclusion settings;
        const auto c = AmbientOcclusionPass::MakeConstants(settings, p, { 0, 0 }, 301, 200, -1);
        CHECK(c.halfSize.x == 151.0f && c.halfSize.y == 100.0f && c.pick.x == 0.0f && c.turn == 0.0f && c.radius == settings.radius);
        for (const float z : { 0.2f, 7.0f, 450.0f })             // the shader's way back from the depth
        {
            const float d = (z * p._33 + p._43) / (z * p._34 + p._44);
            const float back = (c.projection.z - d * c.projection.w) / (d * c.projection.y - c.projection.x);
            CHECK(std::fabs(back - z) < z * 0.01f);
        }
        SceneAmbientOcclusion bad;
        bad.radius = std::numeric_limits<float>::quiet_NaN();
        bad.strength = -3.0f;
        const auto kept = AmbientOcclusionPass::MakeConstants(bad, p, { 0, 0 }, 301, 200, 5);
        CHECK(kept.radius == settings.radius && kept.strength == 0.0f);
        // the first picture of a view looks like one without temporal anti-aliasing; over some pictures all four pixels have been looked at
        const auto first = AmbientOcclusionPass::MakeConstants(settings, p, { 0, 0 }, 301, 200, 0);
        CHECK(first.turn == c.turn && first.shift == c.shift && first.pick.x == c.pick.x && first.pick.y == c.pick.y);
        int corners = 0;
        for (int i = 0; i < 4; ++i)
        {
            const auto k = AmbientOcclusionPass::MakeConstants(settings, p, { 0, 0 }, 301, 200, i);
            corners |= 1 << static_cast<int>(k.pick.x + 2 * k.pick.y);
        }
        CHECK(corners == 15);
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) g_folder = std::filesystem::absolute(argv[1]);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    TestConstants();
    HWND window = CreateWindowExA(0, "STATIC", "ambient occlusion test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return fails ? 1 : 0; }

    // ---- a floor before a step 0.15 m high and very long: a point d before it sees 1 - (1 - d / sqrt(d^2 + h^2)) / 2 of the sky
    {
        Stage s(renderer);
        CHECK(renderer.GetEnvironment().ambientOcclusion.enabled);          // what a scene gets without asking
        s.Box({ 0, -0.5f, 0 }, { 60, 1, 60 });
        s.Box({ 0, 0.075f, 3.0f }, { 60, 0.15f, 2.0f });                      // its face is at z = 2
        s.Look({ 0, 1.6f, -0.6f }, -0.55f);
        for (const bool flat : { false, true })
        {
            if (flat) s.camera->SetOrthographic(true, 3.0f);
            s.Settings(false); const Picture without = s.Draw();
            s.Settings(true, 4.0f); const Picture with = s.Draw();
            Save(without, flat ? "wall_flat_off" : "wall_off"); Save(with, flat ? "wall_flat_on" : "wall_on");
            double worst = 0;
            for (const float d : { 0.03f, 0.05f, 0.1f, 0.2f, 0.4f })
            {
                const double expected = 1.0 - 0.5 * (1.0 - d / std::sqrt(d * d + 0.0225));
                const double got = s.Seen(with, without, { 0.2f, 0, 2.0f - d });
                std::printf("%s, %.2f m before the wall: sees %.2f of the sky, should %.2f\n", flat ? "orthographic" : "perspective", d, got, expected);
                worst = std::max(worst, std::fabs(got - expected));
            }
            CHECK(worst < 0.1);
        }
    }

    // ---- a room of things: what is darkened and what is not
    {
        Stage s(renderer);
        s.Box({ 0, -0.5f, 0 }, { 60, 1, 60 });                              // floor
        s.Box({ 0, 5, 9 }, { 60, 12, 1 });                                  // a wall at z = 8.5
        s.Box({ -1.2f, 0.4f, 2 }, { 0.8f, 0.8f, 0.8f });                    // a box on the floor
        s.Box({ 1.2f, 1.0f, 2 }, { 0.05f, 2.0f, 0.05f });                   // a pole far before the wall
        auto unlit = MaterialFactory::CreateUnlitMaterial("unlit");
        unlit->SetDiffuseColor({ 0.5f, 0.5f, 0.5f, 1 });
        s.Box({ 0.3f, 0.15f, 1.5f }, { 0.3f, 0.3f, 0.3f }, unlit);
        s.Look({ 0, 1.5f, -2.5f }, -0.2f);
        s.Settings(false); const Picture without = s.Draw();
        s.Settings(true);  const Picture with = s.Draw();
        Save(without, "room_off"); Save(with, "room_on");
        const double open = s.Seen(with, without, { 0.3f, 0, 4.5f }), closeBy = s.Seen(with, without, { -1.2f, 0, 1.55f }), away = s.Seen(with, without, { -1.2f, 0, 0.9f });
        const double top = s.Seen(with, without, { -1.2f, 0.8f, 2.0f }), behindPole = s.Seen(with, without, { 1.55f, 1.6f, 8.5f }), corner = s.Seen(with, without, { 0, 0.02f, 8.45f });
        const double glowing = s.Seen(with, without, { 0.3f, 0.15f, 1.35f });
        std::printf("open floor %.3f, before the box %.2f and further %.2f, its top %.3f, the wall behind the pole %.3f, wall and floor %.2f, unlit %.3f\n",
                    open, closeBy, away, top, behindPole, corner, glowing);
        CHECK(open > 0.97 && top > 0.96 && behindPole > 0.96 && std::fabs(glowing - 1.0) < 0.01);
        CHECK(closeBy < 0.85 && away > closeBy + 0.1 && corner < 0.85);
        int brighter = 0;
        for (size_t i = 0; i < with.rgba.size(); ++i) brighter += with.rgba[i] > without.rgba[i] + 1;
        CHECK(brighter == 0);                                               // it only ever takes light away

        // strength 0 is off
        RenderEnvironment e = renderer.GetEnvironment();
        e.ambientOcclusion.strength = 0.0f;
        renderer.SetEnvironment(e);
        CHECK(Most(s.Draw(), without) <= 1);

        // over the pictures of the temporal anti-aliasing its pattern turns: that must not show
        const auto tremble = [&](bool on)
        {
        s.Settings(on);
        s.view->SetAntiAliasing(AntiAliasing::Off);
        s.Draw();
        s.view->SetAntiAliasing(AntiAliasing::Temporal);
        CHECK(Most(s.Draw(), on ? with : without) <= 1);                    // the first picture is a plain one
        Picture last;
        for (int i = 0; i < 40; ++i) last = s.Draw();
        if (on) Save(last, "room_temporal");
        int most = 0, visible = 0;
        for (int i = 0; i < 24; ++i)
        {
            const Picture next = s.Draw();
            most = std::max(most, Most(next, last));
            for (size_t k = 0; k < next.rgba.size(); k += 4) visible += std::abs(next.rgba[k + 1] - last.rgba[k + 1]) > 6;
            last = next;
        }
        std::printf("standing still, a pixel changes by %d at most, %d of %d by more than 6\n", most, visible / 24, kWidth * kHeight);
        return visible / 24;
        };
        const int plain = tremble(false);
        CHECK(tremble(true) <= plain + kWidth * kHeight / 1000);            // (edges change a little by themselves)
        s.view->SetAntiAliasing(AntiAliasing::Off);

        // the sun is not dimmed: without light from all around nothing changes
        SceneFactory::CreateDirectionalLight(s.scene, "Sun", { -0.3f, -0.8f, 0.6f }, { 1, 1, 1 }, 1.0f);
        s.Settings(false, 1.0f, 0.0f); const Picture sunOnly = s.Draw();
        s.Settings(true, 1.0f, 0.0f);
        CHECK(Most(s.Draw(), sunOnly) <= 1);

        // what is seen through is not darkened itself, only what is behind it: a pane before the whole picture dims both alike
        auto glass = MaterialFactory::CreateLitMaterial("glass");
        glass->SetDiffuseColor({ 0.5f, 0.5f, 0.5f, 0.999f });
        glass->SetBlendMode(RHI::BlendMode::AlphaBlend);
        s.Box({ 0, 1.5f, -1.0f }, { 5, 5, 0.01f }, glass);
        s.Settings(false); const Picture paneOff = s.Draw();
        s.Settings(true);
        const Picture paneOn = s.Draw();
        Save(paneOff, "pane_off"); Save(paneOn, "pane_on");
        std::printf("behind a pane: %d at most\n", Most(paneOn, paneOff));
        CHECK(Most(paneOn, paneOff) <= 1);
    }
    for (const auto& error : renderer.GetShaderCache()->GetErrors()) { std::printf("shader error: %s\n", error.message.c_str()); ++fails; }
    renderer.Shutdown();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
