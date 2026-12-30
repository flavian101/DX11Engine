// The procedural sky as the graphics card draws it (sky.hlsli) against the cube that lights the scene (EnvBake::MakeProceduralSky): the sun and
// the clouds must be in the same places and as bright, or what is reflected is another sky than the one that is seen. Then what is drawn only:
// stars at night and none by day, clouds that drift, and their shadows. sky_tests --cost: what the sky takes at 1920 x 1080. Needs a D3D11 device; without one it prints SKIPPED and exits 0.
#include "camera/Camera.h"
#include "game/GameLoop.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Renderer.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "resources/material/Material.h"
#include "scene/TransformSystem.h"
#include <DirectXPackedVector.h>
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

namespace
{
    constexpr float kUp = 0.6f;            // the pitch that looks up
    constexpr int kWidth = 320, kHeight = 200;
    float Luminance(const EnvBake::Vec3& v) { return 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z; }

    struct Outside
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        GameLoop* loop = nullptr;                                     // its clock says how late it is in the world; null: the renderer's time does
        explicit Outside(Renderer& r) : renderer(r)
        {
            view = r.CreateView("sky");
            view->SetSize(kWidth, kHeight);
            view->SetAntiAliasing(AntiAliasing::Off);
            camera->SetProjectionParams(1.2f, static_cast<float>(kWidth) / kHeight, 0.1f, 200.0f);
            SceneFactory::CreateSky(scene, r.GetDevice(), {});
        }
        // the light of every pixel, and the way each looks
        std::vector<EnvBake::Vec3> Draw(const SceneEnvironment& environment, float time, std::vector<EnvBake::Vec3>& ways)
        {
            const Environment::BuiltSky built = Environment::BuildSky(environment, 64);
            EnvironmentQuality quality; quality.specularSize = 16; quality.sampleCount = 8;
            renderer.SetEnvironmentMap(EnvironmentMap::Upload(*renderer.GetDevice(), EnvironmentMap::Prepare(built.cube, quality, &*built.painted), "sky"));
            RenderEnvironment settings;
            Environment::ApplyLighting(environment, settings);
            renderer.SetEnvironment(settings);
            renderer.SetTime(time);
            if (loop)
            {
                GameLoop::Host host;
                host.renderer = &renderer;
                loop->Advance(scene, host);
            }
            TransformSystem::Update(scene);
            const XMMATRIX back = XMMatrixInverse(nullptr, camera->GetViewMatrix() * camera->GetProjectionMatrix());
            renderer.Render(*view, &scene, camera);
            std::vector<uint8_t> raw;
            renderer.GetDevice()->ReadTexture(view->GetHdrTexture(), 0, 0, raw);
            renderer.Present();
            const auto* half = reinterpret_cast<const PackedVector::HALF*>(raw.data());
            std::vector<EnvBake::Vec3> out;
            ways.clear();
            for (int y = 0; y < kHeight; ++y)
                for (int x = 0; x < kWidth; ++x)
                {
                    const auto* t = half + (static_cast<size_t>(y) * kWidth + x) * 4;
                    out.emplace_back(PackedVector::XMConvertHalfToFloat(t[0]), PackedVector::XMConvertHalfToFloat(t[1]), PackedVector::XMConvertHalfToFloat(t[2]));
                    XMFLOAT3 d;
                    XMStoreFloat3(&d, XMVector3TransformCoord(XMVectorSet((x + 0.5f) / kWidth * 2 - 1, 1 - (y + 0.5f) / kHeight * 2, 1.0f, 1.0f), back));
                    ways.push_back(EnvBake::Normalize({ d.x, d.y, d.z }));       // (the camera is at the origin)
                }
            return out;
        }
    };

    SceneEnvironment At(float hour)
    {
        SceneEnvironment e;
        e.sky = SceneEnvironment::Sky::Procedural;
        e.cloudSpeed = 0.0f;
        e.cloudScale = 1;
        Environment::SetTimeOfDay(e, hour);
        return e;
    }

    // The sky over the whole picture, by the size its clouds are drawn at.
    int Cost(Renderer& renderer)
    {
        renderer.SetVSync(false);
        renderer.SetGpuProfilingEnabled(true);
        Outside outside(renderer);
        outside.view->SetSize(1920, 1080);
        outside.camera->SetProjectionParams(1.2f, 1920.0f / 1080.0f, 0.1f, 200.0f);
        outside.camera->SetPosition({ 0, 0, 0 });
        outside.camera->SetRotation({ 0.7f, 0.0f, 0.0f });
        float time = 0.0f;
        for (const auto& [hour, cover] : { std::pair{ 12.0f, 0.0f }, { 12.0f, 0.35f }, { 12.0f, 0.7f }, { 0.0f, 0.35f } })
            for (const int scale : { 1, 2, 4 })
            {
                if (cover == 0.0f && scale > 1) continue;
                SceneEnvironment e = At(hour);
                e.cloudCover = cover; e.cloudScale = scale;
                if (cover == 0.0f) e.cloudWisps = 0.0f;
                std::vector<EnvBake::Vec3> ways;
                outside.Draw(e, time, ways);
                for (int i = 0; i < 260; ++i)
                {
                    renderer.SetTime(time += 0.016f);
                    renderer.Render(*outside.view, &outside.scene, outside.camera);
                    renderer.Present();
                }
                float clouds = 0, dome = 0;
                for (const GpuScopeTiming& s : renderer.GetGpuTimings().scopes) { if (s.name == "clouds") clouds = s.avgMs; if (s.name == "background") dome = s.avgMs; }
                std::printf("  %4.1f h, cover %.2f, clouds 1/%d: %.2f + %.2f = %.2f ms\n", hour, cover, scale, clouds, dome, clouds + dome);
            }
        // ... and what their shadows add to a sunlit floor that fills the picture
        SceneFactory::CreateDirectionalLight(outside.scene, "sun", { 0.3f, -1.0f, 0.2f }, { 1, 1, 1 }, 3.0f).Get<LightComponent>().castsShadows = true;
        SceneFactory::CreatePlane(outside.scene, renderer.GetDevice(), "floor", 200.0f, 200.0f, MaterialFactory::CreateLitMaterial("floor"));
        outside.camera->SetPosition({ 0, 20.0f, 0 });
        outside.camera->SetRotation({ -1.5f, 0.0f, 0.0f });
        for (const float shadows : { 0.0f, 0.6f })
        {
            SceneEnvironment e = At(12.0f);
            e.cloudShadows = shadows;
            std::vector<EnvBake::Vec3> ways;
            outside.Draw(e, time, ways);
            for (int i = 0; i < 260; ++i)
            {
                renderer.SetTime(time += 0.016f);
                renderer.Render(*outside.view, &outside.scene, outside.camera);
                renderer.Present();
            }
            for (const GpuScopeTiming& s : renderer.GetGpuTimings().scopes)
                if (s.name == "opaque") std::printf("  a sunlit floor, clouds' shadows %.1f: %.2f ms\n", shadows, s.avgMs);
        }
        return 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "sky test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 200)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    if (argc > 1 && std::string(argv[1]) == "--cost") return Cost(renderer);
    {
        Outside outside(renderer);
        outside.camera->SetPosition({ 0, 0, 0 });
        outside.camera->SetRotation({ kUp, 0.0f, 0.0f });
        std::vector<EnvBake::Vec3> ways;

        // ---- the same sky on the card and on the processor, at noon with much and little cloud, and at dusk
        for (const auto& [hour, cover] : { std::pair{ 12.0f, 0.35f }, { 12.0f, 0.7f }, { 17.6f, 0.45f } })
        {
            SceneEnvironment e = At(hour);
            e.cloudCover = cover;
            const auto drawn = outside.Draw(e, 0.0f, ways);
            const EnvBake::ProceduralSky sky = Environment::ProceduralSkyFor(e);
            const EnvBake::CubeImage baked = EnvBake::MakeProceduralSky(sky, 512);
            double apart = 0, light = 0; size_t n = 0, up = 0;
            for (size_t i = 0; i < drawn.size(); ++i)
            {
                up += ways[i].y > 0.0f;
                const EnvBake::Vec3 toSun = ways[i] - EnvBake::Normalize(sky.sunDirection);
                if (ways[i].y < 0.05f || EnvBake::Dot(toSun, toSun) < 0.01f) continue;       // the disc has a softer edge in the cube
                const float a = Luminance(drawn[i]), b = Luminance(EnvBake::SampleCube(baked, ways[i], 0.0f));
                apart += std::fabs(a - b); light += b; ++n;
            }
            CHECK(up > drawn.size() / 2);                                       // it does look up
            CHECK(n > 1000 && apart / light < 0.03);
            std::printf("  %4.1f h, cover %.2f: %.2f %% apart\n", hour, cover, n ? 100.0 * apart / light : 0.0);
        }

        // ---- the clouds drawn smaller than the picture are the same ones in the same places, at every size on offer
        {
            SceneEnvironment e = At(12.0f);
            e.cloudCover = 0.5f;
            const auto full = outside.Draw(e, 0.0f, ways);
            e.cloudCover = e.cloudWisps = 0.0f;
            const auto clear = outside.Draw(e, 0.0f, ways);
            e = At(12.0f); e.cloudCover = 0.5f;
            double clouds = 0;
            for (size_t i = 0; i < full.size(); ++i) clouds += std::fabs(Luminance(full[i]) - Luminance(clear[i]));
            for (const int scale : { 2, 4 })
            {
                e.cloudScale = scale;
                const auto coarse = outside.Draw(e, 0.0f, ways);
                // how much is another light, with the smaller ones moved by 'by' pixels: least where they are
                const auto apart = [&](int right, int down)
                {
                    double sum = 0;
                    for (int y = 8; y < kHeight - 8; ++y)
                        for (int x = 8; x < kWidth - 8; ++x)
                            sum += std::fabs(Luminance(full[y * kWidth + x]) - Luminance(coarse[(y + down) * kWidth + x + right]));
                    return sum / clouds;
                };
                const double here = apart(0, 0);
                std::printf("  clouds drawn %d times smaller: %.1f %% of them apart\n", scale, 100.0 * here);
                CHECK(here > 0 && here < 0.3);                          // (the picture is small: a quarter of it is 80 x 50)
                for (const int by : { -scale, scale }) CHECK(here < apart(by, 0) && here < apart(0, by));
            }
        }

        // ---- stars: at night, and not by day; none where they are switched off
        const auto stars = [&](float hour)
        {
            SceneEnvironment e = At(hour);
            e.cloudCover = e.cloudWisps = 0.0f; e.milkyWay = 0.0f; e.moonPhase = 0.0f;
            const auto with = outside.Draw(e, 0.0f, ways);
            e.starBrightness = 0.0f;
            const auto without = outside.Draw(e, 0.0f, ways);
            int found = 0;
            for (size_t i = 0; i < with.size(); ++i) found += Luminance(with[i]) > Luminance(without[i]) + 0.02f;
            return found;
        };
        const int night = stars(0.0f), day = stars(12.0f);
        std::printf("  pixels with stars: %d at night, %d by day\n", night, day);
        CHECK(night > 100 && night < kWidth * kHeight / 8 && day == 0);

        // ---- their shadows: a wide floor in the sun gets darker in places, never brighter, and not where they are switched off
        {
            Outside ground(renderer);
            SceneFactory::CreateDirectionalLight(ground.scene, "sun", { 0.3f, -1.0f, 0.2f }, { 1, 1, 1 }, 3.0f).Get<LightComponent>().castsShadows = true;
            SceneFactory::CreatePlane(ground.scene, renderer.GetDevice(), "floor", 6000.0f, 6000.0f, MaterialFactory::CreateLitMaterial("floor"));
            ground.camera->SetProjectionParams(1.2f, static_cast<float>(kWidth) / kHeight, 1.0f, 9000.0f);
            ground.camera->SetPosition({ 0, 2600.0f, 0 });
            ground.camera->SetRotation({ -1.5f, 0.0f, 0.0f });
            SceneEnvironment e = At(12.0f);
            e.cloudCover = 0.45f; e.cloudShadows = 0.0f;
            const auto none = ground.Draw(e, 0.0f, ways);
            e.cloudShadows = 1.0f;
            const auto shaded = ground.Draw(e, 0.0f, ways);
            size_t darker = 0, brighter = 0;
            for (size_t i = 0; i < none.size(); ++i)
            {
                darker += Luminance(shaded[i]) < 0.7f * Luminance(none[i]);
                brighter += Luminance(shaded[i]) > 1.01f * Luminance(none[i]);
            }
            std::printf("  ground in the clouds' shadow: %.0f %%\n", 100.0 * darker / none.size());
            CHECK(darker > none.size() / 20 && darker < none.size() * 9 / 10 && brighter == 0);
        }

        // ---- the clouds drift with the time, and only if they have a speed
        const auto moved = [&](float speed)
        {
            SceneEnvironment e = At(12.0f);
            e.cloudSpeed = speed;
            const auto before = outside.Draw(e, 1000.0f, ways);
            for (int i = 1; i <= 5; ++i) outside.Draw(e, 1000.0f + 0.9f * i, ways);
            const auto after = outside.Draw(e, 1005.0f, ways);
            double sum = 0;
            for (size_t i = 0; i < before.size(); ++i) sum += std::fabs(Luminance(before[i]) - Luminance(after[i]));
            return sum / before.size();
        };
        const double still = moved(0.0f), drifting = moved(60.0f);
        std::printf("  changed in five seconds: %.5f standing, %.5f drifting\n", still, drifting);
        CHECK(still < 1e-4 && drifting > 1e-3);

        // ---- in a game they go by its clock, and so do the stars: a menu that holds the game holds the sky, however long
        const auto inGame = [&](float hour, bool goesOn)
        {
            GameLoop loop;
            outside.loop = &loop;
            SceneEnvironment e = At(hour);
            e.cloudSpeed = hour > 6.0f ? 200.0f : 0.0f;
            if (hour < 6.0f) e.cloudCover = e.cloudWisps = 0.0f;
            const auto before = outside.Draw(e, 2000.0f, ways);
            std::vector<EnvBake::Vec3> after;
            for (int i = 1; i <= 7; ++i) { loop.BeginFrame(goesOn ? 0.1f : 0.0f); after = outside.Draw(e, 2000.0f + 0.1f * i, ways); }
            outside.loop = nullptr;
            double sum = 0;
            for (size_t i = 0; i < before.size(); ++i) sum += std::fabs(Luminance(before[i]) - Luminance(after[i]));
            return sum / before.size();
        };
        const double clouds[] = { inGame(12.0f, false), inGame(12.0f, true) }, twinkling[] = { inGame(0.0f, false), inGame(0.0f, true) };
        std::printf("  in a game: clouds %.6f held, %.6f going on; stars %.6f held, %.6f going on\n", clouds[0], clouds[1], twinkling[0], twinkling[1]);
        CHECK(clouds[0] < 1e-6 && clouds[1] > 1e-3 && twinkling[0] < 1e-6 && twinkling[1] > 1e-5);
    }
    renderer.Shutdown();
    std::printf(g_failed ? "%d check(s) FAILED\n" : "sky_tests: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
