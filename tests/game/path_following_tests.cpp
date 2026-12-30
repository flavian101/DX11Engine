// Things that go along a path in the game (PathFollowerComponent): at any frame rate the same, there and back, round and round, on a Trigger,
// beside and above it, on the ground, under a turned parent. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "game/GameSystems.h"
#include "game/PathsSystem.h"
#include "physics/TriggerComponent.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/LinkedCopies.h"
#include "scene/path/PathLine.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static Entity MakePath(Scene& scene, const std::vector<XMFLOAT3>& points, bool closed = false, bool corners = false)
{
    Entity e = scene.CreateEntity("path");
    PathComponent path;
    path.closed = closed;
    for (const auto& p : points) path.points.push_back({ p, 1.0f, corners });
    e.Add<PathComponent>(std::move(path));
    return e;
}
static Entity Follow(Scene& scene, Entity path, float speed, PathEnd end)
{
    Entity e = scene.CreateEntity("cart");
    PathFollowerComponent& f = e.Add<PathFollowerComponent>();
    f.path = scene.GetUuid(path);
    f.speed = speed;
    f.atEnd = end;
    return e;
}
static XMFLOAT3 Where(Scene& scene, Entity e) { TransformSystem::Update(scene); return e.Get<TransformComponent>().WorldPosition(); }
static XMFLOAT3 Looks(Scene& scene, Entity e)
{
    TransformSystem::Update(scene);
    const XMFLOAT4X4& w = e.Get<TransformComponent>().world;
    const float l = std::sqrt(w._31 * w._31 + w._32 * w._32 + w._33 * w._33);
    return { w._31 / l, w._32 / l, w._33 / l };
}
static float Apart(const XMFLOAT3& a, const XMFLOAT3& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

struct Playing
{
    Scene& scene;
    GameRuntime game;
    Entity stays;                                             // held at (50, 0, 0): there is no ground
    explicit Playing(Scene& s) : scene(s) { GameSystems::RegisterBuiltIn(game); CHECK(game.Start(scene)); }
    ~Playing() { game.Stop(scene); }
    void Go(float seconds, float fps = 50.0f)
    {
        const int n = static_cast<int>(std::lround(seconds * fps));
        for (int i = 0; i < n; ++i)
        {
            if (stays.IsValid()) stays.Get<TransformComponent>().position = { 50, 0, 0 };
            game.Update(scene, 1.0f / fps);
        }
    }
};

static void TestSpeedAndFrameRate()
{
    XMFLOAT3 at[3];
    int k = 0;
    for (const float fps : { 20.0f, 60.0f, 144.0f })
    {
        Scene scene;
        Entity path = MakePath(scene, { { 0, 0, 0 }, { 20, 3, 5 }, { 30, 0, -10 }, { 60, 8, 0 } });
        Entity cart = Follow(scene, path, 4.0f, PathEnd::Back);
        cart.Get<PathFollowerComponent>().ease = 1.0f;
        Playing p(scene);
        p.Go(5.0f, fps);
        at[k++] = Where(scene, cart);
        const auto line = Paths::LineOf(path);
        CHECK(Apart(at[k - 1], line->At(4.0f * 4.5f).at) < 0.02f);            // one second getting going costs half a second of way
        const float whole = PathFollowing::SecondsFor(cart.Get<PathFollowerComponent>(), line->Length());
        CHECK(std::fabs(whole - (line->Length() / 4.0f + 1.0f)) < 1e-3f);
    }
    CHECK(Apart(at[0], at[1]) < 0.01f && Apart(at[0], at[2]) < 0.01f);

    PathFollowerComponent f;
    f.speed = 5.0f; f.ease = 2.0f; f.atEnd = PathEnd::Stop;
    for (const float length : { 1.0f, 9.0f, 100.0f })
    {
        const float whole = PathFollowing::SecondsFor(f, length);
        float last = 0.0f;
        for (int i = 0; i <= 200; ++i)
        {
            const float t = whole * i / 200.0f, s = PathFollowing::MetresAfter(f, length, t);
            CHECK(s >= last - 1e-4f && s - last <= 5.0f * whole / 200.0f + 1e-3f);
            CHECK(std::fabs(PathFollowing::SecondsAt(f, length, s) - t) < 0.02f * whole);
            last = s;
        }
        CHECK(std::fabs(last - length) < 1e-3f);
    }
}

static void TestEnds()
{
    Scene scene;
    Entity path = MakePath(scene, { { 0, 0, 0 }, { 0, 0, 10 } }), round = MakePath(scene, { { 0, 0, 0 }, { 10, 0, 0 }, { 10, 0, 10 }, { 0, 0, 10 } }, true, true);
    Entity stops = Follow(scene, path, 2.0f, PathEnd::Stop), back = Follow(scene, path, 2.0f, PathEnd::Back), again = Follow(scene, path, 2.0f, PathEnd::Again);
    Entity circles = Follow(scene, round, 5.0f, PathEnd::Again), other = Follow(scene, round, 5.0f, PathEnd::Again), later = Follow(scene, path, 2.0f, PathEnd::Stop);
    other.Get<PathFollowerComponent>().backwards = true;
    later.Get<PathFollowerComponent>().start = 6.0f;
    Entity nothing = Follow(scene, path, 2.0f, PathEnd::Again), still = Follow(scene, path, 0.0f, PathEnd::Again);
    nothing.Get<PathFollowerComponent>().path = Uuid::Generate();              // a path that is gone: it stays where it is
    nothing.Get<TransformComponent>().position = { 7, 7, 7 };
    still.Get<PathFollowerComponent>().start = 4.0f;
    Playing p(scene);
    p.Go(1.0f);
    CHECK(Apart(Where(scene, later), { 0, 0, 8 }) < 0.01f && Apart(Where(scene, nothing), { 7, 7, 7 }) == 0.0f && Apart(Where(scene, still), { 0, 0, 4 }) < 0.01f);
    CHECK(Apart(Where(scene, circles), { 5, 0, 0 }) < 0.01f && Apart(Where(scene, other), { 0, 0, 5 }) < 0.01f);
    p.Go(6.0f);
    CHECK(Apart(Where(scene, stops), { 0, 0, 10 }) < 0.01f && Apart(Where(scene, back), { 0, 0, 6 }) < 0.01f && Apart(Where(scene, again), { 0, 0, 4 }) < 0.01f);
    CHECK(Looks(scene, stops).z > 0.99f && Looks(scene, back).z < -0.99f);
    CHECK(Apart(Where(scene, circles), { 0, 0, 5 }) < 0.02f && Looks(scene, circles).z < -0.99f);           // 35 m of 40
    p.Go(1000.0f, 10.0f);                                                      // a long game: still where it should be
    CHECK(Apart(Where(scene, circles), { 0, 0, 5 }) < 0.1f);
}

static void TestBesideAboveAndTurning()
{
    Scene scene;
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    TerrainEditing::MakeSculptable(scene, ground);
    Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < 65; ++r) for (uint32_t c = 0; c < 65; ++c) h.At(c, r) = 0.25f * h.SampleX(c);

    Entity path = MakePath(scene, { { -20, 10, 0 }, { 0, 10, 0 }, { 0, 20, 20 } }, false, true);
    Entity lane = Follow(scene, path, 5.0f, PathEnd::Stop), walks = Follow(scene, path, 5.0f, PathEnd::Stop), climbs = Follow(scene, path, 5.0f, PathEnd::Stop), stiff = Follow(scene, path, 5.0f, PathEnd::Stop);
    lane.Get<PathFollowerComponent>().side = 2.0f; lane.Get<PathFollowerComponent>().up = 1.0f; lane.Get<PathFollowerComponent>().turnSpeed = 90.0f;
    walks.Get<PathFollowerComponent>().onGround = true;
    climbs.Get<PathFollowerComponent>().level = false; climbs.Get<PathFollowerComponent>().yaw = 180.0f; climbs.Get<PathFollowerComponent>().turnSpeed = 0.0f;
    stiff.Get<PathFollowerComponent>().turns = false;
    // under something turned, scaled and moved it is in the same place
    Entity parent = scene.CreateEntity("parent"), child = Follow(scene, path, 5.0f, PathEnd::Stop);
    parent.Get<TransformComponent>().position = { 3, -4, 5 };
    parent.Get<TransformComponent>().SetEulerDegrees(20.0f, 70.0f, 10.0f);
    parent.Get<TransformComponent>().scale = { 2, 2, 2 };
    scene.SetParent(child, parent);
    Playing p(scene);
    p.Go(2.0f);
    CHECK(Apart(Where(scene, lane), { -10, 11, -2 }) < 0.02f && Looks(scene, lane).x > 0.99f);            // (its right going to +x is -z)
    CHECK(Apart(Where(scene, walks), { -10, -2.5f, 0 }) < 0.02f);
    CHECK(Apart(Where(scene, child), { -10, 10, 0 }) < 0.02f && Looks(scene, child).x > 0.99f);
    CHECK(Looks(scene, stiff).z > 0.99f);
    p.Go(2.5f);                                                               // half a second past the corner: half way round it at 90 degrees a second
    CHECK(Looks(scene, lane).x > 0.6f && Looks(scene, lane).z > 0.6f);
    CHECK(Looks(scene, climbs).z < -0.85f && Looks(scene, climbs).y < -0.4f);                             // turned round by 'yaw', and down the slope behind it
    p.Go(1.0f);
    CHECK(Looks(scene, lane).z > 0.99f && std::fabs(Looks(scene, lane).y) < 1e-3f);

    // the path hangs on something that moves: what follows it goes along
    path.Get<TransformComponent>().position.y = 100.0f;
    p.Go(0.1f);
    CHECK(Where(scene, child).y > 105.0f);
}

static void TestOnATrigger()
{
    Scene scene;
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>().size = { 4, 4, 4 };
    area.Get<TransformComponent>().position = { 100, 0, 0 };
    Entity somebody = scene.CreateEntity("somebody");
    somebody.Add<CharacterControllerComponent>();
    somebody.Get<TransformComponent>().position = { 50, 0, 0 };
    Entity path = MakePath(scene, { { 0, 0, 0 }, { 0, 0, 10 } });
    Entity lift = Follow(scene, path, 5.0f, PathEnd::Back), once = Follow(scene, path, 5.0f, PathEnd::Stop), tour = Follow(scene, path, 1.0f, PathEnd::Again);
    for (Entity e : { lift, once, tour }) { e.Get<PathFollowerComponent>().trigger = scene.GetUuid(area); e.Get<PathFollowerComponent>().stay = 0.5f; }
    Playing p(scene);
    p.Go(1.0f);
    CHECK(Where(scene, lift).z == 0.0f && Where(scene, once).z == 0.0f && Where(scene, tour).z == 0.0f);
    p.stays = somebody;
    area.Get<TransformComponent>().position = { 50, 0, 0 };
    p.Go(3.0f);
    CHECK(std::fabs(Where(scene, lift).z - 10.0f) < 0.01f && std::fabs(Where(scene, once).z - 10.0f) < 0.01f && Where(scene, tour).z > 2.0f);
    area.Get<TransformComponent>().position = { 100, 0, 0 };
    p.Go(1.5f);
    CHECK(Where(scene, lift).z < 6.0f && Where(scene, lift).z > 4.0f && Looks(scene, lift).z < 0.0f && std::fabs(Where(scene, once).z - 10.0f) < 0.01f);
    p.Go(3.0f);
    CHECK(std::fabs(Where(scene, lift).z) < 0.01f && Where(scene, tour).z > 7.0f);
}

// a linked copy keeps the path and the trigger it was given; the rest is the original's
static void TestLinkedCopies()
{
    Scene scene;
    Entity a = MakePath(scene, { { 0, 0, 0 }, { 0, 0, 10 } }), b = MakePath(scene, { { 5, 0, 0 }, { 5, 0, 10 } });
    Entity cart = Follow(scene, a, 5.0f, PathEnd::Back);
    Entity copy = Follow(scene, b, 5.0f, PathEnd::Back);
    LinkedCopies::Link(scene, cart, copy);
    cart.Get<PathFollowerComponent>().speed = 3.0f;
    LinkedCopies::SyncFrom(scene, { cart });
    CHECK(copy.Get<PathFollowerComponent>().path == scene.GetUuid(b) && copy.Get<PathFollowerComponent>().speed == 3.0f);
}

int main()
{
    UseBuiltinComponents();
    const std::pair<const char*, void (*)()> tests[] = { { "speed and frame rate", TestSpeedAndFrameRate }, { "ends", TestEnds }, { "beside, above and turning", TestBesideAboveAndTurning },
                                                         { "on a trigger", TestOnATrigger }, { "linked copies", TestLinkedCopies } };
    for (const auto& [name, test] : tests) { std::printf("%s\n", name); std::fflush(stdout); test(); }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
