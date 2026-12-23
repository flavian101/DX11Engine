// DropToRest: things of a scene fall, tumble and stay where they come to rest, without a Collider in sight. No GPU, no window.
#include "physics/DropToRest.h"
#include "physics/ColliderShapes.h"
#include "physics/RigidBodyComponent.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/EditorFlags.h"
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

static std::shared_ptr<Mesh> Shape(bool round)
{
    static const auto cube = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    static const auto ball = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("ball", 0.5f, 12)), nullptr);
    return round ? ball : cube;
}

static Entity Thing(Scene& scene, const char* name, const XMFLOAT3& at, const XMFLOAT3& size, bool round = false, Entity parent = {})
{
    Entity e = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
    e.Get<TransformComponent>().position = at;
    e.Get<TransformComponent>().scale = size;
    e.Add<MeshRendererComponent>().mesh = Shape(round);
    return e;
}

static float LowestCorner(Entity e)
{
    float lowest = 1e9f;
    for (int i = 0; i < 8; ++i)
        lowest = std::min(lowest, XMVectorGetY(XMVector3TransformCoord(XMVectorSet(i & 1 ? 0.5f : -0.5f, i & 2 ? 0.5f : -0.5f, i & 4 ? 0.5f : -0.5f, 1), e.Get<TransformComponent>().World())));
    return lowest;
}

static void TestOntoWhatOneSees()
{
    Scene scene;
    Thing(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    Entity tilted = Thing(scene, "tilted", { 0, 3, 0 }, { 1, 1, 1 });
    tilted.Get<TransformComponent>().SetEulerDegrees(20, 0, 50);
    Entity a = Thing(scene, "a", { 5, 0.9f, 0 }, { 1, 1, 1 }), b = Thing(scene, "b", { 5.1f, 2.2f, 0.1f }, { 1, 1, 1 });
    Entity other = Thing(scene, "not chosen", { -5, 4, 0 }, { 1, 1, 1 });
    const DropResult r = DropToRest(scene, { tilted, a, b });
    CHECK(r.moved == 3 && r.lost == 0 && r.cannot == 0 && r.seconds > 0.5f && r.seconds < 14.0f);
    CHECK(Near(LowestCorner(tilted), 0.0f, 0.02f) && Near(tilted.Get<TransformComponent>().position.y, 0.5f, 0.03f));                    // it fell on a side
    CHECK(Near(a.Get<TransformComponent>().position.y, 0.5f, 0.02f) && Near(b.Get<TransformComponent>().position.y, 1.5f, 0.03f));       // one on the other
    CHECK(other.Get<TransformComponent>().position.y == 4.0f && !tilted.Has<ColliderComponent>() && !tilted.Has<RigidBodyComponent>());
    const XMFLOAT3 rests = b.Get<TransformComponent>().position;
    const DropResult again = DropToRest(scene, { tilted, a, b });                  // once more: nothing to do
    const XMFLOAT3 still = b.Get<TransformComponent>().position;
    std::printf("  a second time: %zu moved, by %.4f %.4f %.4f\n", again.moved, still.x - rests.x, still.y - rests.y, still.z - rests.z);
    CHECK(again.moved == 0 || (Near(b.Get<TransformComponent>().position.x, rests.x, 5e-3f) && Near(b.Get<TransformComponent>().position.y, rests.y, 5e-3f)));

    // sunk into the floor: it comes out
    Entity sunk = Thing(scene, "sunk", { 10, 0.1f, 0 }, { 1, 1, 1 });
    CHECK(DropToRest(scene, { sunk }).moved == 1 && Near(LowestCorner(sunk), 0.0f, 0.02f));
    // what is hidden does not hold it
    Entity shelf = Thing(scene, "shelf", { 15, 2, 0 }, { 2, 0.2f, 2 }), book = Thing(scene, "book", { 15, 3, 0 }, { 0.5f, 0.5f, 0.5f });
    CHECK(DropToRest(scene, { book }).moved == 1 && Near(LowestCorner(book), 2.1f, 0.02f));
    EditorFlags::SetHidden(shelf, true);
    CHECK(DropToRest(scene, { book }).moved == 1 && Near(LowestCorner(book), 0.0f, 0.02f));
}

static void TestWhatCannot()
{
    Scene scene;
    Entity high = Thing(scene, "high", { 0, 5, 0 }, { 1, 1, 1 }), lamp = scene.CreateEntity("lamp"), ground = scene.CreateEntity("ground");
    ground.Get<TransformComponent>().position = { 100, 0, 0 };
    ground.Add<TerrainComponent>().heightfield = std::make_shared<Heightfield>(9u, 9u, 1.0f);
    DropResult r = DropToRest(scene, { high, lamp, ground, Entity() });
    CHECK(r.moved == 0 && r.lost == 1 && r.cannot == 2 && high.Get<TransformComponent>().position.y == 5.0f && ground.Get<TransformComponent>().position.x == 100.0f);
    CHECK(DropToRest(scene, {}).moved == 0);
    // off the edge of a small floor: back to where it was
    Thing(scene, "floor", { 0, 0, 0 }, { 1, 0.2f, 1 });
    Entity edge = Thing(scene, "edge", { 0.9f, 2, 0 }, { 1, 1, 1 });
    r = DropToRest(scene, { high, edge });
    CHECK(r.moved == 1 && r.lost == 1 && edge.Get<TransformComponent>().position.y == 2.0f && Near(high.Get<TransformComponent>().position.y, 0.6f, 0.03f));
}

// A model of pieces under a turned, larger parent; its Collider when it has one
static void TestWholeObjects()
{
    Scene scene;
    Thing(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    Entity room = scene.CreateEntity("room");
    room.Get<TransformComponent>().position = { 3, 1, 0 };
    room.Get<TransformComponent>().scale = { 2, 2, 2 };
    room.Get<TransformComponent>().SetEulerDegrees(0, 70, 0);
    Entity model = scene.CreateEntity("model", room);
    model.Get<TransformComponent>().position = { 0, 1, 0 };
    Entity low = Thing(scene, "low", { 0, 0, 0 }, { 1, 0.5f, 1 }, false, model), high = Thing(scene, "high", { 0, 0.5f, 0 }, { 0.5f, 0.5f, 0.5f }, false, model);
    CHECK(DropToRest(scene, { model, high }).moved == 1);                           // (what hangs on it goes with it)
    CHECK(Near(LowestCorner(low), 0.0f, 0.02f) && high.Get<TransformComponent>().position.y == 0.5f && Near(low.Get<TransformComponent>().WorldPosition().x, 3.0f, 0.05f));
    CHECK(room.Get<TransformComponent>().position.y == 1.0f && Near(model.Get<TransformComponent>().scale.x, 1.0f));

    Entity wide = Thing(scene, "wide", { -8, 3, 0 }, { 1, 1, 1 });
    ColliderComponent c;
    c.shape = ColliderShape::Box; c.size = { 1, 3, 1 };
    wide.Add<ColliderComponent>(c);
    CHECK(DropToRest(scene, { wide }).moved == 1 && Near(wide.Get<TransformComponent>().position.y, 1.5f, 0.03f));
}

// The one the plan asks for: a pile of stones on a hill settles without shaking, the same way every time, and quickly
static void TestAPileOfStones()
{
    XMFLOAT3 first[2];
    for (int run = 0; run < 2; ++run)
    {
        Scene scene;
        Entity ground = scene.CreateEntity("ground");
        auto heights = std::make_shared<Heightfield>(257u, 257u, 1.0f);
        for (uint32_t r = 0; r < 257; ++r) for (uint32_t c = 0; c < 257; ++c) heights->At(c, r) = 3.0f * std::sin(c * 0.1f) + 2.0f * std::cos(r * 0.13f);
        ground.Add<TerrainComponent>().heightfield = heights;
        std::vector<Entity> stones;
        for (int i = 0; i < 60; ++i)
        {
            Entity s = Thing(scene, "stone", { std::sin(i * 2.4f) * 0.8f, 6.0f + i * 0.35f, std::cos(i * 2.4f) * 0.8f }, { 0.9f, 0.5f, 0.7f }, true);
            s.Get<TransformComponent>().SetEulerDegrees(i * 31.0f, i * 17.0f, i * 53.0f);
            stones.push_back(s);
        }
        const auto start = std::chrono::steady_clock::now();
        const DropResult r = DropToRest(scene, stones);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        float sunk = 0.0f, floats = -1e9f;
        for (Entity s : stones)
        {
            const XMFLOAT3 p = s.Get<TransformComponent>().WorldPosition();
            const uint32_t c = static_cast<uint32_t>(p.x + 128.0f), row = static_cast<uint32_t>(p.z + 128.0f);
            const float under = static_cast<const Heightfield&>(*heights).At(c, row);
            sunk = std::max(sunk, under - p.y);
            floats = std::max(floats, p.y - under);
        }
        std::printf("  60 stones on a hill of 257 x 257: %.1f s of falling in %.0f ms; %zu moved, highest %.2f m up\n", r.seconds, ms, r.moved, floats);
        CHECK(r.moved == 60 && r.lost == 0 && r.seconds < 12.0f && sunk < 0.3f && floats < 3.0f);
        CHECK(ms < 6000.0);
        first[run] = stones[40].Get<TransformComponent>().position;
        const DropResult again = DropToRest(scene, stones);                         // they lie still: hardly anything goes on
        CHECK(again.seconds < 3.0f);
    }
    CHECK(first[0].x == first[1].x && first[0].y == first[1].y);
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "onto what one sees",      TestOntoWhatOneSees },
        { "what cannot fall",        TestWhatCannot },
        { "whole objects",           TestWholeObjects },
        { "a pile of stones",        TestAPileOfStones },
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
