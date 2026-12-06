// The link between a scene's environment (a description saved in the scene file) and the renderer's (baked textures +
// settings): everything that needs no GPU. Baking itself is covered by the environment tests; here is what decides WHAT is baked.
#include "renderer/Environment/SceneEnvironmentSync.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }

static void TestSunDirection()
{
    SceneEnvironment e;
    e.sunElevation = 0.0f; e.sunAzimuth = 0.0f;
    EnvBake::ProceduralSky sky = Environment::ProceduralSkyFor(e);
    CHECK(Near(sky.sunDirection.x, 1.0f) && Near(sky.sunDirection.y, 0.0f) && Near(sky.sunDirection.z, 0.0f));
    e.sunElevation = 1.5707963f;
    sky = Environment::ProceduralSkyFor(e);
    CHECK(Near(sky.sunDirection.y, 1.0f) && Near(sky.sunDirection.x, 0.0f, 1e-3f));          // straight up
    e.sunElevation = 0.6f; e.sunAzimuth = 2.0f; e.sunRadiance = 33.0f; e.skyBrightness = 2.5f;
    sky = Environment::ProceduralSkyFor(e);
    const float length = std::sqrt(sky.sunDirection.x * sky.sunDirection.x + sky.sunDirection.y * sky.sunDirection.y + sky.sunDirection.z * sky.sunDirection.z);
    CHECK(Near(length, 1.0f) && Near(sky.sunRadiance, 33.0f) && Near(sky.intensity, 2.5f));
}

static double Mean(const EnvBake::CubeImage& cube)
{
    double sum = 0; size_t n = 0;
    for (size_t i = 0; i < cube.data.size(); i += 4) { sum += cube.data[i] + cube.data[i + 1] + cube.data[i + 2]; ++n; }
    return n ? sum / double(n) : 0.0;
}

static void TestBuildSky()
{
    SceneEnvironment none;
    auto built = Environment::BuildSky(none, 16);
    CHECK(!built.ok() && built.error.empty() && built.cube.Empty());                          // no sky is not an error

    SceneEnvironment procedural;
    procedural.sky = SceneEnvironment::Sky::Procedural;
    built = Environment::BuildSky(procedural, 16);
    CHECK(built.ok() && built.cube.size == 16 && !built.name.empty());
    bool finite = true;
    for (float v : built.cube.data) finite = finite && std::isfinite(v) && v >= 0.0f;
    CHECK(finite);

    SceneEnvironment brighter = procedural; brighter.skyBrightness = 2.0f;                    // the brightness scales the whole sky
    const double ratio = Mean(Environment::BuildSky(brighter, 16).cube) / Mean(built.cube);
    CHECK(ratio > 1.9 && ratio < 2.1);
}

// A 4 x 2 Radiance image of one colour, written by hand (uncompressed RGBE: images narrower than 8 pixels are never RLE-coded).
static std::string WriteTinyHdr(const std::filesystem::path& dir)
{
    std::filesystem::create_directories(dir);
    const std::filesystem::path file = dir / "tiny.hdr";
    std::ofstream out(file, std::ios::binary);
    out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n";
    for (int i = 0; i < 8; ++i) { const unsigned char px[4] = { 128, 64, 32, 129 }; out.write(reinterpret_cast<const char*>(px), 4); }   // (1, 0.5, 0.25) * 2^1
    return file.generic_string();
}

static void TestBuildSkyFromAnImage()
{
    SceneEnvironment missing;
    missing.sky = SceneEnvironment::Sky::Image;
    missing.imagePath = "definitely/not/here.hdr";
    auto built = Environment::BuildSky(missing, 16);
    CHECK(!built.ok() && built.error.find("not/here.hdr") != std::string::npos && built.cube.Empty());   // says which file, no crash

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dxengine_env_sync_tests";
    SceneEnvironment real = missing;
    real.imagePath = WriteTinyHdr(dir);
    built = Environment::BuildSky(real, 16);
    CHECK(built.ok() && built.cube.size == 16 && built.name == "tiny.hdr");
    CHECK(Mean(built.cube) > 0.5);                                                            // the colour came through
    std::filesystem::remove_all(dir);

    SceneEnvironment text = missing;                                                          // a file that is not an image
    const std::filesystem::path bad = std::filesystem::temp_directory_path() / "dxengine_env_not_an_image.hdr";
    { std::ofstream(bad) << "this is not an image"; }
    text.imagePath = bad.generic_string();
    CHECK(!Environment::BuildSky(text, 16).ok());
    std::filesystem::remove(bad);
}

static void TestToneMapperNames()
{
    for (uint32_t i = 0; i < kToneMapperCount; ++i)
    {
        const ToneMapper m = static_cast<ToneMapper>(i);
        bool known = false;
        CHECK(Environment::ParseToneMapper(Environment::ToneMapperId(m), &known) == m && known);       // every name round-trips
    }
    bool known = true;
    CHECK(Environment::ParseToneMapper("PHOTOGRAPHIC", &known) == ToneMapper::ACESFilmic && !known);   // unknown: the default, flagged
    CHECK(Environment::ParseToneMapper("") == ToneMapper::ACESFilmic);
    // the scene's default is the renderer's default
    CHECK(Environment::ParseToneMapper(SceneEnvironment().toneMapper) == RenderEnvironment().toneMapper);
}

static void TestLightingIsCopiedAndNothingElse()
{
    SceneEnvironment scene;
    scene.ambientColor = { 0.9f, 0.1f, 0.4f }; scene.ambientIntensity = 0.7f; scene.iblIntensity = 2.0f;
    scene.reflectionIntensity = 0.5f; scene.skyIntensity = 3.0f;
    scene.exposureEV = 1.5f; scene.toneMapper = "REINHARD";

    RenderEnvironment env;
    env.gamma = 2.6f; env.lightCulling = LightCullingMode::None; env.depthPrepass = false;            // renderer-owned settings
    Environment::ApplyLighting(scene, env);
    CHECK(Near(env.ambientColor.x, 0.9f) && Near(env.ambientIntensity, 0.7f) && Near(env.iblIntensity, 2.0f));
    CHECK(Near(env.reflectionIntensity, 0.5f) && Near(env.skyIntensity, 3.0f));
    CHECK(Near(env.exposureEV, 1.5f) && env.toneMapper == ToneMapper::Reinhard);
    CHECK(Near(env.gamma, 2.6f) && env.lightCulling == LightCullingMode::None && !env.depthPrepass);   // untouched

    // the defaults of the scene and of the renderer agree: a scene that never set anything changes nothing
    RenderEnvironment fresh, applied;
    Environment::ApplyLighting(SceneEnvironment(), applied);
    CHECK(Near(applied.ambientColor.y, fresh.ambientColor.y) && Near(applied.ambientIntensity, fresh.ambientIntensity) &&
          Near(applied.iblIntensity, fresh.iblIntensity) && Near(applied.reflectionIntensity, fresh.reflectionIntensity) &&
          Near(applied.skyIntensity, fresh.skyIntensity) && Near(applied.exposureEV, fresh.exposureEV) && applied.toneMapper == fresh.toneMapper);

    // ReadLighting is the inverse and keeps the sky it was given
    SceneEnvironment base; base.sky = SceneEnvironment::Sky::Image; base.imagePath = "sky.hdr";
    const SceneEnvironment back = Environment::ReadLighting(env, base);
    CHECK(back.sky == SceneEnvironment::Sky::Image && back.imagePath == "sky.hdr" && back.toneMapper == "REINHARD" && Near(back.exposureEV, 1.5f));
    CHECK(Near(back.reflectionIntensity, 0.5f) && Near(back.skyIntensity, 3.0f));
}

static void TestStoredPath()
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "dxengine_project";
    const std::string inside = (root / "textures" / "sky.hdr").generic_string();
    CHECK(Environment::StoredPath(inside, root.generic_string()) == "textures/sky.hdr");           // inside: relative, forward slashes
    const std::string outside = (std::filesystem::temp_directory_path() / "elsewhere" / "sky.hdr").generic_string();
    CHECK(Environment::StoredPath(outside, root.generic_string()) == outside);                      // outside: kept as it is
    CHECK(Environment::StoredPath("", root.generic_string()).empty());
    CHECK(Environment::StoredPath("a/b.hdr", "") == "a/b.hdr");
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "environment sync: sun direction",                   TestSunDirection },
        { "environment sync: building the sky",                TestBuildSky },
        { "environment sync: a sky from an image file",        TestBuildSkyFromAnImage },
        { "environment sync: tone mapper names",               TestToneMapperNames },
        { "environment sync: only the scene's lighting is copied", TestLightingIsCopiedAndNothingElse },
        { "environment sync: stored paths",                    TestStoredPath },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll environment sync tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
