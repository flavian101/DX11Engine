// Tests for the emission shapes, the launch cone and the wind (roadmap P2, lesson 75) and for the entity's rotation turning the shape (P4).
// The births are random, so the shape tests are STATISTICAL: a seeded generator makes them repeatable (never flaky), and the bounds are wide enough
// for 20 000 births to pass with room to spare and narrow enough to fail when the births are spread wrongly.
#include "particles/ParticleSim.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace DXEngine::Particles;

static int g_failures = 0;
#define CHECK(condition) do { if (!(condition)) { std::printf("FAILED line %d: %s\n", __LINE__, #condition); ++g_failures; } } while (0)
static bool Near(double a, double b, double tolerance = 1e-4) { return std::abs(a - b) <= tolerance; }

static const int kN = 20000;
static const float kStep = static_cast<float>(kStepSeconds);
static const double kPi = 3.14159265358979323846;

// No births by rate, no pull, long lives: only what a test switches on. `births` particles at once at time 0.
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

static bool SameState(const Emitter& a, const Emitter& b)
{
    if (a.Count() != b.Count() || a.Spawned() != b.Spawned() || a.StepsRun() != b.StepsRun()) return false;
    for (std::size_t i = 0; i < a.Count(); ++i) {
        if (a.Positions()[i].x != b.Positions()[i].x || a.Positions()[i].y != b.Positions()[i].y || a.Positions()[i].z != b.Positions()[i].z) return false;
        if (a.Velocities()[i].x != b.Velocities()[i].x || a.Velocities()[i].y != b.Velocities()[i].y || a.Velocities()[i].z != b.Velocities()[i].z) return false;
        if (a.Ages()[i] != b.Ages()[i] || a.Lifetimes()[i] != b.Lifetimes()[i] || a.Randoms()[i] != b.Randoms()[i]) return false;
    }
    return true;
}

static void RunSeconds(Emitter& e, double seconds, float frame)
{
    const int frames = static_cast<int>(std::lround(seconds / frame));
    for (int i = 0; i < frames; ++i) e.Update(frame);
}

static double Dot(const Float3& a, const Float3& b) { return static_cast<double>(a.x) * b.x + static_cast<double>(a.y) * b.y + static_cast<double>(a.z) * b.z; }
static double Length(const Float3& a) { return std::sqrt(Dot(a, a)); }

// The births of a shape read after the first step. With no pull and a launch speed of 0 a particle has not moved from where it was born; with a
// launch speed the velocity is exactly the launch velocity (the step multiplies it by 1 and adds 0).
static Emitter Born(const EmitterSettings& s, const Float3& origin = Float3())
{
    Emitter e(s);
    e.SetOrigin(origin);
    e.Update(kStep);
    return e;
}

static void TestNothingToDrawDrawsNothing()
{
    // A Point shape that launches nothing draws no numbers: every effect made before P2 is bit for bit the same, whatever else the shape says.
    EmitterSettings plain;
    plain.seed = 5; plain.spawnRate = 400.0f; plain.lifetimeMin = 0.1f; plain.lifetimeMax = 0.9f;
    plain.startVelocity = { 1.0f, 2.0f, 3.0f }; plain.velocityJitter = { 0.5f, 0.5f, 0.5f }; plain.maxParticles = 800;
    EmitterSettings shaped = plain;
    shaped.shape.axis = { 1.0f, 1.0f, 0.0f };
    shaped.shape.spreadDegrees = 45.0f;
    shaped.shape.boxSize = { 9.0f, 9.0f, 9.0f };
    shaped.shape.radius = 3.0f;
    shaped.shape.length = 7.0f;
    shaped.shape.launchSpeedMin = 0.0f; shaped.shape.launchSpeedMax = 0.0f;
    Emitter a(plain), b(shaped);
    RunSeconds(a, 2.0, 1.0f / 64.0f);
    RunSeconds(b, 2.0, 1.0f / 64.0f);
    CHECK(a.Count() > 100);
    CHECK(SameState(a, b));
}

static void TestBox()
{
    EmitterSettings s = Quiet(kN);
    s.shape.type = ShapeType::Box;
    s.shape.boxSize = { 4.0f, 2.0f, 6.0f };
    const Float3 origin = { 10.0f, 20.0f, 30.0f };
    Emitter e = Born(s, origin);
    CHECK(e.Count() == static_cast<std::size_t>(kN));
    double sx = 0, sy = 0, sz = 0, maxX = -1e9, minX = 1e9, maxY = -1e9, maxZ = -1e9, minZ = 1e9;
    int innerX = 0;
    bool inside = true;
    for (const Float3& p : e.Positions()) {
        const double dx = p.x - origin.x, dy = p.y - origin.y, dz = p.z - origin.z;
        if (std::abs(dx) > 2.0 + 1e-4 || std::abs(dy) > 1.0 + 1e-4 || std::abs(dz) > 3.0 + 1e-4) inside = false;
        sx += dx; sy += dy; sz += dz;
        maxX = std::max(maxX, dx); minX = std::min(minX, dx); maxY = std::max(maxY, dy); maxZ = std::max(maxZ, dz); minZ = std::min(minZ, dz);
        if (std::abs(dx) < 1.0) ++innerX;
    }
    CHECK(inside);                                                   // every birth is inside the box
    CHECK(Near(sx / kN, 0.0, 0.05) && Near(sy / kN, 0.0, 0.05) && Near(sz / kN, 0.0, 0.05));   // centred on the origin
    CHECK(maxX > 1.95 && minX < -1.95 && maxY > 0.97 && maxZ > 2.9 && minZ < -2.9);            // and it fills the box out to its walls
    CHECK(Near(static_cast<double>(innerX) / kN, 0.5, 0.02));        // even: half of the births are in the middle half of the width

    // The box turns with the axis. Axis +X: the local Y (height 2) lies along world X, local X (width 4) along world -Y, local Z (depth 6) along world Z.
    EmitterSettings t = s;
    t.shape.axis = { 1.0f, 0.0f, 0.0f };
    Emitter tilted = Born(t);
    double ax = 0, ay = 0, az = 0;
    for (const Float3& p : tilted.Positions()) { ax = std::max(ax, static_cast<double>(std::abs(p.x))); ay = std::max(ay, static_cast<double>(std::abs(p.y))); az = std::max(az, static_cast<double>(std::abs(p.z))); }
    CHECK(ax <= 1.0 + 1e-4 && ax > 0.97);
    CHECK(ay <= 2.0 + 1e-4 && ay > 1.95);
    CHECK(az <= 3.0 + 1e-4 && az > 2.9);
}

static void TestConeBaseAndLine()
{
    // Cone: births on the disc of radius 3 across the axis (here +Y): at the origin's height, and even over the AREA.
    EmitterSettings s = Quiet(kN);
    s.shape.type = ShapeType::Cone;
    s.shape.radius = 3.0f;
    const Float3 origin = { 1.0f, 2.0f, 3.0f };
    Emitter e = Born(s, origin);
    double maxR = 0, sx = 0, sz = 0;
    int inner = 0;
    bool flat = true;
    for (const Float3& p : e.Positions()) {
        const double dx = p.x - origin.x, dz = p.z - origin.z;
        const double r = std::sqrt(dx * dx + dz * dz);
        if (p.y != origin.y) flat = false;
        maxR = std::max(maxR, r); sx += dx; sz += dz;
        if (r < 1.5) ++inner;
    }
    CHECK(flat);
    CHECK(maxR <= 3.0 + 1e-4 && maxR > 2.95);
    CHECK(Near(static_cast<double>(inner) / kN, 0.25, 0.015));     // a disc of half the radius has a quarter of the area: not more, as it would if crowded at the centre
    CHECK(Near(sx / kN, 0.0, 0.05) && Near(sz / kN, 0.0, 0.05));

    // Line: along local X (world X for the default axis), 10 m long, centred.
    EmitterSettings l = Quiet(kN);
    l.shape.type = ShapeType::Line;
    l.shape.length = 10.0f;
    Emitter line = Born(l, origin);
    int middle = 0;
    double maxD = 0;
    bool straight = true;
    for (const Float3& p : line.Positions()) {
        if (p.y != origin.y || p.z != origin.z) straight = false;
        const double d = p.x - origin.x;
        maxD = std::max(maxD, std::abs(d));
        if (std::abs(d) < 2.5) ++middle;
    }
    CHECK(straight);
    CHECK(maxD <= 5.0 + 1e-4 && maxD > 4.9);
    CHECK(Near(static_cast<double>(middle) / kN, 0.5, 0.02));
}

static void TestLaunchDirection()
{
    const double speed = 5.0;
    EmitterSettings s = Quiet(kN);
    s.shape.launchSpeedMin = s.shape.launchSpeedMax = static_cast<float>(speed);

    // Spread 0: straight along the axis, all of them.
    s.shape.spreadDegrees = 0.0f;
    Emitter straight = Born(s);
    bool all = true;
    for (const Float3& v : straight.Velocities()) if (!(Near(v.x, 0.0, 1e-5) && Near(v.y, speed, 1e-5) && Near(v.z, 0.0, 1e-5))) all = false;
    CHECK(all);

    // Spread 30: all inside the cone, the speed is the speed, and the directions are even over the cap: cos(angle) is evenly spread from cos 30 to 1,
    // so its mean is (1 + cos 30) / 2 = 0.9330. (A spread even in the angle itself would crowd the births toward the axis and give sin 30 / (pi / 6) = 0.9549:
    // the test tells the two apart.)
    s.shape.spreadDegrees = 30.0f;
    Emitter cone = Born(s);
    const double cos30 = std::cos(30.0 * kPi / 180.0);
    double sumCos = 0, sx = 0, sz = 0;
    bool inCone = true, fast = true;
    for (const Float3& v : cone.Velocities()) {
        const double len = Length(v);
        if (!Near(len, speed, 1e-4)) fast = false;
        const double c = v.y / len;
        if (c < cos30 - 1e-5) inCone = false;
        sumCos += c; sx += v.x; sz += v.z;
    }
    CHECK(fast && inCone);
    CHECK(Near(sumCos / kN, (1.0 + cos30) / 2.0, 0.002));
    CHECK(Near(sx / kN, 0.0, 0.05) && Near(sz / kN, 0.0, 0.05));   // evenly around the axis, no side preferred

    // Spread 180: every direction. The mean velocity is about zero and some birth goes nearly straight against the axis.
    s.shape.spreadDegrees = 180.0f;
    Emitter all180 = Born(s);
    double mx = 0, my = 0, mz = 0, minCos = 1.0;
    for (const Float3& v : all180.Velocities()) { mx += v.x; my += v.y; mz += v.z; minCos = std::min(minCos, static_cast<double>(v.y) / Length(v)); }
    CHECK(Near(mx / kN, 0.0, 0.15) && Near(my / kN, 0.0, 0.15) && Near(mz / kN, 0.0, 0.15));
    CHECK(minCos < -0.99);

    // A tilted axis: spread 10 around +Z.
    EmitterSettings z = Quiet(kN);
    z.shape.axis = { 0.0f, 0.0f, 1.0f };
    z.shape.spreadDegrees = 10.0f;
    z.shape.launchSpeedMin = z.shape.launchSpeedMax = 3.0f;
    Emitter tilted = Born(z);
    const double cos10 = std::cos(10.0 * kPi / 180.0);
    bool near = true;
    double reach = 1.0;
    for (const Float3& v : tilted.Velocities()) { const double c = v.z / Length(v); if (c < cos10 - 1e-5) near = false; reach = std::min(reach, c); }
    CHECK(near);
    CHECK(reach < cos10 + 0.001);   // and the cone is filled out to its edge

    // A speed range: every speed inside it, evenly (the mean is the middle).
    EmitterSettings r = Quiet(kN);
    r.shape.launchSpeedMin = 2.0f; r.shape.launchSpeedMax = 6.0f;
    Emitter ranged = Born(r);
    double sum = 0;
    bool inRange = true;
    for (const Float3& v : ranged.Velocities()) { const double len = Length(v); if (len < 2.0 - 1e-4 || len > 6.0 + 1e-4) inRange = false; sum += len; }
    CHECK(inRange);
    CHECK(Near(sum / kN, 4.0, 0.05));

    // The launch ADDS to the start velocity (and the jitter): 10 m/s up plus 4 m/s along an axis of +X is (4, 10, 0).
    EmitterSettings a = Quiet(10);
    a.startVelocity = { 0.0f, 10.0f, 0.0f };
    a.shape.axis = { 1.0f, 0.0f, 0.0f };
    a.shape.launchSpeedMin = a.shape.launchSpeedMax = 4.0f;
    Emitter sum2 = Born(a);
    CHECK(Near(sum2.Velocities()[0].x, 4.0, 1e-5) && Near(sum2.Velocities()[0].y, 10.0, 1e-5) && Near(sum2.Velocities()[0].z, 0.0, 1e-5));
}

static void TestShapeDrawOrder()
{
    // THE ORDER OF THE DRAWS IS PART OF A RECORDED EFFECT (like P1's: lifetime, jitter x y z, random). A shape adds, after those five: the position (a Box:
    // x, y, z), then the direction (how far from the axis, then the angle round it), then the speed ONLY if min < max. Here the speed is fixed (3, 3), so
    // no speed number is drawn, and the SECOND particle shows it: one number too many shifts everything after it. The expected values are replayed
    // from the generator in the documented order, for two particles.
    EmitterSettings s = Quiet(2);
    s.seed = 4242;
    s.shape.type = ShapeType::Box;
    s.shape.boxSize = { 2.0f, 4.0f, 6.0f };
    s.shape.spreadDegrees = 20.0f;
    s.shape.launchSpeedMin = s.shape.launchSpeedMax = 3.0f;
    Emitter e = Born(s);
    CHECK(e.Count() == 2);
    Rng rng(4242);
    const float cosMax = std::cos(20.0f * (3.14159265358979f / 180.0f));
    bool ok = true;
    for (int p = 0; p < 2; ++p) {
        rng.Range(100.0f, 100.0f);                       // lifetime
        rng.Next01(); rng.Next01(); rng.Next01();        // jitter x, y, z (drawn although the jitter is 0)
        const float random = rng.Next01();
        const float bx = (rng.Next01() - 0.5f) * 2.0f, by = (rng.Next01() - 0.5f) * 4.0f, bz = (rng.Next01() - 0.5f) * 6.0f;
        const float cosA = 1.0f + rng.Next01() * (cosMax - 1.0f);
        const float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
        const float phi = 6.28318530717959f * rng.Next01();
        const float vx = std::cos(phi) * sinA * 3.0f, vy = cosA * 3.0f, vz = std::sin(phi) * sinA * 3.0f;
        const Float3& v = e.Velocities()[p];
        const Float3& q = e.Positions()[p];
        if (e.Randoms()[p] != random) ok = false;
        if (!Near(v.x, vx, 1e-5) || !Near(v.y, vy, 1e-5) || !Near(v.z, vz, 1e-5)) ok = false;
        if (!Near(q.x, bx + vx * kStep, 1e-5) || !Near(q.y, by + vy * kStep, 1e-5) || !Near(q.z, bz + vz * kStep, 1e-5)) ok = false;
    }
    CHECK(ok);
}

static void TestClampShape()
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    EmitterSettings s;
    s.shape.type = static_cast<ShapeType>(99);
    s.shape.axis = { 0.0f, 5.0f, 0.0f };
    s.shape.boxSize = { nan, -3.0f, 1e9f };
    s.shape.radius = -1.0f; s.shape.length = inf;
    s.shape.spreadDegrees = 500.0f;
    s.shape.launchSpeedMin = 9.0f; s.shape.launchSpeedMax = 3.0f;
    s.windInfluence = -4.0f;
    s.Clamp();
    CHECK(s.shape.type == ShapeType::Point);
    CHECK(Near(Length(s.shape.axis), 1.0, 1e-6) && s.shape.axis.y == 1.0f);          // made length 1
    CHECK(s.shape.boxSize.x == EmitterSettings().shape.boxSize.x && s.shape.boxSize.y == 0.0f && s.shape.boxSize.z == EmitterSettings::kShapeSizeMax);
    CHECK(s.shape.radius == 0.0f && s.shape.length == EmitterSettings().shape.length);
    CHECK(s.shape.spreadDegrees == EmitterSettings::kSpreadMax);
    CHECK(s.shape.launchSpeedMax >= s.shape.launchSpeedMin);
    CHECK(s.windInfluence == 0.0f);

    // An axis that is no direction (zero, or not a number) becomes +Y; a long one is shortened.
    EmitterSettings zero;
    zero.shape.axis = { 0.0f, 0.0f, 0.0f };
    zero.Clamp();
    CHECK(zero.shape.axis.x == 0.0f && zero.shape.axis.y == 1.0f && zero.shape.axis.z == 0.0f);
    EmitterSettings broken;
    broken.shape.axis = { nan, 1.0f, 1.0f };
    broken.Clamp();
    CHECK(broken.shape.axis.y == 1.0f && broken.shape.axis.x == 0.0f);
    EmitterSettings infinite;
    infinite.shape.axis = { inf, 0.0f, 0.0f };      // infinity is not caught by "the length is too small": it needs its own check
    infinite.Clamp();
    CHECK(infinite.shape.axis.x == 0.0f && infinite.shape.axis.y == 1.0f && infinite.shape.axis.z == 0.0f);
    EmitterSettings longAxis = Quiet(5);
    longAxis.shape.axis = { 0.0f, 0.0f, 40.0f };
    longAxis.shape.launchSpeedMin = longAxis.shape.launchSpeedMax = 2.0f;
    Emitter e = Born(longAxis);
    CHECK(Near(e.Velocities()[0].z, 2.0, 1e-5));   // an axis of length 40 launches at 2 m/s, not 80
}

static void TestWind()
{
    // Wind only: the velocity closes the gap to the wind by the share 1 - exp(-k dt) each step, so after t seconds it is w (1 - exp(-k t)):
    // 10 m/s of wind with k = 2 gives 8.6466 m/s after one second.
    EmitterSettings s = Quiet(1);
    s.windInfluence = 2.0f;
    Emitter e(s);
    e.SetWind({ 10.0f, 0.0f, 0.0f });
    RunSeconds(e, 1.0, 1.0f / 60.0f);
    CHECK(e.Count() == 1);
    CHECK(Near(e.Velocities()[0].x, 10.0 * (1.0 - std::exp(-2.0)), 1e-3));
    CHECK(Near(e.Velocities()[0].y, 0.0, 1e-6) && Near(e.Velocities()[0].z, 0.0, 1e-6));
    RunSeconds(e, 5.0, 1.0f / 60.0f);
    CHECK(Near(e.Velocities()[0].x, 10.0, 0.01));   // and in the end it moves with the wind

    // A particle that already moves with the wind does not change.
    EmitterSettings same = Quiet(1);
    same.startVelocity = { 6.0f, 0.0f, -2.0f };
    same.windInfluence = 5.0f;
    Emitter m(same);
    m.SetWind({ 6.0f, 0.0f, -2.0f });
    RunSeconds(m, 2.0, 1.0f / 60.0f);
    CHECK(Near(m.Velocities()[0].x, 6.0, 1e-4) && Near(m.Velocities()[0].z, -2.0, 1e-4));

    // No influence: the wind is ignored, bit for bit.
    EmitterSettings off = Quiet(50);
    off.startVelocity = { 1.0f, 2.0f, 3.0f };
    off.velocityJitter = { 1.0f, 1.0f, 1.0f };
    off.gravity = { 0.0f, -9.81f, 0.0f };
    off.windInfluence = 0.0f;
    Emitter calm(off), windy(off);
    windy.SetWind({ 30.0f, -5.0f, 12.0f });
    RunSeconds(calm, 2.0, 1.0f / 64.0f);
    RunSeconds(windy, 2.0, 1.0f / 64.0f);
    CHECK(SameState(calm, windy));

    // A wind that is not a number is no wind; a huge one is limited.
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    Emitter w(Quiet(1));
    w.SetWind({ nan, inf, -inf });
    CHECK(w.Wind().x == 0.0f && w.Wind().y == 0.0f && w.Wind().z == 0.0f);
    w.SetWind({ 1e9f, -1e9f, 3.0f });
    CHECK(w.Wind().x == EmitterSettings::kWindMax && w.Wind().y == -EmitterSettings::kWindMax && w.Wind().z == 3.0f);

    // The scene's wind (a direction in degrees, 0 = +X, 90 = +Z, and a speed) as a velocity.
    const Float3 east = WindVelocity(0.0f, 8.0f), south = WindVelocity(90.0f, 8.0f), west = WindVelocity(180.0f, 8.0f), diag = WindVelocity(45.0f, 10.0f);
    CHECK(Near(east.x, 8.0, 1e-5) && Near(east.z, 0.0, 1e-5) && east.y == 0.0f);
    CHECK(Near(south.x, 0.0, 1e-5) && Near(south.z, 8.0, 1e-5));
    CHECK(Near(west.x, -8.0, 1e-5) && Near(west.z, 0.0, 1e-4));
    CHECK(Near(diag.x, 7.0710678, 1e-5) && Near(diag.z, 7.0710678, 1e-5));
}

static void TestDeterminismWithShapes()
{
    // A busy effect with a shape, a launch and a wind: the same time cut into frames of 1/64, 1/32 and 1/16 s gives the same particles, bit for bit.
    EmitterSettings s;
    s.seed = 31; s.spawnRate = 250.0f; s.maxParticles = 700;
    s.lifetimeMin = 0.2f; s.lifetimeMax = 1.4f;
    s.startVelocity = { 0.0f, 2.0f, 0.0f }; s.velocityJitter = { 0.3f, 0.3f, 0.3f };
    s.drag = 0.4f; s.windInfluence = 1.5f;
    s.shape.type = ShapeType::Cone; s.shape.radius = 1.2f; s.shape.axis = { 0.3f, 1.0f, 0.2f };
    s.shape.spreadDegrees = 25.0f; s.shape.launchSpeedMin = 1.0f; s.shape.launchSpeedMax = 3.0f;
    Emitter a(s), b(s), c(s);
    for (Emitter* e : { &a, &b, &c }) e->SetWind({ 4.0f, 0.0f, -1.0f });
    RunSeconds(a, 3.0, 1.0f / 64.0f);
    RunSeconds(b, 3.0, 1.0f / 32.0f);
    RunSeconds(c, 3.0, 1.0f / 16.0f);
    CHECK(a.Count() > 100);
    CHECK(SameState(a, b) && SameState(a, c));
}

// ---- the entity's rotation (P4): it turns the SHAPE; start velocity, gravity and wind stay in the world
static bool Vec3Near(const Float3& v, double x, double y, double z, double tol = 1e-4) { return Near(v.x, x, tol) && Near(v.y, y, tol) && Near(v.z, z, tol); }

static void TestOrientationTurnsTheLaunchAxis()
{
    EmitterSettings s = Quiet(100);
    s.shape.type = ShapeType::Point;
    s.shape.launchSpeedMin = s.shape.launchSpeedMax = 2.0f;                  // launched along the axis, no spread
    Emitter e(s);
    CHECK(Vec3Near(e.WorldShapeAxis(), 0, 1, 0));                            // no rotation: the settings' axis
    e.SetOrientation({ 0, 0, -1 }, { 1, 0, 0 });                             // the entity's up points along world +X
    CHECK(Vec3Near(e.WorldShapeAxis(), 1, 0, 0));
    e.Update(kStep);
    CHECK(e.Count() == 100);
    for (std::size_t i = 0; i < e.Count(); ++i) CHECK(Vec3Near(e.Velocities()[i], 2, 0, 0));

    // a cone's spread stays a cone around the TURNED axis: every launch direction is within the spread of +X
    EmitterSettings c = Quiet(2000);
    c.shape.type = ShapeType::Cone; c.shape.radius = 0.0f; c.shape.spreadDegrees = 30.0f;
    c.shape.launchSpeedMin = c.shape.launchSpeedMax = 1.0f;
    Emitter f(c);
    f.SetOrientation({ 0, 0, -1 }, { 1, 0, 0 });
    f.Update(kStep);
    double worst = 1.0;
    for (const Float3& v : f.Velocities()) worst = std::min(worst, static_cast<double>(v.x));      // cos of the angle from +X (speed 1)
    CHECK(f.Count() == 2000 && worst >= std::cos(30.0 * kPi / 180.0) - 1e-4 && worst < std::cos(25.0 * kPi / 180.0));   // inside the cone, and it reaches its edge
}

static void TestOrientationTurnsTheShapeItself()
{
    // a line along the shape's local X, 4 m long: turned so local X is world Z, the births spread along Z
    EmitterSettings line = Quiet(4000);
    line.shape.type = ShapeType::Line; line.shape.length = 4.0f;
    Emitter a(line);
    a.SetOrientation({ 0, 0, 1 }, { 0, 1, 0 });
    a.Update(kStep);
    float minZ = 1e9f, maxZ = -1e9f, maxXY = 0.0f;
    for (const Float3& p : a.Positions()) { minZ = std::min(minZ, p.z); maxZ = std::max(maxZ, p.z); maxXY = std::max(maxXY, std::max(std::abs(p.x), std::abs(p.y))); }
    CHECK(minZ < -1.9f && maxZ > 1.9f && minZ >= -2.0f - 1e-4f && maxZ <= 2.0f + 1e-4f && maxXY < 1e-4f);

    // the disc of a cone lies across its axis: the axis turned to world Z puts the births in the XY plane
    EmitterSettings disc = Quiet(4000);
    disc.shape.type = ShapeType::Cone; disc.shape.radius = 3.0f;
    Emitter b(disc);
    b.SetOrientation({ 1, 0, 0 }, { 0, 0, 1 });
    b.Update(kStep);
    float maxZ2 = 0.0f, maxR = 0.0f;
    for (const Float3& p : b.Positions()) { maxZ2 = std::max(maxZ2, std::abs(p.z)); maxR = std::max(maxR, std::sqrt(p.x * p.x + p.y * p.y)); }
    CHECK(maxZ2 < 1e-4f && maxR > 2.8f && maxR <= 3.0f + 1e-4f);

    // the settings' own axis is turned too: a local axis of +Z, with the entity's up along world +X, is world -Y (local Z = X cross Y of the frame)
    EmitterSettings own = Quiet(10);
    own.shape.axis = { 0, 0, 1 };
    Emitter c(own);
    c.SetOrientation({ 0, 0, -1 }, { 1, 0, 0 });
    CHECK(Vec3Near(c.WorldShapeAxis(), 0, -1, 0));
}

static void TestOrientationLeavesTheWorldSpaceNumbersAlone()
{
    EmitterSettings s = Quiet(50);
    s.shape.type = ShapeType::Point;                                         // launches nothing: only the start velocity and gravity act
    s.startVelocity = { 0.0f, 3.0f, 0.0f };
    s.gravity = { 0.0f, -1.0f, 0.0f };
    Emitter e(s);
    e.SetOrientation({ 0, 0, -1 }, { 1, 0, 0 });
    e.Update(kStep);
    for (const Float3& v : e.Velocities()) CHECK(Near(v.x, 0.0, 1e-5) && Near(v.y, 3.0 - kStep, 1e-4) && Near(v.z, 0.0, 1e-5));
}

static void TestOrientationOnlyAffectsNewBirths()
{
    EmitterSettings s = Quiet(10);
    s.bursts = { { 0.0f, 10 }, { 0.5f, 10 } };
    s.maxParticles = 20;
    s.shape.type = ShapeType::Point;
    s.shape.launchSpeedMin = s.shape.launchSpeedMax = 2.0f;
    Emitter e(s);
    RunSeconds(e, 0.25, 0.05f);                                              // the first burst
    e.SetOrientation({ 0, 0, -1 }, { 1, 0, 0 });
    RunSeconds(e, 0.5, 0.05f);                                               // the second burst
    CHECK(e.Count() == 20);
    for (std::size_t i = 0; i < 10; ++i) CHECK(Vec3Near(e.Velocities()[i], 0, 2, 0));          // born before: still going up
    for (std::size_t i = 10; i < 20; ++i) CHECK(Vec3Near(e.Velocities()[i], 2, 0, 0));         // born after: along the turned axis
}

static void TestOrientationInputIsForgiving()
{
    EmitterSettings s = Quiet(10);
    Emitter e(s);
    e.SetOrientation({ 3, 3, 0 }, { 0, 2, 0 });                              // not unit length, right not perpendicular to up: 'up' is kept
    CHECK(Vec3Near(e.WorldShapeAxis(), 0, 1, 0));

    EmitterSettings line = Quiet(500);
    line.shape.type = ShapeType::Line; line.shape.length = 2.0f;
    Emitter l(line);
    l.SetOrientation({ 3, 3, 0 }, { 0, 2, 0 });                              // right minus its part along up = (3, 0, 0): the line lies along world X
    l.Update(kStep);
    float maxYZ = 0.0f, maxX = 0.0f;
    for (const Float3& p : l.Positions()) { maxX = std::max(maxX, std::abs(p.x)); maxYZ = std::max(maxYZ, std::max(std::abs(p.y), std::abs(p.z))); }
    CHECK(maxX > 0.9f && maxYZ < 1e-4f);

    e.SetOrientation({ 0, 1, 0 }, { 0, 1, 0 });                              // right parallel to up: some direction across it is chosen, nothing breaks
    CHECK(Vec3Near(e.WorldShapeAxis(), 0, 1, 0));
    e.SetOrientation({ 0, 0, -1 }, { 1, 0, 0 });
    CHECK(Vec3Near(e.WorldShapeAxis(), 1, 0, 0));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    e.SetOrientation({ nan, 0, 0 }, { 1, 0, 0 });                            // broken: no rotation
    CHECK(Vec3Near(e.WorldShapeAxis(), 0, 1, 0));
    e.SetOrientation({ 0, 0, -1 }, { 1, 0, 0 });
    e.SetOrientation({ 1, 0, 0 }, { 0, 0, 0 });                              // zero up: no rotation
    CHECK(Vec3Near(e.WorldShapeAxis(), 0, 1, 0));
}

static void TestIdentityOrientationChangesNothing()
{
    EmitterSettings s = Quiet(300);
    s.shape.type = ShapeType::Cone; s.shape.radius = 1.0f; s.shape.spreadDegrees = 40.0f;
    s.shape.launchSpeedMin = 1.0f; s.shape.launchSpeedMax = 3.0f;
    s.shape.axis = { 0.3f, 0.8f, -0.5f };
    s.spawnRate = 30.0f;
    Emitter plain(s), turned(s);
    turned.SetOrientation({ 1, 0, 0 }, { 0, 1, 0 });
    RunSeconds(plain, 1.0, 0.05f);
    RunSeconds(turned, 1.0, 0.05f);
    CHECK(SameState(plain, turned));                                         // bit for bit: the identity is exact
}

int main()
{
    TestNothingToDrawDrawsNothing();
    TestBox();
    TestConeBaseAndLine();
    TestLaunchDirection();
    TestShapeDrawOrder();
    TestClampShape();
    TestWind();
    TestDeterminismWithShapes();
    TestOrientationTurnsTheLaunchAxis();
    TestOrientationTurnsTheShapeItself();
    TestOrientationLeavesTheWorldSpaceNumbersAlone();
    TestOrientationOnlyAffectsNewBirths();
    TestOrientationInputIsForgiving();
    TestIdentityOrientationChangesNothing();
    if (g_failures == 0) std::printf("particle_shape_tests: all passed\n");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
