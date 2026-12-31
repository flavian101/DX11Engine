// The particle emitter as a scene component (roadmap P3): ParticleSystem (what advances it), what a copy keeps, and ParticleExtraction (which
// emitters reach the GPU, from where, in which order). No GPU: the extraction produces plain arrays.
#include "particles/ParticleDemoEffects.h"
#include "renderer/Systems/ParticleExtraction.h"
#include "scene/ParticleSystem.h"
#include "scene/ComponentRegistry.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(double a, double b, double e = 1e-5) { return std::fabs(a - b) <= e; }

// An emitter that is easy to reason about: 100 particles a second that live 10 s and are never dropped (maxParticles is large).
struct Effect : ParticleEmitterComponent { ParticleEmitterRuntime runtime; };       // one without an entity
static Effect SteadyEmitter()
{
    Effect c;
    c.settings = Particles::EmitterSettings();
    c.settings.spawnRate = 100.0f;
    c.settings.lifetimeMin = c.settings.lifetimeMax = 10.0f;
    c.settings.startVelocity = { 0.0f, 0.0f, 0.0f };
    c.settings.gravity = { 0.0f, 0.0f, 0.0f };
    c.settings.maxParticles = 5000;
    return c;
}


// Runs 'seconds' of simulation as frames of 0.05 s (a real frame; one long frame would be cut by kMaxFrameSeconds, which TestAHitch... checks).
static void Advance(Effect& c, float seconds, DirectX::XMFLOAT3 at = { 0.0f, 0.0f, 0.0f })
{
    const int frames = static_cast<int>(std::lround(seconds / 0.05f));
    for (int i = 0; i < frames; ++i) ParticleSystem::UpdateEmitter(c, c.runtime, at, 0.05f);
}
static void AdvanceScene(Scene& scene, float seconds)
{
    const int frames = static_cast<int>(std::lround(seconds / 0.05f));
    for (int i = 0; i < frames; ++i) ParticleSystem::Update(scene, 0.05f);
}

// ------------------------------------------------------------------------------------------------ ParticleSystem
static void TestFirstUpdateBuildsTheEmitterAtTheEntity()
{
    Effect c = SteadyEmitter();
    CHECK(!c.runtime.emitter && ParticleSystem::AliveCount(c.runtime) == 0);
    Advance(c, 0.5f, { 1.0f, 2.0f, 3.0f });
    CHECK(c.runtime.emitter != nullptr);
    CHECK(ParticleSystem::AliveCount(c.runtime) == 50);                                      // 100 /s for half a second
    const Particles::Float3 o = c.runtime.emitter->Origin();
    CHECK(Near(o.x, 1.0) && Near(o.y, 2.0) && Near(o.z, 3.0));
    for (const Particles::Float3& p : c.runtime.emitter->Positions())                // born where the entity is
        CHECK(Near(p.x, 1.0) && Near(p.y, 2.0) && Near(p.z, 3.0));
}

static void TestPausedAndTimeScale()
{
    Effect a = SteadyEmitter(), b = SteadyEmitter(), frozen = SteadyEmitter();
    a.timeScale = 2.0f;
    frozen.playing = false;
    Advance(a, 0.25f);
    Advance(b, 0.5f);
    Advance(frozen, 1.0f);
    CHECK(ParticleSystem::AliveCount(a.runtime) == ParticleSystem::AliveCount(b.runtime));          // half a second at 2x = one second at 1x
    CHECK(ParticleSystem::AliveCount(frozen.runtime) == 0);                                  // paused: nothing is born
    frozen.playing = true;
    Advance(frozen, 0.5f);
    CHECK(ParticleSystem::AliveCount(frozen.runtime) == 50);                                 // and it goes on from where it stopped

    Effect still = SteadyEmitter();
    still.timeScale = 0.0f;
    Advance(still, 1.0f);
    CHECK(ParticleSystem::AliveCount(still.runtime) == 0);
}

static void TestAHitchDoesNotMakeAThousandParticles()
{
    Effect c = SteadyEmitter();
    ParticleSystem::UpdateEmitter(c, c.runtime, {}, 30.0f);                                     // a breakpoint
    CHECK(ParticleSystem::AliveCount(c.runtime) == static_cast<size_t>(100 * ParticleSystem::kMaxFrameSeconds));

    Effect bad = SteadyEmitter();
    ParticleSystem::UpdateEmitter(bad, bad.runtime, {}, std::numeric_limits<float>::quiet_NaN());
    ParticleSystem::UpdateEmitter(bad, bad.runtime, {}, -1.0f);
    ParticleSystem::UpdateEmitter(bad, bad.runtime, {}, std::numeric_limits<float>::infinity());   // inf is not finite: nothing happens, nothing breaks
    CHECK(ParticleSystem::AliveCount(bad.runtime) == 0);
}

static void TestSettingsChangeAppliesWithoutRestarting()
{
    Effect c = SteadyEmitter();
    Advance(c, 0.5f);
    const size_t before = ParticleSystem::AliveCount(c.runtime);
    c.settings.spawnRate = 200.0f;
    c.settings.seed = 999;                                                           // a seed only applies at a restart
    c.runtime.MarkChanged();
    Advance(c, 0.5f);
    CHECK(!c.runtime.settingsChanged);
    CHECK(ParticleSystem::AliveCount(c.runtime) == before + 100);                            // the old ones stayed, the new rate applied
    CHECK(c.runtime.emitter->Settings().spawnRate == 200.0f);

    // without MarkChanged an edit of the component is NOT seen (the contract: write, then MarkChanged)
    c.settings.spawnRate = 0.0f;
    Advance(c, 0.5f);
    CHECK(c.runtime.emitter->Settings().spawnRate == 200.0f);
}

static void TestRestart()
{
    Effect c = SteadyEmitter();
    Advance(c, 0.5f);
    CHECK(ParticleSystem::AliveCount(c.runtime) == 50);
    c.settings.spawnRate = 10.0f;
    c.runtime.Restart();
    Advance(c, 0.5f);
    CHECK(!c.runtime.restartRequested);
    CHECK(ParticleSystem::AliveCount(c.runtime) == 5);                                       // the old particles are gone, the new settings are in
    CHECK(c.runtime.emitter->Spawned() == 5);
}

static void TestACopyStartsWithoutParticles()
{
    Scene scene;
    Entity a = scene.CreateEntity("A"), b = scene.CreateEntity("B");
    a.Add<ParticleEmitterComponent>(SteadyEmitter());
    AdvanceScene(scene, 0.5f);
    ComponentRegistry::CopyValue<ParticleEmitterComponent>(scene, a.Id(), scene, b.Id());       // what Duplicate does
    CHECK(!b.Runtime<ParticleEmitterComponent>().emitter);                                      // its own simulation, from the start
    CHECK(b.Get<ParticleEmitterComponent>().settings.spawnRate == 100.0f && b.Get<ParticleEmitterComponent>().playing);
    AdvanceScene(scene, 0.25f);
    CHECK(ParticleSystem::AliveCount(b.Runtime<ParticleEmitterComponent>()) == 25 && ParticleSystem::AliveCount(a.Runtime<ParticleEmitterComponent>()) == 75);   // not the same Emitter
}

static void TestTheSceneUpdateFollowsTheTransformHierarchy()
{
    Scene scene;
    Entity parent = scene.CreateEntity("parent");
    Entity child = scene.CreateEntity("fire", parent);
    parent.Get<TransformComponent>().position = { 10.0f, 0.0f, 0.0f };
    child.Get<TransformComponent>().position = { 0.0f, 2.0f, 0.0f };
    child.Add<ParticleEmitterComponent>(SteadyEmitter());
    scene.CreateEntity("no emitter");                                                // entities without one are not touched

    TransformSystem::Update(scene);
    ParticleSystem::Update(scene, 0.1f);
    const ParticleEmitterComponent& c = child.Get<ParticleEmitterComponent>();
    CHECK(child.Runtime<ParticleEmitterComponent>().emitter && Near(child.Runtime<ParticleEmitterComponent>().emitter->Origin().x, 10.0) && Near(child.Runtime<ParticleEmitterComponent>().emitter->Origin().y, 2.0));
    CHECK(ParticleSystem::AliveCount(child.Runtime<ParticleEmitterComponent>()) == 10);
}

static void TestTheEmitterFollowsTheEntitysRotation()
{
    using namespace DirectX;
    Scene scene;
    Entity parent = scene.CreateEntity("parent");
    Entity fire = scene.CreateEntity("fire", parent);
    XMStoreFloat4(&parent.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(0.3f, 0.5f, XM_PIDIV2));   // turned about every axis
    parent.Get<TransformComponent>().scale = { 2.0f, 3.0f, 0.5f };                                                      // and scaled unevenly: scale must not matter
    Effect c = SteadyEmitter();
    c.settings.spawnRate = 0.0f;
    c.settings.bursts = { { 0.0f, 20 } };
    c.settings.shape.type = Particles::ShapeType::Point;
    c.settings.shape.launchSpeedMin = c.settings.shape.launchSpeedMax = 4.0f;
    fire.Add<ParticleEmitterComponent>(c);

    TransformSystem::Update(scene);
    ParticleSystem::Update(scene, 0.05f);
    const ParticleEmitterComponent& e = fire.Get<ParticleEmitterComponent>();
    CHECK(ParticleSystem::AliveCount(fire.Runtime<ParticleEmitterComponent>()) == 20);

    // the launch goes along the entity's own up in the world: row 1 of its world matrix, made unit length
    const XMFLOAT4X4& w = fire.Get<TransformComponent>().world;
    const XMVECTOR up = XMVector3Normalize(XMVectorSet(w._21, w._22, w._23, 0.0f));
    const XMVECTOR expected = XMVectorScale(up, 4.0f);
    CHECK(Near(XMVectorGetX(expected), 0.0) == false || Near(XMVectorGetY(expected), 4.0) == false);                 // it really is turned (not plain +Y)
    for (const Particles::Float3& v : fire.Runtime<ParticleEmitterComponent>().emitter->Velocities())
        CHECK(Near(v.x, XMVectorGetX(expected), 1e-3) && Near(v.y, XMVectorGetY(expected), 1e-3) && Near(v.z, XMVectorGetZ(expected), 1e-3));
    CHECK(Near(std::sqrt(fire.Runtime<ParticleEmitterComponent>().emitter->Velocities()[0].x * fire.Runtime<ParticleEmitterComponent>().emitter->Velocities()[0].x + fire.Runtime<ParticleEmitterComponent>().emitter->Velocities()[0].y * fire.Runtime<ParticleEmitterComponent>().emitter->Velocities()[0].y +
                         fire.Runtime<ParticleEmitterComponent>().emitter->Velocities()[0].z * fire.Runtime<ParticleEmitterComponent>().emitter->Velocities()[0].z), 4.0, 1e-3));   // the speed is the speed: scale did not stretch it

    // an emitter that is only moved (the position overload) is not turned
    Effect plain = SteadyEmitter();
    plain.settings.spawnRate = 0.0f;
    plain.settings.bursts = { { 0.0f, 5 } };
    plain.settings.shape.type = Particles::ShapeType::Point;
    plain.settings.shape.launchSpeedMin = plain.settings.shape.launchSpeedMax = 4.0f;
    ParticleSystem::UpdateEmitter(plain, plain.runtime, { 0.0f, 0.0f, 0.0f }, 0.05f);
    for (const Particles::Float3& v : plain.runtime.emitter->Velocities()) CHECK(Near(v.x, 0.0, 1e-4) && Near(v.y, 4.0, 1e-4) && Near(v.z, 0.0, 1e-4));
}


// ------------------------------------------------------------------------------------------------ the scene's wind
static void TestWindVelocityIsACompassHeading()
{
    SceneEnvironment e;
    DirectX::XMFLOAT3 w = e.WindVelocity();
    CHECK(w.x == 0.0f && w.y == 0.0f && w.z == 0.0f);                       // the default is still air
    e.windSpeed = 10.0f;
    w = e.WindVelocity();
    CHECK(Near(w.x, 0.0) && Near(w.y, 0.0) && Near(w.z, 10.0));            // heading 0: toward +Z
    e.windHeading = DirectX::XM_PIDIV2;
    w = e.WindVelocity();
    CHECK(Near(w.x, 10.0, 1e-4) && Near(w.z, 0.0, 1e-4));                  // 90 degrees: toward +X
    e.windHeading = DirectX::XM_PI;
    CHECK(Near(e.WindVelocity().z, -10.0, 1e-4));

    e.windSpeed = 1.0e9f;                                                    // absurd: capped
    CHECK(Near(std::sqrt(e.WindVelocity().x * e.WindVelocity().x + e.WindVelocity().z * e.WindVelocity().z), SceneEnvironment::kWindSpeedMax, 1e-2));
    e.windSpeed = std::numeric_limits<float>::quiet_NaN();                   // broken: still air, never NaN into the simulation
    CHECK(e.WindVelocity().x == 0.0f && e.WindVelocity().z == 0.0f);
    e.windSpeed = 5.0f; e.windHeading = std::numeric_limits<float>::infinity();
    CHECK(e.WindVelocity().x == 0.0f && e.WindVelocity().z == 0.0f);

    SceneEnvironment a, b;                                                   // a wind change is a change (undo, and the panel's "write back only if different")
    CHECK(a == b);
    b.windSpeed = 1.0f;
    CHECK(a != b);
    b = a; b.windHeading = 0.5f;
    CHECK(a != b);
}

static void TestTheScenesWindPushesTheParticles()
{
    Scene scene;
    SceneEnvironment breeze;
    breeze.windSpeed = 10.0f;
    breeze.windHeading = DirectX::XM_PIDIV2;                                 // toward +X
    scene.SetEnvironment(breeze);

    Entity windy = scene.CreateEntity("windy");
    ParticleEmitterComponent a = SteadyEmitter();
    a.settings.windInfluence = 5.0f;                                         // 1 - exp(-5 t): almost the whole wind after a second
    windy.Add<ParticleEmitterComponent>(a);
    Entity sheltered = scene.CreateEntity("sheltered");
    sheltered.Add<ParticleEmitterComponent>(SteadyEmitter());                // windInfluence 0: the wind does not reach it

    TransformSystem::Update(scene);
    AdvanceScene(scene, 1.5f);
    const Particles::Emitter& w = *windy.Runtime<ParticleEmitterComponent>().emitter;
    const Particles::Emitter& s = *sheltered.Runtime<ParticleEmitterComponent>().emitter;
    CHECK(w.Count() > 0 && s.Count() > 0);
    CHECK(Near(w.Wind().x, 10.0, 1e-4) && Near(w.Wind().z, 0.0, 1e-4));    // the emitter was handed the scene's wind
    CHECK(Near(s.Wind().x, 10.0, 1e-4));                                     // (everyone is handed it; the influence decides)
    const size_t oldest = 0;                                                 // born at the start: a second and a half in the wind
    CHECK(w.Velocities()[oldest].x > 9.5f && w.Velocities()[oldest].x <= 10.0f + 1e-3f);
    CHECK(Near(w.Velocities()[oldest].z, 0.0, 1e-3) && Near(w.Velocities()[oldest].y, 0.0, 1e-3));
    for (const Particles::Float3& v : s.Velocities()) CHECK(v.x == 0.0f && v.y == 0.0f && v.z == 0.0f);   // influence 0: untouched

    // the wind changes while it runs (the panel edits it): the next update uses the new one
    breeze.windHeading = 0.0f;
    scene.SetEnvironment(breeze);
    AdvanceScene(scene, 1.5f);
    CHECK(Near(w.Wind().x, 0.0, 1e-4) && Near(w.Wind().z, 10.0, 1e-4));
    CHECK(w.Velocities()[oldest].z > 9.0f);                                  // the old particles turn toward it too
}

// ------------------------------------------------------------------------------------------------ ParticleExtraction
static ExtractionCamera LookingDownZ(float x = 0.0f)
{
    using namespace DirectX;
    ExtractionCamera cam;
    cam.position = { x, 0.0f, 0.0f };
    XMStoreFloat4x4(&cam.view, XMMatrixLookToLH(XMVectorSet(x, 0.0f, 0.0f, 1.0f), XMVectorSet(0, 0, 1, 0), XMVectorSet(0, 1, 0, 0)));
    XMStoreFloat4x4(&cam.projection, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 100.0f));
    return cam;
}

static void TestCameraForward()
{
    using namespace DirectX;
    DirectX::XMFLOAT4X4 view;
    XMStoreFloat4x4(&view, XMMatrixLookToLH(XMVectorSet(5, 6, 7, 1), XMVectorSet(0, 0, 1, 0), XMVectorSet(0, 1, 0, 0)));
    Particles::Float3 f = ParticleExtraction::CameraForward(view);
    CHECK(Near(f.x, 0) && Near(f.y, 0) && Near(f.z, 1));

    XMStoreFloat4x4(&view, XMMatrixLookToLH(XMVectorSet(-3, 1, 2, 1), XMVector3Normalize(XMVectorSet(1, 0, 1, 0)), XMVectorSet(0, 1, 0, 0)));
    f = ParticleExtraction::CameraForward(view);                                     // a turned camera: still the way it looks, in the world
    CHECK(Near(f.x, std::sqrt(0.5)) && Near(f.y, 0) && Near(f.z, std::sqrt(0.5)));

    DirectX::XMFLOAT4X4 broken{};                                                    // all zero: no direction, +Z instead of NaN
    f = ParticleExtraction::CameraForward(broken);
    CHECK(Near(f.z, 1.0) && std::isfinite(f.x));
}

static Entity AddFire(Scene& scene, const char* name, DirectX::XMFLOAT3 at, Particles::ParticleBlend blend = Particles::ParticleBlend::Alpha)
{
    Entity e = scene.CreateEntity(name);
    e.Get<TransformComponent>().position = at;
    Effect c = SteadyEmitter();
    c.settings.render.blend = blend;
    c.settings.render.size = 1.0f;
    e.Add<ParticleEmitterComponent>(c);
    return e;
}

static void TestExtractionPacksVisibleEmitters()
{
    Scene scene;
    Entity front = AddFire(scene, "front", { 0.0f, 0.0f, 10.0f });
    AddFire(scene, "behind", { 0.0f, 0.0f, -10.0f });                                // behind the camera
    AddFire(scene, "far left", { -500.0f, 0.0f, 10.0f });                            // far outside the view
    TransformSystem::Update(scene);
    AdvanceScene(scene, 0.5f);

    ParticleExtraction extraction;
    ParticleBatch batch;
    RenderStatistics stats;
    extraction.Extract(scene, LookingDownZ(), batch, stats);
    CHECK(batch.draws.size() == 1);
    CHECK(batch.instances.size() == 50);
    CHECK(stats.particleEmitters == 1 && stats.particlesDrawn == 50 && stats.particlesDropped == 0);
    if (batch.draws.size() == 1)
    {
        CHECK(batch.draws[0].firstInstance == 0 && batch.draws[0].instanceCount == 50);
        CHECK(batch.draws[0].render == &front.Runtime<ParticleEmitterComponent>().emitter->Settings().render);   // the emitter's own settings, not a copy
        CHECK(Near(batch.draws[0].distance, 10.0, 0.5));
        CHECK(Near(batch.instances[0].position[2], 10.0));
        CHECK(Near(batch.instances[0].size, 1.0));
    }

    // the camera turns to the others: what was outside is now seen, what was inside is not
    batch.Clear();
    stats = RenderStatistics{};
    extraction.Extract(scene, LookingDownZ(-500.0f), batch, stats);
    CHECK(batch.draws.size() == 1 && batch.draws[0].render != nullptr);
    CHECK(batch.draws.size() == 1 && Near(batch.instances[0].position[0], -500.0));
}

static void TestExtractionOrdersEffectsFarToNear()
{
    Scene scene;
    AddFire(scene, "near", { 0.0f, 0.0f, 5.0f });
    AddFire(scene, "far", { 0.0f, 0.0f, 50.0f });
    AddFire(scene, "middle", { 0.0f, 0.0f, 20.0f }, Particles::ParticleBlend::Additive);
    TransformSystem::Update(scene);
    AdvanceScene(scene, 0.2f);

    ParticleExtraction extraction;
    ParticleBatch batch;
    RenderStatistics stats;
    extraction.Extract(scene, LookingDownZ(), batch, stats);
    CHECK(batch.draws.size() == 3);
    for (size_t i = 1; i < batch.draws.size(); ++i) CHECK(batch.draws[i - 1].distance >= batch.draws[i].distance);
    // the ranges tile the shared array: sorted by where they start, each begins where the last one ended (no gap, no overlap)
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    for (const ParticleDraw& d : batch.draws) ranges.push_back({ d.firstInstance, d.instanceCount });
    std::sort(ranges.begin(), ranges.end());
    uint32_t next = 0;
    for (const auto& r : ranges) { CHECK(r.first == next); next = r.first + r.second; }
    CHECK(next == batch.instances.size() && next == 60);
}

static void TestExtractionSkipsWhatHasNothingToDraw()
{
    Scene scene;
    Entity idle = AddFire(scene, "never ran", { 0.0f, 0.0f, 10.0f });               // no Update yet: no emitter, no particles
    Entity noParticles = AddFire(scene, "alive but empty", { 0.0f, 0.0f, 10.0f });
    noParticles.Get<ParticleEmitterComponent>().settings.spawnRate = 0.0f;
    TransformSystem::Update(scene);
    ParticleSystem::UpdateEmitter(noParticles.Get<ParticleEmitterComponent>(), noParticles.Runtime<ParticleEmitterComponent>(), { 0, 0, 10 }, 1.0f);

    ParticleExtraction extraction;
    ParticleBatch batch;
    RenderStatistics stats;
    batch.instances.resize(7);                                                       // 'out' is cleared first
    extraction.Extract(scene, LookingDownZ(), batch, stats);
    CHECK(batch.Empty() && batch.instances.empty());
    CHECK(stats.particleEmitters == 0 && stats.particlesDrawn == 0);
    (void)idle;
}

static void TestBufferCapacityGrowsInPowersOfTwo()
{
    CHECK(ParticleBufferCapacityFor(0) == kMinParticleCapacity);
    CHECK(ParticleBufferCapacityFor(kMinParticleCapacity) == kMinParticleCapacity);
    CHECK(ParticleBufferCapacityFor(kMinParticleCapacity + 1) == 2 * kMinParticleCapacity);
    CHECK(ParticleBufferCapacityFor(5000) == 8192);
    CHECK(ParticleBufferCapacityFor(0xFFFFFFFFu) == kMaxParticleInstances);          // never above the safety net
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "system: the first update builds the emitter at the entity", TestFirstUpdateBuildsTheEmitterAtTheEntity },
        { "system: pause and the preview speed",                       TestPausedAndTimeScale },
        { "system: a hitch or a bad delta makes no flood",             TestAHitchDoesNotMakeAThousandParticles },
        { "system: a settings change does not restart",                TestSettingsChangeAppliesWithoutRestarting },
        { "system: restart",                                           TestRestart },
        { "component: a copy starts without particles",                TestACopyStartsWithoutParticles },
        { "system: follows the transform hierarchy",                   TestTheSceneUpdateFollowsTheTransformHierarchy },
        { "system: the shape follows the entity's rotation",           TestTheEmitterFollowsTheEntitysRotation },
        { "wind: the compass heading and the limits",                 TestWindVelocityIsACompassHeading },
        { "wind: the scene's wind pushes the particles",              TestTheScenesWindPushesTheParticles },
        { "extraction: the camera's forward direction",                TestCameraForward },
        { "extraction: only visible emitters, from the right place",   TestExtractionPacksVisibleEmitters },
        { "extraction: far effects first, ranges tile the array",      TestExtractionOrdersEffectsFarToNear },
        { "extraction: nothing alive, nothing drawn",                  TestExtractionSkipsWhatHasNothingToDraw },
        { "instance buffer capacity",                                  TestBufferCapacityGrowsInPowersOfTwo },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll particle scene tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
