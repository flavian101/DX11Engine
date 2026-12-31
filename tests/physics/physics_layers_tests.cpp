// Who meets whom (physics/PhysicsLayers): the table and its file, every pair of kinds of things with the tick and without, rays and sweeps that are stopped by
// some layers only, what a character's own searches see, and a scene whose objects name their layer. No GPU, no window.
#include "core/Log.h"
#include "game/BuiltinComponents.h"
#include "physics/PhysicsWorld.h"
#include "physics/ScenePhysics.h"
#include "project/EngineAssetBridge.h"
#include "scene/Components.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

using namespace DXEngine;
using namespace DirectX;
using L = PhysicsLayers;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 0.03f) { return std::fabs(a - b) <= e; }
static constexpr float kFrame = 1.0f / 60.0f;

static void TestTheTable()
{
    L t;
    CHECK(t.Count() == L::kBuiltIn && t.Find("world") == L::kWorld && t.Find("things") == L::kThings && t.Find("characters") == L::kCharacters && t.Find("camera") == L::kCamera);
    CHECK(t.Find("") == -1 && t.Find("World") == -1 && t.Of("", L::kThings) == L::kThings && t.Of("nobody", L::kWorld) == L::kWorld && t.Of("camera", L::kWorld) == L::kCamera);
    // as it was before there were layers
    for (int a = 0; a < L::kCamera; ++a)
        for (int b = 0; b < L::kCamera; ++b) CHECK(t.Meets(a, b) == !(a == L::kCharacters && b == L::kCharacters));
    CHECK(t.Meets(L::kCamera, L::kWorld) && t.Meets(L::kCamera, L::kThings) && !t.Meets(L::kCamera, L::kCharacters));

    const int barrier = t.Add("  Barrier "), foes = t.Add("Foes of the player", L::kCharacters), again = t.Add("barrier");
    CHECK(barrier == 4 && foes == 5 && again == 6);
    CHECK(t.All()[4].id == "barrier" && t.All()[4].name == "Barrier" && t.All()[5].id == "foesOfThePlayer" && t.All()[6].id == "barrier2");
    CHECK(t.Add("  ") == -1 && t.Add("\xC3\xA4\xC3\xB6") == 7 && t.All()[7].id == "layer");
    for (int other = 0; other < 4; ++other) CHECK(t.Meets(barrier, other) == t.Meets(L::kWorld, other) && t.Meets(foes, other) == t.Meets(L::kCharacters, other));
    CHECK(t.Meets(barrier, barrier) && !t.Meets(foes, foes) && t.Meets(barrier, foes) && !t.Meets(foes, L::kCharacters) && t.Meets(again, barrier));

    t.SetMeets(barrier, L::kThings, false);
    CHECK(!t.Meets(L::kThings, barrier) && !t.Meets(barrier, L::kThings) && t.Meets(barrier, L::kCharacters));
    CHECK(!t.MetBy(barrier).Has(L::kThings) && t.MetBy(barrier).Has(L::kWorld) && t.MetBy(barrier) == t.MetBy(barrier));
    const LayerMask two = t.Mask({ "barrier", "things", "nobody" });
    CHECK(two.Has(barrier) && two.Has(L::kThings) && !two.Has(L::kWorld) && t.Mask({}).bits == 0 && LayerMask{}.Has(15) && (t.Mask({ "world" }) | two).Has(L::kWorld));

    // another name keeps the id; what is always there keeps both
    CHECK(t.Rename(barrier, " Fence ") && t.All()[4].name == "Fence" && t.Find("barrier") == barrier && !t.Rename(barrier, " ") && !t.Rename(L::kWorld, "All") && !t.Rename(99, "x"));

    // one goes: whatever the others meet stays
    t.SetMeets(again, foes, false);
    CHECK(!t.Remove(L::kCamera) && !t.Remove(99) && t.Remove(barrier) && t.Find("barrier") == -1);
    const int foesNow = t.Find("foesOfThePlayer"), againNow = t.Find("barrier2");
    CHECK(foesNow == 4 && againNow == 5 && !t.Meets(foesNow, againNow) && !t.Meets(foesNow, foesNow) && t.Meets(foesNow, L::kWorld) && t.Meets(againNow, L::kThings) && t.Meets(againNow, againNow));

    while (t.Count() < L::kMost) CHECK(t.Add("more") >= 0);
    CHECK(t.Add("too many") == -1 && t.Count() == L::kMost);
    t.SetMeets(15, 14, false);
    CHECK(!t.Meets(14, 15) && t.Meets(15, 15));
    t.SetMeets(-1, 3, false); t.SetMeets(3, 16, false);
}

static void TestTheFile()
{
    CHECK(L().ToJson().Size() == 0 && L::FromJson(L().ToJson()) == L() && L::FromJson({}) == L());
    L t;
    const int barrier = t.Add("Barrier"), foes = t.Add("Foes", L::kCharacters);
    t.SetMeets(barrier, L::kThings, false);
    t.SetMeets(L::kCharacters, foes, true);
    t.SetMeets(L::kCharacters, L::kCharacters, true);
    t.Rename(barrier, "Fence");
    CHECK(L::FromJson(t.ToJson()) == t);
    // only a tick is another one: that is said, too
    L ticked;
    ticked.SetMeets(L::kThings, L::kThings, false);
    CHECK(L::FromJson(ticked.ToJson()) == ticked && !ticked.ToJson().Has("layers"));
    L all;
    all.SetMeets(L::kCharacters, L::kCharacters, true);
    all.SetMeets(L::kCharacters, L::kCamera, true);
    CHECK(L::FromJson(all.ToJson()) == all);

    // what makes no sense is left out
    const auto read = [](const char* text) { const auto r = Json::Parse(text); CHECK(r.ok); return L::FromJson(r.value); };
    const L odd = read(R"({ "layers": [ { "id": "a" }, { "name": "no id" }, { "id": "world", "name": "Mine" }, 7, { "id": "a", "name": "twice" } ], "apart": [ ["a", "things"], ["a"], ["ghost", "a"], 3 ] })");
    CHECK(odd.Count() == 5 && odd.All()[4].name == "a" && !odd.Meets(4, L::kThings) && odd.Meets(4, L::kWorld) && odd.Meets(4, 4) && odd.All()[0].name == "World");
    // only new layers: the rest is as at first
    const L named = read(R"({ "layers": [ { "id": "a", "name": "A" } ] })");
    CHECK(named.Count() == 5 && named.Meets(4, L::kCharacters) && !named.Meets(L::kCharacters, L::kCharacters));
    std::string many = "{ \"layers\": [";
    for (int i = 0; i < 40; ++i) many += (i ? ",{\"id\":\"l" : "{\"id\":\"l") + std::to_string(i) + "\"}";
    CHECK(read((many + "] }").c_str()).Count() == L::kMost);
}

// ---- what meets what in a world
struct Two
{
    L layers;
    int a, b;
    explicit Two(bool meet) { a = layers.Add("A"); b = layers.Add("B"); layers.SetMeets(a, b, meet); }
};
static PhysicsWorld::BodyDesc Box(const XMFLOAT3& half, const XMFLOAT3& at, std::optional<int> layer = {}, bool falls = false)
{
    PhysicsWorld::BodyDesc d{ .shape = PhysicsShapes::Box(half), .position = at };
    d.layer = layer;
    if (falls) d.falls = PhysicsWorld::Falls{};
    return d;
}
static void Run(PhysicsWorld& w, float seconds) { for (float t = 0.0f; t < seconds; t += kFrame) { w.FinishMoves(); w.Step(kFrame); } }

static void TestEveryPair()
{
    for (const bool meet : { true, false })
    {
        const Two t(meet);
        // something that falls (A), over something of B that stands, was moved, or fell itself
        for (const char* kind : { "still", "moved", "falls" })
            for (const bool many : { false, true })
            {
                PhysicsWorld w(t.layers);
                w.Add(Box({ 20, 0.5f, 20 }, { 0, -0.5f, 0 }));
                const std::string is = kind;
                const PhysicsWorld::Body under = w.Add(Box({ 1, 0.5f, 1 }, { 0, 0.5f, 0 }, t.b, is == "falls"));
                if (is == "moved") { w.MoveTo(under, { 0, 0.4f, 0 }, { 0, 0, 0, 1 }); w.FinishMoves(); w.MoveTo(under, { 0, 0.5f, 0 }, { 0, 0, 0, 1 }); w.FinishMoves(); }
                const PhysicsWorld::BodyDesc desc = Box({ 0.25f, 0.25f, 0.25f }, { 0, 2, 0 }, t.a, true);
                const PhysicsWorld::Body box = many ? w.AddMany({ desc }).front() : w.Add(desc);
                Run(w, 3.0f);
                const float y = w.StateOf(box).position.y;
                if (!Near(y, meet ? 1.25f : 0.25f)) { std::printf("  %s, %s: it lies at %.2f\n", kind, meet ? "meets" : "does not meet", y); ++g_failed; }
            }
        // a character of A walks against a wall of B that stands, was moved, or is heavy and could fall
        for (const char* kind : { "still", "moved", "falls" })
        {
            PhysicsWorld w(t.layers);
            w.Add(Box({ 20, 0.5f, 20 }, { 0, -0.5f, 0 }));
            const std::string is = kind;
            PhysicsWorld::BodyDesc wall = Box({ 1, 1, 0.5f }, { 0, 1, 3 }, t.b, is == "falls");
            if (wall.falls) wall.falls->mass = 5000.0f;
            const PhysicsWorld::Body body = w.Add(wall);
            if (is == "moved") { w.MoveTo(body, { 0, 1, 3.5f }, { 0, 0, 0, 1 }); w.FinishMoves(); w.MoveTo(body, { 0, 1, 3 }, { 0, 0, 0, 1 }); w.FinishMoves(); }
            const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0, 0 }, t.a);
            CharacterState s;
            for (int i = 0; i < 180; ++i) { w.FinishMoves(); w.Step(kFrame); s = w.MoveCharacter(who, { .walk = { 0, 0, 2 } }, kFrame); }
            if (!(meet ? s.feet.z < 2.3f : s.feet.z > 5.9f)) { std::printf("  a character, %s, %s: it came to %.2f\n", kind, meet ? "meets" : "does not meet", s.feet.z); ++g_failed; }
            CHECK(s.grounded && Near(s.feet.y, 0.0f));
        }
    }
    // without a choice each is on the layer that fits it
    L apart;
    apart.SetMeets(L::kWorld, L::kThings, false);
    PhysicsWorld w(apart);
    w.Add(Box({ 20, 0.5f, 20 }, { 0, -0.5f, 0 }));
    const PhysicsWorld::Body box = w.Add(Box({ 0.25f, 0.25f, 0.25f }, { 0, 1, 0 }, {}, true));
    const PhysicsWorld::Character who = w.AddCharacter({}, { 3, 0, 0 });
    CharacterState s;
    for (int i = 0; i < 120; ++i) { w.FinishMoves(); w.Step(kFrame); s = w.MoveCharacter(who, {}, kFrame); }
    CHECK(w.StateOf(box).position.y < -5.0f && s.grounded && Near(s.feet.y, 0.0f));
    // (a number that is no layer: nothing breaks)
    PhysicsWorld odd;
    CHECK(odd.Add(Box({ 1, 1, 1 }, { 0, 0, 0 }, 99)) != PhysicsWorld::kNone && odd.Add(Box({ 1, 1, 1 }, { 9, 0, 0 }, -4)) != PhysicsWorld::kNone);
    odd.AddCharacter({}, { 0, 5, 0 }, 77);
}

static void TestRaysAndSweeps()
{
    const Two t(true);
    PhysicsWorld w(t.layers);
    w.Add({ .shape = PhysicsShapes::Box({ 1, 1, 1 }), .position = { 5, 0, 0 }, .user = 1, .layer = t.a });
    const PhysicsWorld::Body near = w.Add({ .shape = PhysicsShapes::Box({ 1, 1, 1 }), .position = { 10, 0, 0 }, .user = 2, .falls = PhysicsWorld::Falls{ .gravity = 0.0f }, .layer = t.b });
    w.Add({ .shape = PhysicsShapes::Box({ 1, 1, 1 }), .position = { 15, 0, 0 }, .user = 3 });
    const auto ray = [&](LayerMask what, PhysicsWorld::Body except = PhysicsWorld::kNone) -> uint64_t { PhysicsHit h; return w.Raycast({ 0, 0, 0 }, { 1, 0, 0 }, 100.0f, h, what, except) ? h.user : 0; };
    const auto sweep = [&](LayerMask what, float radius) -> uint64_t { PhysicsHit h; return w.SweepSphere({ 0, 0, 0 }, radius, { 1, 0, 0 }, 100.0f, h, what) ? h.user : 0; };
    CHECK(ray({}) == 1 && ray(t.layers.Mask({ "b" })) == 2 && ray(t.layers.Mask({ "b", "world" })) == 2 && ray(t.layers.Mask({ "world" })) == 3 && ray(t.layers.Mask({ "characters" })) == 0);
    CHECK(ray(t.layers.Mask({ "b", "world" }), near) == 3);
    for (const float radius : { 0.5f, 0.0f })
        CHECK(sweep({}, radius) == 1 && sweep(t.layers.Mask({ "b" }), radius) == 2 && sweep(t.layers.Mask({ "world" }), radius) == 3 && sweep(t.layers.Mask({ "characters" }), radius) == 0);
    // whatever a layer meets
    L camera = t.layers;
    camera.SetMeets(L::kCamera, t.a, false);
    CHECK(ray(camera.MetBy(L::kCamera)) == 2);
}

// What a character does not meet is not there for any of its searches: no floor under it, no ceiling over a step, no slope at the edge it stands on
static void TestWhatACharacterLooksFor()
{
    Two t(true);
    t.layers.SetMeets(L::kCharacters, t.b, false);
    {
        // nothing solid under it but what it does not meet: it stays at the height it last stood at
        PhysicsWorld w(t.layers);
        w.Add(Box({ 20, 0.5f, 20 }, { 0, -50.0f, 0 }, t.b));
        const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0, 0 });
        CharacterState s;
        for (int i = 0; i < 60; ++i) s = w.MoveCharacter(who, {}, kFrame);
        CHECK(s.grounded && Near(s.feet.y, 0.0f));
    }
    for (const bool ghost : { true, false })
    {
        // up a step under a ceiling so low that nobody fits beneath it
        PhysicsWorld w(t.layers);
        w.Add(Box({ 20, 0.5f, 20 }, { 0, -0.5f, 0 }));
        w.Add(Box({ 5, 0.15f, 5 }, { 0, 0.15f, 7 }));
        w.Add(Box({ 5, 0.5f, 5 }, { 0, 2.4f, 5 }, ghost ? t.b : t.a));
        const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0, 0 });
        CharacterState s;
        for (int i = 0; i < 180; ++i) s = w.MoveCharacter(who, { .walk = { 0, 0, 2 } }, kFrame);
        CHECK(ghost ? s.feet.z > 5.8f && Near(s.feet.y, 0.3f) : s.feet.z < 2.2f);
    }
    // Up a flight of steps full of what it does not meet: a ceiling low over every step (the room above it), steep sheets at every edge (its footing). It goes
    // exactly as it does when nothing is there.
    XMFLOAT4 steep;
    XMStoreFloat4(&steep, XMQuaternionRotationRollPitchYaw(XMConvertToRadians(80.0f), 0, 0));
    enum { Nothing, Ceilings, Sheets };
    for (const auto& [rise, deep, speed, dt] : { std::array{ 0.25f, 0.3f, 2.0f, kFrame }, std::array{ 0.25f, 0.25f, 1.5f, kFrame }, std::array{ 0.35f, 0.5f, 1.5f, kFrame },
                                                 std::array{ 0.35f, 0.5f, 5.2f, 1.0f / 240.0f }, std::array{ 0.2f, 0.32f, 1.5f, 1.0f / 240.0f } })
    {
        std::vector<XMFLOAT4> ways[3];
        for (const int there : { Nothing, Ceilings, Sheets })
        {
            PhysicsWorld w(t.layers);
            w.Add(Box({ 20, 0.5f, 20 }, { 0, -0.5f, 0 }));
            std::vector<PhysicsWorld::BodyDesc> sheets;
            for (int i = 0; i < 8; ++i)
            {
                const float top = rise * (i + 1), edge = deep * i;
                w.Add(Box({ 5, rise * 0.5f, 5 }, { 0, top - rise * 0.5f, edge + 5 }));
                if (there == Ceilings) w.Add(Box({ 5, 0.05f, deep * 0.5f }, { 0, top + 1.65f, edge + deep * 0.5f }, t.b));
                for (float z = edge - 0.02f; there == Sheets && z < edge + 0.1f; z += 0.004f)
                {
                    sheets.push_back(Box({ 1, 0.0005f, 0.05f }, { 0, top, z }, t.b));
                    sheets.back().rotation = steep;
                }
            }
            w.AddMany(sheets);
            const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0, -0.6f });
            for (float time = 0.0f; time < 8 * deep / speed + 1.0f; time += dt)
            {
                const CharacterState s = w.MoveCharacter(who, { .walk = { 0, 0, speed } }, dt);
                ways[there].push_back({ s.feet.x, s.feet.y, s.feet.z, s.grounded ? 1.0f : 0.0f });
            }
        }
        CHECK(Near(ways[Nothing].back().y, 8 * rise));
        for (const int there : { Ceilings, Sheets })
        {
            float most = 0.0f;
            int footing = 0;
            for (size_t i = 0; i < ways[there].size(); ++i)
            {
                const XMFLOAT4 &a = ways[Nothing][i], &b = ways[there][i];
                most = std::max({ most, std::fabs(a.x - b.x), std::fabs(a.y - b.y), std::fabs(a.z - b.z) });
                footing += a.w != b.w;
            }
            if (most > 1e-3f || footing)
            {
                std::printf("  FAILED steps of %.2f x %.2f, %s: up to %.3f m from the way without them, %d times another footing\n", rise, deep, there == Ceilings ? "ceilings" : "sheets", most, footing);
                ++g_failed;
            }
        }
    }
}

// ---- a scene
static Entity Solid(Scene& scene, const char* name, const XMFLOAT3& at, const XMFLOAT3& size, const std::string& layer = {})
{
    Entity e = scene.CreateEntity(name);
    e.Get<TransformComponent>().position = at;
    ColliderComponent c;
    c.shape = ColliderShape::Box; c.size = size; c.layer = layer;
    e.Add<ColliderComponent>(c);
    return e;
}
static int Said(uint64_t since, const std::string& what)
{
    int n = 0;
    for (const LogMessage& m : Log::Since(since)) n += m.text.find(what) != std::string::npos;
    return n;
}

static void TestAScene()
{
    L layers;
    const int barrier = layers.Add("Barrier");
    layers.SetMeets(barrier, L::kThings, false);
    const int ghosts = layers.Add("Ghosts", L::kCharacters);
    layers.SetMeets(ghosts, barrier, false);

    Scene scene;
    Solid(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    Entity wall = Solid(scene, "wall", { 0, 1, 3 }, { 10, 2, 1 }, "barrier");
    Entity box = Solid(scene, "box", { 0, 4, 3 }, { 0.5f, 0.5f, 0.5f });
    box.Add<RigidBodyComponent>();
    Entity who = scene.CreateEntity("who");
    who.Add<CharacterControllerComponent>();
    ScenePhysics physics;
    physics.Use(layers);
    CHECK(physics.Layers() == L());                                      // (it counts once a game starts)
    physics.Begin(scene);
    CHECK(physics.Layers() == layers);
    const auto frame = [&] { TransformSystem::Update(scene); physics.Update(scene, kFrame); };
    const auto walk = [&](int frames, XMFLOAT3 from = { 3, 0, 0 })
    {
        for (int i = 0; i < frames; ++i) { frame(); from = physics.MoveCharacter(who, {}, from, { .walk = { 0, 0, 2 } }, kFrame).feet; }
        return from.z;
    };
    CHECK(walk(180) < 2.3f && Near(box.Get<TransformComponent>().position.y, 0.25f));      // it stops the character, and the box fell through it
    PhysicsHit hit;
    CHECK(physics.Raycast({ 3, 1, 0 }, { 0, 0, 1 }, 50, hit) && Near(hit.distance, 2.5f) && physics.EntityOf(scene, hit).Id() == wall.Id());
    CHECK(!physics.Raycast({ 3, 1, 0 }, { 0, 0, 1 }, 50, hit, physics.Layers().Mask({ "world" })) && !physics.SweepSphere({ 3, 1, 0 }, 0.2f, { 0, 0, 1 }, 50, hit, physics.Layers().Mask({ "world" })));

    // another layer while the game runs: of the character, of the wall, of what falls
    who.Get<CharacterControllerComponent>().layer = "ghosts";
    CHECK(walk(180) > 5.8f);
    who.Get<CharacterControllerComponent>().layer.clear();
    CHECK(walk(180) < 2.3f);
    wall.Get<ColliderComponent>().layer.clear();
    box.Get<TransformComponent>().position = { 0, 4, 3 };
    for (int i = 0; i < 120; ++i) frame();
    CHECK(Near(box.Get<TransformComponent>().position.y, 2.25f));
    box.Get<ColliderComponent>().layer = "ghosts";                       // (a body has the layer of its first Collider)
    wall.Get<ColliderComponent>().layer = "barrier";
    for (int i = 0; i < 120; ++i) frame();
    CHECK(physics.Raycast({ 0, 5, 3 }, { 0, -1, 0 }, 50, hit, physics.Layers().Mask({ "ghosts" })) && physics.EntityOf(scene, hit).Id() == box.Id());
    CHECK(Near(box.Get<TransformComponent>().position.y, 0.25f));

    // one that the project does not have: said once, and it is as if none was chosen
    const uint64_t before = Log::LastSequence();
    wall.Get<ColliderComponent>().layer = "forgotten";
    who.Get<CharacterControllerComponent>().layer = "forgotten";
    CHECK(walk(180) < 2.3f && Said(before, "forgotten") == 1 && Said(before, "'wall'") == 1);

    // a new table while it runs: from the next start on
    L open = layers;
    open.SetMeets(L::kCharacters, L::kWorld, false);
    physics.Use(open);
    CHECK(physics.Layers() == layers && walk(60) > 1.0f);
    physics.End();
    physics.Begin(scene);
    CHECK(physics.Layers() == open);
    physics.Begin(scene);                                                // (and at every start after it)
    CHECK(physics.Layers() == open);
}

static void TestAScatter()
{
    L layers;
    layers.SetMeets(layers.Add("Thicket"), L::kCharacters, false);
    Scene scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    Entity scatter = scene.CreateEntity("Scatter");
    ScatterItem item;
    item.variants[0].shape = "pine";
    item.spacing = 9.0f;
    item.solid = ScatterItem::Solid::Trunk;
    ScatterComponent& s = scatter.Add<ScatterComponent>();
    s.surfaces.push_back(scene.GetUuid(ground));
    s.AddItem(item);
    Entity who = scene.CreateEntity("who");
    who.Add<CharacterControllerComponent>();
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);

    XMFLOAT3 tree{ 1e9f, 0, 0 };
    for (const auto& draw : scatter.Runtime<ScatterComponent>().draws)
        for (const ScatterPatch::Tiles* list : draw.patch->All())
            for (const auto& tile : *list)
                if (tile) for (const auto& matrices : tile->matrices) for (const XMFLOAT4X4& m : matrices) if (std::hypot(m._41, m._43) < std::hypot(tree.x, tree.z)) tree = { m._41, 0, m._43 };
    CHECK(std::hypot(tree.x, tree.z) < 20.0f);

    ScenePhysics physics;
    physics.Use(layers);
    physics.Begin(scene);
    const auto passes = [&]
    {
        XMFLOAT3 at{ tree.x - 2, 0, tree.z };
        for (int i = 0; i < 120; ++i) { physics.Update(scene, kFrame); at = physics.MoveCharacter(who, {}, at, { .walk = { 2, 0, 0 } }, kFrame).feet; }
        return at.x > tree.x + 1.5f && Near(at.z, tree.z);
    };
    PhysicsHit hit;
    CHECK(!passes());
    CHECK(physics.Raycast({ tree.x - 2, 5, tree.z }, { 0, -1, 0 }, 50, hit, layers.Mask({ "world" })) && physics.EntityOf(scene, hit).Id() == ground.Id());
    s.items[0].layer = "thicket";                                        // while the game runs
    CHECK(passes() && physics.ScatteredCount() > 0);
    CHECK(physics.Raycast({ tree.x - 2, 1, tree.z }, { 1, 0, 0 }, 3, hit) && !physics.Raycast({ tree.x - 2, 1, tree.z }, { 1, 0, 0 }, 3, hit, layers.MetBy(L::kCharacters)));
    s.items[0].layer.clear();
    CHECK(!passes());
}

static void TestSaved()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, std::filesystem::current_path().generic_string());
    Scene scene;
    Entity box = Solid(scene, "box", { 0, 0, 0 }, { 1, 1, 1 });
    Entity who = scene.CreateEntity("who");
    who.Add<CharacterControllerComponent>();
    Entity scatter = scene.CreateEntity("scatter");
    scatter.Add<ScatterComponent>().AddItem(ScatterItem());
    // a scene from before is written as it was
    CHECK(SceneSerializer::Save(scene, bridge).text.find("\"layer\"") == std::string::npos);
    box.Get<ColliderComponent>().layer = "barrier";
    who.Get<CharacterControllerComponent>().layer = "ghosts";
    scatter.Get<ScatterComponent>().items[0].layer = "nobody knows it";
    Scene read;
    const auto r = SceneSerializer::Load(SceneSerializer::Save(scene, bridge).text, read, bridge);
    CHECK(r.ok && r.warnings.empty());
    int found = 0;
    for (auto [id, c] : read.Registry().view<ColliderComponent>().each()) found += c.layer == "barrier";
    for (auto [id, c] : read.Registry().view<CharacterControllerComponent>().each()) found += c.layer == "ghosts";
    for (auto [id, c] : read.Registry().view<ScatterComponent>().each()) found += c.items[0].layer == "nobody knows it";
    CHECK(found == 3);
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "the table",                                        TestTheTable },
        { "its file",                                         TestTheFile },
        { "every pair of kinds, ticked and not",              TestEveryPair },
        { "rays and sweeps ask some layers",                  TestRaysAndSweeps },
        { "a character looks only for what it meets",         TestWhatACharacterLooksFor },
        { "a scene whose objects name their layer",           TestAScene },
        { "a Scatter's item on a layer",                      TestAScatter },
        { "it is saved",                                      TestSaved },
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
