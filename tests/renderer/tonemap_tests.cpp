// Tone mapping without a GPU. The curves run in a pixel shader, so the C++ copy in renderer/Core/ToneMapping.h is what is
// tested: the properties every tone mapper must have, the numbers of the well known curves, and that the HLSL file names the
// same enumerators with the same values (the two lists are the shader interface and must not drift apart).
#include "renderer/Core/ToneMapping.h"
#include "renderer/Passes/TonemapPass.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

static ToneMapper Mapper(uint32_t i) { return static_cast<ToneMapper>(i); }

// ---- every curve: 0 stays 0, never darker for brighter light, never outside [0, 1], finite for any input
static void TestEveryCurveIsATrueToneMapper()
{
    for (uint32_t m = 0; m < kToneMapperCount; ++m)
    {
        const ToneMapper mapper = Mapper(m);

        const ToneRgb black = ApplyToneMapper(mapper, { 0, 0, 0 });
        CHECK(Near(black.r, 0.0f, 1e-4f) && Near(black.g, 0.0f, 1e-4f) && Near(black.b, 0.0f, 1e-4f));

        // grey ramp from 0 to 10000 (a very bright sun): each channel never goes down, and stays inside [0, 1]
        ToneRgb previous = black;
        for (int i = 1; i <= 400; ++i)
        {
            const float x = 0.001f * std::pow(1.04f, static_cast<float>(i));       // 0.001 .. ~6000, a geometric ramp
            const ToneRgb out = ApplyToneMapper(mapper, { x, x, x });
            CHECK(out.r >= previous.r - 1e-5f);
            CHECK(out.r >= 0.0f && out.r <= 1.0f && out.g >= 0.0f && out.g <= 1.0f && out.b >= 0.0f && out.b <= 1.0f);
            CHECK(std::isfinite(out.r) && std::isfinite(out.g) && std::isfinite(out.b));
            previous = out;
        }

        // a negative value (a bad shader) is treated as black, not as a huge number
        const ToneRgb negative = ApplyToneMapper(mapper, { -5, -1, -0.1f });
        CHECK(Near(negative.r, 0.0f, 1e-4f) && Near(negative.g, 0.0f, 1e-4f) && Near(negative.b, 0.0f, 1e-4f));
    }
}

// ---- a grey stays grey (no curve may tint a neutral): the per channel ones by construction, ACES Fitted because both of its
// matrices have rows that add up to one
static void TestGreyStaysGrey()
{
    for (uint32_t m = 0; m < kToneMapperCount; ++m)
        for (float x : { 0.02f, 0.18f, 0.5f, 1.0f, 3.0f, 20.0f })
        {
            const ToneRgb out = ApplyToneMapper(Mapper(m), { x, x, x });
            CHECK(Near(out.r, out.g, 2e-3f) && Near(out.g, out.b, 2e-3f));
        }
}

// ---- the numbers of the well known curves
static void TestKnownValues()
{
    CHECK(Near(ApplyToneMapper(ToneMapper::Linear, { 0.25f, 1.0f, 4.0f }).r, 0.25f));
    CHECK(Near(ApplyToneMapper(ToneMapper::Linear, { 0.25f, 1.0f, 4.0f }).b, 1.0f));          // clamped

    CHECK(Near(ApplyToneMapper(ToneMapper::Reinhard, { 1, 1, 1 }).g, 0.5f));                  // x / (1 + x)
    CHECK(Near(ApplyToneMapper(ToneMapper::Reinhard, { 3, 3, 3 }).g, 0.75f));

    // Narkowicz at 1.0 is (2.51 + 0.03) / (2.43 + 0.59 + 0.14) = 2.54 / 3.16
    CHECK(Near(ApplyToneMapper(ToneMapper::ACESFilmic, { 1, 1, 1 }).g, 2.54f / 3.16f, 1e-4f));
    // and it reaches 1.0 for a big input
    CHECK(ApplyToneMapper(ToneMapper::ACESFilmic, { 50, 50, 50 }).g > 0.99f);

    // Uncharted 2 maps its own linear white (11.2, with the 2.0 bias applied inside) to 1.0 by construction
    CHECK(Near(ApplyToneMapper(ToneMapper::Uncharted2, { 11.2f / 2.0f, 11.2f / 2.0f, 11.2f / 2.0f }).g, 1.0f, 2e-3f));

    // middle grey (0.18) of the filmic curves lands brighter than the input: the curve has a toe AND lifts the mids
    CHECK(ApplyToneMapper(ToneMapper::ACESFilmic, { 0.18f, 0.18f, 0.18f }).g > 0.18f);
}

// ---- ACES Fitted mixes the channels: a saturated colour that is brighter than the display can show rolls toward white
static void TestFittedDesaturatesBrightColours()
{
    const ToneRgb dim    = ApplyToneMapper(ToneMapper::ACESFitted, { 0.5f, 0.1f, 0.05f });
    const ToneRgb bright = ApplyToneMapper(ToneMapper::ACESFitted, { 50.0f, 10.0f, 5.0f });    // the same hue, 100x the light
    const float dimSpread    = dim.r - dim.b;
    const float brightSpread = bright.r - bright.b;
    CHECK(dimSpread > 0.2f);
    CHECK(brightSpread < dimSpread);                                                           // closer to white

    // the per channel curve keeps the ratio far longer
    const ToneRgb perChannel = ApplyToneMapper(ToneMapper::ACESFilmic, { 50.0f, 10.0f, 5.0f });
    CHECK(perChannel.r > 0.99f && perChannel.g > 0.9f);
}

// ---- exposure in stops
static void TestExposure()
{
    CHECK(Near(ExposureScale(0.0f), 1.0f));
    CHECK(Near(ExposureScale(1.0f), 2.0f));
    CHECK(Near(ExposureScale(-2.0f), 0.25f));
    CHECK(Near(ExposureScale(1.5f) * ExposureScale(-1.5f), 1.0f));                            // stops add up
}

// ---- names
static void TestNames()
{
    for (uint32_t m = 0; m < kToneMapperCount; ++m)
    {
        CHECK(IsValid(Mapper(m)));
        CHECK(ToneMapperName(Mapper(m))[0] != '\0' && ToneMapperName(Mapper(m))[0] != '?');
        CHECK(ToneMapperShaderName(Mapper(m))[0] != '\0');
        for (uint32_t n = m + 1; n < kToneMapperCount; ++n)
            CHECK(std::string(ToneMapperName(Mapper(m))) != ToneMapperName(Mapper(n)) &&
                  std::string(ToneMapperShaderName(Mapper(m))) != ToneMapperShaderName(Mapper(n)));
    }
    CHECK(!IsValid(Mapper(kToneMapperCount)));
}

// ---- the HLSL side: "#define TONEMAP_<NAME> <value>" for every enumerator
static void TestShaderUsesTheSameNumbers()
{
    std::ifstream in(std::string(SHADER_DIR) + "tonemap.hlsli");
    CHECK(static_cast<bool>(in));
    std::stringstream text; text << in.rdbuf();
    const std::string source = text.str();

    for (uint32_t m = 0; m < kToneMapperCount; ++m)
    {
        const std::string line = std::string("#define TONEMAP_") + ToneMapperShaderName(Mapper(m)) + " ";
        const size_t at = source.find(line);
        CHECK(at != std::string::npos);
        if (at == std::string::npos) continue;
        const int value = std::atoi(source.c_str() + at + line.size());
        CHECK(value == static_cast<int>(m));
    }

    // the shader's switch must handle every named curve (a #define nobody uses would silently fall back to Linear)
    for (uint32_t m = 1; m < kToneMapperCount; ++m)
        CHECK(source.find(std::string("case TONEMAP_") + ToneMapperShaderName(Mapper(m)) + ":") != std::string::npos);
}

// ---- the new curves: AgX keeps middle grey near the display's middle, PBR Neutral leaves the darks and mids exactly as they are
static void TestAgxAndNeutral()
{
    const ToneRgb agxGrey = ApplyToneMapper(ToneMapper::AgX, { 0.18f, 0.18f, 0.18f });
    CHECK(agxGrey.g > 0.1f && agxGrey.g < 0.3f);
    CHECK(ApplyToneMapper(ToneMapper::AgX, { 100, 100, 100 }).g > 0.9f);

    for (float x : { 0.1f, 0.3f, 0.6f })                                   // above the toe and below the shoulder: x - 0.04
        CHECK(Near(ApplyToneMapper(ToneMapper::PbrNeutral, { x, x, x }).g, x - 0.04f, 1e-4f));
    const ToneRgb red = ApplyToneMapper(ToneMapper::PbrNeutral, { 0.5f, 0.2f, 0.1f });
    CHECK(Near(red.r - red.g, 0.3f, 1e-4f) && Near(red.g - red.b, 0.1f, 1e-4f));   // the hue of an ordinary colour is untouched
}

// ---- what the shader gets: the defaults change nothing, nonsense is made safe
static void TestToneMapConstants()
{
    const RenderEnvironment env;
    const ToneMapConstants c = MakeToneMapConstants(env, false, 1920, 1080, 12.5f);
    CHECK(Near(c.exposureScale, 1.0f) && c.toneMapper == static_cast<uint32_t>(ToneMapper::ACESFilmic) && Near(c.gamma, 2.2f));
    CHECK(Near(c.colorGain.x, 1.0f) && Near(c.colorGain.y, 1.0f) && Near(c.colorGain.z, 1.0f));
    CHECK(Near(c.contrast, 1.0f) && Near(c.saturation, 1.0f) && c.vignette == 0.0f && c.grain == 0.0f);
    CHECK(c.bloomIntensity == 0.0f);                                        // no glow was made this frame: nothing is mixed in
    CHECK(Near(c.aspect, 1920.0f / 1080.0f));

    CHECK(MakeToneMapConstants(env, true, 64, 64, 0.0f).bloomIntensity > 0.0f);   // on by default, when BloomPass made one
    RenderEnvironment off = env; off.bloom.enabled = false;
    CHECK(MakeToneMapConstants(off, true, 64, 64, 0.0f).bloomIntensity == 0.0f);
    RenderEnvironment additive = env; additive.bloom.threshold = 1.0f;
    CHECK(MakeToneMapConstants(additive, true, 64, 64, 0.0f).bloomAdditive == 1.0f);

    RenderEnvironment bad = env;
    bad.exposureEV = std::nanf(""); bad.grading.contrast = -5.0f; bad.grading.saturation = 50.0f; bad.grading.vignette = std::nanf("");
    bad.toneMapper = static_cast<ToneMapper>(99);
    const ToneMapConstants b = MakeToneMapConstants(bad, false, 0, 0, 0.0f);
    CHECK(Near(b.exposureScale, 1.0f) && b.contrast == 0.0f && b.saturation == 3.0f && b.vignette == 0.0f);
    CHECK(b.toneMapper == static_cast<uint32_t>(ToneMapper::Linear) && Near(b.aspect, 1.0f));

    RenderEnvironment warm = env; warm.grading.temperature = 9000.0f;
    const ToneMapConstants w = MakeToneMapConstants(warm, false, 64, 64, 0.0f);
    CHECK(w.colorGain.x > w.colorGain.z);                                   // a higher white balance warms the picture
}

int main()
{
    TestEveryCurveIsATrueToneMapper();
    TestGreyStaysGrey();
    TestKnownValues();
    TestFittedDesaturatesBrightColours();
    TestExposure();
    TestNames();
    TestShaderUsesTheSameNumbers();
    TestAgxAndNeutral();
    TestToneMapConstants();

    if (g_failed) { std::printf("tonemap_tests: %d check(s) FAILED\n", g_failed); return 1; }
    std::printf("tonemap_tests: all checks passed\n");
    return 0;
}
