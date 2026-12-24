// The arithmetic of the automatic exposure, without a GPU: what light a picture is taken to have, how many stops that asks for, how the eye gets
// there. exposure_tests compares the shader with it.
#include "renderer/Core/AutoExposure.h"
#include <cmath>
#include <cstdio>
#include <limits>

using namespace DXEngine;
using namespace DXEngine::AutoExposure;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

// a picture of one brightness, and one with a part of it (its first rows) of another
static std::vector<float> Even(float light) { return std::vector<float>(static_cast<size_t>(kCellsX) * kCellsY, light); }
static std::vector<float> Two(float share, float first, float rest)
{
    std::vector<float> cells = Even(rest);
    for (size_t i = 0; i < static_cast<size_t>(share * cells.size() + 0.5f); ++i) cells[i] = first;
    return cells;
}

static void TestMeasuredLight()
{
    SceneAutoExposure s;
    for (const bool middle : { false, true })
    {
        s.middle = middle;
        const ExposureConstants c = MakeConstants(s, 0.0f, false);
        for (const float light : { -11.9f, -7.3f, -2.47f, 0.0f, 0.123f, 5.5f, 11.9f }) CHECK(Near(MeasuredLight(Even(light), c), light, 0.002f));   // whatever bin it falls into
        CHECK(Near(MeasuredLight(Even(-50.0f), c), kDarkest) && Near(MeasuredLight(Even(50.0f), c), kBrightest));       // outside: the ends
    }
    s.middle = false;
    s.ignoreDarkest = s.ignoreBrightest = 0.0f;
    CHECK(Near(MeasuredLight(Two(0.5f, -6.0f, 2.0f), MakeConstants(s, 0, false)), -2.0f, 0.01f));      // nothing ignored: the plain average of the logarithms

    // a sun over 8 % of the picture and a black corner of 8 % count for nothing while 10 % are ignored at either end
    s.ignoreDarkest = s.ignoreBrightest = 0.1f;
    const ExposureConstants c = MakeConstants(s, 0, false);
    CHECK(Near(MeasuredLight(Two(0.08f, 11.0f, -3.0f), c), -3.0f, 0.02f) && Near(MeasuredLight(Two(0.08f, -12.0f, -3.0f), c), -3.0f, 0.02f));
    CHECK(MeasuredLight(Two(0.3f, 11.0f, -3.0f), c) > 0.0f);                                          // a third of it does

    // the middle counts for more
    std::vector<float> lamp = Even(-6.0f);
    for (int y = 6; y < 12; ++y) for (int x = 11; x < 21; ++x) lamp[static_cast<size_t>(y) * kCellsX + x] = 0.0f;
    std::vector<float> edge = Even(-6.0f);
    for (int y = 0; y < 6; ++y) for (int x = 0; x < 10; ++x) edge[static_cast<size_t>(y) * kCellsX + x] = 0.0f;
    CHECK(Near(MeasuredLight(lamp, c), MeasuredLight(edge, c), 0.01f));
    s.middle = true;
    const ExposureConstants m = MakeConstants(s, 0, false);
    CHECK(MeasuredLight(lamp, m) > MeasuredLight(edge, m) + 1.0f);
}

static void TestWantedStops()
{
    SceneAutoExposure s;
    s.strength = 1.0f; s.brighten = 4.0f; s.darken = 2.0f;
    ExposureConstants c = MakeConstants(s, 0, false);
    CHECK(Near(WantedStops(kMiddleGrey, c), 0.0f) && Near(std::exp2(kMiddleGrey), 0.18f));
    CHECK(Near(WantedStops(kMiddleGrey - 3.0f, c), 3.0f) && Near(WantedStops(kMiddleGrey + 1.0f, c), -1.0f));
    CHECK(Near(WantedStops(-12.0f, c), 4.0f) && Near(WantedStops(12.0f, c), -2.0f));                   // no further than allowed
    s.strength = 0.5f;
    c = MakeConstants(s, 0, false);
    CHECK(Near(WantedStops(kMiddleGrey - 3.0f, c), 1.5f) && Near(WantedStops(kMiddleGrey + 1.0f, c), -0.5f));
    s.strength = 0.0f;
    CHECK(WantedStops(-9.0f, MakeConstants(s, 0, false)) == 0.0f);
}

static void TestAdapting()
{
    SceneAutoExposure s;
    // one second in 10, 60 or 240 pictures ends at the same place
    float end[3];
    int i = 0;
    for (const int frames : { 10, 60, 240 })
    {
        float stops = 0.0f;
        for (int f = 0; f < frames; ++f) stops = AdaptedStops(stops, 2.0f, MakeConstants(s, 1.0f / frames, true));
        end[i++] = stops;
    }
    CHECK(Near(end[0], end[1]) && Near(end[1], end[2]) && Near(end[0], 2.0f * (1.0f - std::exp(-s.speedToDark))));

    // into the light is faster than into the dark
    const ExposureConstants c = MakeConstants(s, 0.1f, true);
    CHECK(-AdaptedStops(0.0f, -1.0f, c) > AdaptedStops(0.0f, 1.0f, c) * 2.0f);
    // the first picture is there at once, no time is no step, a long break never overshoots
    CHECK(AdaptedStops(5.0f, 1.25f, MakeConstants(s, 0.0f, false)) == 1.25f);
    CHECK(AdaptedStops(5.0f, 1.25f, MakeConstants(s, 0.0f, true)) == 5.0f);
    CHECK(AdaptedStops(5.0f, 1.25f, MakeConstants(s, 1000.0f, true)) == 1.25f);
}

static void TestNonsenseIsRepaired()
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    SceneAutoExposure s;
    s.strength = s.brighten = s.darken = s.speedToBright = s.speedToDark = s.ignoreDarkest = s.ignoreBrightest = nan;
    const ExposureConstants c = MakeConstants(s, 0.5f, true), d = MakeConstants(SceneAutoExposure{}, 0.5f, true);
    CHECK(c.strength == d.strength && c.brighten == d.brighten && c.darken == d.darken && c.towardBright == d.towardBright && c.towardDark == d.towardDark &&
          c.ignoreDarkest == d.ignoreDarkest && c.ignoreBrightest == d.ignoreBrightest);
    s = {};
    s.ignoreDarkest = s.ignoreBrightest = 0.9f;                       // more than there is: something is still measured
    CHECK(Near(MeasuredLight(Even(-3.0f), MakeConstants(s, 0, false)), -3.0f, 0.02f));
    s.speedToDark = -5.0f;
    CHECK(MakeConstants(s, 1.0f, true).towardDark == 0.0f && MakeConstants(s, -1.0f, true).towardBright == 0.0f);
}

int main()
{
    CHECK(!SceneAutoExposure{}.enabled);                              // a scene that was lit by eye keeps its picture
    TestMeasuredLight();
    TestWantedStops();
    TestAdapting();
    TestNonsenseIsRepaired();
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("auto exposure tests passed\n");
    return 0;
}
