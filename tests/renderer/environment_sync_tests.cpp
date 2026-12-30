// The link between a scene's environment (a description saved in the scene file) and the renderer's (baked textures +
// settings): everything that needs no GPU. Baking itself is covered by the environment tests; here is what decides WHAT is baked.
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Environment/EnvironmentMap.h"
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
    CHECK(Near(length, 1.0f) && Near(sky.sunRadiance, 33.0f) && Near(sky.intensity, 2.5f * Environment::kClearSkyCalibration));
}

static double Mean(const EnvBake::CubeImage& cube)
{
    double sum = 0; size_t n = 0;
    for (size_t i = 0; i < cube.data.size(); i += 4) { sum += cube.data[i] + cube.data[i + 1] + cube.data[i + 2]; ++n; }
    return n ? sum / double(n) : 0.0;
}

// The sky follows the sun: a low sun gives a dark, warm sky and a red sun; high up it is the plain noon sky the numbers describe.
// The sky and the sun are balanced: at the default settings the sky lights a white surface facing up with a QUARTER of what a sun of
// intensity pi at 45 degrees does. (Before, the sky gave about 0.48 against the sun's 0.71: it out-shone the shadows away.)
static void TestSkyIsBalancedAgainstTheSun()
{
    SceneEnvironment e; e.sky = SceneEnvironment::Sky::Procedural; e.sunElevation = 0.785f;       // 45 degrees, skyBrightness 1
    const Environment::BuiltSky built = Environment::BuildSky(e, 64);
    CHECK(built.ok());
    const float sunOnHorizontal = Environment::kSunReferenceIntensity / 3.14159265f * std::sin(0.785f);     // intensity / pi, times sin(elevation)
    const float ratio = built.skyLightUp / sunOnHorizontal;
    std::printf("  the sky lights the ground with %.3f, the sun with %.3f\n", built.skyLightUp, sunOnHorizontal);
    CHECK(built.skyLightUp > 0.12f && built.skyLightUp < 0.26f && ratio > 0.15f && ratio < 0.40f);
    SceneEnvironment brighter = e; brighter.skyBrightness = 2.0f;
    CHECK(Near(Environment::BuildSky(brighter, 64).skyLightUp, 2.0f * built.skyLightUp, 0.02f));   // the brightness scales the light linearly
    CHECK(Environment::BuildSky(SceneEnvironment(), 64).skyLightUp == 0.0f);                          // no sky: no readout
}

static void TestSkyFollowsTheSun()
{
    auto luminance = [](const EnvBake::Vec3& v) { return 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z; };
    SceneEnvironment noon; noon.sunElevation = 1.2f;
    SceneEnvironment low = noon; low.sunElevation = 0.05f;
    SceneEnvironment horizon = noon; horizon.sunElevation = 0.0f;

    const EnvBake::ProceduralSky plain;                                                  // the defaults are a clear noon
    const EnvBake::ProceduralSky high = Environment::ProceduralSkyFor(noon);
    CHECK(Near(high.zenith.z, plain.zenith.z) && Near(high.horizon.x, plain.horizon.x) && Near(high.sunColor.y, plain.sunColor.y));   // high up: untouched

    const EnvBake::ProceduralSky dusk = Environment::ProceduralSkyFor(low), set = Environment::ProceduralSkyFor(horizon);
    CHECK(luminance(dusk.zenith) < 0.5f * luminance(high.zenith));                       // the sky overhead is darker
    CHECK(dusk.sunColor.z < high.sunColor.z && dusk.sunColor.x >= dusk.sunColor.z * 2.0f);   // the sun is redder
    CHECK(dusk.horizon.x > dusk.horizon.z && luminance(dusk.ground) < luminance(high.ground));  // warm near the horizon, a darker ground
    CHECK(Near(set.sunColor.y, 0.42f) && Near(set.zenith.z, 0.12f));                     // on the horizon: all the way

    // monotonic: a higher sun never makes the zenith darker
    float previous = -1.0f; bool monotonic = true;
    for (int i = 0; i <= 30; ++i)
    {
        SceneEnvironment e; e.sunElevation = 1.55f * i / 30.0f;
        const float l = luminance(Environment::ProceduralSkyFor(e).zenith);
        monotonic = monotonic && l >= previous - 1e-6f; previous = l;
    }
    CHECK(monotonic);

    // the baked sky really changes: the same sun disc, a different picture
    SceneEnvironment a = noon, b = noon; a.sky = b.sky = SceneEnvironment::Sky::Procedural; b.sunElevation = 0.05f;
    CHECK(Mean(Environment::BuildSky(a, 16).cube) > 1.3 * Mean(Environment::BuildSky(b, 16).cube));
}

// The night and the clouds: what is on when, what the moon's phase and a closed sky do to the light, and what costs a bake.
static void TestNightAndClouds()
{
    SceneEnvironment day; day.sky = SceneEnvironment::Sky::Procedural; Environment::SetTimeOfDay(day, 12.0f);
    SceneEnvironment dusk = day, night = day;
    Environment::SetTimeOfDay(dusk, 18.2f); Environment::SetTimeOfDay(night, 0.0f);
    CHECK(Environment::ProceduralSkyFor(day).starBrightness == 0.0f && Environment::ProceduralSkyFor(dusk).starBrightness == 0.0f);   // the last light goes first
    CHECK(Near(Environment::ProceduralSkyFor(night).starBrightness, 1.0f));

    // the stars' frame is a rotation, and turns with the hours
    const EnvBake::ProceduralSky a = Environment::ProceduralSkyFor(night), b = Environment::ProceduralSkyFor(dusk);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) CHECK(Near(EnvBake::Dot(a.starFrame[i], a.starFrame[j]), i == j ? 1.0f : 0.0f));
    CHECK(EnvBake::Dot(a.starFrame[0], b.starFrame[0]) < 0.9f && Near(EnvBake::Dot(a.starFrame[2], b.starFrame[2]), 1.0f));
    // ... as the moon does: it stays where it is among them
    const auto place = [](const EnvBake::ProceduralSky& s) { return EnvBake::Vec3(EnvBake::Dot(s.starFrame[0], s.moonDirection), EnvBake::Dot(s.starFrame[1], s.moonDirection), EnvBake::Dot(s.starFrame[2], s.moonDirection)); };
    const EnvBake::Vec3 apart = place(a) - place(b);
    CHECK(EnvBake::Dot(apart, apart) < 1e-5f);

    // a new moon gives no light, half a moon half of it; a closed sky takes most of the sun's, a fair one none
    const float full = Environment::CelestialFor(night).moon.intensity;
    SceneEnvironment half = night, dark = night, grey = day, open = day;
    half.moonPhase = 0.25f; dark.moonPhase = 0.0f; grey.cloudCover = 1.0f; open.cloudCover = 0.0f;
    CHECK(Near(full, night.moonStrength) && Near(Environment::CelestialFor(half).moon.intensity, 0.5f * full) && Near(Environment::CelestialFor(dark).moon.intensity, 0.0f));
    CHECK(Near(Environment::CelestialFor(day).sun.intensity, Environment::CelestialFor(open).sun.intensity));
    CHECK(Environment::CelestialFor(grey).sun.intensity < 0.3f * Environment::CelestialFor(day).sun.intensity);

    // clouds hide the more the more there are, and nothing below the horizon
    float previous = -1.0f;
    for (const float cover : { 0.0f, 0.35f, 0.7f, 1.0f })
    {
        SceneEnvironment e = day; e.cloudCover = cover; e.cloudWisps = 0.0f;
        const EnvBake::ProceduralSky sky = Environment::ProceduralSkyFor(e);
        float hidden = 0.0f;
        for (int i = 0; i < 400; ++i)
        {
            const EnvBake::Vec3 h = EnvBake::Hammersley(i, 400);
            const float y = 0.3f + 0.7f * h.x, r = std::sqrt(1.0f - y * y);
            hidden += EnvBake::SkyClouds(sky, { r * std::cos(6.2832f * h.y), y, r * std::sin(6.2832f * h.y) }, 0.005f).cover / 400.0f;
        }
        CHECK(hidden > previous && (cover > 0.0f || hidden == 0.0f) && (cover < 1.0f || hidden > 0.8f));
        previous = hidden;
        CHECK(EnvBake::SkyClouds(sky, { 0.8f, -0.6f, 0.0f }, 0.005f).cover == 0.0f);
    }

    // the sun sets: below the horizon there is ground, not its disc
    SceneEnvironment setting = day; setting.sunElevation = -0.02f;
    const EnvBake::ProceduralSky sky = Environment::ProceduralSkyFor(setting);
    const EnvBake::Vec3 below = EnvBake::SampleCube(EnvBake::MakeProceduralSky(sky, 256), sky.sunDirection, 0.0f);
    CHECK(below.x < 0.5f * sky.sunRadiance * sky.intensity);

    // sizes: automatic as it always was, and what is asked for within reason
    CHECK(Environment::QualityFor(day).skySize == 256 && Environment::QualityFor(day).specularSize == 128 && Environment::QualityFor(day).paintedSize == 0);
    SceneEnvironment sharp = day; sharp.skyResolution = 1024; sharp.reflectionResolution = 512;
    CHECK(Environment::QualityFor(sharp).paintedSize == 1024 && Environment::QualityFor(sharp).specularSize == 512 && Environment::QualityFor(sharp).skySize == 512);
    CHECK(!sharp.SameSky(day));
    sharp.sky = SceneEnvironment::Sky::Image;
    CHECK(Environment::QualityFor(sharp).skySize == 1024);
    sharp.skyResolution = 1000000; sharp.reflectionResolution = 0;
    CHECK(Environment::QualityFor(sharp).skySize == 2048 && Environment::QualityFor(sharp).specularSize == 256);
    SceneEnvironment coarse = day; coarse.cloudScale = 4; coarse.cloudShadows = 0.1f;
    CHECK(coarse != day && coarse.SameSky(day));                                                    // how the clouds are drawn costs no bake

    SceneEnvironment faster = day; faster.cloudSpeed = 30.0f;
    CHECK(faster != day && faster.SameSky(day) && !grey.SameSky(day) && !half.SameSky(night));      // their speed costs no bake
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

// A 24-bit BMP of one colour (stb_image reads it): the six faces of a skybox, made by hand.
static std::string WriteFace(const std::filesystem::path& dir, const char* name, int size, unsigned char value)
{
    std::filesystem::create_directories(dir);
    const std::filesystem::path file = dir / name;
    const int rowBytes = (size * 3 + 3) / 4 * 4;
    const uint32_t imageBytes = static_cast<uint32_t>(rowBytes * size), fileBytes = 54 + imageBytes;
    std::ofstream out(file, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("BM", 2); u32(fileBytes); u32(0); u32(54);
    u32(40); u32(size); u32(size); u16(1); u16(24); u32(0); u32(imageBytes); u32(0); u32(0); u32(0); u32(0);
    std::string row(static_cast<size_t>(rowBytes), static_cast<char>(value));
    for (int y = 0; y < size; ++y) out.write(row.data(), rowBytes);
    return file.generic_string();
}

static void TestBuildSkyFromSixFaces()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dxengine_env_cube_tests" / "Skybox";
    std::filesystem::remove_all(dir.parent_path());

    SceneEnvironment cube;
    cube.sky = SceneEnvironment::Sky::Cube;
    cube.ldrHighlightBoost = 1.0f;                                       // first without the boost: what the pictures say
    const char* names[6] = { "back.bmp", "bottom.bmp", "front.bmp", "left.bmp", "right.bmp", "top.bmp" };
    for (int i = 0; i < 6; ++i) cube.cubeFaces[i] = WriteFace(dir, names[i], 8, static_cast<unsigned char>(i == 5 ? 255 : 128));

    auto built = Environment::BuildSky(cube, 512);
    CHECK(built.ok() && built.cube.size == 8 && built.name == "Skybox (6 images)");               // no bigger than the faces
    // face 5 is white, the others grey 128 (0.2159 linear by the sRGB curve): every face landed where the order says
    const float grey = built.cube.Texel(0, 0, 3, 3)[0], white = built.cube.Texel(5, 0, 3, 3)[0];
    CHECK(Near(grey, 0.2159f, 2e-3f) && Near(white, 1.0f, 2e-3f) && Near(built.cube.Texel(4, 0, 0, 0)[2], 0.2159f, 2e-3f));

    // the boost: white (a clipped sun or cloud) rises, the grey faces do not
    SceneEnvironment boosted = cube; boosted.ldrHighlightBoost = 6.0f;
    built = Environment::BuildSky(boosted, 512);
    CHECK(built.ok() && Near(built.cube.Texel(5, 0, 3, 3)[0], 6.0f, 0.05f) && Near(built.cube.Texel(0, 0, 3, 3)[0], 0.2159f, 2e-3f));

    // a bigger request than the pictures allow is capped; a smaller one is honoured
    CHECK(Environment::BuildSky(cube, 4).cube.size == 4);

    // SameSky: the faces and the boost are what costs a bake
    CHECK(cube.SameSky(cube) && !cube.SameSky(boosted));
    SceneEnvironment other = cube; other.cubeFaces[2] = "elsewhere.png";
    CHECK(!cube.SameSky(other));
    SceneEnvironment lighting = cube; lighting.exposureEV = 1.0f; lighting.ambientIntensity = 0.5f;
    CHECK(cube.SameSky(lighting) && cube != lighting);                                             // lighting changes never rebake

    // failures say which file, and never crash
    SceneEnvironment missing = cube; missing.cubeFaces[3] = "definitely/not/here.png";
    built = Environment::BuildSky(missing, 512);
    CHECK(!built.ok() && built.error.find("not/here.png") != std::string::npos && built.cube.Empty());
    WriteFace(dir, "small.bmp", 4, 128);
    SceneEnvironment mismatched = cube; mismatched.cubeFaces[1] = (dir / "small.bmp").generic_string();
    built = Environment::BuildSky(mismatched, 512);
    CHECK(!built.ok() && built.error.find("same size") != std::string::npos);
    SceneEnvironment empty; empty.sky = SceneEnvironment::Sky::Cube;                                // no faces at all
    CHECK(!Environment::BuildSky(empty, 512).ok());

    std::filesystem::remove_all(dir.parent_path());
}

// An 8-bit panorama gets the same boost; a .hdr keeps its own range untouched by it.
static void TestBoostOnlyForEightBitImages()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dxengine_env_boost_tests";
    std::filesystem::remove_all(dir);
    const std::string hdr = WriteTinyHdr(dir);                                                       // (2, 1, 0.5)
    const std::string ldr = WriteFace(dir, "white.bmp", 8, 255);

    SceneEnvironment a; a.sky = SceneEnvironment::Sky::Image; a.imagePath = hdr; a.ldrHighlightBoost = 1.0f;
    SceneEnvironment b = a; b.ldrHighlightBoost = 8.0f;
    CHECK(Near(Mean(Environment::BuildSky(a, 16).cube), Mean(Environment::BuildSky(b, 16).cube), 1e-3f));    // HDR: the boost is not applied

    a.imagePath = b.imagePath = ldr;
    const double plain = Mean(Environment::BuildSky(a, 16).cube), boosted = Mean(Environment::BuildSky(b, 16).cube);
    CHECK(plain > 2.9 && plain < 3.1 && boosted > 23.0 && boosted < 25.0);                          // white (1 + 1 + 1) x 8
    std::filesystem::remove_all(dir);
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
    scene.ambientOcclusion = { false, 2.0f, 0.5f };
    scene.exposureEV = 1.5f; scene.toneMapper = "REINHARD";
    scene.autoExposure.enabled = true; scene.autoExposure.brighten = 1.0f;

    RenderEnvironment env;
    env.gamma = 2.6f; env.lightCulling = LightCullingMode::None; env.depthPrepass = false;            // renderer-owned settings
    scene.fog.enabled = true;
    scene.fog.density = 0.03f;
    Environment::ApplyLighting(scene, env);
    CHECK(env.fog == scene.fog);
    CHECK(Near(env.ambientColor.x, 0.9f) && Near(env.ambientIntensity, 0.7f) && Near(env.iblIntensity, 2.0f));
    CHECK(Near(env.reflectionIntensity, 0.5f) && Near(env.skyIntensity, 3.0f));
    CHECK(Near(env.exposureEV, 1.5f) && env.toneMapper == ToneMapper::Reinhard && env.ambientOcclusion == scene.ambientOcclusion && env.autoExposure == scene.autoExposure);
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
    CHECK(back.ambientOcclusion == scene.ambientOcclusion && back.autoExposure == scene.autoExposure);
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
        { "environment sync: the night and the clouds",        TestNightAndClouds },
        { "environment sync: the sky follows the sun",         TestSkyFollowsTheSun },
        { "environment sync: the sky is balanced to the sun",  TestSkyIsBalancedAgainstTheSun },
        { "environment sync: a sky from an image file",        TestBuildSkyFromAnImage },
        { "environment sync: a sky from six pictures",         TestBuildSkyFromSixFaces },
        { "environment sync: the boost is for 8-bit pictures", TestBoostOnlyForEightBitImages },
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
