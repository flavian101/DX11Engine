// The procedural sky as the graphics card draws it (sky.hlsli) against the cube that lights the scene (EnvBake::MakeProceduralSky): the sun and
// the clouds must be in the same places and as bright, or what is reflected is another sky than the one that is seen. Then what is drawn only:
// stars at night and none by day, and clouds that drift. Needs a D3D11 device; without one it prints SKIPPED and exits 0.
#include "camera/Camera.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Renderer.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <DirectXPackedVector.h>
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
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
        Environment::SetTimeOfDay(e, hour);
        return e;
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "sky test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 200)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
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
    }
    renderer.Shutdown();
    std::printf(g_failed ? "%d check(s) FAILED\n" : "sky_tests: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
