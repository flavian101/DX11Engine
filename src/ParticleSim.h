#pragma once
// The particle simulation core (roadmap P1). Pure: no Direct3D, no DirectXMath. Tests: tests/particle_sim_test.cpp.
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
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Particles {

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

    // One source of truth for the valid ranges: Clamp() enforces them, the editor sliders will use them.
    static constexpr int kMaxParticlesMin = 1, kMaxParticlesMax = 100000;
    static constexpr float kSpawnRateMax = 10000.0f;
    static constexpr float kDurationMax = 3600.0f;
    static constexpr int kBurstsMax = 32, kBurstCountMax = 100000;
    static constexpr float kLifetimeMin = 0.01f, kLifetimeMax = 600.0f;
    static constexpr float kSpeedMax = 1000.0f;     // limit of every velocity and jitter component
    static constexpr float kGravityMax = 1000.0f;   // limit of every gravity component
    static constexpr float kDragMax = 100.0f;

    // Puts every field in range. A number that is not finite (NaN, infinity) becomes the default of that field.
    void Clamp();
};

class Emitter {
public:
    explicit Emitter(const EmitterSettings& settings = EmitterSettings());

    // Changes the settings while running. A maxParticles below the living count removes the particles at the END of the arrays. The seed only applies at the next Reset.
    void SetSettings(const EmitterSettings& settings);
    const EmitterSettings& Settings() const { return settings_; }

    void SetOrigin(const Float3& origin) { origin_ = origin; }   // where particles are born (world space); a moving emitter leaves a trail
    const Float3& Origin() const { return origin_; }

    void Reset();                    // no particles, clock at 0, generator re-seeded: runs the same effect again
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
    void SkipPastBursts();           // burstIndex_ := the first burst that has not fired yet at the current tick

    EmitterSettings settings_;
    Float3 origin_;
    Rng rng_;
    std::vector<Float3> positions_, velocities_;
    std::vector<float> ages_, lifetimes_, randoms_;
    std::uint64_t ticks_ = 0;        // steps into the current cycle (integers: no drifting clock)
    double frameCarry_ = 0.0;        // simulated time that has not made a whole step yet
    double spawnCarry_ = 0.0;        // the fraction of a particle that has not been born yet
    std::size_t burstIndex_ = 0;
    std::uint64_t spawned_ = 0, dropped_ = 0, stepsRun_ = 0;
    bool finished_ = false;          // a non-looping cycle has run out
};

}  // namespace Particles
