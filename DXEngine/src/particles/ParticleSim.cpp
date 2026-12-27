#include "ParticleSim.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::Particles {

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

// ---- curves, gradients, wind ---------------------------------------------------------------------------------------------------------------------
float Curve::Eval(float t, float fallback) const
{
    if (keys.empty()) return fallback;
    if (!(t > keys.front().t)) return keys.front().value;   // before the first key, and a t that is not a number
    if (t >= keys.back().t) return keys.back().value;
    std::size_t i = 0;
    while (i + 1 < keys.size() && !(t < keys[i + 1].t)) ++i;   // the segment keys[i].t <= t < keys[i+1].t (never of zero width)
    const float span = keys[i + 1].t - keys[i].t;
    const float f = (t - keys[i].t) / span;
    return keys[i].value + (keys[i + 1].value - keys[i].value) * f;
}

Float3 Gradient::Eval(float t) const
{
    if (keys.empty()) return { 1.0f, 1.0f, 1.0f };
    if (!(t > keys.front().t)) return keys.front().rgb;
    if (t >= keys.back().t) return keys.back().rgb;
    std::size_t i = 0;
    while (i + 1 < keys.size() && !(t < keys[i + 1].t)) ++i;
    const float f = (t - keys[i].t) / (keys[i + 1].t - keys[i].t);
    const Float3& a = keys[i].rgb;
    const Float3& b = keys[i + 1].rgb;
    return { a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f };
}

Float3 WindVelocity(float directionDegrees, float speed)
{
    const float radians = directionDegrees * (3.14159265358979f / 180.0f);
    return { std::cos(radians) * speed, 0.0f, std::sin(radians) * speed };   // 0 = +X, 90 = +Z: the convention of the waves and WindSettings
}

// ---- settings ----------------------------------------------------------------------------------------------------------------------------------
namespace {
float Fin(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
float Limit(float v, float lo, float hi, float fallback) { return std::clamp(Fin(v, fallback), lo, hi); }
Float3 Limit3(const Float3& v, float lo, float hi, const Float3& fallback)
{
    return { Limit(v.x, lo, hi, fallback.x), Limit(v.y, lo, hi, fallback.y), Limit(v.z, lo, hi, fallback.z) };
}
void ClampCurve(Curve& curve, float lo, float hi, float defaultValue)
{
    auto& k = curve.keys;
    k.erase(std::remove_if(k.begin(), k.end(), [](const CurveKey& key) { return !std::isfinite(key.t) || !std::isfinite(key.value); }), k.end());
    for (CurveKey& key : k) { key.t = std::clamp(key.t, 0.0f, 1.0f); key.value = std::clamp(key.value, lo, hi); }
    std::stable_sort(k.begin(), k.end(), [](const CurveKey& a, const CurveKey& b) { return a.t < b.t; });
    if (static_cast<int>(k.size()) > EmitterSettings::kCurveKeysMax) k.resize(EmitterSettings::kCurveKeysMax);
    if (k.empty()) curve = Curve::Constant(defaultValue);
}

void ClampGradient(Gradient& gradient)
{
    auto& k = gradient.keys;
    k.erase(std::remove_if(k.begin(), k.end(), [](const ColorKey& key) { return !std::isfinite(key.t) || !std::isfinite(key.rgb.x) || !std::isfinite(key.rgb.y) || !std::isfinite(key.rgb.z); }), k.end());
    for (ColorKey& key : k) {
        key.t = std::clamp(key.t, 0.0f, 1.0f);
        key.rgb = { std::clamp(key.rgb.x, 0.0f, EmitterSettings::kColorMax), std::clamp(key.rgb.y, 0.0f, EmitterSettings::kColorMax), std::clamp(key.rgb.z, 0.0f, EmitterSettings::kColorMax) };
    }
    std::stable_sort(k.begin(), k.end(), [](const ColorKey& a, const ColorKey& b) { return a.t < b.t; });
    if (static_cast<int>(k.size()) > EmitterSettings::kCurveKeysMax) k.resize(EmitterSettings::kCurveKeysMax);
    if (k.empty()) gradient = Gradient::Constant({ 1.0f, 1.0f, 1.0f });
}

// A direction of length 1; anything that is not a usable direction (not finite, or nearly zero) becomes `fallback`.
Float3 UnitOr(const Float3& v, const Float3& fallback)
{
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return fallback;
    const double len = std::sqrt(static_cast<double>(v.x) * v.x + static_cast<double>(v.y) * v.y + static_cast<double>(v.z) * v.z);
    if (!(len > 1e-6)) return fallback;
    return { static_cast<float>(v.x / len), static_cast<float>(v.y / len), static_cast<float>(v.z / len) };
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
    windInfluence = Limit(windInfluence, 0.0f, kWindInfluenceMax, defaults.windInfluence);

    const ShapeSettings& ds = defaults.shape;
    shape.type = (shape.type == ShapeType::Box || shape.type == ShapeType::Cone || shape.type == ShapeType::Line) ? shape.type : ShapeType::Point;
    shape.axis = UnitOr(shape.axis, ds.axis);
    shape.boxSize = Limit3(shape.boxSize, 0.0f, kShapeSizeMax, ds.boxSize);
    shape.radius = Limit(shape.radius, 0.0f, kShapeSizeMax, ds.radius);
    shape.length = Limit(shape.length, 0.0f, kShapeSizeMax, ds.length);
    shape.spreadDegrees = Limit(shape.spreadDegrees, 0.0f, kSpreadMax, ds.spreadDegrees);
    shape.launchSpeedMin = Limit(shape.launchSpeedMin, 0.0f, kSpeedMax, ds.launchSpeedMin);
    shape.launchSpeedMax = Limit(shape.launchSpeedMax, 0.0f, kSpeedMax, ds.launchSpeedMax);
    if (shape.launchSpeedMax < shape.launchSpeedMin) shape.launchSpeedMax = shape.launchSpeedMin;

    ClampCurve(sizeOverLife, 0.0f, kSizeMax, 1.0f);
    ClampGradient(colorOverLife);
    ClampCurve(alphaOverLife, 0.0f, 1.0f, 1.0f);
    sizeVariation = Limit(sizeVariation, 0.0f, 1.0f, defaults.sizeVariation);
    ground.bounce = Limit(ground.bounce, 0.0f, 1.0f, defaults.ground.bounce);
    ground.friction = Limit(ground.friction, 0.0f, 1.0f, defaults.ground.friction);
    trail.seconds = Limit(trail.seconds, 0.0f, kTrailSecondsMax, defaults.trail.seconds);
    trail.width = Limit(trail.width, 0.0f, 1.0f, defaults.trail.width);
    trail.points = std::clamp(trail.points, kTrailPointsMin, kTrailPointsMax);
    render.Clamp();

    // Bursts: drop the ones that can never fire (no particles, negative or not-a-number time), keep the time order, keep at most kBurstsMax.
    bursts.erase(std::remove_if(bursts.begin(), bursts.end(), [](const Burst& b) { return b.count <= 0 || !std::isfinite(b.time) || b.time < 0.0f; }), bursts.end());
    for (Burst& b : bursts) {
        b.count = std::min(b.count, kBurstCountMax);
        b.time = std::min(b.time, kDurationMax);
    }
    std::stable_sort(bursts.begin(), bursts.end(), [](const Burst& a, const Burst& b) { return a.time < b.time; });
    if (static_cast<int>(bursts.size()) > kBurstsMax) bursts.resize(kBurstsMax);
}

void ParticleRenderSettings::Clamp()
{
    const ParticleRenderSettings defaults;
    blend = (blend == ParticleBlend::Additive) ? ParticleBlend::Additive : ParticleBlend::Alpha;
    sort = (sort == ParticleSort::Always || sort == ParticleSort::Never) ? sort : ParticleSort::Auto;
    if (texture.size() > kTextureNameMax) texture.resize(kTextureNameMax);
    flipbook.columns = std::clamp(flipbook.columns, 1, kFlipbookCellsMax);
    flipbook.rows = std::clamp(flipbook.rows, 1, kFlipbookCellsMax);
    flipbook.frames = std::clamp(flipbook.frames, 1, flipbook.columns * flipbook.rows);
    flipbook.fps = Limit(flipbook.fps, 0.0f, kFpsMax, defaults.flipbook.fps);
    size = Limit(size, 0.0f, kSizeMax, defaults.size);
    randomRotation = Limit(randomRotation, 0.0f, 1.0f, defaults.randomRotation);
    softness = Limit(softness, 0.0f, kSoftnessMax, defaults.softness);
    lighting = Limit(lighting, 0.0f, 1.0f, defaults.lighting);
}

// ---- the emitter -------------------------------------------------------------------------------------------------------------------------------
Emitter::Emitter(const EmitterSettings& settings)
{
    settings_ = settings;
    settings_.Clamp();
    UpdateBasis();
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
    ahead_.clear(); trails_.clear(); trailCounts_.clear();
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

void Emitter::Hold(bool held)
{
    if (held_ && !held) { ticks_ = 0; burstIndex_ = 0; spawnCarry_ = 0.0; finished_ = false; }
    held_ = held;
}

void Emitter::SetSettings(const EmitterSettings& settings)
{
    const int points = settings_.trail.points;
    settings_ = settings;
    settings_.Clamp();
    if (settings_.trail.points != points) { trails_.clear(); trailCounts_.clear(); }      // (laid out by the number of points)
    UpdateBasis();       // the seed applies at the next Reset: re-seeding in the middle of a run would not be the same effect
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

void Emitter::UpdateBasis()
{
    // local Y = the axis; local X = axis x helper (the helper is world +Z, or world +X when the axis is nearly along Z); local Z = X x Y. For the
    // default axis (+Y) that gives X = world X and Z = world Z.
    const Float3& y = settings_.shape.axis;
    const Float3 helper = std::abs(y.z) < 0.9f ? Float3{ 0.0f, 0.0f, 1.0f } : Float3{ 1.0f, 0.0f, 0.0f };
    const Float3 x = UnitOr({ y.y * helper.z - y.z * helper.y, y.z * helper.x - y.x * helper.z, y.x * helper.y - y.y * helper.x }, { 1.0f, 0.0f, 0.0f });
    basisX_ = x;
    basisZ_ = { x.y * y.z - x.z * y.y, x.z * y.x - x.x * y.z, x.x * y.y - x.y * y.x };

    // Into the world: the shape's frame turned by the entity's rotation (the identity rotation changes nothing: x * 1 + y * 0 + z * 0).
    const auto turn = [this](const Float3& v) {
        return Float3{ rotX_.x * v.x + rotY_.x * v.y + rotZ_.x * v.z,
                       rotX_.y * v.x + rotY_.y * v.y + rotZ_.y * v.z,
                       rotX_.z * v.x + rotY_.z * v.y + rotZ_.z * v.z };
    };
    shapeX_ = turn(basisX_);
    shapeY_ = turn(y);
    shapeZ_ = turn(basisZ_);
}

void Emitter::SetOrientation(const Float3& right, const Float3& up)
{
    const auto finite = [](const Float3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    const auto lengthSq = [](const Float3& v) { return v.x * v.x + v.y * v.y + v.z * v.z; };
    Float3 x = { 1.0f, 0.0f, 0.0f }, y = { 0.0f, 1.0f, 0.0f }, z = { 0.0f, 0.0f, 1.0f };
    if (finite(right) && finite(up) && lengthSq(up) > 1e-12f) {
        y = UnitOr(up, y);
        // right, made perpendicular to up. If it was (nearly) along up it leaves nothing: any direction across up will do, chosen the same way every time.
        const float d = right.x * y.x + right.y * y.y + right.z * y.z;
        Float3 across = { right.x - y.x * d, right.y - y.y * d, right.z - y.z * d };
        if (lengthSq(across) < 1e-12f) {
            const Float3 helper = std::abs(y.z) < 0.9f ? Float3{ 0.0f, 0.0f, 1.0f } : Float3{ 1.0f, 0.0f, 0.0f };
            across = { y.y * helper.z - y.z * helper.y, y.z * helper.x - y.x * helper.z, y.x * helper.y - y.y * helper.x };
        }
        x = UnitOr(across, { 1.0f, 0.0f, 0.0f });
        z = { x.y * y.z - x.z * y.y, x.z * y.x - x.x * y.z, x.x * y.y - x.y * y.x };
    }
    rotX_ = x; rotY_ = y; rotZ_ = z;
    UpdateBasis();
}

void Emitter::SetWind(const Float3& windVelocity)
{
    auto fix = [](float v) { return std::isfinite(v) ? std::clamp(v, -EmitterSettings::kWindMax, EmitterSettings::kWindMax) : 0.0f; };
    wind_ = { fix(windVelocity.x), fix(windVelocity.y), fix(windVelocity.z) };
}

void Emitter::SampleAppearance(Appearance& out) const
{
    const std::size_t n = positions_.size();
    out.sizes.resize(n);
    out.colors.resize(n);
    out.alphas.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const float t = std::clamp(ages_[i] / lifetimes_[i], 0.0f, 1.0f);   // lifetimes are at least kLifetimeMin: never a division by zero
        const float variation = 1.0f + settings_.sizeVariation * (2.0f * randoms_[i] - 1.0f);
        out.sizes[i] = settings_.sizeOverLife.Eval(t, 1.0f) * variation;
        out.colors[i] = settings_.colorOverLife.Eval(t);
        out.alphas[i] = settings_.alphaOverLife.Eval(t, 1.0f);
    }
}

void Emitter::Remove(std::size_t i)
{
    const std::size_t last = positions_.size() - 1;
    if (i != last) {
        positions_[i] = positions_[last]; velocities_[i] = velocities_[last];
        ages_[i] = ages_[last]; lifetimes_[i] = lifetimes_[last]; randoms_[i] = randoms_[last];
        if (last < ahead_.size()) ahead_[i] = ahead_[last];
        if (last < trailCounts_.size()) {
            const std::size_t points = static_cast<std::size_t>(settings_.trail.points);
            std::copy_n(trails_.begin() + static_cast<std::ptrdiff_t>(last * points), points, trails_.begin() + static_cast<std::ptrdiff_t>(i * points));
            trailCounts_[i] = trailCounts_[last];
        }
    }
    if (last < ahead_.size()) ahead_.pop_back();
    if (last < trailCounts_.size()) { trailCounts_.pop_back(); trails_.resize(trailCounts_.size() * static_cast<std::size_t>(settings_.trail.points)); }
    positions_.pop_back(); velocities_.pop_back(); ages_.pop_back(); lifetimes_.pop_back(); randoms_.pop_back();
}

void Emitter::Spawn()
{
    if (positions_.size() >= static_cast<std::size_t>(settings_.maxParticles)) { ++dropped_; return; }   // a dropped birth draws no numbers
    // THE ORDER OF THE DRAWS IS PART OF THE FILE FORMAT of a recorded effect: lifetime, jitter x, y, z, random. (tests/particles/particle_sim_tests.cpp pins it)
    const float lifetime = rng_.Range(settings_.lifetimeMin, settings_.lifetimeMax);
    const Float3& v = settings_.startVelocity;
    const Float3& j = settings_.velocityJitter;
    Float3 velocity;
    velocity.x = v.x + j.x * (2.0f * rng_.Next01() - 1.0f);
    velocity.y = v.y + j.y * (2.0f * rng_.Next01() - 1.0f);
    velocity.z = v.z + j.z * (2.0f * rng_.Next01() - 1.0f);
    const float random = rng_.Next01();

    // The shape (P2): the numbers it needs are drawn AFTER the five above, in this order: the position (Box: x, y, z; Cone: radius, angle; Line: along),
    // then, only if it launches (launchSpeedMax > 0): the direction (only if spreadDegrees > 0: how far from the axis, then the angle around it),
    // then the speed (only if min < max). A shape that has nothing to draw draws nothing, so effects made before P2 are unchanged.
    const ShapeSettings& sh = settings_.shape;
    const Float3& ay = shapeY_;   // the shape's frame in the world (the settings' axis and its local X and Z, turned by SetOrientation)
    Float3 position = origin_;
    switch (sh.type) {
    case ShapeType::Box: {
        const float ux = (rng_.Next01() - 0.5f) * sh.boxSize.x;
        const float uy = (rng_.Next01() - 0.5f) * sh.boxSize.y;
        const float uz = (rng_.Next01() - 0.5f) * sh.boxSize.z;
        position.x += shapeX_.x * ux + ay.x * uy + shapeZ_.x * uz;
        position.y += shapeX_.y * ux + ay.y * uy + shapeZ_.y * uz;
        position.z += shapeX_.z * ux + ay.z * uy + shapeZ_.z * uz;
        break; }
    case ShapeType::Cone: {
        const float r = sh.radius * std::sqrt(rng_.Next01());          // the square root makes the births even over the AREA, not crowded at the centre
        const float phi = 6.28318530717959f * rng_.Next01();
        const float ux = r * std::cos(phi), uz = r * std::sin(phi);
        position.x += shapeX_.x * ux + shapeZ_.x * uz;
        position.y += shapeX_.y * ux + shapeZ_.y * uz;
        position.z += shapeX_.z * ux + shapeZ_.z * uz;
        break; }
    case ShapeType::Line: {
        const float ux = (rng_.Next01() - 0.5f) * sh.length;
        position.x += shapeX_.x * ux; position.y += shapeX_.y * ux; position.z += shapeX_.z * ux;
        break; }
    case ShapeType::Point:
        break;
    }
    if (sh.launchSpeedMax > 0.0f) {
        Float3 dir = ay;
        if (sh.spreadDegrees > 0.0f) {
            // Even over the cap of the sphere that the cone cuts out: cos(angle from the axis) is spread evenly between cos(spread) and 1.
            const float cosMax = std::cos(sh.spreadDegrees * (3.14159265358979f / 180.0f));
            const float cosA = 1.0f + rng_.Next01() * (cosMax - 1.0f);
            const float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
            const float phi = 6.28318530717959f * rng_.Next01();
            const float cx = std::cos(phi) * sinA, cz = std::sin(phi) * sinA;
            dir = { ay.x * cosA + shapeX_.x * cx + shapeZ_.x * cz, ay.y * cosA + shapeX_.y * cx + shapeZ_.y * cz, ay.z * cosA + shapeX_.z * cx + shapeZ_.z * cz };
        }
        const float speed = sh.launchSpeedMax > sh.launchSpeedMin ? rng_.Range(sh.launchSpeedMin, sh.launchSpeedMax) : sh.launchSpeedMin;
        velocity.x += dir.x * speed; velocity.y += dir.y * speed; velocity.z += dir.z * speed;
    }

    positions_.push_back(position);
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
    if (!finished_ && !held_) {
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
    const float windPull = 1.0f - std::exp(-settings_.windInfluence * h);   // the share of the gap to the wind closed in one step; exactly 0 without influence
    const Float3& g = settings_.gravity;
    FitExtras();                                        // (for those just born)
    const bool touches = !ahead_.empty();
    for (std::size_t i = 0; i < positions_.size();) {
        ages_[i] += h;
        if (ages_[i] >= lifetimes_[i]) { Remove(i); continue; }   // the particle swapped into slot i has not been aged yet: look at slot i again
        Float3& v = velocities_[i];
        float vx = v.x + g.x * h, vy = v.y + g.y * h, vz = v.z + g.z * h;
        vx += (wind_.x - vx) * windPull; vy += (wind_.y - vy) * windPull; vz += (wind_.z - vz) * windPull;
        v.x = vx * keep; v.y = vy * keep; v.z = vz * keep;
        positions_[i].x += v.x * h;
        positions_[i].y += v.y * h;
        positions_[i].z += v.z * h;
        if (touches && ahead_[i].solid && Touch(i)) { Remove(i); continue; }
        ++i;
    }
    ++stepsRun_;
    if (!trailCounts_.empty() && stepsRun_ % static_cast<std::uint64_t>(TrailSteps()) == 0) KeepTrails();

    // 3. The clock, in whole steps.
    if (held_) return;
    ++ticks_;
    if (settings_.duration > 0.0f && ticks_ >= static_cast<std::uint64_t>(DurationTicks())) {
        if (settings_.loop) { ticks_ = 0; burstIndex_ = 0; }
        else finished_ = true;
    }
}

void Emitter::FitExtras()
{
    const std::size_t n = positions_.size();
    if (settings_.ground.on && solid_) ahead_.resize(n); else ahead_.clear();
    if (settings_.trail.seconds > 0.0f) {
        const std::size_t points = static_cast<std::size_t>(settings_.trail.points);
        for (std::size_t i = trailCounts_.size(); i < n; ++i) { trailCounts_.push_back(1); trails_.resize((i + 1) * points, positions_[i]); }      // (all of it where it was born)
    } else if (!trailCounts_.empty()) { trails_.clear(); trailCounts_.clear(); }
}

int Emitter::TrailSteps() const
{
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(settings_.trail.seconds) * kStepsPerSecond / (settings_.trail.points - 1))));
}

void Emitter::KeepTrails()
{
    const std::size_t points = static_cast<std::size_t>(settings_.trail.points);
    for (std::size_t i = 0; i < trailCounts_.size(); ++i) {
        Float3* own = trails_.data() + i * points;
        std::copy_backward(own, own + points - 1, own + points);
        own[0] = positions_[i];
        trailCounts_[i] = std::min(trailCounts_[i] + 1, settings_.trail.points);
    }
}

void Emitter::TrailOf(std::size_t i, std::vector<Float3>& out) const
{
    const std::size_t points = static_cast<std::size_t>(settings_.trail.points);
    out.assign(points + 1, positions_[i]);
    if (i >= trailCounts_.size()) return;                 // born since the last step
    const Float3* own = trails_.data() + i * points;
    const std::size_t count = static_cast<std::size_t>(trailCounts_[i]);
    for (std::size_t k = 0; k < points; ++k) out[k + 1] = own[std::min(k, count - 1)];
    if (count == points) {                                // its end moves up a little every step, not a whole point at a time
        const float gone = static_cast<float>(stepsRun_ % static_cast<std::uint64_t>(TrailSteps())) / static_cast<float>(TrailSteps());
        Float3& last = out[points];
        const Float3& before = out[points - 1];
        last = { last.x + (before.x - last.x) * gone, last.y + (before.y - last.y) * gone, last.z + (before.z - last.z) * gone };
    }
}

namespace {
constexpr float kLookSeconds = 0.1f;      // how far ahead a particle asks what is in its way
float Dot(const Float3& a, const Float3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
}  // namespace

void Emitter::LookAhead(float seconds)
{
    const float t = std::max(seconds, kLookSeconds);
    const Float3& g = settings_.gravity;
    const float room = 0.25f * settings_.render.size + 0.02f;
    for (std::size_t i = 0; i < positions_.size(); ++i) {
        Ahead& a = ahead_[i];
        if (ages_[i] < a.until) continue;
        a.until = ages_[i] + t - seconds * 0.5f;           // (whole frames: a little early rather than one too late)
        const Float3& p = positions_[i];
        const Float3& v = velocities_[i];
        Float3 way = { (v.x + g.x * t * 0.5f) * t, (v.y + g.y * t * 0.5f) * t, (v.z + g.z * t * 0.5f) * t };
        const float length = std::sqrt(Dot(way, way));
        if (length < 1e-6f) continue;                      // it lies still: what it lies on is still there
        const float more = (length + room) / length;       // and as far as it reaches itself
        a.solid = solid_(p, { p.x + way.x * more, p.y + way.y * more, p.z + way.z * more }, a.plane);
    }
}

bool Emitter::Touch(std::size_t i)
{
    const SolidPlane& s = ahead_[i].plane;
    Float3& p = positions_[i];
    const float reach = 0.25f * settings_.render.size * settings_.sizeOverLife.Eval(std::clamp(ages_[i] / lifetimes_[i], 0.0f, 1.0f), 1.0f);     // (most sprites are empty at their edge)
    const float in = reach - Dot({ p.x - s.point.x, p.y - s.point.y, p.z - s.point.z }, s.normal);
    if (in <= 0.0f) return false;
    if (settings_.ground.dies) return true;
    p = { p.x + s.normal.x * in, p.y + s.normal.y * in, p.z + s.normal.z * in };
    Float3& v = velocities_[i];
    const float into = Dot(v, s.normal);
    if (into >= 0.0f) return false;
    // what a step of gravity gives a thing that lies there does not make it hop
    const float out = -into > 0.25f ? -into * settings_.ground.bounce : 0.0f;
    // the friction of a touch: all of it for a knock, its share of a second for what slides along
    const float keep = -into > 0.25f ? 1.0f - settings_.ground.friction : std::pow(1.0f - settings_.ground.friction, 12.0f * static_cast<float>(kStepSeconds));
    v = { (v.x - s.normal.x * into) * keep + s.normal.x * out, (v.y - s.normal.y * into) * keep + s.normal.y * out, (v.z - s.normal.z * into) * keep + s.normal.z * out };
    if (out > 0.0f) ahead_[i].until = 0.0f;                 // it goes another way now
    return false;
}

void Emitter::Emit(int count)
{
    for (int n = std::min(count, settings_.maxParticles); n > 0; --n) Spawn();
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
    FitExtras();
    if (steps > 0 && !ahead_.empty()) LookAhead(static_cast<float>(steps * kStepSeconds));
    for (int s = 0; s < steps; ++s) Step();
}

}  // namespace DXEngine::Particles
