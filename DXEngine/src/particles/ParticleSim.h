#pragma once
// The particle simulation core (roadmap P1). Pure: no Direct3D, no DirectXMath. Tests: tests/particles/particle_sim_tests.cpp.
//
// THE IDEAS, in the order they depend on each other (lesson 74):
//
// 1. NOTHING HERE KNOWS WHAT FIRE IS. An emitter is numbers: how many particles are born per second (and in bursts), how long they live,
//    which way they start, what pulls on them. Fire, magic and the mist of a waterfall are different numbers for the same emitter (presets, P6).
//
// 2. A FIXED STEP. The world is simulated in steps of exactly 1/120 s (kStepsPerSecond), however long the frame was. A frame is a number of
//    whole steps plus a remainder that waits for the next frame. So the result depends on how much time passed, not on how it was cut into
//    frames: 1 s as 64 frames or as 16 frames gives the same particles, bit for bit. That is what makes the tests exact and a recorded effect
//    repeatable. (A frame length that is not a multiple of a step can still move a step from one frame to the next; the total never changes.)
//
// 3. SEEDED RANDOM NUMBERS. The emitter owns a PCG32 generator (integers only, so every platform gives the same numbers) and draws from it in
//    one fixed order per particle. Same seed and same settings: same effect. Change the ORDER of the draws and every saved effect changes, which
//    is why a golden test pins the first particles.
//
// 4. STRUCTURE OF ARRAYS. Positions in one array, velocities in another, ages in a third: the renderer (P3) can copy the arrays it needs straight
//    into a GPU buffer. The arrays hold exactly the living particles, packed. When a particle dies, the LAST one takes its slot, so the order of the
//    particles is not kept and nothing may depend on it (a particle's index can change whenever another one dies).
//
// 5. A FULL EMITTER DROPS, IT DOES NOT GROW. At maxParticles a birth is skipped and counted (Dropped()), so a runaway rate costs a bounded
//    amount of work and the number can be shown in the editor.
//
// 6. (P2) SHAPES, WIND AND LOOKS. A shape says WHERE a particle is born (a point, a box, the disc under a cone, a line) and in which direction it is
//    launched (inside a cone of any width around the shape's axis); the launch ADDS to the start velocity of P1. The scene's wind pulls a particle's
//    velocity toward the wind's velocity. Size, colour and alpha are curves of a particle's age / lifetime: they are not part of the simulation, they are
//    sampled from it once per frame (SampleAppearance) for the renderer. Everything defaults to "off", so an effect made with P1 only is unchanged
//    bit for bit. A shape draws only the random numbers it uses, AFTER the five of P1 (lifetime, jitter x y z, random).
#include "ParticleRenderSettings.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace DXEngine::Particles {

struct Float3 { float x = 0.0f, y = 0.0f, z = 0.0f; };

constexpr int kStepsPerSecond = 120;                                      // the fixed step: 1/120 s
constexpr double kStepSeconds = 1.0 / static_cast<double>(kStepsPerSecond);
constexpr int kMaxStepsPerUpdate = kStepsPerSecond;                       // a frame longer than 1 s of simulation drops the rest (a breakpoint, a hitch)

// PCG32 (M. O'Neill, pcg-random.org): 64 bits of state, 32 bits out, integers only. Seed(s) follows the reference `pcg32_srandom_r(s, 54)`.
class Rng {
public:
    explicit Rng(std::uint64_t seed = 1) { Seed(seed); }
    void Seed(std::uint64_t seed);
    std::uint32_t NextU32();
    float Next01();                                          // 24 random bits: every value is k / 2^24, in [0, 1)
    float Range(float lo, float hi) { return lo + (hi - lo) * Next01(); }
private:
    std::uint64_t state_ = 0, inc_ = 0;
};

// A group of particles born together: `count` of them when the emitter's clock reaches `time` (seconds from the start of a cycle).
struct Burst {
    float time = 0.0f;
    int count = 0;
};

// Where particles are born and which way they are launched. The shape lives in a frame made from `axis` (its local +Y): local X and Z are any two
// directions that make a right-handed frame with it, chosen the same way every time (for the default axis: local X = world X, local Z = world Z).
enum class ShapeType : int {
    Point = 0,   // born at the emitter's origin
    Box = 1,     // born anywhere inside a box of boxSize (x, y, z in the local frame) centred on the origin
    Cone = 2,    // born anywhere on the disc of `radius` that is the base of the cone, in the plane across the axis (the opening is `spreadDegrees`)
    Line = 3,    // born anywhere on a line of `length` along local X, centred on the origin
};

struct ShapeSettings {
    ShapeType type = ShapeType::Point;
    Float3 axis = { 0.0f, 1.0f, 0.0f };        // the shape's up and the centre of the launch cone; Clamp() makes it length 1 (a zero or broken axis becomes +Y)
    Float3 boxSize = { 1.0f, 1.0f, 1.0f };     // metres, full width in each local axis (Box only)
    float radius = 0.5f;                       // metres, the disc's radius (Cone only)
    float length = 1.0f;                       // metres (Line only)
    float spreadDegrees = 0.0f;                // half-angle of the launch cone around the axis: 0 = straight along it, 180 = in every direction
    float launchSpeedMin = 0.0f, launchSpeedMax = 0.0f;   // m/s along the launch direction, ADDED to startVelocity. 0 = the shape launches nothing (and draws nothing)
};

// A value that changes over a particle's life: keys at t = age / lifetime in [0, 1], straight lines between them, the first value before the first
// key and the last after the last. Two keys at the same t make a step. Clamp() keeps the keys sorted and in range.
struct CurveKey { float t = 0.0f; float value = 0.0f; };
struct Curve {
    std::vector<CurveKey> keys;
    static Curve Constant(float value) { Curve c; c.keys.push_back({ 0.0f, value }); return c; }
    float Eval(float t, float fallback) const;   // `fallback` only if there are no keys
};

struct ColorKey { float t = 0.0f; Float3 rgb = { 1.0f, 1.0f, 1.0f }; };   // linear colour; above 1 is allowed (additive fire is brighter than white)
struct Gradient {
    std::vector<ColorKey> keys;
    static Gradient Constant(const Float3& rgb) { Gradient g; g.keys.push_back({ 0.0f, rgb }); return g; }
    Float3 Eval(float t) const;                  // white if there are no keys
};

// What is solid stops them: they bounce off it, slide and come to rest, or are gone.
struct GroundSettings {
    bool on = false;
    float bounce = 0.4f;     // 0..1: how much of the speed into the surface comes back out
    float friction = 0.3f;   // 0..1: how much of the speed along it is lost at each touch
    bool dies = false;       // gone at the first touch (rain, snow)
};

// Each particle draws a ribbon where it has just been: a spark, a shooting star. Narrower and fainter towards its end.
struct TrailSettings {
    float seconds = 0.0f;    // how long ago its end was where it is; 0 = none
    float width = 0.4f;      // at the particle, as a part of the particle's size
    int points = 8;          // corners of its curve: more for what turns quickly
};

// A flat piece of something solid that a particle is about to meet: a point of it and the way it faces (length 1).
struct SolidPlane { Float3 point, normal = { 0.0f, 1.0f, 0.0f }; };
// Asked for the way of a particle, from one point to another: is there something solid between them?
using SolidQuery = std::function<bool(const Float3& from, const Float3& to, SolidPlane& hit)>;

// The scene's wind (WindSettings: a direction in degrees, 0 = +X and 90 = +Z, the way it blows TOWARD, and a speed in m/s) as a velocity in m/s.
Float3 WindVelocity(float directionDegrees, float speed);

struct EmitterSettings {
    // --- how many, and when ---
    int maxParticles = 1000;           // the most that live at once; more births are dropped
    std::uint32_t seed = 1;
    float spawnRate = 10.0f;           // particles per second, spread evenly (a fraction carries over to the next step)
    std::vector<Burst> bursts;         // at most kBurstsMax, sorted by time by Clamp()
    float duration = 0.0f;             // seconds an emitting cycle lasts; 0 = endless
    bool loop = true;                  // after `duration`: start the cycle again (bursts fire again) or stop emitting. Ignored when duration is 0

    // --- how long, and how fast they start (all in metres and seconds) ---
    float lifetimeMin = 1.0f, lifetimeMax = 2.0f;   // each particle lives a random time in this range
    Float3 startVelocity = { 0.0f, 1.0f, 0.0f };    // m/s, world space
    Float3 velocityJitter = { 0.0f, 0.0f, 0.0f };   // half-width of a random offset added to the start velocity, per axis (m/s)

    // --- what pulls on them ---
    Float3 gravity = { 0.0f, -9.81f, 0.0f };        // m/s^2, world space (fire wants it positive: hot air rises)
    float drag = 0.0f;                              // 1/s: the velocity shrinks by exp(-drag * dt); 0 = none
    float windInfluence = 0.0f;                     // 1/s: how fast the velocity is pulled toward the wind's (Emitter::SetWind); 0 = the wind does not touch it

    // --- where they are born, and how they look over their life (P2) ---
    ShapeSettings shape;
    Curve sizeOverLife = Curve::Constant(1.0f);                    // a size multiplier (the renderer decides what size 1 is)
    Gradient colorOverLife = Gradient::Constant({ 1.0f, 1.0f, 1.0f });
    Curve alphaOverLife = Curve::Constant(1.0f);
    float sizeVariation = 0.0f;                     // 0..1: each particle's size is scaled by 1 +- this, picked with its own random number

    GroundSettings ground;
    TrailSettings trail;

    // --- how it is drawn (P3): blend, sort, sprite, flipbook, size. ParticleRenderSettings.h ---
    ParticleRenderSettings render;

    // One source of truth for the valid ranges: Clamp() enforces them, the editor sliders will use them.
    static constexpr int kMaxParticlesMin = 1, kMaxParticlesMax = 100000;
    static constexpr float kSpawnRateMax = 10000.0f;
    static constexpr float kDurationMax = 3600.0f;
    static constexpr int kBurstsMax = 32, kBurstCountMax = 100000;
    static constexpr float kLifetimeMin = 0.01f, kLifetimeMax = 600.0f;
    static constexpr float kSpeedMax = 1000.0f;     // limit of every velocity and jitter component
    static constexpr float kGravityMax = 1000.0f;   // limit of every gravity component
    static constexpr float kDragMax = 100.0f;
    static constexpr float kWindInfluenceMax = 100.0f;
    static constexpr float kWindMax = 200.0f;                   // limit of every component of the wind velocity (m/s)
    static constexpr float kShapeSizeMax = 10000.0f;            // limit of boxSize, radius and length (metres)
    static constexpr float kSpreadMax = 180.0f;
    static constexpr int kCurveKeysMax = 16;
    static constexpr float kSizeMax = 1000.0f;                  // limit of a size curve's values
    static constexpr float kColorMax = 64.0f;                   // limit of a colour component
    static constexpr float kTrailSecondsMax = 10.0f;
    static constexpr int kTrailPointsMin = 2, kTrailPointsMax = 32;

    // Puts every field in range. A number that is not finite (NaN, infinity) becomes the default of that field.
    void Clamp();
};

// What the renderer needs per particle, worked out from the simulation by SampleAppearance (derived data: nothing here feeds back into the simulation).
struct Appearance {
    std::vector<float> sizes;
    std::vector<Float3> colors;
    std::vector<float> alphas;
};

class Emitter {
public:
    explicit Emitter(const EmitterSettings& settings = EmitterSettings());

    // Changes the settings while running. A maxParticles below the living count removes the particles at the END of the arrays. The seed only applies at the next Reset.
    void SetSettings(const EmitterSettings& settings);
    const EmitterSettings& Settings() const { return settings_; }

    void SetOrigin(const Float3& origin) { origin_ = origin; }   // where particles are born (world space); a moving emitter leaves a trail
    const Float3& Origin() const { return origin_; }

    // The entity's rotation: where its local X ('right') and Y ('up') point in the world. It turns the SHAPE (the axis a cone launches along, and the
    // box, disc or line around it) into the world; it does NOT turn the start velocity, the gravity or the wind, which are world-space numbers (smoke
    // still rises, and fire still rises, however the campfire is turned). The vectors need not be unit length or exactly perpendicular (a scaled
    // entity): 'up' is kept, 'right' is made perpendicular to it and Z follows. A broken vector (zero, NaN) means no rotation. Only particles born
    // AFTER the call are affected. The default is no rotation.
    void SetOrientation(const Float3& right, const Float3& up);
    // The shape's axis in the world (the settings' axis turned by the orientation): the way a cone launches, what the editor draws.
    const Float3& WorldShapeAxis() const { return shapeY_; }

    // The scene's wind as a velocity in m/s (world space), pushed in by the scene; a number that is not finite is taken as 0. It only acts when
    // settings.windInfluence > 0: each step the velocity moves toward it by the share 1 - exp(-windInfluence * dt), the same at any step size.
    void SetWind(const Float3& windVelocity);
    const Float3& Wind() const { return wind_; }

    // What is solid (GroundSettings::on). Empty: nothing is. Each particle asks ten times a second for the way it will go until then, not at every step.
    void SetSolid(SolidQuery solid) { solid_ = std::move(solid); }

    // Held: nothing is born and the cycle stands still; what lives goes on. Letting go starts the cycle from its beginning (bursts and all).
    void Hold(bool held);
    bool IsHeld() const { return held_; }

    // The ribbon of particle i, from where it is now to its end: settings.trail.points + 1 places (a young one repeats its last). Only with trail.seconds > 0.
    void TrailOf(std::size_t i, std::vector<Float3>& out) const;

    // Size, colour and alpha of every living particle right now (t = age / lifetime): the buffers are resized and reused, so call it once a frame.
    void SampleAppearance(Appearance& out) const;

    void Reset();                    // no particles, clock at 0, generator re-seeded: runs the same effect again
    void Emit(int count);            // 'count' more are born at once, here and now, whatever the cycle does (a footstep's dust); those that live go on
    void Update(float dt);           // advance by dt seconds (ignored unless dt is finite and > 0)

    // The living particles, packed: Count() entries in each array.
    std::size_t Count() const { return positions_.size(); }
    const std::vector<Float3>& Positions() const { return positions_; }
    const std::vector<Float3>& Velocities() const { return velocities_; }
    const std::vector<float>& Ages() const { return ages_; }          // seconds since birth, always < the particle's lifetime
    const std::vector<float>& Lifetimes() const { return lifetimes_; }
    const std::vector<float>& Randoms() const { return randoms_; }    // one fixed random number in [0, 1) per particle, for variation (curves, flipbook offset, P2)

    double Time() const { return static_cast<double>(ticks_) * kStepSeconds; }   // seconds into the current cycle
    bool Emitting() const;           // false once a non-looping cycle has ended
    bool IsFinished() const { return !Emitting() && Count() == 0; }
    std::uint64_t Spawned() const { return spawned_; }    // births since Reset
    std::uint64_t Dropped() const { return dropped_; }    // births skipped because the emitter was full
    std::uint64_t StepsRun() const { return stepsRun_; }  // fixed steps simulated since Reset

private:
    void Step();                     // exactly one fixed step: births, then ageing and moving
    void Spawn();
    void Remove(std::size_t i);
    int DurationTicks() const;
    long long BurstTick(const Burst& b) const;
    void UpdateBasis();              // the shape's local X and Z from its axis
    void LookAhead(float seconds);   // asks 'solid_' for the particles whose last answer has run out
    bool Touch(std::size_t i);       // back out of what it has gone into; true: that was its end
    void KeepTrails();               // where every particle is, into its trail
    void FitExtras();                // the arrays that only some emitters need, as long as the others
    int TrailSteps() const;          // steps from one point of a trail to the next
    void SkipPastBursts();           // burstIndex_ := the first burst that has not fired yet at the current tick

    EmitterSettings settings_;
    Float3 origin_;
    Float3 wind_;
    Float3 basisX_ = { 1.0f, 0.0f, 0.0f }, basisZ_ = { 0.0f, 0.0f, 1.0f };   // the shape's local X and Z (local Y is settings_.shape.axis)
    Float3 rotX_ = { 1.0f, 0.0f, 0.0f }, rotY_ = { 0.0f, 1.0f, 0.0f }, rotZ_ = { 0.0f, 0.0f, 1.0f };   // the entity's rotation: its X, Y, Z in the world (a rotation matrix's columns)
    Float3 shapeX_ = { 1.0f, 0.0f, 0.0f }, shapeY_ = { 0.0f, 1.0f, 0.0f }, shapeZ_ = { 0.0f, 0.0f, 1.0f };   // the shape's frame in the WORLD: what births and launches use
    Rng rng_;
    std::vector<Float3> positions_, velocities_;
    std::vector<float> ages_, lifetimes_, randoms_;
    struct Ahead { SolidPlane plane; float until = 0.0f; bool solid = false; };      // until: the age at which it asks again
    std::vector<Ahead> ahead_;             // only with settings_.ground.on
    std::vector<Float3> trails_;           // only with a trail: settings_.trail.points places for each particle, the newest first
    std::vector<int> trailCounts_;         // how many of them it has been at
    SolidQuery solid_;
    bool held_ = false;
    std::uint64_t ticks_ = 0;        // steps into the current cycle (integers: no drifting clock)
    double frameCarry_ = 0.0;        // simulated time that has not made a whole step yet
    double spawnCarry_ = 0.0;        // the fraction of a particle that has not been born yet
    std::size_t burstIndex_ = 0;
    std::uint64_t spawned_ = 0, dropped_ = 0, stepsRun_ = 0;
    bool finished_ = false;          // a non-looping cycle has run out
};

}  // namespace DXEngine::Particles
