// Putting things down on other things (ScenePlacement): drop to ground, moving on surfaces, onto a corner. No GPU: meshes are built
// without a device.
#include "editor/ScenePlacement.h"
#include "editor/SceneEditing.h"
#include "scene/Scene.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/TerrainSettings.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 2e-3f) { return std::fabs(a - b) < e; }

static std::shared_ptr<Mesh> Cube(float size) { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", size)), nullptr); }
static std::shared_ptr<Mesh> Sphere(float radius)
{
    return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("sphere", radius)), nullptr);
}

static Entity Add(Scene& scene, const char* name, XMFLOAT3 position, std::shared_ptr<Mesh> mesh, XMFLOAT3 scale = { 1, 1, 1 },
                  XMFLOAT3 rotationRadians = { 0, 0, 0 }, Entity parent = {})
{
    Entity e = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
    auto& t = e.Get<TransformComponent>();
    t.position = position;
    t.scale = scale;
    XMStoreFloat4(&t.rotation, XMQuaternionRotationRollPitchYaw(rotationRadians.x, rotationRadians.y, rotationRadians.z));
    if (mesh) e.Add<MeshRendererComponent>().mesh = std::move(mesh);
    return e;
}

// a floor 40 m across whose top is at height 0
static Entity Floor(Scene& scene) { return Add(scene, "floor", { 0, -0.5f, 0 }, Cube(1.0f), { 40, 1, 40 }); }

static float Y(Entity e) { return e.Get<TransformComponent>().world._42; }
static XMFLOAT3 Up(Entity e)
{
    const XMFLOAT4X4& w = e.Get<TransformComponent>().world;
    XMFLOAT3 up;
    XMStoreFloat3(&up, XMVector3Normalize(XMVectorSet(w._21, w._22, w._23, 0)));
    return up;
}

static PickResult Down(Scene& scene, XMFLOAT3 from, const std::vector<Entity>& moving)
{
    return ScenePlacement::Cast(scene, Ray(XMVectorSet(from.x, from.y, from.z, 1), XMVectorSet(0, -1, 0, 0)),
                                ScenePlacement::Subtrees(scene, moving));
}

// Things fall until they rest on what is under them, by their own lowest point; one sunk in comes up; one over nothing stays.
static void TestDropRestsOnWhatIsBelow()
{
    Scene scene;
    Floor(scene);
    Entity cube = Add(scene, "cube", { 0, 5, 0 }, Cube(1.0f));
    Entity ball = Add(scene, "ball", { 4, 7, 2 }, Sphere(0.5f));
    Entity sunk = Add(scene, "sunk", { -4, 0.2f, 0 }, Cube(1.0f));
    Entity beyond = Add(scene, "beyond", { 100, 5, 0 }, Cube(1.0f));
    TransformSystem::Update(scene);

    CHECK(ScenePlacement::Drop(scene, { cube, ball, sunk, beyond }) == 3);
    CHECK(Near(Y(cube), 0.5f));
    CHECK(Near(Y(ball), 0.5f, 0.01f));                     // a ball touches with its belly: its centre is a radius up
    CHECK(Near(Y(sunk), 0.5f));
    CHECK(Near(Y(beyond), 5.0f));                          // nothing under it
    CHECK(Near(cube.Get<TransformComponent>().world._41, 0.0f) && Near(ball.Get<TransformComponent>().world._43, 2.0f));   // only down
    CHECK(ScenePlacement::Drop(scene, { cube }) == 0);    // resting already
}

// A pile: dropped together, the lower one falls first and the upper one lands on it. A stone half over another rests on it.
static void TestDropPilesUp()
{
    Scene scene;
    Floor(scene);
    Entity upper = Add(scene, "upper", { 0.4f, 9, 0 }, Cube(1.0f));      // listed first, but it is higher
    Entity lower = Add(scene, "lower", { 0, 3, 0 }, Cube(1.0f));
    TransformSystem::Update(scene);

    CHECK(ScenePlacement::Drop(scene, { upper, lower }) == 2);
    CHECK(Near(Y(lower), 0.5f));
    CHECK(Near(Y(upper), 1.5f));                                         // on the lower one, though only 0.6 of it is over it

    // A tilted stone: its lowest corner is over the floor, but its other corner is over a block and touches that first. (Its box's
    // bottom, or its lowest point alone, would put it down into the block.)
    Entity block = Add(scene, "block", { 11.5f, 0.5f, 0 }, Cube(1.0f), { 2, 1, 2 });          // x 10.5 .. 12.5, top at 1
    const float turn = XMConvertToRadians(20.0f);
    Entity tilted = Add(scene, "tilted", { 10, 6, 0 }, Cube(1.0f), { 1, 1, 1 }, { 0, 0, turn });
    TransformSystem::Update(scene);
    CHECK(ScenePlacement::Drop(scene, { tilted }) == 1);
    const float highCorner = 0.5f * std::sin(turn) - 0.5f * std::cos(turn);  // the (+0.5, -0.5) corner, turned: below the centre
    CHECK(Near(Y(tilted), 1.0f - highCorner, 0.01f));
    (void)block;
}

// A model's root has no mesh; its parts do. The parts decide where it rests, the root moves, and they move with it.
static void TestDropMovesTheRootByItsParts()
{
    Scene scene;
    Floor(scene);
    Entity root = Add(scene, "statue", { 2, 6, 0 }, nullptr);
    Entity part = Add(scene, "base", { 0, -1, 0 }, Cube(1.0f), { 1, 1, 1 }, { 0, 0, 0 }, root);    // its bottom 1.5 below the root
    TransformSystem::Update(scene);

    CHECK(ScenePlacement::Drop(scene, { part, root }) == 1);              // the part is under the root: only the root moves
    CHECK(Near(Y(root), 1.5f) && Near(Y(part), 0.5f));
    CHECK(Near(part.Get<TransformComponent>().position.y, -1.0f));        // the part kept its place on the model
}

// Water is not ground: a stone dropped into a lake goes to the bottom.
static void TestDropGoesThroughWater()
{
    Scene scene;
    Floor(scene);
    Entity water = Add(scene, "lake", { 0, 2, 0 }, Cube(1.0f), { 20, 0.1f, 20 });
    water.Add<WaterComponent>();
    Entity stone = Add(scene, "stone", { 1, 6, 1 }, Cube(1.0f));
    TransformSystem::Update(scene);

    ScenePlacement::Drop(scene, { stone });
    CHECK(Near(Y(stone), 0.5f));
}

// Align: on a slope it is turned so its up is the slope's normal, and it rests on it (not floating over the low side).
static void TestDropAlignsToASlope()
{
    Scene scene;
    const float tilt = XM_PI / 6.0f;                                       // 30 degrees
    Add(scene, "slope", { 0, 0, 0 }, Cube(1.0f), { 40, 1, 40 }, { 0, 0, tilt });
    Entity rock = Add(scene, "rock", { 0, 8, 0 }, Cube(1.0f));
    TransformSystem::Update(scene);

    ScenePlacement::DropOptions options;
    options.align = true;
    CHECK(ScenePlacement::Drop(scene, { rock }, options) == 1);
    const XMFLOAT3 up = Up(rock);
    const XMFLOAT3 normal{ -std::sin(tilt), std::cos(tilt), 0.0f };       // a slab turned about z: its top faces up and to -x
    CHECK(Near(up.x, normal.x, 0.01f) && Near(up.y, normal.y, 0.01f) && Near(up.z, 0.0f, 0.01f));

    // resting: the rock's centre is half its height above the slab's top, along the normal
    const XMFLOAT4X4& w = rock.Get<TransformComponent>().world;
    const float aboveTop = w._41 * normal.x + w._42 * normal.y + w._43 * normal.z;     // the slab's top plane passes 0.5 from its centre
    CHECK(Near(aboveTop, 0.5f + 0.5f, 0.01f));
}

// Moving on surfaces: the foot goes onto the point under the mouse (on top of another object), against a wall by its side, and with
// Align it stands square to the surface.
static void TestPlaceOnSurfaces()
{
    Scene scene;
    Floor(scene);
    Entity block = Add(scene, "block", { 5, 1, 5 }, Cube(2.0f));                 // top at 2
    Entity wall = Add(scene, "wall", { -10, 3, 0 }, Cube(1.0f), { 1, 6, 10 });  // its +x face at -9.5
    Entity stone = Add(scene, "stone", { 0, 0.5f, 0 }, Cube(1.0f));
    TransformSystem::Update(scene);

    // onto the block
    const PickResult onBlock = Down(scene, { 5.2f, 20, 4.9f }, { stone });
    CHECK(onBlock.entity == block);
    CHECK(ScenePlacement::PlaceOn(scene, { stone }, stone, onBlock, false));
    const XMFLOAT4X4& w = stone.Get<TransformComponent>().world;
    CHECK(Near(w._41, 5.2f) && Near(w._42, 2.5f) && Near(w._43, 4.9f));

    // the ray from above passes through the stone itself (it is what is being placed)
    const PickResult again = Down(scene, { 5.2f, 20, 4.9f }, { stone });
    CHECK(again.entity == block);

    // against the wall: its side touches the wall, it does not sink into it
    const PickResult onWall = ScenePlacement::Cast(scene, Ray(XMVectorSet(10, 3, 1, 1), XMVectorSet(-1, 0, 0, 0)),
                                                   ScenePlacement::Subtrees(scene, { stone }));
    CHECK(onWall.entity == wall && Near(onWall.normal.x, 1.0f));
    CHECK(ScenePlacement::PlaceOn(scene, { stone }, stone, onWall, false));
    CHECK(Near(stone.Get<TransformComponent>().world._41, -9.0f) && Near(stone.Get<TransformComponent>().world._42, 3.0f));

    // aligned to the wall: its up is the wall's normal
    CHECK(ScenePlacement::PlaceOn(scene, { stone }, stone, onWall, true));
    CHECK(Near(Up(stone).x, 1.0f, 0.01f));
    CHECK(Near(stone.Get<TransformComponent>().world._41, -9.0f));

    // a group moves as one: the second keeps its offset from the first
    Entity pebble = Add(scene, "pebble", { 2, 0.25f, 0 }, Cube(0.5f));
    stone.Get<TransformComponent>().position = { 0, 0.5f, 0 };
    stone.Get<TransformComponent>().rotation = { 0, 0, 0, 1 };
    TransformSystem::Update(scene);
    CHECK(ScenePlacement::PlaceOn(scene, { stone, pebble }, stone, Down(scene, { 5, 20, 5 }, { stone, pebble }), false));
    const float dx = pebble.Get<TransformComponent>().world._41 - stone.Get<TransformComponent>().world._41;
    CHECK(Near(dx, 2.0f));
    CHECK(Near(Y(stone), 2.5f));                       // on the block; the pebble hangs over its edge with it
}

// Vertex snap: the group's nearest corner goes exactly onto the target.
static void TestSnapToVertex()
{
    Scene scene;
    Entity a = Add(scene, "a", { 0, 0, 0 }, Cube(1.0f));                       // corners at +-0.5
    TransformSystem::Update(scene);
    CHECK(ScenePlacement::SnapToVertex(scene, { a }, { 3.0f, 1.0f, 0.4f }));
    const XMFLOAT4X4& w = a.Get<TransformComponent>().world;
    CHECK(Near(w._41, 2.5f) && Near(w._42, 0.5f) && Near(w._43, -0.1f));        // its (+0.5, +0.5, +0.5) corner is on the target
    CHECK(!ScenePlacement::SnapToVertex(scene, { a }, { 3.0f, 1.0f, 0.4f }));   // already there
}

// A terrain: dropping lands on the ground, and the selection may not be a terrain itself.
static void TestDropOntoTerrain()
{
    Scene scene;
    TerrainSettings s;
    s.columns = 65; s.rows = 65; s.spacing = 1.0f; s.amplitude = 0.0f;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, nullptr);
    ground.Get<TransformComponent>().position = { 0, 3, 0 };
    Entity crate = Add(scene, "crate", { 1, 10, 1 }, Cube(1.0f));
    TransformSystem::Update(scene);

    CHECK(ScenePlacement::Drop(scene, { crate, ground }) == 1);
    CHECK(Near(Y(crate), 3.5f));
    CHECK(Near(ground.Get<TransformComponent>().position.y, 3.0f));
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "placement: drop rests on what is below",        TestDropRestsOnWhatIsBelow },
        { "placement: dropping a pile",                    TestDropPilesUp },
        { "placement: a model's parts decide, its root moves", TestDropMovesTheRootByItsParts },
        { "placement: water is not ground",                TestDropGoesThroughWater },
        { "placement: align to a slope",                   TestDropAlignsToASlope },
        { "placement: moving on surfaces",                 TestPlaceOnSurfaces },
        { "placement: snap to a vertex",                   TestSnapToVertex },
        { "placement: drop onto a terrain",                TestDropOntoTerrain },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll placement tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
