#include "ParticleSim.h"
#include <algorithm>
#include <cmath>

namespace Particles {

// ---- the random number generator ---------------------------------------------------------------------------------------------------------------
void Rng::Seed(std::uint64_t seed)
{
    // pcg32_srandom_r(&rng, seed, 54): the reference seeding, so the first numbers can be checked against the published ones.
    state_ = 0;
    inc_ = (static_cast<std::uint64_t>(54) << 1u) | 1u;
    NextU32();
    state_ += seed;
    NextU32();
}

std::uint32_t Rng::NextU32()
{
    const std::uint64_t old = state_;
    state_ = old * 6364136223846793005ULL + inc_;
    const std::uint32_t xorshifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
    const std::uint32_t rot = static_cast<std::uint32_t>(old >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((~rot + 1u) & 31u));
}

float Rng::Next01()
{
    return static_cast<float>(NextU32() >> 8u) * (1.0f / 16777216.0f);   // 24 bits are exact in a float
}

// ---- settings ----------------------------------------------------------------------------------------------------------------------------------
namespace {
float Fin(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
float Limit(float v, float lo, float hi, float fallback) { return std::clamp(Fin(v, fallback), lo, hi); }
Float3 Limit3(const Float3& v, float lo, float hi, const Float3& fallback)
{
    return { Limit(v.x, lo, hi, fallback.x), Limit(v.y, lo, hi, fallback.y), Limit(v.z, lo, hi, fallback.z) };
}
}  // namespace

void EmitterSettings::Clamp()
{
    const EmitterSettings defaults;
    maxParticles = std::clamp(maxParticles, kMaxParticlesMin, kMaxParticlesMax);
    spawnRate = Limit(spawnRate, 0.0f, kSpawnRateMax, defaults.spawnRate);
    duration = Limit(duration, 0.0f, kDurationMax, defaults.duration);
    lifetimeMin = Limit(lifetimeMin, kLifetimeMin, kLifetimeMax, defaults.lifetimeMin);
    lifetimeMax = Limit(lifetimeMax, kLifetimeMin, kLifetimeMax, defaults.lifetimeMax);
    if (lifetimeMax < lifetimeMin) lifetimeMax = lifetimeMin;
    startVelocity = Limit3(startVelocity, -kSpeedMax, kSpeedMax, defaults.startVelocity);
    velocityJitter = Limit3(velocityJitter, 0.0f, kSpeedMax, defaults.velocityJitter);
    gravity = Limit3(gravity, -kGravityMax, kGravityMax, defaults.gravity);
    drag = Limit(drag, 0.0f, kDragMax, defaults.drag);

    // Bursts: drop the ones that can never fire (no particles, negative or not-a-number time), keep the time order, keep at most kBurstsMax.
    bursts.erase(std::remove_if(bursts.begin(), bursts.end(), [](const Burst& b) { return b.count <= 0 || !std::isfinite(b.time) || b.time < 0.0f; }), bursts.end());
    for (Burst& b : bursts) {
        b.count = std::min(b.count, kBurstCountMax);
        b.time = std::min(b.time, kDurationMax);
    }
    std::stable_sort(bursts.begin(), bursts.end(), [](const Burst& a, const Burst& b) { return a.time < b.time; });
    if (static_cast<int>(bursts.size()) > kBurstsMax) bursts.resize(kBurstsMax);
}

// ---- the emitter -------------------------------------------------------------------------------------------------------------------------------
Emitter::Emitter(const EmitterSettings& settings)
{
    settings_ = settings;
    settings_.Clamp();
    Reset();
}

int Emitter::DurationTicks() const
{
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(settings_.duration) * kStepsPerSecond)));
}

long long Emitter::BurstTick(const Burst& b) const
{
    // The step whose first instant is at or after the burst's time; the small offset keeps 0.5 s at step 60 although 0.5 * 120 is not always exact.
    return static_cast<long long>(std::floor(static_cast<double>(b.time) * kStepsPerSecond + 1e-4));
}

void Emitter::SkipPastBursts()
{
    burstIndex_ = 0;
    while (burstIndex_ < settings_.bursts.size() && BurstTick(settings_.bursts[burstIndex_]) < static_cast<long long>(ticks_)) ++burstIndex_;
}

bool Emitter::Emitting() const { return !finished_; }

void Emitter::Reset()
{
    positions_.clear(); velocities_.clear(); ages_.clear(); lifetimes_.clear(); randoms_.clear();
    const std::size_t capacity = static_cast<std::size_t>(settings_.maxParticles);
    positions_.reserve(capacity); velocities_.reserve(capacity); ages_.reserve(capacity); lifetimes_.reserve(capacity); randoms_.reserve(capacity);
    rng_.Seed(settings_.seed);
    ticks_ = 0;
    frameCarry_ = 0.0;
    spawnCarry_ = 0.0;
    burstIndex_ = 0;
    spawned_ = dropped_ = stepsRun_ = 0;
    finished_ = false;
}

void Emitter::SetSettings(const EmitterSettings& settings)
{
    settings_ = settings;
    settings_.Clamp();   // the seed applies at the next Reset: re-seeding in the middle of a run would not be the same effect
    const std::size_t capacity = static_cast<std::size_t>(settings_.maxParticles);
    if (positions_.size() > capacity) {
        positions_.resize(capacity); velocities_.resize(capacity); ages_.resize(capacity); lifetimes_.resize(capacity); randoms_.resize(capacity);
    }
    positions_.reserve(capacity); velocities_.reserve(capacity); ages_.reserve(capacity); lifetimes_.reserve(capacity); randoms_.reserve(capacity);
    // The cycle may now be shorter than the time already run: a looping one starts again, a single one is over, an endless one never is.
    if (settings_.duration > 0.0f && ticks_ >= static_cast<std::uint64_t>(DurationTicks())) {
        if (settings_.loop) ticks_ = 0;
    }
    finished_ = settings_.duration > 0.0f && !settings_.loop && ticks_ >= static_cast<std::uint64_t>(DurationTicks());
    SkipPastBursts();
}

void Emitter::Remove(std::size_t i)
{
    const std::size_t last = positions_.size() - 1;
    if (i != last) {
        positions_[i] = positions_[last]; velocities_[i] = velocities_[last];
        ages_[i] = ages_[last]; lifetimes_[i] = lifetimes_[last]; randoms_[i] = randoms_[last];
    }
    positions_.pop_back(); velocities_.pop_back(); ages_.pop_back(); lifetimes_.pop_back(); randoms_.pop_back();
}

void Emitter::Spawn()
{
    if (positions_.size() >= static_cast<std::size_t>(settings_.maxParticles)) { ++dropped_; return; }   // a dropped birth draws no numbers
    // THE ORDER OF THE DRAWS IS PART OF THE FILE FORMAT of a recorded effect: lifetime, jitter x, y, z, random. (tests/particle_sim_test.cpp pins it)
    const float lifetime = rng_.Range(settings_.lifetimeMin, settings_.lifetimeMax);
    const Float3& v = settings_.startVelocity;
    const Float3& j = settings_.velocityJitter;
    Float3 velocity;
    velocity.x = v.x + j.x * (2.0f * rng_.Next01() - 1.0f);
    velocity.y = v.y + j.y * (2.0f * rng_.Next01() - 1.0f);
    velocity.z = v.z + j.z * (2.0f * rng_.Next01() - 1.0f);
    const float random = rng_.Next01();
    positions_.push_back(origin_);
    velocities_.push_back(velocity);
    ages_.push_back(0.0f);
    lifetimes_.push_back(lifetime);
    randoms_.push_back(random);
    ++spawned_;
}

void Emitter::Step()
{
    const float h = static_cast<float>(kStepSeconds);

    // 1. Births: the rate, then the bursts whose step has come.
    if (!finished_) {
        spawnCarry_ += static_cast<double>(settings_.spawnRate) * kStepSeconds;
        long long births = static_cast<long long>(std::floor(spawnCarry_ + 1e-9));   // the offset: 100/s must give 100 in a second, not 99
        spawnCarry_ = std::max(0.0, spawnCarry_ - static_cast<double>(births));
        for (long long n = 0; n < births; ++n) Spawn();
        while (burstIndex_ < settings_.bursts.size() && BurstTick(settings_.bursts[burstIndex_]) <= static_cast<long long>(ticks_)) {
            for (int n = 0; n < settings_.bursts[burstIndex_].count; ++n) Spawn();
            ++burstIndex_;
        }
    }

    // 2. Age and move (semi-implicit Euler: the velocity changes first, then the position moves with the NEW velocity).
    const float keep = std::exp(-settings_.drag * h);   // drag as a factor per step: the same pull at any step size
    const Float3& g = settings_.gravity;
    for (std::size_t i = 0; i < positions_.size();) {
        ages_[i] += h;
        if (ages_[i] >= lifetimes_[i]) { Remove(i); continue; }   // the particle swapped into slot i has not been aged yet: look at slot i again
        Float3& v = velocities_[i];
        v.x = (v.x + g.x * h) * keep;
        v.y = (v.y + g.y * h) * keep;
        v.z = (v.z + g.z * h) * keep;
        positions_[i].x += v.x * h;
        positions_[i].y += v.y * h;
        positions_[i].z += v.z * h;
        ++i;
    }

    // 3. The clock, in whole steps.
    ++ticks_;
    ++stepsRun_;
    if (settings_.duration > 0.0f && ticks_ >= static_cast<std::uint64_t>(DurationTicks())) {
        if (settings_.loop) { ticks_ = 0; burstIndex_ = 0; }
        else finished_ = true;
    }
}

void Emitter::Update(float dt)
{
    if (!std::isfinite(dt) || !(dt > 0.0f)) return;
    frameCarry_ += static_cast<double>(dt);
    const double whole = std::floor(frameCarry_ / kStepSeconds + 1e-6);   // the offset: a frame of exactly two steps is two steps
    int steps;
    if (whole > static_cast<double>(kMaxStepsPerUpdate)) {
        steps = kMaxStepsPerUpdate;   // a hitch or a breakpoint: simulate one second and let the rest go, instead of freezing the frame
        frameCarry_ = 0.0;
    } else {
        steps = static_cast<int>(whole);
        frameCarry_ = std::max(0.0, frameCarry_ - static_cast<double>(steps) * kStepSeconds);
    }
    for (int s = 0; s < steps; ++s) Step();
}

}  // namespace Particles
