// The project's table of physics layers (physics/PhysicsLayers.h) in a game: asked at every start, and whoever looks for something solid goes by it: Triggers for some
// only, the camera of a Spring arm, sounds behind walls, particles that bounce, and Drop to rest in the editor. No GPU, no window, no sound.
#include "audio/SoundComponents.h"
#include "core/Log.h"
#include "game/BuiltinComponents.h"
#include "game/GameCode.h"
#include "game/SoundHost.h"
#include "physics/DropToRest.h"
#include "physics/ScenePhysics.h"
#include "physics/TriggerComponent.h"
#include "physics/Triggers.h"
#include "project/EngineAssetBridge.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/SpringArm.h"
#include "scene/TransformSystem.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/TerrainEditing.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace DXEngine;
using namespace DirectX;
using L = PhysicsLayers;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 0.03f) { return std::fabs(a - b) <= e; }
static constexpr float kFrame = 1.0f / 60.0f;

static Entity Solid(Scene& scene, const char* name, const XMFLOAT3& at, const XMFLOAT3& size, const std::string& layer = {})
{
    Entity e = scene.CreateEntity(name);
    e.Get<TransformComponent>().position = at;
    ColliderComponent c;
    c.shape = ColliderShape::Box; c.size = size; c.layer = layer;
    e.Add<ColliderComponent>(c);
    return e;
}
static Entity Somebody(Scene& scene, const XMFLOAT3& at, const std::string& layer = {})
{
    Entity e = scene.CreateEntity("somebody");
    e.Get<TransformComponent>().position = at;
    e.Add<CharacterControllerComponent>().layer = layer;
    e.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    return e;
}
static int Said(uint64_t since, const std::string& what)
{
    int n = 0;
    for (const LogMessage& m : Log::Since(since)) n += m.text.find(what) != std::string::npos;
    return n;
}

// One that 'layer' does not meet, called "ghost"
static L Apart(int layer)
{
    L t;
    t.SetMeets(t.Add("Ghost"), layer, false);
    return t;
}

static void TestAskedAtEveryStart()
{
    L table;
    int asked = 0;
    GameRuntime game;
    CHECK(GameSystems::RegisterWithGame(game, {}, nullptr, {}, [&] { ++asked; return table; }).empty() && asked == 0);

    Scene scene;
    Solid(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    Solid(scene, "shelf", { 0, 2, 0 }, { 4, 0.2f, 4 }, "ghost");
    Entity box = Solid(scene, "box", { 0, 4, 0 }, { 0.5f, 0.5f, 0.5f });
    box.Add<RigidBodyComponent>();
    const auto falls = [&](Scene& in, Entity what)
    {
        what.Get<TransformComponent>().position = { 0, 4, 0 };
        CHECK(game.Start(in));
        for (int i = 0; i < 120; ++i) { TransformSystem::Update(in); game.Update(in, kFrame); }
        game.Stop(in);
        return what.Get<TransformComponent>().position.y;
    };
    CHECK(Near(falls(scene, box), 2.35f) && asked == 1);                 // (nobody knows the layer: it is World)
    table = Apart(L::kThings);
    CHECK(Near(falls(scene, box), 0.25f) && asked == 2);
    table = L();
    CHECK(Near(falls(scene, box), 2.35f) && asked == 3);

    // what is solid comes only while the game runs: it goes by the same table
    table = Apart(L::kThings);
    Scene later;
    CHECK(!ScenePhysics::Needed(later) && game.Start(later) && game.Update(later, kFrame));
    Solid(later, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    Solid(later, "shelf", { 0, 2, 0 }, { 4, 0.2f, 4 }, "ghost");
    Entity late = Solid(later, "box", { 0, 4, 0 }, { 0.5f, 0.5f, 0.5f });
    late.Add<RigidBodyComponent>();
    for (int i = 0; i < 120; ++i) { TransformSystem::Update(later); game.Update(later, kFrame); }
    CHECK(Near(late.Get<TransformComponent>().position.y, 0.25f));
    game.Stop(later);
}

static void TestTriggersForSome()
{
    L table;
    table.Add("Foes");
    table.Add("Barrels");
    GameRuntime game;
    GameSystems::RegisterWithGame(game, {}, nullptr, {}, [&] { return table; });
    Scene scene;
    Solid(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    Entity player = Somebody(scene, { -1, 0, 0 }), foe = Somebody(scene, { 1, 0, 0 }, "foes"), lost = Somebody(scene, { 0, 0, 1 }, "nobody knows it");
    Entity crate = Solid(scene, "crate", { 0, 0.25f, -1 }, { 0.5f, 0.5f, 0.5f }), barrel = Solid(scene, "barrel", { 1, 0.25f, -1 }, { 0.5f, 0.5f, 0.5f }, "barrels");
    crate.Add<RigidBodyComponent>();
    barrel.Add<RigidBodyComponent>();
    Entity area = scene.CreateEntity("area");
    TriggerComponent& t = area.Add<TriggerComponent>();
    t.size = { 6, 2, 6 };
    t.things = true;
    CHECK(game.Start(scene));
    const auto in = [&](std::vector<std::string> only)
    {
        t.only = std::move(only);
        for (int i = 0; i < 3; ++i) { TransformSystem::Update(scene); game.Update(scene, kFrame); }
        const auto& inside = area.Runtime<TriggerComponent>().inside;
        std::string who;
        const std::pair<Entity, const char*> all[] = { { player, "p" }, { foe, "f" }, { lost, "l" }, { crate, "c" }, { barrel, "b" } };
        for (const auto& [e, letter] : all) if (std::find(inside.begin(), inside.end(), e.Id()) != inside.end()) who += letter;
        return who;
    };
    CHECK(in({}) == "pflcb");                                            // none chosen: all, as before
    CHECK(in({ "foes" }) == "f" && in({ "characters" }) == "pl" && in({ "characters", "foes" }) == "pfl");
    CHECK(in({ "things" }) == "c" && in({ "barrels" }) == "b" && in({ "barrels", "characters" }) == "plb" && in({ "world" }).empty());
    t.characters = false;                                                // both have to be so
    CHECK(in({ "foes" }).empty() && in({ "foes", "things" }) == "c");
    t.characters = true;
    t.things = false;
    CHECK(in({ "things" }).empty() && in({}) == "pfl");

    // who is put on another layer while in there leaves
    CHECK(in({ "foes" }) == "f");
    foe.Get<CharacterControllerComponent>().layer.clear();
    TransformSystem::Update(scene);
    game.Update(scene, kFrame);
    CHECK(area.Runtime<TriggerComponent>().inside.empty() && area.Runtime<TriggerComponent>().left.size() == 1);
    foe.Get<CharacterControllerComponent>().layer = "foes";

    // a layer the project does not have: nobody is on it, said once
    const uint64_t since = Log::LastSequence();
    CHECK(in({ "gone" }).empty() && in({ "gone", "foes" }) == "f" && in({ "nobody knows it" }).empty());
    CHECK(Said(since, "'gone'") == 1 && Said(since, "'area'") == 2);
    game.Stop(scene);
}

static void TestTheCamera()
{
    const auto length = [](const L& table, bool beside)
    {
        Scene scene;
        Solid(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
        Solid(scene, "wall", { 0, 5, -2 }, { 20, 10, 0.2f }, "ghost");
        Entity player = SceneFactory::CreateThirdPersonPlayer(scene, { 0, 0.05f, 0 });
        Entity arm = GameSystems::LookPivot(scene, player);
        SpringArmComponent& a = arm.Get<SpringArmComponent>();
        a.length = 5.0f; a.offset = { 0, 0, 0 }; a.probeMargin = 0.2f;
        arm.Get<TransformComponent>().rotation = { 0, 0, 0, 1 };
        TransformSystem::Update(scene);
        const XMFLOAT4X4& at = arm.Get<TransformComponent>().world;
        // so close that the arm itself is asked for, not a ball round it
        if (beside) Solid(scene, "post", { at._41 + 0.2f, at._42, at._43 }, { 0.2f, 0.2f, 0.2f });
        TransformSystem::Update(scene);
        ScenePhysics physics;
        physics.Use(table);
        physics.Begin(scene);
        for (int i = 0; i < 240; ++i) GameSystems::StepSpringArm(scene, physics, arm, kFrame);
        return -SpringArm::CameraOf(scene, arm).Get<TransformComponent>().position.z;
    };
    for (const bool beside : { false, true })
    {
        CHECK(length(L(), beside) < 2.0f && length(Apart(L::kThings), beside) < 2.0f);
        CHECK(Near(length(Apart(L::kCamera), beside), 5.0f));
    }
}

// Somebody between the camera and the player stops it when the table says so; the player themselves never do. Nobody muffles a sound, nor stops particles.
static void TestPeopleInBetween()
{
    for (const bool ticked : { false, true })
    {
        L table;
        table.SetMeets(L::kCharacters, L::kCamera, ticked);
        table.SetMeets(L::kCharacters, table.Add("Post"), false);        // (it does not push the player away)
        for (const auto& [other, post] : { std::pair(false, false), std::pair(true, false), std::pair(false, true) })
        {
            GameRuntime game;
            GameSystems::RegisterWithGame(game, {}, nullptr, {}, [&] { return table; });
            Scene scene;
            Solid(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
            Entity player = SceneFactory::CreateThirdPersonPlayer(scene, { 0, 0.05f, 0 });
            Entity arm = GameSystems::LookPivot(scene, player);
            SpringArmComponent& a = arm.Get<SpringArmComponent>();
            a.length = 5.0f; a.offset = { 0, 0, 0 }; a.probeMargin = 0.2f;
            arm.Get<TransformComponent>().rotation = { 0, 0, 0, 1 };
            if (other)
            {
                Entity e = scene.CreateEntity("other");
                e.Get<TransformComponent>().position = { 0.4f, 0, -3 };       // (a ball as large as the margin touches them, the arm itself does not)
                e.Add<CharacterControllerComponent>();
                e.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
            }
            TransformSystem::Update(scene);
            const XMFLOAT4X4& pivot = arm.Get<TransformComponent>().world;
            if (post) Solid(scene, "post", { pivot._41 + 0.25f, pivot._42, pivot._43 }, { 0.2f, 0.2f, 0.2f }, "post");      // (it touches the ball at the start: the arm itself is asked for)
            // a bell behind the other one, and drops that fall on the player's head
            Entity bell = scene.CreateEntity("bell");
            bell.Get<TransformComponent>().position = { 1.2f, 1, -10 };          // (in line with them)
            SoundComponent s;
            s.walls = true; s.farthest = 50;
            bell.Add<SoundComponent>(s);
            scene.Registry().ctx().emplace<SoundEar>().at = { 0, 1, 0 };
            Entity drops = scene.CreateEntity("drops");
            drops.Get<TransformComponent>().position = { 0, 3, 0 };
            ParticleEmitterComponent p;
            p.settings.spawnRate = 60.0f; p.settings.lifetimeMin = p.settings.lifetimeMax = 3.0f;
            p.settings.gravity = { 0.0f, -9.81f, 0.0f }; p.settings.startVelocity = { 0, 0, 0 };
            p.settings.ground.on = true;
            drops.Add<ParticleEmitterComponent>(p);
            TransformSystem::Update(scene);
            CHECK(game.Start(scene));
            for (int i = 0; i < 240; ++i) { game.Update(scene, kFrame); ParticleSystem::Update(scene, kFrame); }
            const float length = -SpringArm::CameraOf(scene, arm).Get<TransformComponent>().position.z;
            CHECK(ticked && other ? length < 2.9f && length > 2.0f : Near(length, 5.0f));
            CHECK(bell.Runtime<SoundComponent>().behind == 0.0f);
            float lowest = 99.0f;
            for (const Particles::Float3& at : drops.Runtime<ParticleEmitterComponent>().emitter->Positions()) lowest = std::min(lowest, at.y);
            CHECK(lowest < 0.2f && lowest > -0.05f);                            // (they lie as high as they are thick)
            game.Stop(scene);
        }
    }
}

static void TestSoundsBehindIt()
{
    const auto behind = [](const L& table)
    {
        GameRuntime game;
        GameSystems::RegisterWithGame(game, {}, nullptr, {}, [&] { return table; });
        Scene scene;
        Solid(scene, "wall", { 0, 0, -5 }, { 10, 10, 0.5f }, "ghost");
        Entity e = scene.CreateEntity("bell");
        e.Get<TransformComponent>().position = { 0, 0, -10 };
        SoundComponent s;
        s.walls = true; s.farthest = 50;
        e.Add<SoundComponent>(s);
        scene.Registry().ctx().emplace<SoundEar>();
        TransformSystem::Update(scene);
        CHECK(game.Start(scene));
        for (int i = 0; i < 90; ++i) game.Update(scene, kFrame);
        const float is = e.Runtime<SoundComponent>().behind;
        game.Stop(scene);
        return is;
    };
    CHECK(behind(L()) > 0.95f && behind(Apart(L::kThings)) > 0.95f && behind(Apart(L::kCamera)) == 0.0f);
}

static void TestParticlesThatBounce()
{
    const auto lowest = [](const L& table)
    {
        GameRuntime game;
        GameSystems::RegisterWithGame(game, {}, nullptr, {}, [&] { return table; });
        Scene scene;
        Solid(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 }, "ghost");
        Entity e = scene.CreateEntity("drops");
        e.Get<TransformComponent>().position = { 0, 2, 0 };
        ParticleEmitterComponent p;
        p.settings.spawnRate = 60.0f; p.settings.lifetimeMin = p.settings.lifetimeMax = 3.0f;
        p.settings.gravity = { 0.0f, -9.81f, 0.0f }; p.settings.startVelocity = { 0, 0, 0 };
        p.settings.ground.on = true;
        e.Add<ParticleEmitterComponent>(p);
        TransformSystem::Update(scene);
        CHECK(game.Start(scene));
        for (int i = 0; i < 150; ++i) { game.Update(scene, kFrame); ParticleSystem::Update(scene, kFrame); }
        float y = 99.0f;
        for (const Particles::Float3& at : e.Runtime<ParticleEmitterComponent>().emitter->Positions()) y = std::min(y, at.y);
        game.Stop(scene);
        return y;
    };
    CHECK(lowest(L()) > -0.05f && lowest(Apart(L::kCamera)) > -0.05f && lowest(Apart(L::kThings)) < -2.0f);
}

static void TestDropToRest()
{
    Scene scene;
    Solid(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    Solid(scene, "barrier", { 0, 2, 0 }, { 4, 0.2f, 4 }, "ghost");
    Entity box = Solid(scene, "box", { 0, 4, 0 }, { 0.5f, 0.5f, 0.5f });
    const auto falls = [&](const L& table)
    {
        box.Get<TransformComponent>().position = { 0, 4, 0 };
        CHECK(DropToRest(scene, { box }, 15.0f, table).moved == 1);
        return box.Get<TransformComponent>().position.y;
    };
    CHECK(Near(falls(L()), 2.35f) && Near(falls(Apart(L::kThings)), 0.25f));
    // its own layer counts: this one is stopped by it
    L table = Apart(L::kThings);
    table.Add("Heavy");
    box.Get<ColliderComponent>().layer = "heavy";
    CHECK(Near(falls(table), 2.35f));

    // among trees that let it through
    Scene wood;
    Entity ground = SceneFactory::CreateTerrain(wood, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    Entity scatter = wood.CreateEntity("Scatter");
    ScatterItem item;
    item.variants[0].shape = "pine";
    item.spacing = 9.0f;
    item.solid = ScatterItem::Solid::Trunk;
    item.layer = "ghost";
    ScatterComponent& s = scatter.Add<ScatterComponent>();
    s.surfaces.push_back(wood.GetUuid(ground));
    s.AddItem(item);
    TransformSystem::Update(wood);
    ScatterSystem::Finish(wood);
    XMFLOAT3 tree{ 1e9f, 0, 0 };
    for (const auto& draw : scatter.Runtime<ScatterComponent>().draws)
        for (const ScatterPatch::Tiles* list : draw.patch->All())
            for (const auto& tile : *list)
                if (tile) for (const auto& matrices : tile->matrices) for (const XMFLOAT4X4& m : matrices) if (std::hypot(m._41, m._43) < std::hypot(tree.x, tree.z)) tree = { m._41, 0, m._43 };
    CHECK(std::hypot(tree.x, tree.z) < 20.0f);
    Entity slab = Solid(wood, "slab", {}, { 2, 1, 2 });
    const auto lies = [&](const L& with)
    {
        slab.Get<TransformComponent>().position = { tree.x, 12, tree.z };
        slab.Get<TransformComponent>().rotation = { 0, 0, 0, 1 };
        DropToRest(wood, { slab }, 15.0f, with);
        return slab.Get<TransformComponent>().position;
    };
    const XMFLOAT3 through = lies(Apart(L::kThings)), onIt = lies(L());
    CHECK(Near(through.y, 0.5f) && Near(through.x, tree.x) && Near(through.z, tree.z));
    CHECK(onIt.y > 0.6f || std::hypot(onIt.x - tree.x, onIt.z - tree.z) > 0.5f);
}

static void TestSaved()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, std::filesystem::current_path().generic_string());
    Scene scene;
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>();
    CHECK(SceneSerializer::Save(scene, bridge).text.find("\"only\"") == std::string::npos);
    const auto again = [&](std::string text, size_t warnings)
    {
        Scene read;
        const auto r = SceneSerializer::Load(text, read, bridge);
        CHECK(r.ok && r.warnings.size() == warnings);
        return read.FindByName("area").Get<TriggerComponent>().only;
    };
    area.Get<TriggerComponent>().only = { "foes", "gone" };
    std::string text = SceneSerializer::Save(scene, bridge).text;
    CHECK(again(text, 0) == area.Get<TriggerComponent>().only);
    text.replace(text.find("\"gone\""), 6, "7");
    CHECK(again(text, 1) == std::vector<std::string>{ "foes" });
    const size_t from = text.find("[", text.find("\"only\""));
    text.replace(from, text.find("]", from) + 1 - from, "\"foes\"");
    CHECK(again(text, 1).empty());
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "the table is asked at every start",      TestAskedAtEveryStart },
        { "a Trigger for some only",                TestTriggersForSome },
        { "the camera of a Spring arm",             TestTheCamera },
        { "people between: only the camera minds",  TestPeopleInBetween },
        { "sounds behind it",                       TestSoundsBehindIt },
        { "particles that bounce",                  TestParticlesThatBounce },
        { "Drop to rest",                           TestDropToRest },
        { "a Trigger's layers are saved",           TestSaved },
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
