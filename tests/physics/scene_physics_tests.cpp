// The solid things of a scene, without a window or a GPU: what a Collider becomes, terrain with holes, a staircase of stones, a cave,
// lifts and doors moved by the gameplay systems, and scenes that change while the game runs.
#include "game/BuiltinComponents.h"
#include "game/GameSystems.h"
#include "physics/ScenePhysics.h"
#include "physics/ShapeCache.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "core/Log.h"
#include "scene/rock/Rock.h"
#include "scene/rock/RockComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-2f) { return std::fabs(a - b) <= e; }
static constexpr float kFrame = 1.0f / 60.0f;

static std::shared_ptr<Mesh> Cube() { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr); }

static Entity Thing(Scene& scene, const char* name, const XMFLOAT3& position, const XMFLOAT3& scale = { 1, 1, 1 }, bool solid = true, Entity parent = {})
{
    static const std::shared_ptr<Mesh> cube = Cube();
    Entity e = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
    e.Get<TransformComponent>().position = position;
    e.Get<TransformComponent>().scale = scale;
    e.Add<MeshRendererComponent>().mesh = cube;
    if (solid) e.Add<ColliderComponent>();
    return e;
}

static Entity Ground(Scene& scene, uint32_t samples = 65, float spacing = 1.0f)
{
    return SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(samples, samples, spacing), MaterialFactory::CreateLitMaterial("grass"));
}

// How high the first solid thing under (x, z) is; -1000 for none.
static float Top(const ScenePhysics& physics, float x, float z, float from = 500.0f)
{
    PhysicsHit hit;
    return physics.Raycast({ x, from, z }, { 0, -1, 0 }, 1000.0f, hit) ? hit.point.y : -1000.0f;
}

// Ground of any size, rough up to its edges: Jolt has nothing to complain about (it read past the heights of an odd-sized tile), and a ray
// finds the heights
static void TestGroundOfAnySize()
{
    const uint64_t before = Log::LastSequence();
    std::mt19937 random(5);
    std::uniform_real_distribution<float> height(-3.0f, 3.0f);
    for (const uint32_t samples : { 2u, 3u, 4u, 5u, 8u, 9u, 64u, 65u, 66u })
        for (int run = 0; run < 4; ++run)
        {
            std::vector<float> heights(static_cast<size_t>(samples) * samples);
            // rough, or gentle hills (what is rough enough is done with before its edge is looked at)
            for (size_t i = 0; i < heights.size(); ++i)
                heights[i] = run == 0 ? height(random) : std::pow(0.1f, static_cast<float>(run - 1)) * std::sin((i % samples) * 0.05f + 0.4f) * std::cos((i / samples) * 0.07f);
            const PhysicsShapePtr shape = PhysicsShapes::Ground(heights, samples, samples, 1.0f, 1.0f, {});
            PhysicsWorld world;
            world.Add({ .shape = shape });
            const uint32_t c = (samples - 1) / 2, r = samples - 2;
            PhysicsHit hit;
            CHECK(shape && world.Raycast({ c + 0.001f, 50.0f, r + 0.001f }, { 0, -1, 0 }, 100.0f, hit) && Near(hit.point.y, heights[r * samples + c], 0.02f));
        }
    const std::vector<LogMessage> log = Log::Since(before);
    for (const LogMessage& m : log) if (m.category == "Physics") std::printf("  %s\n", m.text.c_str());
    CHECK(std::none_of(log.begin(), log.end(), [](const LogMessage& m) { return m.category == "Physics"; }));
}

// A model that lies down in its file and is turned upright by its root (what many exporters write): a capsule fitted to it is upright all
// the same, and stands where the model does
static void TestCapsuleOnATurnedModel()
{
    Scene scene;
    Entity tree = scene.CreateEntity("tree");
    tree.Get<TransformComponent>().position = { 5, 2, 3 };
    tree.Get<TransformComponent>().SetEulerDegrees(-90, 0, 0);
    tree.Get<TransformComponent>().scale = { 2, 2, 2 };
    Entity trunk = Thing(scene, "trunk", { 0, 0, 1.5f }, { 0.4f, 0.4f, 3.0f }, false, tree);                     // 6 m along the tree's own z
    TransformSystem::Update(scene);
    const float foot = trunk.Get<TransformComponent>().WorldPosition().y - 3.0f;
    ColliderComponent c;
    c.shape = ColliderShape::Capsule;
    CHECK(ColliderShapes::Fit(scene, tree, c) && c.axis == 2 && Near(c.height, 3.0f) && Near(c.radius, 0.2f));
    tree.Add<ColliderComponent>(c);
    ScenePhysics physics;
    physics.Begin(scene);
    physics.Update(scene);
    const XMFLOAT3 at = trunk.Get<TransformComponent>().WorldPosition();
    PhysicsHit hit;
    CHECK(Near(Top(physics, at.x, at.z), foot + 6.0f, 0.02f));
    CHECK(physics.Raycast({ at.x - 9, foot + 1.0f, at.z }, { 1, 0, 0 }, 20.0f, hit) && Near(hit.point.x, at.x - 0.4f, 0.02f));
    CHECK(physics.Raycast({ at.x - 9, foot + 5.0f, at.z }, { 1, 0, 0 }, 20.0f, hit) && Near(hit.point.x, at.x - 0.4f, 0.02f));
    CHECK(!physics.Raycast({ at.x - 9, foot + 1.0f, at.z + 1.0f }, { 1, 0, 0 }, 20.0f, hit));
    // a log that lies down keeps its length
    Entity log = Thing(scene, "log", { 20, 0, 0 }, { 5.0f, 0.5f, 0.5f }, false);
    TransformSystem::Update(scene);
    CHECK(ColliderShapes::Fit(scene, log, c) && c.axis == 0 && Near(c.height, 1.0f));
}

static void TestColliderShapes()
{
    Scene scene;
    Entity box = Thing(scene, "box", { 0, 0, 0 }, { 2, 4, 2 });
    box.Get<ColliderComponent>().shape = ColliderShape::Box;                          // its 1 m box, made larger by the scale
    Entity ball = Thing(scene, "ball", { 10, 0, 0 }, { 1, 3, 1 });
    ball.Get<ColliderComponent>().shape = ColliderShape::Sphere;
    Entity pill = Thing(scene, "pill", { 20, 0, 0 });
    pill.Get<ColliderComponent>().shape = ColliderShape::Capsule;
    pill.Get<ColliderComponent>().offset = { 0, 1, 0 };
    Entity exact = Thing(scene, "exact", { 30, 0, 0 }, { 1, 6, 1 });
    exact.Get<TransformComponent>().SetEulerDegrees(0, 45, 0);
    Entity mirrored = Thing(scene, "mirrored", { 40, 0, 0 }, { -1, 2, 1 });
    Entity soft = Thing(scene, "not solid", { 50, 0, 0 }, { 1, 1, 1 }, false);
    Entity nothing = scene.CreateEntity("nothing to take a shape from");
    nothing.Add<ColliderComponent>();
    Entity zero = Thing(scene, "no size", { 60, 0, 0 }, { 0, 1, 1 });

    ScenePhysics physics;
    PhysicsHit hit;
    CHECK(!physics.Running() && !physics.Raycast({ 0, 9, 0 }, { 0, -1, 0 }, 100.0f, hit));
    physics.Begin(scene);
    CHECK(physics.Running());
    CHECK(Near(Top(physics, 0, 0), 2.0f) && Near(Top(physics, 0.99f, 0.0f), 2.0f, 0.06f) && Top(physics, 1.05f, 0) < -999.0f);
    CHECK(Near(Top(physics, 10, 0), 1.5f));
    CHECK(Near(Top(physics, 20, 0, 10.0f), 2.0f));                                    // (from 500 m up a round thing is 1 cm off)
    CHECK(Near(Top(physics, 30, 0), 3.0f) && Near(Top(physics, 30.65f, 0), 3.0f) && Top(physics, 30.45f, 0.45f) < -999.0f);     // turned with it
    CHECK(Near(Top(physics, 40, 0), 1.0f));
    CHECK(Top(physics, 50, 0) < -999.0f && Top(physics, 60, 0) < -999.0f);
    CHECK(physics.Raycast({ 30, 9, 0 }, { 0, -1, 0 }, 100.0f, hit) && ScenePhysics::EntityOf(scene, hit) == exact);
    physics.End();
    CHECK(!physics.Running() && physics.SolidCount() == 0);
    (void)soft; (void)zero; (void)mirrored;
}

static void TestAModelIsOneCollider()
{
    Scene scene;
    Entity model = scene.CreateEntity("model");
    model.Get<TransformComponent>().position = { 5, 0, 0 };
    model.Get<TransformComponent>().scale = { 2, 2, 2 };
    model.Add<ColliderComponent>();
    Entity left = Thing(scene, "left", { -2, 0.5f, 0 }, { 1, 1, 1 }, false, model);
    Entity right = Thing(scene, "right", { 2, 1.5f, 0 }, { 1, 1, 1 }, false, left);     // a piece of a piece
    Entity own = Thing(scene, "own", { 0, 0.5f, 5 }, { 1, 1, 1 }, true, model);          // has a Collider of its own
    ScenePhysics physics;
    physics.Begin(scene);
    CHECK(Near(Top(physics, 1, 0), 2.0f) && Near(Top(physics, 5, 0), 5.0f) && Near(Top(physics, 5, 10), 2.0f));
    PhysicsHit hit;
    CHECK(physics.Raycast({ 5, 99, 0 }, { 0, -1, 0 }, 200, hit) && ScenePhysics::EntityOf(scene, hit) == model);
    CHECK(physics.Raycast({ 5, 99, 10 }, { 0, -1, 0 }, 200, hit) && ScenePhysics::EntityOf(scene, hit) == own);

    // Fit: a box round the pieces, in the model's own space
    ColliderComponent c;
    c.shape = ColliderShape::Box;
    CHECK(ColliderShapes::Fit(scene, model, c));
    CHECK(Near(c.size.x, 3.0f) && Near(c.size.y, 2.5f) && Near(c.size.z, 1.0f) && Near(c.offset.x, -1.0f) && Near(c.offset.y, 1.25f));
    CHECK(!ColliderShapes::Fit(scene, scene.CreateEntity("empty"), c));

    // the moved model takes all of its pieces along
    model.Get<TransformComponent>().position = { 105, 0, 0 };
    physics.Update(scene);
    physics.Update(scene);
    CHECK(Top(physics, 1, 0) < -999.0f && Near(Top(physics, 101, 0), 2.0f) && Near(Top(physics, 105, 10), 2.0f));
    (void)right;
}

static void TestTerrainAndHoles()
{
    Scene scene;
    Entity ground = Ground(scene, 130, 0.5f);                                          // 3 x 3 tiles, the last ones a sliver
    Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < h.Rows(); ++r) for (uint32_t c = 0; c < h.Columns(); ++c) h.At(c, r) = std::sin(c * 0.3f) + std::cos(r * 0.21f) * 2.0f;
    // one square alone, one at the border of two tiles, and a block
    h.SetHole(10, 20, true);
    h.SetHole(63, 40, true);
    for (uint32_t r = 90; r < 94; ++r) for (uint32_t c = 90; c < 93; ++c) h.SetHole(c, r, true);
    ground.Get<TransformComponent>().position = { 7, 3, -4 };
    ScenePhysics physics;
    physics.Begin(scene);

    int wrong = 0;
    float worst = 0.0f;
    for (uint32_t r = 0; r + 1 < h.Rows(); ++r)
        for (uint32_t c = 0; c + 1 < h.Columns(); ++c)
            for (const float at : { 0.04f, 0.96f })                                    // close to the square's corners
            {
                const float x = (c + at) * 0.5f - h.Width() * 0.5f, z = (r + at) * 0.5f - h.Depth() * 0.5f;
                const float top = Top(physics, x + 7, z - 4);
                if ((top < -999.0f) != h.IsHole(c, r)) ++wrong;
                else if (top > -999.0f) worst = std::max(worst, std::fabs(top - 3.0f - h.HeightAt(x, z)));
            }
    std::printf("  ground: %d squares wrong, at most %.3f m off\n", wrong, worst);
    CHECK(wrong == 0 && worst < 0.02f);

    // turned, larger one way than the other, and mirrored (by triangles)
    for (const XMFLOAT3 scale : { XMFLOAT3{ 2, 3, 0.5f }, XMFLOAT3{ -1, 1, 1 } })
    {
        ground.Get<TransformComponent>().scale = scale;
        ground.Get<TransformComponent>().SetEulerDegrees(0, 30, 0);
        physics.Update(scene);
        const TransformComponent& t = ground.Get<TransformComponent>();
        float off = 0.0f;
        for (const auto& [x, z] : { std::pair(3.1f, 4.2f), std::pair(-20.3f, 11.7f), std::pair(30.0f, -30.0f) })
        {
            XMFLOAT3 p;
            XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(x, h.HeightAt(x, z), z, 1), t.World()));
            off = std::max(off, std::fabs(Top(physics, p.x, p.z) - p.y));
        }
        CHECK(off < 0.05f);
    }

    // sculpted while it runs, then removed
    h.At(65, 65) = 90.0f;
    physics.Update(scene);
    ground.Get<TransformComponent>() = TransformComponent{};
    physics.Update(scene);
    CHECK(Near(Top(physics, 65 * 0.5f - h.Width() * 0.5f, 65 * 0.5f - h.Depth() * 0.5f), 90.0f, 0.1f));
    scene.DestroyEntity(ground);
    physics.Update(scene);
    CHECK(Top(physics, 0, 0) < -999.0f && physics.SolidCount() == 0);
}

// ------------------------------------------------------------------------------------------------ playing
struct Played
{
    Scene scene;
    GameRuntime game;
    PlayerInput input;
    Entity player;
    TransformComponent& At() { return player.Get<TransformComponent>(); }
    CharacterRuntime& Now() { return player.Get<CharacterControllerComponent>().runtime; }
    void Start(const XMFLOAT3& feet)
    {
        player = SceneFactory::CreatePlayer(scene, feet);
        GameSystems::RegisterBuiltIn(game, [this] { return input; });
        TransformSystem::Update(scene);
        CHECK(game.Start(scene));
    }
    void Run(float seconds) { for (float t = 0; t < seconds; t += kFrame) { CHECK(game.Update(scene, kFrame)); TransformSystem::Update(scene); } }
};

static void TestStaircaseOfStones()
{
    Played p;
    Ground(p.scene);
    // twelve flat stones, each 0.25 m higher and 0.6 m further than the last, turned a little, as one piles them up
    std::mt19937 random(3);
    std::uniform_real_distribution<float> any(-1.0f, 1.0f);
    for (int i = 0; i < 12; ++i)
    {
        RockShape shape = Rocks::FindPreset("Slab")->shape;
        shape.size = { 3.0f, 0.5f, 1.6f }; shape.seed = 10 + i; shape.detail = 4;
        const std::shared_ptr<RockSurface> surface = Rocks::Base(shape);
        Entity stone = p.scene.CreateEntity("stone");
        stone.Add<MeshRendererComponent>().mesh = Rocks::MakeMesh(*surface, {}, shape, nullptr);
        stone.Add<RockComponent>().shape = shape;
        stone.Add<ColliderComponent>();
        stone.Get<TransformComponent>().position = { 0, 0.25f * i, 3.0f + 0.6f * i };
        stone.Get<TransformComponent>().SetEulerDegrees(0, any(random) * 12.0f, 0);
    }
    p.Start({ 0, 0, 0 });
    p.Run(0.2f);
    p.input.moveZ = 1.0f;
    float highest = 0.0f, jerk = 0.0f, last = p.At().position.y;
    for (int i = 0; i < 60 * 3; ++i)
    {
        p.Run(kFrame * 0.5f);
        highest = std::max(highest, p.At().position.y);
        if (p.At().position.z < 9.0f) jerk = std::max(jerk, std::fabs(p.At().position.y - last));     // (then it walks off the last one)
        last = p.At().position.y;
    }
    std::printf("  stones: got %.2f m up, at most %.3f m in one frame\n", highest, jerk);
    CHECK(highest > 2.6f && jerk < 0.12f);
}

static void TestIntoACave()
{
    // a hole of 4 x 4 squares, a slope down into it, a floor and a roof under the ground
    Played p;
    Entity ground = Ground(p.scene);
    Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 34; r < 41; ++r) for (uint32_t c = 30; c < 34; ++c) h.SetHole(c, r, true);        // x -2..2, z 2..9
    Entity ramp = Thing(p.scene, "ramp", { 0, -2.1f, 5.4f }, { 4, 0.2f, 9.5f });
    ramp.Get<TransformComponent>().SetEulerDegrees(30, 0, 0);                                            // down towards +z
    Thing(p.scene, "floor", { 0, -4.3f, 20 }, { 10, 0.2f, 24 });
    p.Start({ 0, 0, 0 });
    p.Run(0.2f);
    CHECK(Near(p.At().position.y, 0.0f) && p.Now().grounded);
    p.input.moveZ = 1.0f;
    p.Run(5.0f);
    CHECK(Near(p.At().position.y, -4.2f, 0.05f) && p.At().position.z > 12.0f && p.Now().grounded);      // below the ground, which is above its head
    // beside the hole the ground carries, right up to its edge
    Played q;
    Entity ground2 = Ground(q.scene);
    ground2.Get<TerrainComponent>().heightfield->SetHole(32, 34, true);                                  // x 0..1, z 2..3
    Thing(q.scene, "far below", { 0, -30, 0 }, { 100, 1, 100 });
    q.Start({ -0.35f, 0, 0 });
    q.input.moveZ = 1.0f;
    q.Run(1.5f);
    CHECK(Near(q.At().position.y, 0.0f) && q.At().position.z > 5.0f);
}

static void TestWallsAndOwnModel()
{
    Played p;
    Ground(p.scene);
    Thing(p.scene, "wall", { 0, 1, 4 }, { 8, 2, 0.5f });
    Thing(p.scene, "bush", { 0, 1, 2 }, { 8, 2, 0.5f }, false);                         // no Collider: walked through
    p.Start({ 0, 0, 0 });
    Thing(p.scene, "body", { 0, 0.9f, 0 }, { 0.5f, 1.8f, 0.5f }, true, p.player);        // the player's own model does not stop it
    p.input.moveZ = 1.0f;
    p.Run(2.0f);
    CHECK(Near(p.At().position.z, 3.75f - 0.3f, 0.05f) && Near(p.At().position.y, 0.0f));

    // the wall goes while the game runs: on it walks; a new one stops it
    p.scene.DestroyEntity(p.scene.FindByName("wall"));
    p.Run(1.0f);
    CHECK(p.At().position.z > 7.0f);
    Thing(p.scene, "new wall", { 0, 1, 14 }, { 8, 2, 0.5f });
    p.Run(3.0f);
    CHECK(Near(p.At().position.z, 13.75f - 0.3f, 0.05f));
    // its settings change: a ball of 1 m half way up, which it is stopped by further on (or slides off)
    p.scene.FindByName("new wall").Get<ColliderComponent>().offset = { 0, 50, 0 };
    p.scene.FindByName("new wall").Get<ColliderComponent>().shape = ColliderShape::Box;
    p.Run(1.0f);
    CHECK(p.At().position.z > 16.0f);
}

static void TestLiftAndTurntable()
{
    Played p;
    Entity lift = Thing(p.scene, "lift", { 0, -0.5f, 0 }, { 3, 1, 3 });
    MoverComponent up; up.offset = { 0, 6, 0 }; up.duration = 3.0f; up.pingPong = true;
    lift.Add<MoverComponent>(up);
    Entity table = Thing(p.scene, "turntable", { 20, -0.5f, 0 }, { 8, 1, 8 });
    RotatorComponent turn; turn.degreesPerSecond = 90.0f;
    table.Add<RotatorComponent>(turn);
    p.Start({ 0, 0, 0 });
    float worst = 0.0f, highest = 0.0f;
    for (int i = 0; i < 360; ++i)
    {
        p.Run(kFrame * 0.5f);
        worst = std::max(worst, std::fabs(p.At().position.y - (lift.Get<TransformComponent>().position.y + 0.5f)));
        highest = std::max(highest, p.At().position.y);
        CHECK(p.Now().grounded);
    }
    std::printf("  lift: at most %.3f m off it, %.2f m up\n", worst, highest);
    CHECK(worst < 0.06f && highest > 5.9f);
    // a quarter turn a second, 2 m from the middle: carried round
    p.At().position = { 22, 0, 0 };
    p.Run(1.0f);
    CHECK(Near(p.At().position.x, 20.0f, 0.15f) && Near(p.At().position.z, -2.0f, 0.15f));
}

static void TestLiftAtAnyFrameRate()
{
    for (const bool withGround : { false, true })
        for (const float rate : { 20.0f, 60.0f, 144.0f, 500.0f, 1000.0f, 3000.0f })
        {
            Played p;
            if (withGround) Ground(p.scene);
            Entity lift = Thing(p.scene, "lift", { 0, 0.3f, 0 }, { 3, 0.5f, 3 });
            MoverComponent up; up.offset = { 0, 3, 0 }; up.duration = 1.0f; up.pingPong = true;
            lift.Add<MoverComponent>(up);
            p.Start({ 0, 0.6f, 0 });
            float worst = 0.0f;
            for (float t = 0; t < 2.0f; t += 1.0f / rate)
            {
                CHECK(p.game.Update(p.scene, 1.0f / rate));
                TransformSystem::Update(p.scene);
                worst = std::max(worst, std::fabs(p.At().position.y - lift.Get<TransformComponent>().position.y - 0.25f));
            }
            std::printf("  lift at %.0f frames a second%s: at most %.3f m off it\n", rate, withGround ? ", over ground" : "", worst);
            CHECK(worst < 0.06f);
        }
}

// A hitch: the lift does not leap away, and nobody is left inside it. A door that closes pushes who stands in its way.
static void TestHitchAndDoor()
{
    for (const int hitch : { 0, 5, 40 })
    {
        Played p;
        Ground(p.scene);
        Entity lift = Thing(p.scene, "lift", { 0, 0.3f, 0 }, { 3, 0.5f, 3 });
        MoverComponent up; up.offset = { 0, 3, 0 }; up.duration = 2.0f; up.pingPong = true;
        lift.Add<MoverComponent>(up);
        p.Start({ 0, 0.6f, 0 });
        for (int i = 0; i < 60; ++i)
        {
            CHECK(p.game.Update(p.scene, i == hitch ? 2.0f : kFrame));
            TransformSystem::Update(p.scene);
        }
        CHECK(Near(p.At().position.y, lift.Get<TransformComponent>().position.y + 0.25f, 0.06f));
    }
    Played p;
    Ground(p.scene);
    Entity door = Thing(p.scene, "door", { -3, 1, 0 }, { 0.2f, 2, 3 });
    MoverComponent shut; shut.offset = { 4, 0, 0 }; shut.duration = 2.0f; shut.pingPong = false;
    door.Add<MoverComponent>(shut);
    p.Start({ 0, 0, 0 });
    p.Run(2.5f);
    std::printf("  door: at %.2f, who stood in its way at %.2f\n", door.Get<TransformComponent>().position.x, p.At().position.x);
    CHECK(Near(p.At().position.x, 1.0f + 0.1f + 0.3f, 0.06f) && Near(p.At().position.y, 0.0f));
}

static void TestManyAndShared()
{
    Scene scene;
    Ground(scene, 1025, 1.0f);
    std::mt19937 random(9);
    std::uniform_real_distribution<float> any(-400.0f, 400.0f), turn(0.0f, 360.0f);
    RockShape shape; shape.detail = 5;
    const std::shared_ptr<Mesh> rock = Rocks::MakeMesh(*Rocks::Base(shape), {}, shape, nullptr);
    for (int i = 0; i < 500; ++i)
    {
        Entity e = scene.CreateEntity("rock");
        e.Add<MeshRendererComponent>().mesh = rock;
        e.Add<RockComponent>().shape = shape;
        e.Add<ColliderComponent>();
        TransformComponent& t = e.Get<TransformComponent>();
        t.position = { any(random), 0.5f, any(random) };
        t.SetEulerDegrees(turn(random), turn(random), turn(random));
        const float s = i % 2 ? 1.0f : 1.7f;
        t.scale = { s, s, s };
    }
    TransformSystem::Update(scene);
    const uint64_t before = Log::LastSequence();
    ScenePhysics physics;
    const auto start = std::chrono::steady_clock::now();
    physics.Begin(scene);
    const auto begun = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) physics.Update(scene);
    const auto updated = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) TransformSystem::Update(scene);
    std::printf("  of which transforms %.3f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - updated).count() / 100.0);
    for (const LogMessage& m : Log::Since(before)) if (m.category == "Physics") std::printf("  %s\n", m.text.c_str());
    std::printf("  a 1025 x 1025 ground and 500 rocks: %.0f ms to begin, %.3f ms a frame while nothing moves\n",
                std::chrono::duration<double, std::milli>(begun - start).count(), std::chrono::duration<double, std::milli>(updated - begun).count() / 100.0);
    CHECK(physics.SolidCount() == 501);
    const std::vector<LogMessage> log = Log::Since(before);
    bool shared = false;
    for (const LogMessage& m : log) shared |= m.text.find(" 2 new shapes") != std::string::npos;       // one hull in two sizes
    CHECK(shared);
}

// Physics is something a scene asks for: with nothing to use it there is no world, and a terrain by itself does not ask.
static void TestOnlyWhenNeeded()
{
    const auto playing = [](Scene& scene, const std::function<void(const ScenePhysics&)>& during)
    {
        const auto physics = std::make_shared<ScenePhysics>();
        const std::unique_ptr<IGameSystem> system = GameSystems::MakePhysicsSystem(physics);
        system->OnStart(scene);
        system->OnUpdate(scene, kFrame);
        during(*physics);
        system->OnUpdate(scene, kFrame);
        const bool running = physics->Running();
        system->OnStop(scene);
        CHECK(!physics->Running());
        return running;
    };
    const auto nothing = [](const ScenePhysics&) {};
    Scene plain;
    Entity ground = Ground(plain);
    Entity cube = Thing(plain, "cube", { 0, 2, 0 }, { 1, 1, 1 }, false);
    CHECK(!ScenePhysics::Needed(plain) && !playing(plain, nothing));
    cube.Add<SpringArmComponent>().collide = false;
    CHECK(!ScenePhysics::Needed(plain));
    cube.Get<SpringArmComponent>().collide = true;
    CHECK(ScenePhysics::Needed(plain) && playing(plain, nothing));
    cube.Remove<SpringArmComponent>();
    // asked for in the middle of the game
    CHECK(playing(plain, [&](const ScenePhysics& p) { CHECK(!p.Running()); cube.Add<ColliderComponent>(); }));
    cube.Remove<ColliderComponent>();
    Entity walker = plain.CreateEntity("walker");
    walker.Add<CharacterControllerComponent>();
    CHECK(ScenePhysics::Needed(plain) && playing(plain, nothing));

    // the terrain's own switch, also while the game runs
    ScenePhysics physics;
    physics.Begin(plain);
    CHECK(Near(Top(physics, 9, 9), 0.0f));
    ground.Get<TerrainComponent>().solid = false;
    physics.Update(plain);
    CHECK(Top(physics, 9, 9) < -999.0f && physics.SolidCount() == 0);
    ground.Get<TerrainComponent>().solid = true;
    physics.Update(plain);
    CHECK(Near(Top(physics, 9, 9), 0.0f));
}

// Shapes are kept: the second Play makes none. A changed mesh gets a new one, a gone one is forgotten.
static void TestShapesAreKept()
{
    ShapeCache& cache = ShapeCache::Get();
    cache.Clear();
    Scene scene;
    Entity ship = scene.CreateEntity("ship");
    ship.Add<ColliderComponent>();
    std::vector<std::shared_ptr<MeshResource>> hulls;
    for (int i = 0; i < 24; ++i)                                                       // 24 pieces, about 400 000 triangles
    {
        hulls.push_back(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("part", 1.0f + i * 0.01f, 130)));
        Entity part = scene.CreateEntity("part", ship);
        part.Get<TransformComponent>().position = { i * 1.5f, 0, 0 };
        part.Add<MeshRendererComponent>().mesh = std::make_shared<Mesh>(hulls.back(), nullptr);
    }
    const auto play = [&]
    {
        ScenePhysics physics;
        const auto start = std::chrono::steady_clock::now();
        physics.Begin(scene);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        CHECK(Near(Top(physics, 0, 0), 1.0f, 0.02f));
        return ms;
    };
    const double first = play(), second = play();
    size_t triangles = 0;
    for (const auto& h : hulls) triangles += h->GetBaseIndexCount() / 3;
    std::printf("  %zu triangles: Play took %.0f ms, the second time %.1f ms\n", triangles, first, second);
    CHECK(cache.Count() == 1 && second < 100.0 && second < first * 0.5);

    ship.Get<TransformComponent>().position = { 0, 50, 0 };                            // elsewhere, turned: still the same shape
    ship.Get<TransformComponent>().SetEulerDegrees(0, 90, 0);
    { ScenePhysics physics; physics.Begin(scene); CHECK(Near(Top(physics, 0, 0), 51.0f, 0.02f)); }
    CHECK(cache.Count() == 1);

    // a very fine, smooth thing: still something to look at, and not painted over
    {
        ColliderComponent c;
        c.shape = ColliderShape::Triangles;
        TransformSystem::Update(scene);
        ColliderShapes::Pose pose;
        CHECK(ColliderShapes::PoseOf(ship.Get<TransformComponent>().world, pose));
        const ColliderShapes::Plan plan = ColliderShapes::PlanFor(scene, ship, c, pose);
        const PhysicsShapePtr shape = ColliderShapes::Make(plan, ColliderShapes::Corners(plan));
        const size_t drawn = shape ? PhysicsShapes::Lines(*shape).size() / 2 : 0;
        CHECK(drawn > 1000 && drawn <= 6000);
    }

    // two boxes of the same mesh are one shape, and the picture of it is its twelve edges
    Scene boxes;
    Entity a = Thing(boxes, "a", { 0, 0, 0 }), b = Thing(boxes, "b", { 5, 0, 0 });
    TransformSystem::Update(boxes);
    const auto plan = [&](Entity e)
    {
        ColliderShapes::Pose pose;
        CHECK(ColliderShapes::PoseOf(e.Get<TransformComponent>().world, pose));
        return ColliderShapes::PlanFor(boxes, e, e.Get<ColliderComponent>(), pose);
    };
    size_t made = 0;
    const std::vector<PhysicsShapePtr> shapes = cache.Make({ plan(a), plan(b) }, &made);
    CHECK(made == 1 && shapes[0] && shapes[0] == shapes[1]);
    ShapeCache::Lines lines;
    for (int i = 0; i < 500 && !lines; ++i) { lines = cache.LinesOf(plan(a)); if (!lines) std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    CHECK(lines && lines->size() == 24 && cache.LinesOf(plan(b)) == lines);
    if (lines) for (const XMFLOAT3& p : *lines) CHECK(Near(std::fabs(p.x), 0.5f) && Near(std::fabs(p.y), 0.5f) && Near(std::fabs(p.z), 0.5f));
    // the lines asked for before there is a shape, and never a wait for them
    a.Get<TransformComponent>().scale = { 3, 1, 1 };
    TransformSystem::Update(boxes);
    lines.reset();
    for (int i = 0; i < 500 && !lines; ++i) { lines = cache.LinesOf(plan(a)); if (!lines) std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    CHECK(lines && lines->size() == 24);
    cache.Make({ plan(a) }, &made);
    CHECK(made == 0);

    // the ship is gone: its shape goes with the next one that is made
    const size_t before = cache.Count();
    hulls.clear();
    scene.Clear();
    b.Get<TransformComponent>().scale = { 1, 7, 1 };
    TransformSystem::Update(boxes);
    cache.Make({ plan(b) }, &made);
    CHECK(made == 1 && cache.Count() == before);
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "what a Collider becomes",                          TestColliderShapes },
        { "a model with many pieces is one Collider",         TestAModelIsOneCollider },
        { "terrain: every square, every hole",                TestTerrainAndHoles },
        { "up a staircase of stones",                         TestStaircaseOfStones },
        { "into a cave, and past a hole",                     TestIntoACave },
        { "walls, the player's own model, changes",           TestWallsAndOwnModel },
        { "a lift and a turntable",                           TestLiftAndTurntable },
        { "ground of any size",                               TestGroundOfAnySize },
        { "a capsule on a turned model",                      TestCapsuleOnATurnedModel },
        { "a lift at any frame rate",                         TestLiftAtAnyFrameRate },
        { "a hitch, and a door that shuts",                   TestHitchAndDoor },
        { "a large scene; shapes are shared",                 TestManyAndShared },
        { "no physics unless something needs it",             TestOnlyWhenNeeded },
        { "shapes are kept between plays",                    TestShapesAreKept },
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
