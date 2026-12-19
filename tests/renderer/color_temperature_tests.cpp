// Colour temperature without a GPU: a light's temperature and the picture's white balance (renderer/Core/ColorTemperature.h).
#include "renderer/Core/ColorTemperature.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }
static float Luma(const LinearRgb& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

// ---- 6500 K is the engine's white, exactly
static void TestNeutralIsWhite()
{
    const LinearRgb c = TemperatureToRgb(kNeutralTemperature);
    CHECK(Near(c.r, 1.0f) && Near(c.g, 1.0f) && Near(c.b, 1.0f));
    const LinearRgb g = WhiteBalanceGain(kNeutralTemperature, 0.0f);
    CHECK(Near(g.r, 1.0f) && Near(g.g, 1.0f) && Near(g.b, 1.0f));
}

// ---- warm is red-heavy, cool is blue-heavy, and the change is steady across the range
static void TestWarmAndCool()
{
    const LinearRgb bulb = TemperatureToRgb(2700.0f);
    CHECK(bulb.r > bulb.g && bulb.g > bulb.b);                         // a tungsten bulb is orange
    const LinearRgb sky = TemperatureToRgb(12000.0f);
    CHECK(sky.b > sky.g && sky.g > sky.r);                             // blue sky light is blue
    float previous = -1.0f;
    for (float k = kMinTemperature; k <= kMaxTemperature; k += 100.0f)
    {
        const LinearRgb c = TemperatureToRgb(k);
        const float blueToRed = c.b / c.r;
        CHECK(blueToRed >= previous - 1e-4f);                          // hotter is never less blue
        CHECK(std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && c.r >= 0.0f && c.g >= 0.0f && c.b >= 0.0f);
        previous = blueToRed;
    }
}

// ---- the temperature changes the colour, never the brightness
static void TestLuminanceIsKept()
{
    for (float k : { 1700.0f, 2700.0f, 4000.0f, 5500.0f, 6500.0f, 8000.0f, 20000.0f })
    {
        CHECK(Near(Luma(TemperatureToRgb(k)), 1.0f));
        for (float tint : { -1.0f, 0.0f, 0.5f })
            CHECK(Near(Luma(WhiteBalanceGain(k, tint)), 1.0f));
    }
}

// ---- a white balance set to a light's temperature makes that light white (and a higher setting makes the picture warmer)
static void TestWhiteBalanceCancelsTheLight()
{
    for (float k : { 2700.0f, 4000.0f, 9000.0f })
    {
        const LinearRgb light = TemperatureToRgb(k), gain = WhiteBalanceGain(k, 0.0f);
        const float r = light.r * gain.r, g = light.g * gain.g, b = light.b * gain.b;
        CHECK(Near(r, g, 1e-2f * g) && Near(g, b, 1e-2f * g));
    }
    const LinearRgb warmer = WhiteBalanceGain(9000.0f, 0.0f);
    CHECK(warmer.r > warmer.b);
    const LinearRgb magenta = WhiteBalanceGain(6500.0f, 1.0f), green = WhiteBalanceGain(6500.0f, -1.0f);
    CHECK(magenta.g < magenta.r && green.g > green.r);
}

// ---- out of range and NaN never break the picture
static void TestOutOfRange()
{
    const LinearRgb low = TemperatureToRgb(100.0f), min = TemperatureToRgb(kMinTemperature);
    CHECK(Near(low.r, min.r) && Near(low.b, min.b));
    const LinearRgb high = TemperatureToRgb(1e9f), max = TemperatureToRgb(kMaxTemperature);
    CHECK(Near(high.r, max.r) && Near(high.b, max.b));
    const LinearRgb nan = TemperatureToRgb(std::nanf(""));
    CHECK(Near(nan.r, 1.0f) && Near(nan.g, 1.0f) && Near(nan.b, 1.0f));
    const LinearRgb g = WhiteBalanceGain(std::nanf(""), std::nanf(""));
    CHECK(std::isfinite(g.r) && std::isfinite(g.g) && std::isfinite(g.b));
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "temperature: 6500 K is white",                    TestNeutralIsWhite },
        { "temperature: warm is red, cool is blue",          TestWarmAndCool },
        { "temperature: brightness is kept",                 TestLuminanceIsKept },
        { "temperature: white balance cancels the light",    TestWhiteBalanceCancelsTheLight },
        { "temperature: out of range values are safe",       TestOutOfRange },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "[ ok ]" : "[FAIL]", t.name);
    }
    std::printf("\n%s\n", g_failed == 0 ? "all colour temperature tests passed" : "SOME COLOUR TEMPERATURE TESTS FAILED");
    return g_failed == 0 ? 0 : 1;
}
