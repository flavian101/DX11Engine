// Tests for the curves over a particle's life and for SampleAppearance (roadmap P2, lesson 75).
#include "particles/ParticleSim.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace DXEngine::Particles;

static int g_failures = 0;
#define CHECK(condition) do { if (!(condition)) { std::printf("FAILED line %d: %s\n", __LINE__, #condition); ++g_failures; } } while (0)
static bool Near(double a, double b, double tolerance = 1e-5) { return std::abs(a - b) <= tolerance; }
static const float kStep = static_cast<float>(kStepSeconds);

static Curve MakeCurve(std::initializer_list<CurveKey> keys) { Curve c; c.keys.assign(keys); return c; }

static EmitterSettings Quiet(int births)
{
    EmitterSettings s;
    s.spawnRate = 0.0f;
    s.lifetimeMin = s.lifetimeMax = 100.0f;
    s.startVelocity = { 0.0f, 0.0f, 0.0f };
    s.velocityJitter = { 0.0f, 0.0f, 0.0f };
    s.gravity = { 0.0f, 0.0f, 0.0f };
    s.drag = 0.0f;
    s.maxParticles = std::max(births, 1);
    s.bursts = { {0.0f, births} };
    return s;
}

static bool SameSimulation(const Emitter& a, const Emitter& b)
{
    if (a.Count() != b.Count() || a.Spawned() != b.Spawned()) return false;
    for (std::size_t i = 0; i < a.Count(); ++i) {
        if (a.Positions()[i].x != b.Positions()[i].x || a.Positions()[i].y != b.Positions()[i].y || a.Positions()[i].z != b.Positions()[i].z) return false;
        if (a.Ages()[i] != b.Ages()[i] || a.Lifetimes()[i] != b.Lifetimes()[i] || a.Randoms()[i] != b.Randoms()[i]) return false;
    }
    return true;
}

static void TestCurveEval()
{
    const Curve c = MakeCurve({ {0.0f, 0.0f}, {0.5f, 10.0f}, {1.0f, 4.0f} });
    CHECK(Near(c.Eval(0.0f, -1.0f), 0.0));
    CHECK(Near(c.Eval(0.25f, -1.0f), 5.0));      // straight lines between the keys
    CHECK(Near(c.Eval(0.5f, -1.0f), 10.0));
    CHECK(Near(c.Eval(0.75f, -1.0f), 7.0));
    CHECK(Near(c.Eval(1.0f, -1.0f), 4.0));
    CHECK(Near(c.Eval(-3.0f, -1.0f), 0.0));      // before the first key: the first value
    CHECK(Near(c.Eval(9.0f, -1.0f), 4.0));       // after the last: the last value
    CHECK(Near(c.Eval(std::numeric_limits<float>::quiet_NaN(), -1.0f), 0.0));   // not a number: the first value, never a NaN out

    // Keys that do not start at 0 or end at 1: flat outside them.
    const Curve mid = MakeCurve({ {0.25f, 2.0f}, {0.75f, 6.0f} });
    CHECK(Near(mid.Eval(0.0f, 0.0f), 2.0) && Near(mid.Eval(0.5f, 0.0f), 4.0) && Near(mid.Eval(1.0f, 0.0f), 6.0));

    // Two keys at the same t make a step, with no division by zero.
    const Curve step = MakeCurve({ {0.0f, 1.0f}, {0.5f, 1.0f}, {0.5f, 5.0f}, {1.0f, 5.0f} });
    CHECK(Near(step.Eval(0.25f, 0.0f), 1.0) && Near(step.Eval(0.4999f, 0.0f), 1.0));
    CHECK(Near(step.Eval(0.5f, 0.0f), 5.0) && Near(step.Eval(0.75f, 0.0f), 5.0));

    // No keys: the fallback.
    CHECK(Near(Curve().Eval(0.3f, 7.5f), 7.5));
    CHECK(Near(Curve::Constant(3.0f).Eval(0.9f, 0.0f), 3.0));

    // A gradient is the same for each colour channel.
    Gradient g;
    g.keys = { {0.0f, {1.0f, 0.0f, 0.0f}}, {1.0f, {0.0f, 0.0f, 1.0f}} };
    const Float3 half = g.Eval(0.5f);
    CHECK(Near(half.x, 0.5) && Near(half.y, 0.0) && Near(half.z, 0.5));
    CHECK(Near(g.Eval(-1.0f).x, 1.0) && Near(g.Eval(2.0f).z, 1.0));
    CHECK(Near(Gradient().Eval(0.5f).x, 1.0) && Near(Gradient().Eval(0.5f).y, 1.0));   // no keys: white
}

static void TestClampCurves()
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    EmitterSettings s;
    s.sizeOverLife = MakeCurve({ {1.5f, 3.0f}, {-0.5f, -2.0f}, {nan, 1.0f}, {0.5f, nan}, {0.5f, inf}, {0.25f, 1e9f} });
    s.alphaOverLife = MakeCurve({ {1.0f, 5.0f}, {0.0f, -1.0f} });
    s.colorOverLife.keys = { {0.9f, {100.0f, -1.0f, 0.5f}}, {0.1f, {nan, 0.0f, 0.0f}}, {0.0f, {2.0f, 3.0f, 4.0f}} };
    s.sizeVariation = 3.0f;
    s.Clamp();

    // Not-a-number and infinite keys are gone; t is put in [0, 1]; the keys are sorted by t; values are put in range (a size is >= 0, an alpha is in [0, 1]).
    CHECK(s.sizeOverLife.keys.size() == 3);
    CHECK(s.sizeOverLife.keys[0].t == 0.0f && s.sizeOverLife.keys[0].value == 0.0f);                        // -0.5 -> 0, -2 -> 0
    CHECK(s.sizeOverLife.keys[1].t == 0.25f && s.sizeOverLife.keys[1].value == EmitterSettings::kSizeMax);  // 1e9 -> the limit
    CHECK(s.sizeOverLife.keys[2].t == 1.0f && s.sizeOverLife.keys[2].value == 3.0f);                        // 1.5 -> 1
    CHECK(s.alphaOverLife.keys[0].t == 0.0f && s.alphaOverLife.keys[0].value == 0.0f);
    CHECK(s.alphaOverLife.keys[1].t == 1.0f && s.alphaOverLife.keys[1].value == 1.0f);
    CHECK(s.colorOverLife.keys.size() == 2);
    CHECK(s.colorOverLife.keys[0].t == 0.0f && s.colorOverLife.keys[0].rgb.z == 4.0f);
    CHECK(s.colorOverLife.keys[1].rgb.x == EmitterSettings::kColorMax && s.colorOverLife.keys[1].rgb.y == 0.0f);   // 100 -> 64, -1 -> 0
    CHECK(s.sizeVariation == 1.0f);

    // Equal t keeps the order given (a stable sort): a step stays a step in the order it was written.
    EmitterSettings stepped;
    stepped.sizeOverLife = MakeCurve({ {0.5f, 1.0f}, {0.5f, 9.0f}, {0.0f, 0.0f} });
    stepped.Clamp();
    CHECK(stepped.sizeOverLife.keys[1].value == 1.0f && stepped.sizeOverLife.keys[2].value == 9.0f);

    // No keys left: back to the default (1, white, 1). More than kCurveKeysMax: the EARLIEST are kept.
    EmitterSettings empty;
    empty.sizeOverLife = Curve(); empty.alphaOverLife = MakeCurve({ {nan, nan} }); empty.colorOverLife = Gradient();
    empty.Clamp();
    CHECK(empty.sizeOverLife.keys.size() == 1 && empty.sizeOverLife.keys[0].value == 1.0f);
    CHECK(empty.alphaOverLife.keys.size() == 1 && empty.alphaOverLife.keys[0].value == 1.0f);
    CHECK(empty.colorOverLife.keys.size() == 1 && empty.colorOverLife.keys[0].rgb.x == 1.0f && empty.colorOverLife.keys[0].rgb.z == 1.0f);
    EmitterSettings many;
    many.sizeOverLife.keys.clear();
    for (int i = 0; i < 40; ++i) many.sizeOverLife.keys.push_back({ static_cast<float>(39 - i) / 39.0f, static_cast<float>(i) });
    many.Clamp();
    CHECK(static_cast<int>(many.sizeOverLife.keys.size()) == EmitterSettings::kCurveKeysMax);
    CHECK(many.sizeOverLife.keys.front().t == 0.0f && many.sizeOverLife.keys[1].t < 0.05f);   // sorted, then cut: the earliest stay
}

static void TestSampleAppearance()
{
    // Defaults: every particle is size 1, white, opaque.
    Emitter plain(Quiet(5));
    plain.Update(kStep);
    Appearance out;
    plain.SampleAppearance(out);
    CHECK(out.sizes.size() == 5 && out.colors.size() == 5 && out.alphas.size() == 5);
    bool defaults = true;
    for (std::size_t i = 0; i < 5; ++i) if (out.sizes[i] != 1.0f || out.alphas[i] != 1.0f || out.colors[i].x != 1.0f || out.colors[i].y != 1.0f || out.colors[i].z != 1.0f) defaults = false;
    CHECK(defaults);

    // One particle with a life of 1 s: size grows from 0 to 10, alpha fades from 1 to 0, the colour goes red to blue, all with t = age / lifetime.
    EmitterSettings s = Quiet(1);
    s.lifetimeMin = s.lifetimeMax = 1.0f;
    s.sizeOverLife = MakeCurve({ {0.0f, 0.0f}, {1.0f, 10.0f} });
    s.alphaOverLife = MakeCurve({ {0.0f, 1.0f}, {1.0f, 0.0f} });
    s.colorOverLife.keys = { {0.0f, {1.0f, 0.0f, 0.0f}}, {1.0f, {0.0f, 0.0f, 1.0f}} };
    Emitter e(s);
    double lastAlpha = 2.0;
    bool agrees = true, fades = true;
    for (int frame = 0; frame < 100; ++frame) {
        e.Update(kStep);
        e.SampleAppearance(out);
        if (e.Count() != 1) break;
        const double t = static_cast<double>(e.Ages()[0]) / e.Lifetimes()[0];
        if (!Near(out.sizes[0], 10.0 * t, 1e-4) || !Near(out.alphas[0], 1.0 - t, 1e-5) || !Near(out.colors[0].x, 1.0 - t, 1e-5) || !Near(out.colors[0].z, t, 1e-5)) agrees = false;
        if (out.alphas[0] > lastAlpha) fades = false;
        lastAlpha = out.alphas[0];
    }
    CHECK(agrees && fades);
    CHECK(e.Count() == 1);   // 100 steps is 0.83 s of a 1 s life: still alive, and t was below 1 the whole time

    // At the end of its life a particle is just below the last key, never past it.
    while (e.Count() == 1) {
        e.Update(kStep);
        if (e.Count() == 1) {
            e.SampleAppearance(out);
            CHECK(out.sizes[0] <= 10.0f && out.sizes[0] >= 0.0f && out.alphas[0] >= 0.0f && out.alphas[0] <= 1.0f);
        }
    }
    e.SampleAppearance(out);
    CHECK(out.sizes.empty() && out.colors.empty() && out.alphas.empty());   // the buffers follow the number of particles

    // Size variation: size = curve * (1 + variation * (2 r - 1)) with the particle's OWN random number r, so it lies within +-variation of the curve.
    EmitterSettings v = Quiet(2000);
    v.sizeVariation = 0.5f;
    v.sizeOverLife = Curve::Constant(4.0f);
    Emitter ve(v);
    ve.Update(kStep);
    ve.SampleAppearance(out);
    bool exact = true, bounded = true;
    float lo = 1e9f, hi = -1e9f;
    for (std::size_t i = 0; i < ve.Count(); ++i) {
        const double expected = 4.0 * (1.0 + 0.5 * (2.0 * ve.Randoms()[i] - 1.0));
        if (!Near(out.sizes[i], expected, 1e-5)) exact = false;
        if (out.sizes[i] < 2.0f - 1e-5f || out.sizes[i] > 6.0f + 1e-5f) bounded = false;
        lo = std::min(lo, out.sizes[i]); hi = std::max(hi, out.sizes[i]);
    }
    CHECK(exact && bounded);
    CHECK(lo < 2.05f && hi > 5.95f);   // and the variation really spreads over the whole range

    // The curves only LOOK at the simulation: with or without them, sampled or not, the particles are the same, bit for bit.
    EmitterSettings busy;
    busy.seed = 77; busy.spawnRate = 300.0f; busy.maxParticles = 500; busy.lifetimeMin = 0.1f; busy.lifetimeMax = 1.0f;
    busy.velocityJitter = { 1.0f, 1.0f, 1.0f };
    EmitterSettings curved = busy;
    curved.sizeOverLife = MakeCurve({ {0.0f, 1.0f}, {1.0f, 0.0f} });
    curved.alphaOverLife = MakeCurve({ {0.0f, 0.0f}, {0.2f, 1.0f}, {1.0f, 0.0f} });
    curved.colorOverLife.keys = { {0.0f, {8.0f, 4.0f, 1.0f}}, {1.0f, {0.2f, 0.0f, 0.0f}} };
    curved.sizeVariation = 0.7f;
    Emitter a(busy), b(curved);
    for (int frame = 0; frame < 180; ++frame) { a.Update(1.0f / 60.0f); b.Update(1.0f / 60.0f); b.SampleAppearance(out); }
    CHECK(a.Count() > 50);
    CHECK(SameSimulation(a, b));
}

int main()
{
    TestCurveEval();
    TestClampCurves();
    TestSampleAppearance();
    if (g_failures == 0) std::printf("particle_curves_tests: all passed\n");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
