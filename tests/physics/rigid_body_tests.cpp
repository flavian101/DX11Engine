// Rigid bodies in a scene: entities that fall, whatever they hang on, made of several Colliders, on a lift, on a plate that opens a door,
// pushed by a character and by a game, changed while the game runs. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "game/GameSystems.h"
#include "physics/RigidBodies.h"
#include "physics/ScenePhysics.h"
#include "physics/TriggerComponent.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
static constexpr float kFrame = 1.0f / 60.0f;

static const std::shared_ptr<Mesh>& Cube()
{
    static const auto cube = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    return cube;
}

static Entity Block(Scene& scene, const char* name, const XMFLOAT3& at, const XMFLOAT3& size, bool falls = false, Entity parent = {})
{
    Entity e = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
    e.Get<TransformComponent>().position = at;
    e.Get<TransformComponent>().scale = size;
    e.Add<MeshRendererComponent>().mesh = Cube();
    e.Add<ColliderComponent>();
    if (falls) e.Add<RigidBodyComponent>();
    return e;
}

static XMFLOAT3 WorldOf(Scene& scene, Entity e)
{
    XMFLOAT3 p;
    XMStoreFloat3(&p, TransformSystem::WorldNow(scene, e).r[3]);
    return p;
}

// degrees between a direction of the entity's own and the world's up
static float Tilt(Scene& scene, Entity e)
{
    XMFLOAT3 up;
    XMStoreFloat3(&up, XMVector3Normalize(TransformSystem::WorldNow(scene, e).r[1]));
    return XMConvertToDegrees(std::acos(std::clamp(up.y, -1.0f, 1.0f)));
}

static void Run(ScenePhysics& physics, Scene& scene, float seconds, float dt = kFrame)
{
    for (int i = 0; i < static_cast<int>(std::lround(seconds / dt)); ++i) physics.Update(scene, dt);
}

static void TestFallsWhateverItHangsOn()
{
    Scene scene;
    Block(scene, "floor", { 0, -0.5f, 0 }, { 100, 1, 100 });
    Entity plain = Block(scene, "plain", { 0, 3, 0 }, { 1, 1, 1 }, true);
    plain.Get<TransformComponent>().SetEulerDegrees(0, 30, 0);
    Entity table = scene.CreateEntity("turned, larger, elsewhere");
    table.Get<TransformComponent>().position = { 10, 2, 5 };
    table.Get<TransformComponent>().SetEulerDegrees(0, 40, 25);
    table.Get<TransformComponent>().scale = { 2, 2, 2 };
    Entity under = Block(scene, "under it", { 0, 1, 0 }, { 0.5f, 0.5f, 0.5f }, true, table);
    under.Get<TransformComponent>().SetEulerDegrees(0, 0, -25);
    Entity still = Block(scene, "still", { -5, 3, 0 }, { 1, 1, 1 });
    Entity empty = scene.CreateEntity("nothing to fall with");
    empty.Get<TransformComponent>().position = { 0, 7, 0 };
    empty.Add<RigidBodyComponent>();
    TransformSystem::Update(scene);
    const XMFLOAT3 startsAt = WorldOf(scene, under);

    ScenePhysics physics;
    physics.Begin(scene);
    physics.Update(scene, kFrame);
    CHECK(plain.Get<TransformComponent>().position.y < 3.0f && plain.Get<TransformComponent>().position.y > 2.98f);
    const XMFLOAT3 soon = WorldOf(scene, under);
    CHECK(Near(soon.x, startsAt.x, 1e-3f) && Near(soon.z, startsAt.z, 1e-3f) && soon.y < startsAt.y && soon.y > startsAt.y - 0.02f);
    CHECK(plain.Get<RigidBodyComponent>().runtime.velocity.y < 0.0f && !plain.Get<RigidBodyComponent>().runtime.resting);
    Run(physics, scene, 4.0f);
    XMFLOAT3 forward;
    XMStoreFloat3(&forward, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), XMLoadFloat4(&plain.Get<TransformComponent>().rotation)));
    std::printf("  rests at %.4f, turned %.3f\n", WorldOf(scene, plain).y, XMConvertToDegrees(std::atan2(forward.x, forward.z)));
    CHECK(Near(WorldOf(scene, plain).y, 0.5f, 0.02f) && Near(std::atan2(forward.x, forward.z), XMConvertToRadians(30), 0.01f));
    CHECK(Near(WorldOf(scene, under).y, 0.5f, 0.03f));                            // half a metre large, twice as large by its parent
    CHECK(Near(table.Get<TransformComponent>().position.y, 2.0f) && Near(under.Get<TransformComponent>().scale.x, 0.5f));
    CHECK(WorldOf(scene, still).y == 3.0f && WorldOf(scene, empty).y == 7.0f);
    CHECK(plain.Get<RigidBodyComponent>().runtime.resting && under.Get<RigidBodyComponent>().runtime.resting);
    CHECK(plain.Get<RigidBodyComponent>().runtime.velocity.y == 0.0f);

    // at rest nothing changes any more, and what it hangs on may go: it stays where it is in the world
    const XMFLOAT3 rested = WorldOf(scene, under);
    table.Get<TransformComponent>().position.x += 3.0f;
    physics.Update(scene, kFrame);
    CHECK(std::fabs(WorldOf(scene, under).x - rested.x) < 0.01f || std::fabs(WorldOf(scene, under).x - rested.x - 3.0f) < 0.01f);
    const XMFLOAT3 kept = plain.Get<TransformComponent>().position;
    Run(physics, scene, 0.5f);
    CHECK(plain.Get<TransformComponent>().position.x == kept.x && plain.Get<TransformComponent>().position.y == kept.y);
}

// A table of five Colliders, one without any of its own that has them under it
static void TestSeveralParts()
{
    Scene scene;
    Block(scene, "floor", { 0, -0.5f, 0 }, { 100, 1, 100 });
    Entity table = scene.CreateEntity("table");
    table.Get<TransformComponent>().position = { 0, 2, 0 };
    table.Add<RigidBodyComponent>();
    Block(scene, "top", { 0, 1, 0 }, { 2, 0.1f, 1 }, false, table);
    for (int i = 0; i < 4; ++i) Block(scene, "leg", { i & 1 ? 0.9f : -0.9f, 0.5f, i & 2 ? 0.4f : -0.4f }, { 0.1f, 1, 0.1f }, false, table);
    CHECK(RigidBodies::PartsOf(scene, table).size() == 5);
    ScenePhysics physics;
    physics.Begin(scene);
    CHECK(physics.SolidCount() == 2);
    Run(physics, scene, 3.0f);
    CHECK(Near(table.Get<TransformComponent>().position.y, 0.0f, 0.02f) && Tilt(scene, table) < 0.5f);
    PhysicsHit hit;
    CHECK(physics.Raycast({ 0.3f, 5, 0 }, { 0, -1, 0 }, 10, hit) && Near(hit.distance, 3.95f, 0.03f) && ScenePhysics::EntityOf(scene, hit) == table);
    CHECK(physics.Raycast({ -5, 0.5f, 0 }, { 1, 0, 0 }, 20, hit) == false);        // between the legs: it is not filled in
    // a leg is taken off: another shape, and it tips over
    for (Entity c = scene.FirstChild(table); c.IsValid(); c = scene.NextSibling(c))
        if (c.Get<NameComponent>().name == "leg") { scene.DestroyEntity(c); break; }
    for (Entity c = scene.FirstChild(table); c.IsValid(); c = scene.NextSibling(c))
        if (c.Get<NameComponent>().name == "leg") { scene.DestroyEntity(c); break; }
    Run(physics, scene, 3.0f);
    CHECK(Tilt(scene, table) > 10.0f);

    // exact triangles fall as tight pieces, a thing in a thing is its own
    Entity exact = Block(scene, "exact", { 20, 2, 0 }, { 1, 1, 1 }, true);
    exact.Get<ColliderComponent>().shape = ColliderShape::Triangles;
    CHECK(ColliderShapes::Resolve(exact, ColliderShape::Triangles) == ColliderShape::Pieces && ColliderShapes::Resolve(exact, ColliderShape::Automatic) == ColliderShape::Pieces);
    Entity inside = Block(scene, "inside", { 0, 2, 0 }, { 1, 1, 1 }, true, exact);
    CHECK(RigidBodies::PartsOf(scene, exact).size() == 1 && RigidBodies::Over(scene, inside) == inside);
    Run(physics, scene, 4.0f);
    CHECK(Near(WorldOf(scene, exact).y, 0.5f, 0.02f) && Near(WorldOf(scene, inside).y, 1.5f, 0.04f));       // one on the other
}

static void TestChangesWhileItRuns()
{
    Scene scene;
    Entity floor = Block(scene, "floor", { 0, -0.5f, 0 }, { 100, 1, 100 });
    Entity a = Block(scene, "a", { 0, 5, 0 }, { 1, 1, 1 });
    ScenePhysics physics;
    physics.Begin(scene);
    Run(physics, scene, 0.5f);
    CHECK(a.Get<TransformComponent>().position.y == 5.0f);
    a.Add<RigidBodyComponent>();                                                   // from now on it falls
    Run(physics, scene, 3.0f);
    CHECK(Near(a.Get<TransformComponent>().position.y, 0.5f, 0.02f) && physics.SolidCount() == 2);
    a.Get<TransformComponent>().position = { 3, 4, 0 };                            // put elsewhere: falls from there
    physics.Update(scene, kFrame);
    CHECK(Near(a.Get<TransformComponent>().position.x, 3.0f) && a.Get<TransformComponent>().position.y > 3.9f && a.Get<RigidBodyComponent>().runtime.velocity.y > -0.5f);
    Run(physics, scene, 3.0f);
    CHECK(Near(a.Get<TransformComponent>().position.y, 0.5f, 0.02f) && Near(a.Get<TransformComponent>().position.x, 3.0f, 0.02f));
    a.Get<RigidBodyComponent>().runtime.push = { 0, 5 * 300, 0 };                  // a game throws it up: five metres a second
    physics.Update(scene, kFrame);
    CHECK(a.Get<RigidBodyComponent>().runtime.push.y == 0.0f && a.Get<RigidBodyComponent>().runtime.velocity.y > 4.0f);
    Run(physics, scene, 0.4f);
    CHECK(a.Get<TransformComponent>().position.y > 1.4f);
    Run(physics, scene, 3.0f);
    a.Get<TransformComponent>().scale = { 2, 2, 2 };                               // larger
    Run(physics, scene, 3.0f);
    CHECK(Near(a.Get<TransformComponent>().position.y, 1.0f, 0.05f));
    a.Get<RigidBodyComponent>().lockY = true;
    a.Get<TransformComponent>().position.y = 8.0f;
    Run(physics, scene, 1.0f);
    CHECK(a.Get<TransformComponent>().position.y == 8.0f);
    a.Get<RigidBodyComponent>().lockY = false;
    Run(physics, scene, 3.0f);
    CHECK(Near(a.Get<TransformComponent>().position.y, 1.0f, 0.05f) && a.Get<RigidBodyComponent>().runtime.resting);
    scene.DestroyEntity(floor);                                                    // the ground goes from under it
    Run(physics, scene, 0.5f);
    CHECK(a.Get<TransformComponent>().position.y < 0.5f);
    a.Remove<RigidBodyComponent>();
    Run(physics, scene, 0.1f);
    const float stays = a.Get<TransformComponent>().position.y;
    Run(physics, scene, 0.5f);
    CHECK(a.Get<TransformComponent>().position.y == stays && physics.SolidCount() == 1);
    a.Add<RigidBodyComponent>();
    a.Add<MoverComponent>();                                                       // a Mover says where it is
    CHECK(!RigidBodies::Falls(scene, a));
    Run(physics, scene, 0.5f);
    CHECK(a.Get<TransformComponent>().position.y == stays);
    scene.DestroyEntity(a);
    physics.Update(scene, kFrame);
    CHECK(physics.SolidCount() == 0);
}

// The game itself: a crate on a lift, one pushed onto a plate that opens a door, and somebody who does the pushing
static void TestInAGame()
{
    Scene scene;
    Block(scene, "floor", { 0, -0.5f, 0 }, { 60, 1, 60 });
    Entity lift = Block(scene, "lift", { 20, 0.1f, 0 }, { 3, 0.2f, 3 });
    MoverComponent up;
    up.offset = { 0, 4, 0 }; up.duration = 2.0f; up.pingPong = false;
    lift.Add<MoverComponent>(up);
    Entity load = Block(scene, "load", { 20, 0.7f, 0 }, { 1, 1, 1 }, true);
    Entity crate = Block(scene, "crate", { 0, 0.25f, 2 }, { 0.5f, 0.5f, 0.5f }, true);
    Entity plate = scene.CreateEntity("plate");
    plate.Get<TransformComponent>().position = { 0, 0, 6 };
    TriggerComponent notices;
    notices.size = { 1, 1, 1 }; notices.offset = { 0, 0.5f, 0 }; notices.characters = false; notices.things = true;
    plate.Add<TriggerComponent>(notices);
    Entity door = Block(scene, "door", { 8, 1, 6 }, { 1, 2, 1 });
    MoverComponent opens;
    opens.offset = { 0, 2, 0 }; opens.duration = 0.5f; opens.pingPong = false; opens.trigger = scene.GetUuid(plate);
    door.Add<MoverComponent>(opens);
    Entity who = scene.CreateEntity("who");
    who.Add<CharacterControllerComponent>();
    who.Get<CharacterControllerComponent>().stepHeight = 0.2f;

    GameRuntime game;
    PlayerInput keys;
    keys.moveZ = 0.5f;
    GameSystems::RegisterBuiltIn(game, [&] { return keys; });
    CHECK(game.Start(scene));
    float worst = 0.0f;
    bool openedByCrate = false;
    for (int i = 0; i < 100 * 4; ++i)
    {
        CHECK(game.Update(scene, 0.01f));
        worst = std::max(worst, std::fabs(load.Get<TransformComponent>().position.y - lift.Get<TransformComponent>().position.y - 0.6f));
        const auto& inside = plate.Get<TriggerComponent>().runtime.inside;
        if (inside.size() == 1 && inside[0] == crate.Id()) openedByCrate = true;
        CHECK(inside.empty() || inside[0] == crate.Id());                       // the one who pushes does not count
        if (openedByCrate) keys.moveZ = 0.0f;
    }
    std::printf("  a crate on a lift: at most %.3f m off it; pushed to z = %.2f\n", worst, crate.Get<TransformComponent>().position.z);
    CHECK(worst < 0.03f && Near(load.Get<TransformComponent>().position.y, 4.7f, 0.03f));
    CHECK(openedByCrate && Near(door.Get<TransformComponent>().position.y, 3.0f));
    game.Stop(scene);
}

// Down a hill of a terrain, over the borders of its tiles
static void TestDownAHill()
{
    Scene scene;
    Entity ground = scene.CreateEntity("ground");
    auto heights = std::make_shared<Heightfield>(129u, 129u, 1.0f);
    for (uint32_t r = 0; r < 129; ++r) for (uint32_t c = 0; c < 129; ++c) heights->At(c, r) = 40.0f - r * 0.25f;
    ground.Add<TerrainComponent>().heightfield = heights;
    Entity ball = scene.CreateEntity("ball");
    ball.Get<TransformComponent>().position = { 3, 40.0f - 10 * 0.25f + 0.6f, -54 };
    ball.Add<ColliderComponent>().shape = ColliderShape::Sphere;
    ball.Add<RigidBodyComponent>();
    ScenePhysics physics;
    physics.Begin(scene);
    CHECK(physics.SolidCount() == 2);
    float off = 0.0f;
    for (int i = 0; i < 900; ++i)
    {
        physics.Update(scene, kFrame);
        const XMFLOAT3 p = ball.Get<TransformComponent>().position;
        if (p.z > 60.0f) break;
        // its middle is its radius from the slope
        if (i > 60) off = std::max(off, std::fabs((p.y - (40.0f - (p.z + 64.0f) * 0.25f)) * std::cos(std::atan(0.25f)) - 0.5f));
    }
    std::printf("  a ball down a hill: z = %.1f, at most %.3f m off the ground\n", ball.Get<TransformComponent>().position.z, off);
    CHECK(ball.Get<TransformComponent>().position.z > 60.0f && off < 0.03f);
}

static void TestManyCostLittle()
{
    Scene scene;
    Block(scene, "floor", { 0, -0.5f, 0 }, { 100, 1, 100 });
    for (int i = 0; i < 500; ++i) Block(scene, "box", { (i % 25) * 1.5f - 18, 0.5f + (i / 250) * 1.0f, (i / 25 % 10) * 1.5f }, { 1, 1, 1 }, true);
    ScenePhysics physics;
    physics.Begin(scene);
    const auto time = [&](int frames)
    {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < frames; ++i) physics.Update(scene, kFrame);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
    };
    const double moving = time(30);
    Run(physics, scene, 3.0f);
    std::printf("  500 boxes: %.3f ms a frame while they settle, %.3f ms at rest\n", moving, time(60));
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "falls, whatever it hangs on", TestFallsWhateverItHangsOn },
        { "several Colliders as one",    TestSeveralParts },
        { "changes while it runs",       TestChangesWhileItRuns },
        { "in a game",                   TestInAGame },
        { "down a hill",                 TestDownAHill },
        { "many",                        TestManyCostLittle },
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
