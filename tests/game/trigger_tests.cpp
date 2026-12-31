// Areas that notice who enters and leaves (physics/TriggerComponent, physics/Triggers), and a Mover that waits for one: a door that opens when
// somebody comes near, stays, and shuts again. No GPU, no window.
#include "audio/SoundComponents.h"
#include "game/BuiltinComponents.h"
#include "game/GameSystems.h"
#include "physics/Triggers.h"
#include "physics/ScenePhysics.h"
#include "physics/TriggerComponent.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/Scene.h"
#include "scene/SceneDoorComponent.h"
#include "scene/TransformSystem.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/AnimationStates.h"
#include "scene/keyframes/KeyframesComponent.h"
#include "scene/path/PathComponent.h"
#include "ui/ScreenComponents.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

static Entity Somebody(Scene& scene, const XMFLOAT3& at, const char* name = "somebody")
{
    Entity e = scene.CreateEntity(name);
    e.Add<CharacterControllerComponent>();
    e.Get<TransformComponent>().position = at;
    return e;
}

static Entity Area(Scene& scene, const XMFLOAT3& at, ColliderShape shape = ColliderShape::Box, Entity parent = {})
{
    Entity e = parent.IsValid() ? scene.CreateEntity("area", parent) : scene.CreateEntity("area");
    e.Get<TransformComponent>().position = at;
    e.Add<TriggerComponent>().shape = shape;
    return e;
}

static const TriggerRuntime& Of(Entity area) { return area.Runtime<TriggerComponent>(); }

static void TestWhereItReaches()
{
    Scene scene;
    Entity who = Somebody(scene, { 0, 0, 0 });                 // 0.3 m round, 1.8 m high
    Entity area = Area(scene, { 0, 0, 0 });
    TriggerWatch watch;
    const auto in = [&](const XMFLOAT3& feet)
    {
        watch.Reset(scene);
        who.Get<TransformComponent>().position = feet;
        watch.Update(scene);
        return !Of(area).inside.empty();
    };
    TriggerComponent& t = area.Get<TriggerComponent>();
    TransformComponent& at = area.Get<TransformComponent>();
    // a box of 2 m that stands on the entity
    CHECK(in({ 0, 0, 0 }) && in({ 1.28f, 0, 0 }) && !in({ 1.33f, 0, 0 }) && in({ 0, 1.98f, 0 }) && !in({ 0, 2.03f, 0 }) && in({ 0, -1.78f, 0 }) && !in({ 0, -1.83f, 0 }));
    // larger, turned, elsewhere, under a parent
    at.scale = { 3, 1, 1 };
    CHECK(in({ 3.28f, 0, 0 }) && !in({ 0, 0, 1.33f }));
    at.SetEulerDegrees(0, 90, 0);
    CHECK(in({ 0, 0, 3.28f }) && !in({ 1.33f, 0, 0 }));
    Entity parent = scene.CreateEntity("parent");
    parent.Get<TransformComponent>().position = { 100, 5, 0 };
    scene.SetParent(area, parent);
    CHECK(in({ 100, 5, 3.28f }) && !in({ 0, 0, 0 }));
    scene.SetParent(area, Entity());
    at.scale = { 1, 1, 1 }; at.SetEulerDegrees(0, 0, 0);

    t.shape = ColliderShape::Sphere; t.offset = { 0, 0, 0 }; t.radius = 4.0f;
    CHECK(in({ 0, 0, 0 }) && in({ 0, 3.9f, 0 }) && in({ 4.2f, -0.9f, 0 }) && !in({ 4.35f, -0.9f, 0 }) && !in({ 3.6f, 2.8f, 0 }));      // round, not a box
    t.shape = ColliderShape::Capsule; t.radius = 1.0f; t.height = 6.0f;
    CHECK(in({ 0, 2.9f, 0 }) && !in({ 0, 3.1f, 0 }) && in({ 1.25f, 0, 0 }) && !in({ 1.35f, 0, 0 }));
    // a small one inside a large body, and one without a size
    t.shape = ColliderShape::Box; t.offset = { 0, 0.9f, 0 }; t.size = { 0.05f, 0.05f, 0.05f };
    CHECK(in({ 0, 0, 0 }) && in({ 0.3f, 0, 0 }) && !in({ 0.4f, 0, 0 }));
    at.scale = { 0, 1, 1 };
    CHECK(!in({ 0, 0, 0 }));
}

static void TestEnteredAndLeft()
{
    Scene scene;
    Entity area = Area(scene, { 0, 0, 0 }), one = Somebody(scene, { -5, 0, 0 }), two = Somebody(scene, { 0.5f, 0, 0 }, "two");
    TriggerWatch watch;
    watch.Reset(scene);
    const auto frame = [&](float x) { one.Get<TransformComponent>().position.x = x; watch.Update(scene); };
    const auto only = [](const std::vector<entt::entity>& list, Entity e) { return list.size() == 1 && list[0] == e.Id(); };

    frame(-5.0f);                                              // somebody who starts in it enters it
    CHECK(only(Of(area).inside, two) && only(Of(area).entered, two) && Of(area).left.empty());
    frame(-4.9f);
    CHECK(only(Of(area).inside, two) && Of(area).entered.empty() && Of(area).left.empty());
    int entered = 0, left = 0;
    for (float x = -4.9f; x < 5.0f; x += 0.1f) { frame(x); entered += only(Of(area).entered, one); left += only(Of(area).left, one); if (x > -1.0f && x < 1.0f) CHECK(Of(area).inside.size() == 2); }
    CHECK(entered == 1 && left == 1 && only(Of(area).inside, two));

    // the ways of not being there any more
    frame(0.0f);
    CHECK(only(Of(area).entered, one));
    const entt::entity gone = one.Id();
    scene.DestroyEntity(one);
    watch.Update(scene);
    CHECK(Of(area).left == std::vector<entt::entity>{ gone } && only(Of(area).inside, two));
    two.Remove<CharacterControllerComponent>();
    watch.Update(scene);
    CHECK(only(Of(area).left, two) && Of(area).inside.empty());
    watch.Update(scene);
    CHECK(Of(area).left.empty());

    // the game ends: nothing is left standing in it
    two.Add<CharacterControllerComponent>();
    watch.Update(scene);
    CHECK(!Of(area).inside.empty());
    Entity copy = scene.CreateEntity("Copy");
    ComponentRegistry::CopyValue<TriggerComponent>(scene, area.Id(), scene, copy.Id());
    CHECK(copy.Has<TriggerComponent>() && copy.Runtime<TriggerComponent>().inside.empty());
    watch.Reset(scene);
    CHECK(Of(area).inside.empty() && Of(area).entered.empty());
}

static void TestQuickAndCarried()
{
    Scene scene;
    Entity gate = Area(scene, { 0, 0, 0 });
    gate.Get<TriggerComponent>().size = { 0.05f, 3, 3 };         // thinner than one goes in a frame
    Entity who = Somebody(scene, { -1.2f, 0, 0 });
    Entity carried = Area(scene, { 0, 0, 0 }, ColliderShape::Sphere, who);      // an area it has round itself
    TriggerWatch watch;
    watch.Reset(scene);
    watch.Update(scene);
    who.Get<TransformComponent>().position.x = 1.2f;
    watch.Update(scene);
    CHECK(Of(gate).inside.empty() && Of(gate).entered.size() == 1 && Of(gate).left.size() == 1);
    watch.Update(scene);
    CHECK(Of(gate).entered.empty() && Of(gate).left.empty());
    who.Get<TransformComponent>().position.x = -30.0f;           // put elsewhere: it was not in between
    watch.Update(scene);
    CHECK(Of(gate).entered.empty());
    CHECK(Of(carried).inside.empty());
    Entity other = Somebody(scene, { -30.5f, 0, 0 }, "other");
    watch.Update(scene);
    CHECK(Of(carried).inside.size() == 1 && Of(carried).inside[0] == other.Id());
}

static void TestAMoverThatWaits()
{
    Scene scene;
    Entity area = Area(scene, { 0, 0, 0 }), who = Somebody(scene, { 10, 0, 0 });
    const auto door = [&](bool back, float metres)
    {
        Entity e = scene.CreateEntity("door");
        MoverComponent m;
        m.offset = { metres, 0, 0 }; m.duration = 1.0f; m.smooth = false; m.pingPong = back; m.trigger = scene.GetUuid(area); m.stay = 0.5f;
        e.Add<MoverComponent>(m);
        return e;
    };
    Entity left = door(true, -1.0f), right = door(true, 1.0f), once = door(false, 1.0f), lost = door(true, 1.0f);
    lost.Get<MoverComponent>().trigger = Uuid::Generate();
    GameRuntime game;
    game.Add(GameSystems::MakeMoverSystem());
    game.Add(GameSystems::MakeTriggerSystem());
    CHECK(game.Start(scene));
    const auto run = [&](float seconds) { for (int i = 0; i < static_cast<int>(std::lround(seconds * 20.0f)); ++i) game.Update(scene, 0.05f); };
    const auto x = [](Entity e) { return e.Get<TransformComponent>().position.x; };
    run(2.0f);
    CHECK(x(left) == 0.0f && x(right) == 0.0f && x(once) == 0.0f);
    who.Get<TransformComponent>().position.x = 0.0f;
    run(0.55f);                                                  // (seen at the end of the first frame)
    CHECK(Near(x(right), 0.5f) && Near(x(left), -0.5f) && Near(x(once), 0.5f));
    run(3.0f);                                                   // there, and waiting, for as long as somebody is
    CHECK(Near(x(right), 1.0f) && Near(x(left), -1.0f));
    who.Get<TransformComponent>().position.x = 10.0f;
    run(0.45f);
    CHECK(Near(x(right), 1.0f));                                 // stays half a second
    run(0.55f);
    const float half = x(right);
    CHECK(half > 0.4f && half < 0.6f);
    who.Get<TransformComponent>().position.x = 0.0f;             // back again: it turns round where it is, without a jump
    float before = half;
    for (int i = 0; i < 4; ++i) { run(0.05f); CHECK(std::fabs(x(right) - before) < 0.051f); before = x(right); }
    CHECK(before > half);
    who.Get<TransformComponent>().position.x = 10.0f;
    run(4.0f);
    CHECK(x(right) == 0.0f && x(left) == 0.0f && Near(x(once), 1.0f) && x(lost) == 0.0f);

    // at once
    right.Get<MoverComponent>().duration = 0.0f;
    who.Get<TransformComponent>().position.x = 0.0f;
    run(0.1f);
    CHECK(x(right) == 1.0f);
    game.Stop(scene);
    CHECK(Of(area).inside.empty());
}

// The whole of it: a wall with a door in it, and somebody who walks at it with the keys.
static void TestThroughTheDoor()
{
    for (const bool opens : { false, true })
    {
        Scene scene;
        const auto cube = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
        const auto block = [&](const char* name, const XMFLOAT3& at, const XMFLOAT3& size)
        {
            Entity e = scene.CreateEntity(name);
            e.Get<TransformComponent>().position = at;
            e.Get<TransformComponent>().scale = size;
            e.Add<MeshRendererComponent>().mesh = cube;
            e.Add<ColliderComponent>();
            return e;
        };
        block("floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
        block("wall", { -5.6f, 1.5f, 0 }, { 10, 3, 0.4f });
        block("wall", { 5.6f, 1.5f, 0 }, { 10, 3, 0.4f });
        Entity door = block("door", { 0, 1.5f, 0 }, { 1.2f, 3, 0.2f });
        Entity area = Area(scene, { 0, 0, 0 });
        area.Get<TriggerComponent>().size = { 2, 2, 5 };
        MoverComponent slide;
        slide.offset = { 0, 3.2f, 0 }; slide.duration = 0.5f;
        slide.trigger = opens ? scene.GetUuid(area) : Uuid::Generate();
        door.Add<MoverComponent>(slide);
        Entity who = Somebody(scene, { 0, 0, -6 });

        GameRuntime game;
        PlayerInput keys;
        keys.moveZ = 1.0f;
        GameSystems::RegisterBuiltIn(game, [&] { return keys; });
        int entered = 0, left = 0;
        struct Counter final : IGameSystem                       // a game's own system, after the built-in ones
        {
            Entity area; int& entered; int& left;
            Counter(Entity a, int& e, int& l) : area(a), entered(e), left(l) {}
            void OnUpdate(Scene&, float) override { entered += static_cast<int>(Of(area).entered.size()); left += static_cast<int>(Of(area).left.size()); }
        };
        game.Add(std::make_unique<Counter>(area, entered, left));
        CHECK(game.Start(scene));
        float opened = 0.0f;
        for (int i = 0; i < 240; ++i) { CHECK(game.Update(scene, 1.0f / 60.0f)); opened = std::max(opened, door.Get<TransformComponent>().position.y); }     // four seconds
        const float z = who.Get<TransformComponent>().position.z;
        CHECK(opens ? z > 5.0f && opened > 4.6f : z < -0.3f && z > -0.6f && opened == 1.5f);
        CHECK(entered == 1 && left == (opens ? 1 : 0));
        for (int i = 0; i < 120; ++i) game.Update(scene, 1.0f / 60.0f);
        CHECK(Near(door.Get<TransformComponent>().position.y, 1.5f));               // shut again behind them
        game.Stop(scene);
    }
}

static void TestManyCostLittle()
{
    Scene scene;
    for (int i = 0; i < 1000; ++i) Area(scene, { static_cast<float>(i % 40) * 5.0f, 0, static_cast<float>(i / 40) * 5.0f });
    Entity who = Somebody(scene, { 0, 0, 0 });
    TriggerWatch watch;
    watch.Reset(scene);
    CHECK(!ScenePhysics::Needed(scene) || who.Has<CharacterControllerComponent>());
    int entered = 0;
    const auto start = std::chrono::steady_clock::now();
    constexpr int kFrames = 2000;
    for (int i = 0; i < kFrames; ++i)
    {
        who.Get<TransformComponent>().position.x = i * 0.1f;
        watch.Update(scene);
        for (auto [id, t] : scene.Registry().view<TriggerComponent>().each()) entered += static_cast<int>(RuntimeOf<TriggerComponent>(scene.Registry(), id).entered.size());
    }
    CHECK(entered == 40);
    std::printf("  1000 areas, one character: %.3f ms a frame\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kFrames);
    // an area alone asks for no physics
    who.Remove<CharacterControllerComponent>();
    CHECK(!ScenePhysics::Needed(scene));
}

static void TestParticlesThatWait()
{
    Scene scene;
    Entity area = Area(scene, { 0, 0, 0 });
    Entity who = Somebody(scene, { 10, 0, 0 });
    who.Remove<CharacterControllerComponent>();
    who.Add<CharacterControllerComponent>().gravity = 0.0f;
    const auto effect = [&](bool waits, bool goesOn)
    {
        Entity e = scene.CreateEntity("effect");
        ParticleEmitterComponent p;
        p.settings.spawnRate = 60.0f;
        p.settings.lifetimeMin = p.settings.lifetimeMax = 0.2f;
        if (waits) p.trigger = scene.GetUuid(area);
        p.goesOn = goesOn;
        e.Add<ParticleEmitterComponent>(p);
        return e;
    };
    Entity always = effect(false, false), inside = effect(true, false), after = effect(true, true);
    Entity linked = effect(false, false);
    const auto alive = [](Entity e) { return ParticleSystem::AliveCount(e.Runtime<ParticleEmitterComponent>()); };
    GameRuntime game;
    const auto run = [&](int frames) { for (int i = 0; i < frames; ++i) { game.Update(scene, 1.0f / 60.0f); ParticleSystem::Update(scene, 1.0f / 60.0f); } };
    TransformSystem::Update(scene);
    for (int i = 0; i < 30; ++i) ParticleSystem::Update(scene, 1.0f / 60.0f);
    CHECK(alive(inside) > 5);                                  // the editor shows it, with nobody there
    GameSystems::RegisterBuiltIn(game);
    CHECK(game.Start(scene));
    run(20);
    CHECK(alive(always) > 5 && alive(inside) == 0 && alive(after) == 0);
    who.Get<TransformComponent>().position = { 0, 0, 0 };
    run(20);
    CHECK(alive(inside) > 5 && alive(after) > 5);
    who.Get<TransformComponent>().position = { 10, 0, 0 };
    run(20);
    CHECK(alive(always) > 5 && alive(inside) == 0 && alive(after) > 5);
    who.Get<TransformComponent>().position = { 0, 0, 0 };
    run(20);
    CHECK(alive(inside) > 5);
    who.Get<TransformComponent>().position = { 10, 0, 0 };
    game.Stop(scene);
    for (int i = 0; i < 30; ++i) ParticleSystem::Update(scene, 1.0f / 60.0f);
    CHECK(alive(inside) > 5);                                  // the editor's again
    // copied together with its area it waits for the copy
    Entity other = Area(scene, { 50, 0, 0 });
    Triggers::Copied(scene, { { area, other }, { inside, linked } });
    CHECK(linked.Get<ParticleEmitterComponent>().trigger.IsNull());
    linked.Get<ParticleEmitterComponent>().trigger = scene.GetUuid(area);
    Triggers::Copied(scene, { { area, other }, { inside, linked } });
    CHECK(linked.Get<ParticleEmitterComponent>().trigger == scene.GetUuid(other));
}

// Who waits for a Trigger, whatever it waits with (the Inspector says it)
static void TestWhoWaits()
{
    Scene scene;
    Entity area = Area(scene, { 0, 0, 0 }), other = Area(scene, { 9, 0, 0 });
    const Uuid it = scene.GetUuid(area);
    using Names = std::vector<std::string>;
    const auto waiting = [&](Entity trigger)
    {
        Names all;
        for (auto& w : Triggers::WaitingFor(scene, trigger)) all.push_back(w.who.Get<NameComponent>().name + "/" + w.what->key);
        std::sort(all.begin(), all.end());
        return all;
    };
    CHECK(waiting(area).empty() && waiting(Entity()).empty());

    scene.CreateEntity("cart").Add<PathFollowerComponent>().trigger = it;
    CHECK(waiting(area) == Names({ "cart/followPath" }) && waiting(other).empty());
    Entity guard = scene.CreateEntity("guard");
    guard.Add<AnimationStatesComponent>().values.resize(3);
    for (AnimationValue& v : guard.Get<AnimationStatesComponent>().values) { v.source = AnimationSource::InTrigger; v.trigger = it; }
    CHECK(waiting(area) == Names({ "cart/followPath", "guard/animationStates" }));          // (once, whatever number of its values do)
    for (AnimationValue& v : guard.Get<AnimationStatesComponent>().values) v.source = AnimationSource::Jumped;      // the choice is kept, but it is about something else now
    CHECK(waiting(area) == Names({ "cart/followPath" }));

    // a sound only if it plays when somebody is there; none chosen is the one on the object itself
    Entity bell = scene.CreateEntity("bell");
    bell.Add<SoundComponent>().trigger = it;
    CHECK(waiting(area).size() == 1);
    bell.Get<SoundComponent>().plays = SoundPlays::InTrigger;
    CHECK(waiting(area) == Names({ "bell/sound", "cart/followPath" }));
    bell.Get<SoundComponent>().trigger = {};
    CHECK(waiting(area).size() == 1 && waiting(bell) == Names({ "bell/sound" }));
    other.Add<SceneDoorComponent>();
    other.Add<SoundSpaceComponent>();
    other.Add<ScreenRectComponent>();
    other.Add<MoverComponent>();                                                            // (one that waits for none moves all the time)
    CHECK(waiting(other) == Names({ "area/sceneDoor", "area/screenRect", "area/soundSpace" }) && waiting(area).size() == 1);

    // what is named for something else does not wait: the path that is followed, the menu a button opens, whom an animation event is about
    scene.CreateEntity("wagon").Add<PathFollowerComponent>().path = it;
    scene.CreateEntity("button").Add<ScreenButtonComponent>().menu = it;
    AnimationEvent happens;
    happens.target = it;
    scene.CreateEntity("dancer").Add<AnimationEventsComponent>().events.push_back(happens);
    CHECK(waiting(area).size() == 1);

    scene.CreateEntity("lift").Add<MoverComponent>().trigger = it;
    scene.CreateEntity("lamp").Add<KeyframesComponent>().trigger = it;
    scene.CreateEntity("smoke").Add<ParticleEmitterComponent>().trigger = it;
    CHECK(waiting(area) == Names({ "cart/followPath", "lamp/keyframes", "lift/mover", "smoke/particles" }));
}

// Off a box in the running game (the physics' things), off the ground in the editor
static void TestParticlesThatBounce()
{
    Scene scene;
    Entity floor = scene.CreateEntity("floor");
    floor.Get<TransformComponent>().position = { 0, -0.5f, 0 };
    floor.Get<TransformComponent>().scale = { 40, 1, 40 };
    floor.Add<MeshRendererComponent>().mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    floor.Add<ColliderComponent>();
    Entity e = scene.CreateEntity("drops");
    e.Get<TransformComponent>().position = { 0, 2, 0 };
    ParticleEmitterComponent p;
    p.settings.spawnRate = 100.0f; p.settings.lifetimeMin = p.settings.lifetimeMax = 3.0f; p.settings.maxParticles = 1000;
    p.settings.gravity = { 0.0f, -9.81f, 0.0f }; p.settings.startVelocity = { 0, 0, 0 };
    p.settings.render.size = 0.1f;
    p.settings.ground.on = true;
    e.Add<ParticleEmitterComponent>(p);
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    TransformSystem::Update(scene);
    CHECK(game.Start(scene));
    for (int i = 0; i < 240; ++i) { game.Update(scene, 1.0f / 60.0f); ParticleSystem::Update(scene, 1.0f / 60.0f); }
    const auto lowest = [&] { float y = 99.0f; for (const Particles::Float3& at : e.Runtime<ParticleEmitterComponent>().emitter->Positions()) y = std::min(y, at.y); return y; };
    CHECK(ParticleSystem::AliveCount(e.Runtime<ParticleEmitterComponent>()) > 250 && lowest() > 0.0f && lowest() < 0.1f);
    // what the game knows is solid costs: said for a thousand of them
    e.Get<ParticleEmitterComponent>().settings.spawnRate = 1000.0f;
    e.Get<ParticleEmitterComponent>().settings.maxParticles = 1000;
    e.Runtime<ParticleEmitterComponent>().MarkChanged();
    for (int i = 0; i < 120; ++i) { game.Update(scene, 1.0f / 60.0f); ParticleSystem::Update(scene, 1.0f / 60.0f); }
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 120; ++i) ParticleSystem::Update(scene, 1.0f / 60.0f);
    std::printf("  %zu that bounce: %.3f ms a frame\n", ParticleSystem::AliveCount(e.Runtime<ParticleEmitterComponent>()), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 120);
    game.Stop(scene);
    for (int i = 0; i < 240; ++i) ParticleSystem::Update(scene, 1.0f / 60.0f);
    CHECK(lowest() < -5.0f);                                   // no game, no terrain: nothing is solid
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "how far an area reaches",          TestWhereItReaches },
        { "entered and left, once each",      TestEnteredAndLeft },
        { "a quick one, and one's own area",  TestQuickAndCarried },
        { "a Mover that waits",               TestAMoverThatWaits },
        { "through a door that opens",        TestThroughTheDoor },
        { "many areas",                       TestManyCostLittle },
        { "particles that wait",              TestParticlesThatWait },
        { "who waits for one",                TestWhoWaits },
        { "particles that bounce",            TestParticlesThatBounce },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok   " : "FAIL ", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
