// Tests for the particle simulation core (roadmap P1, lesson 74): the random numbers, the fixed step, births, deaths, motion and the limits.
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

// An emitter that only does what a test asks for: no births, no pull, nothing random.
static EmitterSettings Quiet()
{
    EmitterSettings s;
    s.spawnRate = 0.0f;
    s.lifetimeMin = s.lifetimeMax = 100.0f;
    s.startVelocity = { 0.0f, 0.0f, 0.0f };
    s.velocityJitter = { 0.0f, 0.0f, 0.0f };
    s.gravity = { 0.0f, 0.0f, 0.0f };
    s.drag = 0.0f;
    return s;
}

static void RunSeconds(Emitter& e, double seconds, float frame)
{
    const int frames = static_cast<int>(std::lround(seconds / frame));
    for (int i = 0; i < frames; ++i) e.Update(frame);
}

// Every array holds the same number of particles, and every particle is alive: 0 <= age < lifetime.
static bool Consistent(const Emitter& e)
{
    const std::size_t n = e.Count();
    if (e.Positions().size() != n || e.Velocities().size() != n || e.Ages().size() != n || e.Lifetimes().size() != n || e.Randoms().size() != n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        if (!(e.Ages()[i] >= 0.0f) || !(e.Ages()[i] < e.Lifetimes()[i])) return false;
        if (!(e.Randoms()[i] >= 0.0f) || !(e.Randoms()[i] < 1.0f)) return false;
    }
    return true;
}

static bool SameState(const Emitter& a, const Emitter& b)
{
    if (a.Count() != b.Count() || a.Spawned() != b.Spawned() || a.Dropped() != b.Dropped() || a.StepsRun() != b.StepsRun()) return false;
    for (std::size_t i = 0; i < a.Count(); ++i) {
        if (a.Positions()[i].x != b.Positions()[i].x || a.Positions()[i].y != b.Positions()[i].y || a.Positions()[i].z != b.Positions()[i].z) return false;
        if (a.Velocities()[i].x != b.Velocities()[i].x || a.Velocities()[i].y != b.Velocities()[i].y || a.Velocities()[i].z != b.Velocities()[i].z) return false;
        if (a.Ages()[i] != b.Ages()[i] || a.Lifetimes()[i] != b.Lifetimes()[i] || a.Randoms()[i] != b.Randoms()[i]) return false;
    }
    return true;
}

static void TestRng()
{
    // The published reference output of pcg32_srandom_r(&rng, 42, 54) (pcg-random.org, pcg32-demo): our seeding and our generator must agree with it.
    Rng reference(42);
    const std::uint32_t expected[6] = { 0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu };
    for (std::uint32_t e : expected) CHECK(reference.NextU32() == e);

    // Same seed, same numbers; another seed, other numbers.
    Rng a(7), b(7), c(8);
    bool differs = false;
    for (int i = 0; i < 100; ++i) {
        const std::uint32_t x = a.NextU32();
        CHECK(x == b.NextU32());
        if (x != c.NextU32()) differs = true;
    }
    CHECK(differs);

    // Next01 is in [0, 1) and evenly spread: mean 0.5, and each tenth of the range holds about a tenth of the numbers.
    Rng r(123);
    double sum = 0.0;
    int bins[10] = {};
    const int n = 200000;
    bool inRange = true;
    for (int i = 0; i < n; ++i) {
        const float v = r.Next01();
        if (!(v >= 0.0f && v < 1.0f)) inRange = false;
        sum += v;
        ++bins[std::min(9, static_cast<int>(v * 10.0f))];
    }
    CHECK(inRange);
    CHECK(Near(sum / n, 0.5, 0.005));
    for (int bin : bins) CHECK(std::abs(bin - n / 10) < n / 100);
    Rng range(5);
    for (int i = 0; i < 1000; ++i) { const float v = range.Range(-3.0f, 7.0f); CHECK(v >= -3.0f && v < 7.0f); }
}

static void TestClamp()
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    EmitterSettings s;
    s.maxParticles = -5; s.spawnRate = nan; s.duration = -1.0f;
    s.lifetimeMin = 50.0f; s.lifetimeMax = 5.0f;
    s.startVelocity = { inf, -inf, nan };
    s.velocityJitter = { -2.0f, 1e9f, nan };
    s.gravity = { 1e9f, nan, -1e9f };
    s.drag = -3.0f;
    s.Clamp();
    CHECK(s.maxParticles == EmitterSettings::kMaxParticlesMin);
    CHECK(s.spawnRate == EmitterSettings().spawnRate);          // not a number: the default
    CHECK(s.duration == 0.0f);
    CHECK(s.lifetimeMax >= s.lifetimeMin);
    CHECK(s.startVelocity.x == EmitterSettings().startVelocity.x && s.startVelocity.y == EmitterSettings().startVelocity.y && s.startVelocity.z == EmitterSettings().startVelocity.z);   // infinity is not a number either: the defaults
    EmitterSettings fast;
    fast.startVelocity = { 1e9f, -1e9f, 5.0f };
    fast.Clamp();
    CHECK(fast.startVelocity.x == EmitterSettings::kSpeedMax && fast.startVelocity.y == -EmitterSettings::kSpeedMax && fast.startVelocity.z == 5.0f);   // too big: the limit
    CHECK(s.velocityJitter.x == 0.0f && s.velocityJitter.y == EmitterSettings::kSpeedMax && s.velocityJitter.z == 0.0f);
    CHECK(s.gravity.x == EmitterSettings::kGravityMax && s.gravity.y == EmitterSettings().gravity.y && s.gravity.z == -EmitterSettings::kGravityMax);
    CHECK(s.drag == 0.0f);

    EmitterSettings big;
    big.maxParticles = 100000000; big.spawnRate = 1e9f; big.lifetimeMin = 0.0f; big.lifetimeMax = 1e9f;
    big.Clamp();
    CHECK(big.maxParticles == EmitterSettings::kMaxParticlesMax && big.spawnRate == EmitterSettings::kSpawnRateMax);
    CHECK(big.lifetimeMin == EmitterSettings::kLifetimeMin && big.lifetimeMax == EmitterSettings::kLifetimeMax);

    // Bursts: the ones that can never fire go, the rest are sorted by time, and there are never more than kBurstsMax.
    EmitterSettings b;
    b.bursts = { {2.0f, 5}, {0.5f, 3}, {1.0f, 0}, {-1.0f, 4}, {nan, 4}, {1.0f, -2}, {0.1f, 1} };
    b.Clamp();
    CHECK(b.bursts.size() == 3);
    CHECK(b.bursts[0].time == 0.1f && b.bursts[1].time == 0.5f && b.bursts[2].time == 2.0f);
    EmitterSettings many;
    for (int i = 0; i < 100; ++i) many.bursts.push_back({ static_cast<float>(100 - i), 1 });
    many.Clamp();
    CHECK(static_cast<int>(many.bursts.size()) == EmitterSettings::kBurstsMax);
    CHECK(many.bursts.front().time == 1.0f);   // sorted first, then cut: the EARLIEST ones stay
}

static void TestRate()
{
    // 100 per second for one second is 100 particles, exactly (the fraction carries from step to step).
    EmitterSettings s = Quiet();
    s.spawnRate = 100.0f;
    Emitter e(s);
    RunSeconds(e, 1.0, 1.0f / 60.0f);
    CHECK(e.Spawned() == 100 && e.Count() == 100);
    CHECK(Consistent(e));

    // 7.5 per second for 2 s is 15; 0.5 per second is a particle every 2 s (none after 1 s, one after 2 s).
    s.spawnRate = 7.5f;
    Emitter slow(s);
    RunSeconds(slow, 2.0, 1.0f / 60.0f);
    CHECK(slow.Spawned() == 15);
    s.spawnRate = 0.5f;
    Emitter rare(s);
    RunSeconds(rare, 1.0, 1.0f / 60.0f);
    CHECK(rare.Spawned() == 0);
    RunSeconds(rare, 1.0, 1.0f / 60.0f);
    CHECK(rare.Spawned() == 1);

    // Rate zero: nothing, ever.
    s.spawnRate = 0.0f;
    Emitter none(s);
    RunSeconds(none, 3.0, 1.0f / 60.0f);
    CHECK(none.Spawned() == 0 && none.Count() == 0);
}

static void TestCapacity()
{
    // A full emitter drops births and says so. When one dies, the next birth gets in.
    EmitterSettings s = Quiet();
    s.maxParticles = 10;
    s.spawnRate = 1000.0f;
    s.lifetimeMin = s.lifetimeMax = 0.5f;
    Emitter e(s);
    RunSeconds(e, 0.25, 1.0f / 60.0f);
    CHECK(e.Count() == 10);
    CHECK(e.Dropped() > 0);
    CHECK(e.Spawned() == 10);
    CHECK(e.Spawned() + e.Dropped() == static_cast<std::uint64_t>(std::llround(1000.0 * 0.25)));   // every birth the rate asked for is either in or counted
    RunSeconds(e, 1.0, 1.0f / 60.0f);
    CHECK(e.Count() <= 10);
    CHECK(e.Spawned() > 10);   // after the first ones died, new ones got in
    CHECK(Consistent(e));

    // Shrinking the capacity of a running emitter removes the particles that do not fit.
    EmitterSettings roomy = Quiet();
    roomy.spawnRate = 100.0f;
    Emitter r(roomy);
    RunSeconds(r, 1.0, 1.0f / 60.0f);
    CHECK(r.Count() == 100);
    EmitterSettings small = roomy;
    small.maxParticles = 30;
    r.SetSettings(small);
    CHECK(r.Count() == 30);
    CHECK(Consistent(r));
    RunSeconds(r, 0.5, 1.0f / 60.0f);
    CHECK(r.Count() == 30);   // still full: births are dropped
}

static void TestLifetime()
{
    // 5 particles at once with a life of 0.5 s: all there at 0.4 s, all gone at 0.51 s.
    EmitterSettings s = Quiet();
    s.lifetimeMin = s.lifetimeMax = 0.5f;
    s.bursts = { {0.0f, 5} };
    Emitter e(s);
    RunSeconds(e, 0.4, 1.0f / 60.0f);
    CHECK(e.Count() == 5);
    RunSeconds(e, 0.11, 1.0f / 60.0f);
    CHECK(e.Count() == 0);

    // Over a long, busy run with random lifetimes, no particle is ever older than its lifetime, and all arrays stay the same size.
    EmitterSettings busy = Quiet();
    busy.spawnRate = 800.0f;
    busy.lifetimeMin = 0.05f; busy.lifetimeMax = 1.5f;
    busy.maxParticles = 2000;
    Emitter b(busy);
    bool ok = true;
    for (int frame = 0; frame < 600; ++frame) {
        b.Update(1.0f / 60.0f);
        if (!Consistent(b)) ok = false;
    }
    CHECK(ok);
    CHECK(b.Count() > 100 && b.Count() < 2000);
    // In the steady state the number alive is the rate times the mean lifetime (800 * 0.775 = 620), within a tenth.
    CHECK(std::abs(static_cast<double>(b.Count()) - 620.0) < 62.0);
}

static void TestMotion()
{
    // Free fall: one particle thrown sideways at 3 m/s with gravity -10. The steps are semi-implicit Euler, which has an exact sum:
    //   y(n) = g h^2 n (n + 1) / 2   (n steps of h), which is g t^2 / 2 + g t h / 2. After 1 s that is -5.0417, not -5: this test pins the scheme.
    EmitterSettings s = Quiet();
    s.startVelocity = { 3.0f, 0.0f, 0.0f };
    s.gravity = { 0.0f, -10.0f, 0.0f };
    s.bursts = { {0.0f, 1} };
    Emitter e(s);
    RunSeconds(e, 1.0, 1.0f / 60.0f);
    CHECK(e.Count() == 1);
    const double h = kStepSeconds, n = kStepsPerSecond;
    CHECK(Near(e.Positions()[0].x, 3.0 * n * h, 1e-3));
    CHECK(Near(e.Positions()[0].y, -10.0 * h * h * n * (n + 1.0) / 2.0, 1e-3));
    CHECK(Near(e.Velocities()[0].y, -10.0, 1e-3));
    CHECK(Near(e.Positions()[0].z, 0.0));

    // Drag: with a pull and a drag the speed settles. Each step multiplies by exp(-k h) after adding g h, whose fixed point is g h d / (1 - d),
    // and for a small step that is about g / k (here 10 / 2 = 5 m/s).
    EmitterSettings d = Quiet();
    d.gravity = { 0.0f, -10.0f, 0.0f };
    d.drag = 2.0f;
    d.bursts = { {0.0f, 1} };
    Emitter fall(d);
    RunSeconds(fall, 6.0, 1.0f / 60.0f);
    const double dd = std::exp(-2.0 * kStepSeconds);
    CHECK(Near(fall.Velocities()[0].y, -10.0 * kStepSeconds * dd / (1.0 - dd), 1e-3));
    CHECK(Near(fall.Velocities()[0].y, -5.0, 0.05));

    // Without a pull and with drag, a speed only shrinks, by exp(-k t): 8 m/s with k = 1 after 1 s is 8 / e.
    EmitterSettings coast = Quiet();
    coast.startVelocity = { 8.0f, 0.0f, 0.0f };
    coast.drag = 1.0f;
    coast.bursts = { {0.0f, 1} };
    Emitter c(coast);
    RunSeconds(c, 1.0, 1.0f / 60.0f);
    CHECK(Near(c.Velocities()[0].x, 8.0 / std::exp(1.0), 1e-3));

    // The jitter: every start velocity lies in start +- jitter, per axis, and the numbers really do spread over that range.
    EmitterSettings j = Quiet();
    j.startVelocity = { 1.0f, 2.0f, 3.0f };
    j.velocityJitter = { 0.5f, 0.0f, 2.0f };
    j.maxParticles = 5000;
    j.bursts = { {0.0f, 4000} };
    Emitter jit(j);
    jit.Update(static_cast<float>(kStepSeconds));   // one step: the births, aged by one step with no pull
    CHECK(jit.Count() == 4000);
    float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f;
    bool inside = true;
    for (const Float3& v : jit.Velocities()) {
        if (v.x < 0.5f - 1e-5f || v.x > 1.5f + 1e-5f || v.y != 2.0f || v.z < 1.0f - 1e-5f || v.z > 5.0f + 1e-5f) inside = false;
        minX = std::min(minX, v.x); maxX = std::max(maxX, v.x); minZ = std::min(minZ, v.z); maxZ = std::max(maxZ, v.z);
    }
    CHECK(inside);
    CHECK(minX < 0.52f && maxX > 1.48f && minZ < 1.1f && maxZ > 4.9f);

    // The origin: a particle is born where the emitter is at that moment, and a moving emitter leaves a trail behind it.
    EmitterSettings o = Quiet();
    o.spawnRate = 60.0f;
    Emitter trail(o);
    for (int frame = 0; frame < 60; ++frame) {
        trail.SetOrigin({ static_cast<float>(frame), 0.0f, 0.0f });
        trail.Update(1.0f / 60.0f);
    }
    CHECK(trail.Count() == 60);
    float lo = 1e9f, hi = -1e9f;
    for (const Float3& p : trail.Positions()) { lo = std::min(lo, p.x); hi = std::max(hi, p.x); }
    CHECK(Near(lo, 0.0, 1.0) && Near(hi, 59.0, 1.0));
}

static void TestBursts()
{
    // A burst fires once, at its step: nothing at 0.49 s, three at 0.51 s, and still three (not more) at 3 s.
    EmitterSettings s = Quiet();
    s.bursts = { {0.5f, 3} };
    Emitter e(s);
    RunSeconds(e, 0.49, 1.0f / 100.0f);
    CHECK(e.Spawned() == 0);
    RunSeconds(e, 0.02, 1.0f / 100.0f);
    CHECK(e.Spawned() == 3);
    RunSeconds(e, 2.5, 1.0f / 100.0f);
    CHECK(e.Spawned() == 3);

    // A looping cycle of 1 s with a burst at 0.25 s fires it at 0.25, 1.25, 2.25 and 3.25 s: four times in 3.5 s.
    EmitterSettings loop = Quiet();
    loop.duration = 1.0f;
    loop.loop = true;
    loop.bursts = { {0.25f, 10} };
    Emitter l(loop);
    RunSeconds(l, 3.5, 1.0f / 60.0f);
    CHECK(l.Spawned() == 40);
    CHECK(l.Emitting());

    // A single cycle of 1 s with a rate: it emits for one second and then stops, and the emitter is finished when the last particle dies.
    EmitterSettings once = Quiet();
    once.duration = 1.0f;
    once.loop = false;
    once.spawnRate = 50.0f;
    once.lifetimeMin = once.lifetimeMax = 0.5f;
    Emitter o(once);
    RunSeconds(o, 0.9, 1.0f / 60.0f);
    CHECK(o.Emitting() && !o.IsFinished());
    RunSeconds(o, 0.3, 1.0f / 60.0f);
    CHECK(!o.Emitting());
    CHECK(o.Spawned() == 50);
    CHECK(!o.IsFinished());   // particles of the last births are still alive
    RunSeconds(o, 1.0, 1.0f / 60.0f);
    CHECK(o.IsFinished());
    CHECK(o.Spawned() == 50);

    // Bursts at the very start and a rate together.
    EmitterSettings both = Quiet();
    both.spawnRate = 10.0f;
    both.bursts = { {0.0f, 7} };
    Emitter b(both);
    RunSeconds(b, 1.0, 1.0f / 60.0f);
    CHECK(b.Spawned() == 17);
}

static void TestExactDeath()
{
    // A particle dies on the step where its age REACHES its lifetime, not one step later. The lifetime is built the way the age is: three additions of one step.
    const float h = static_cast<float>(kStepSeconds);
    const float threeSteps = (h + h) + h;
    EmitterSettings s = Quiet();
    s.lifetimeMin = s.lifetimeMax = threeSteps;
    s.bursts = { {0.0f, 7} };
    Emitter e(s);
    e.Update(h);   // step 1 (the births, then 1 step old)
    e.Update(h);   // step 2
    CHECK(e.Count() == 7);
    e.Update(h);   // step 3: age == lifetime: all seven die together, none is skipped when another is removed
    CHECK(e.Count() == 0);
    CHECK(e.StepsRun() == 3);
}

// A naive model of the same rules: one struct per particle, erase to remove, no packing tricks. It draws from its own generator in the documented order.
struct RefParticle { Float3 position, velocity; float age, lifetime, random; };
struct Reference {
    EmitterSettings s;
    Rng rng;
    std::vector<RefParticle> live;
    std::uint64_t ticks = 0;
    double carry = 0.0;
    std::size_t burst = 0;
    explicit Reference(const EmitterSettings& settings) : s(settings), rng(settings.seed) {}
    void Spawn()
    {
        if (live.size() >= static_cast<std::size_t>(s.maxParticles)) return;
        RefParticle p;
        p.lifetime = rng.Range(s.lifetimeMin, s.lifetimeMax);
        p.velocity.x = s.startVelocity.x + s.velocityJitter.x * (2.0f * rng.Next01() - 1.0f);
        p.velocity.y = s.startVelocity.y + s.velocityJitter.y * (2.0f * rng.Next01() - 1.0f);
        p.velocity.z = s.startVelocity.z + s.velocityJitter.z * (2.0f * rng.Next01() - 1.0f);
        p.random = rng.Next01();
        p.position = {};
        p.age = 0.0f;
        live.push_back(p);
    }
    void Step()
    {
        const float h = static_cast<float>(kStepSeconds);
        carry += static_cast<double>(s.spawnRate) * kStepSeconds;
        const long long births = static_cast<long long>(std::floor(carry + 1e-9));
        carry = std::max(0.0, carry - static_cast<double>(births));
        for (long long i = 0; i < births; ++i) Spawn();
        while (burst < s.bursts.size() && static_cast<long long>(std::floor(static_cast<double>(s.bursts[burst].time) * kStepsPerSecond + 1e-4)) <= static_cast<long long>(ticks)) {
            for (int i = 0; i < s.bursts[burst].count; ++i) Spawn();
            ++burst;
        }
        const float keep = std::exp(-s.drag * h);
        std::vector<RefParticle> next;
        for (RefParticle p : live) {
            p.age += h;
            if (p.age >= p.lifetime) continue;
            p.velocity.x = (p.velocity.x + s.gravity.x * h) * keep;
            p.velocity.y = (p.velocity.y + s.gravity.y * h) * keep;
            p.velocity.z = (p.velocity.z + s.gravity.z * h) * keep;
            p.position.x += p.velocity.x * h; p.position.y += p.velocity.y * h; p.position.z += p.velocity.z * h;
            next.push_back(p);
        }
        live = next;
        ++ticks;
    }
};

static void TestAgainstReference()
{
    // Run the emitter and the naive model side by side, step for step. The emitter keeps its particles packed and fills a gap with the LAST one, so the
    // ORDER differs; compare as sets, matched by each particle's own random number. Every field of every particle must agree, so a field that is not
    // moved along with the others when a particle dies shows up here (the plain consistency checks cannot see it).
    EmitterSettings s;
    s.seed = 2026;
    s.maxParticles = 400;
    s.spawnRate = 500.0f;
    s.lifetimeMin = 0.02f; s.lifetimeMax = 0.9f;
    s.startVelocity = { 1.0f, 4.0f, -1.0f };
    s.velocityJitter = { 2.0f, 2.0f, 2.0f };
    s.gravity = { 0.0f, -9.81f, 0.5f };
    s.drag = 0.7f;
    s.bursts = { {0.2f, 60}, {0.21f, 60}, {1.0f, 200} };
    Emitter e(s);
    Reference ref(s);
    std::uint64_t seen = 0;
    bool same = true;
    int compared = 0;
    for (int frame = 0; frame < 400 && same; ++frame) {
        e.Update(1.0f / 120.0f);
        while (ref.ticks < e.StepsRun()) ref.Step();
        if (e.Count() != ref.live.size()) { same = false; break; }
        std::vector<RefParticle> sorted = ref.live;
        std::sort(sorted.begin(), sorted.end(), [](const RefParticle& a, const RefParticle& b) { return a.random < b.random; });
        std::vector<std::size_t> order(e.Count());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return e.Randoms()[a] < e.Randoms()[b]; });
        for (std::size_t k = 0; k < order.size(); ++k) {
            const std::size_t i = order[k];
            const RefParticle& r = sorted[k];
            if (e.Randoms()[i] != r.random || e.Ages()[i] != r.age || e.Lifetimes()[i] != r.lifetime) same = false;
            if (e.Positions()[i].x != r.position.x || e.Positions()[i].y != r.position.y || e.Positions()[i].z != r.position.z) same = false;
            if (e.Velocities()[i].x != r.velocity.x || e.Velocities()[i].y != r.velocity.y || e.Velocities()[i].z != r.velocity.z) same = false;
            ++compared;
        }
        seen = std::max<std::uint64_t>(seen, e.Count());
    }
    CHECK(same);
    CHECK(seen > 100);          // it was a busy run: bursts on top of the rate, with births and deaths in every step
    CHECK(compared > 20000);
    CHECK(e.Dropped() > 0);     // and it hit the capacity, so dropped births are part of what was compared
}

static void TestDeterminism()
{
    EmitterSettings s;
    s.spawnRate = 300.0f;
    s.lifetimeMin = 0.2f; s.lifetimeMax = 1.2f;
    s.startVelocity = { 0.5f, 3.0f, 0.0f };
    s.velocityJitter = { 1.0f, 1.0f, 1.0f };
    s.drag = 0.3f;
    s.maxParticles = 600;
    s.bursts = { {0.1f, 50}, {0.7f, 80} };
    s.seed = 99;

    // The same effect run twice gives the same particles, bit for bit; after Reset it runs again the same way.
    Emitter a(s), b(s);
    RunSeconds(a, 3.0, 1.0f / 64.0f);
    RunSeconds(b, 3.0, 1.0f / 64.0f);
    CHECK(a.Count() > 0);
    CHECK(SameState(a, b));
    a.Reset();
    RunSeconds(a, 3.0, 1.0f / 64.0f);
    CHECK(SameState(a, b));

    // The same time cut into other frames (64, 32 and 16 frames a second: exact in binary) gives the same particles at the end.
    Emitter f32(s), f16(s);
    RunSeconds(f32, 3.0, 1.0f / 32.0f);
    RunSeconds(f16, 3.0, 1.0f / 16.0f);
    CHECK(SameState(a, f32));
    CHECK(SameState(a, f16));

    // Another seed gives another effect.
    EmitterSettings other = s;
    other.seed = 100;
    Emitter c(other);
    RunSeconds(c, 3.0, 1.0f / 64.0f);
    CHECK(!SameState(a, c));
    CHECK(c.Spawned() == a.Spawned());   // the numbers differ, not how many are born
}

static void TestGolden()
{
    // The order the numbers are drawn in is part of every recorded effect. These are the first two particles of seed 12345 with a wide spread of
    // everything, pinned: if this test fails because the draw order changed ON PURPOSE, every saved effect changes too, so say so in the commit.
    EmitterSettings s = Quiet();
    s.seed = 12345;
    s.lifetimeMin = 1.0f; s.lifetimeMax = 3.0f;
    s.startVelocity = { 0.0f, 5.0f, 0.0f };
    s.velocityJitter = { 2.0f, 1.0f, 2.0f };
    s.bursts = { {0.0f, 2} };
    Emitter e(s);
    e.Update(static_cast<float>(kStepSeconds));
    CHECK(e.Count() == 2);
    // Rebuild the expected values from the generator in the documented order: lifetime, then x, y, z jitter, then the random number.
    Rng rng(12345);
    for (int p = 0; p < 2; ++p) {
        const float life = rng.Range(1.0f, 3.0f);
        const float vx = 0.0f + 2.0f * (2.0f * rng.Next01() - 1.0f);
        const float vy = 5.0f + 1.0f * (2.0f * rng.Next01() - 1.0f);
        const float vz = 0.0f + 2.0f * (2.0f * rng.Next01() - 1.0f);
        const float rnd = rng.Next01();
        CHECK(e.Lifetimes()[p] == life);
        CHECK(e.Velocities()[p].x == vx && e.Velocities()[p].y == vy && e.Velocities()[p].z == vz);
        CHECK(e.Randoms()[p] == rnd);
    }
    // And three literal numbers, so the test also catches a change in the generator itself (the values this implementation gave when P1 landed).
    CHECK(Near(e.Lifetimes()[0], 2.92190599, 1e-6));
    CHECK(Near(e.Lifetimes()[1], 2.47241354, 1e-6));
    CHECK(Near(e.Velocities()[0].x, 1.23047972, 1e-6));
}

static void TestRobustness()
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    EmitterSettings s = Quiet();
    s.spawnRate = 100.0f;
    Emitter e(s);
    e.Update(nan); e.Update(inf); e.Update(-1.0f); e.Update(0.0f); e.Update(-inf);
    CHECK(e.StepsRun() == 0 && e.Spawned() == 0 && e.Count() == 0);

    // A frame of 1000 s (a breakpoint): at most one second is simulated, and the emitter carries on normally.
    e.Update(1000.0f);
    CHECK(e.StepsRun() == static_cast<std::uint64_t>(kMaxStepsPerUpdate));
    CHECK(Consistent(e));
    e.Update(1.0f / 60.0f);
    CHECK(e.StepsRun() == static_cast<std::uint64_t>(kMaxStepsPerUpdate) + 2);

    // A tiny frame makes no step by itself, but the time is not lost: 120 frames of 1/1200 s are a whole step... ten steps.
    Emitter tiny(Quiet());
    for (int i = 0; i < 1200; ++i) tiny.Update(1.0f / 1200.0f);
    CHECK(tiny.StepsRun() >= 119 && tiny.StepsRun() <= 120);

    // Settings changed while running: a looping cycle shortened below the time already run starts again; the arrays stay consistent.
    EmitterSettings run = Quiet();
    run.spawnRate = 200.0f; run.lifetimeMin = run.lifetimeMax = 0.3f; run.duration = 5.0f; run.loop = true;
    Emitter r(run);
    RunSeconds(r, 3.0, 1.0f / 60.0f);
    run.duration = 1.0f;
    r.SetSettings(run);
    CHECK(r.Emitting());
    RunSeconds(r, 0.4, 1.0f / 60.0f);       // 0.4 s into the new, 1 s cycle
    CHECK(Consistent(r));
    run.loop = false; run.duration = 0.25f;  // a single cycle of 0.25 s: already over at 0.4 s
    r.SetSettings(run);
    CHECK(!r.Emitting());
    run.duration = 0.0f;                     // endless again: emitting resumes
    r.SetSettings(run);
    CHECK(r.Emitting());
}

// ---- what is solid: a floor at y = 0 and a wall at x = 3
static bool FloorAndWall(const Float3& from, const Float3& to, SolidPlane& hit)
{
    if (from.y >= 0.0f && to.y < 0.0f) { hit.point = { from.x, 0.0f, from.z }; hit.normal = { 0.0f, 1.0f, 0.0f }; return true; }
    if (from.x <= 3.0f && to.x > 3.0f) { hit.point = { 3.0f, from.y, from.z }; hit.normal = { -1.0f, 0.0f, 0.0f }; return true; }
    return false;
}

static void TestGround()
{
    EmitterSettings s = Quiet();
    s.bursts = { { 0.0f, 50 } };
    s.lifetimeMin = s.lifetimeMax = 60.0f;
    s.startVelocity = { 1.0f, 0.0f, 0.0f }; s.velocityJitter = { 0.5f, 0.5f, 0.5f };
    s.gravity = { 0.0f, -9.81f, 0.0f };
    s.render.size = 0.2f;                                     // (a quarter of it, 5 cm, keeps it off)
    s.ground.on = true; s.ground.bounce = 0.5f; s.ground.friction = 0.2f;

    // They fall two metres, never go through, bounce lower every time and come to rest; at 60, 20 and 5 frames a second.
    for (const float frame : { 1.0f / 60.0f, 1.0f / 20.0f, 0.2f }) {
        Emitter e(s);
        e.SetSolid(FloorAndWall);
        e.SetOrigin({ 0.0f, 2.0f, 0.0f });
        float lowest = 9.0f, furthest = -9.0f, second = 0.0f;
        bool met = false;
        for (float t = 0.0f; t < 30.0f; t += frame) {
            e.Update(frame);
            float highest = 0.0f;
            for (const Float3& p : e.Positions()) { lowest = std::min(lowest, p.y); furthest = std::max(furthest, p.x); highest = std::max(highest, p.y); }
            if (t > 0.84f && t < 1.1f) second = std::max(second, highest);
            met |= highest < 0.6f;
        }
        CHECK(e.Count() == 50 && met);
        CHECK(lowest > -0.01f && furthest < 3.01f);
        CHECK(second > 0.3f && second < 1.2f);                 // a quarter of the height, for half of the speed
        float moving = 0.0f, high = 0.0f;
        for (const Float3& v : e.Velocities()) moving = std::max(moving, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
        for (const Float3& p : e.Positions()) high = std::max(high, p.y);
        CHECK(moving < 0.1f && high < 0.06f && high > 0.04f);  // at rest, on it and not half in it
    }

    // Gone at a touch; without a word about what is solid, or with it off, they fall through.
    s.ground.dies = true;
    Emitter rain(s);
    rain.SetSolid(FloorAndWall);
    rain.SetOrigin({ 0.0f, 2.0f, 0.0f });
    RunSeconds(rain, 0.3, 1.0f / 60.0f);
    CHECK(rain.Count() == 50);
    RunSeconds(rain, 1.0, 1.0f / 60.0f);
    CHECK(rain.Count() == 0);
    Emitter blind(s);
    RunSeconds(blind, 2.0, 1.0f / 60.0f);
    CHECK(blind.Count() == 50 && blind.Positions()[0].y < -5.0f);

    // It asks seldom: ten times a second for each, not at every one of the 120 steps.
    s.ground.dies = false; s.gravity = { 0.0f, 0.0f, 0.0f };
    int asked = 0;
    Emitter counts(s);
    counts.SetSolid([&](const Float3&, const Float3&, SolidPlane&) { ++asked; return false; });
    RunSeconds(counts, 2.0, 1.0f / 60.0f);
    CHECK(asked > 50 * 15 && asked < 50 * 26);
}

static void TestTrails()
{
    EmitterSettings s = Quiet();
    s.bursts = { { 0.0f, 3 } };
    s.lifetimeMin = s.lifetimeMax = 5.0f;
    s.startVelocity = { 2.0f, 0.0f, 0.0f };
    s.trail.seconds = 0.5f; s.trail.points = 10;
    Emitter e(s);
    std::vector<Float3> trail;
    // a young one's is only as long as its way
    RunSeconds(e, 0.1, 1.0f / 60.0f);
    e.TrailOf(0, trail);
    CHECK(trail.size() == 11 && trail[0].x == e.Positions()[0].x && Near(trail.back().x, 0.0, 0.03));
    RunSeconds(e, 1.0, 1.0f / 60.0f);
    float shortest = 9.0f, longest = 0.0f;
    bool ordered = true;
    for (int f = 0; f < 30; ++f) {
        e.Update(1.0f / 60.0f);
        e.TrailOf(1, trail);
        for (std::size_t k = 1; k < trail.size(); ++k) ordered &= trail[k].x <= trail[k - 1].x + 1e-5f;
        const float length = trail.front().x - trail.back().x;                // 2 m/s for half a second: one metre
        shortest = std::min(shortest, length); longest = std::max(longest, length);
    }
    CHECK(ordered && shortest > 0.9f && longest < 1.1f && longest - shortest < 0.02f);      // and it does not twitch

    // Those that die take theirs along; everybody else keeps their own.
    EmitterSettings busy = Quiet();
    busy.spawnRate = 200.0f; busy.lifetimeMin = 0.05f; busy.lifetimeMax = 1.0f;
    busy.shape.type = ShapeType::Box; busy.shape.boxSize = { 100.0f, 0.0f, 0.0f };
    busy.startVelocity = { 0.0f, 1.0f, 0.0f };
    busy.trail.seconds = 0.3f; busy.trail.points = 4;
    Emitter b(busy);
    bool own = true;
    for (int f = 0; f < 240; ++f) {
        b.Update(1.0f / 60.0f);
        for (std::size_t i = 0; i < b.Count(); ++i) {
            b.TrailOf(i, trail);
            for (const Float3& p : trail) own &= std::fabs(p.x - b.Positions()[i].x) < 1e-3f && p.y <= b.Positions()[i].y + 1e-4f;
        }
    }
    CHECK(own && b.Count() > 50);

    // The same particles with and without: a trail changes nothing about where they go.
    busy.trail.seconds = 0.0f;
    Emitter plain(busy);
    RunSeconds(plain, 4.0, 1.0f / 60.0f);
    CHECK(plain.Count() == b.Count());
    // The number of corners changed while it runs
    busy.trail.seconds = 0.3f; busy.trail.points = 9;
    b.SetSettings(busy);
    b.Update(1.0f / 60.0f);
    b.TrailOf(0, trail);
    CHECK(trail.size() == 10);
}

static void TestHeld()
{
    EmitterSettings s = Quiet();
    s.bursts = { { 0.0f, 10 }, { 0.5f, 7 } };
    s.lifetimeMin = s.lifetimeMax = 1.0f; s.duration = 1.0f; s.loop = false;
    Emitter e(s);
    e.Hold(true);
    RunSeconds(e, 2.0, 1.0f / 60.0f);
    CHECK(e.Count() == 0 && e.Spawned() == 0 && !e.IsFinished());
    e.Hold(false);                                             // now its time begins
    RunSeconds(e, 0.25, 1.0f / 60.0f);
    CHECK(e.Count() == 10);
    e.Hold(true);                                              // held in the middle: who lives lives on, the second burst does not come
    RunSeconds(e, 0.5, 1.0f / 60.0f);
    CHECK(e.Count() == 10);
    RunSeconds(e, 1.0, 1.0f / 60.0f);
    CHECK(e.Count() == 0);
    e.Hold(false);                                             // and again from the beginning
    e.Hold(false);
    RunSeconds(e, 0.75, 1.0f / 60.0f);
    CHECK(e.Spawned() == 27);
    RunSeconds(e, 3.0, 1.0f / 60.0f);
    CHECK(e.IsFinished() && e.Spawned() == 27);
    e.Hold(true); e.Hold(false);
    RunSeconds(e, 0.25, 1.0f / 60.0f);
    CHECK(e.Spawned() == 37);
}

int main()
{
    TestGround();
    TestTrails();
    TestHeld();
    TestRng();
    TestClamp();
    TestRate();
    TestCapacity();
    TestLifetime();
    TestMotion();
    TestExactDeath();
    TestBursts();
    TestAgainstReference();
    TestDeterminism();
    TestGolden();
    TestRobustness();
    if (g_failures == 0) std::printf("particle_sim_tests: all passed\n");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
