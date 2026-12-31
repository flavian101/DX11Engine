// Scene doors (scene/SceneDoorComponent) and who carries them out (game/SceneChanger): a character walks into a Trigger, the picture fades out, the
// other scene is there with its character at the door's arrival, the picture fades in; and back again. What is refused, saved, copied and named.
// No GPU, no window.
#include "assets/AssetReferences.h"
#include "game/BuiltinComponents.h"
#include "project/LoadedNames.h"
#include "assets/RenamedFiles.h"
#include "assets/model/ModelLibrary.h"
#include "game/GameSystems.h"
#include "game/SceneChanger.h"
#include "physics/Triggers.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/GameRuntime.h"
#include "scene/SceneDoorComponent.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "serialization/Json.h"
#include <cmath>
#include <cstdio>
#include <map>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

// Scenes are texts in memory; there are no assets.
static std::map<std::string, std::string> g_Files;
struct Files : IAssetBridge
{
    std::string NameMesh(const Mesh&) override { return {}; }
    std::string NameMaterial(const Material&) override { return {}; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string&) override { return nullptr; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
    bool ReadProjectFile(const std::string& name, std::string& bytes) override
    {
        const auto it = g_Files.find(name);
        if (it == g_Files.end()) return false;
        bytes = it->second;
        return true;
    }
};

static Entity Player(Scene& scene, const XMFLOAT3& at, const char* name = "Player")
{
    Entity e = scene.CreateEntity(name);
    CharacterControllerComponent c;
    c.gravity = 0.0f;                                       // (there is no ground)
    e.Add<CharacterControllerComponent>(c);
    e.Get<TransformComponent>().position = at;
    return e;
}

static Entity Door(Scene& scene, const XMFLOAT3& at, const std::string& to, const std::string& arrive, const char* name = "Door")
{
    Entity e = scene.CreateEntity(name);
    e.Get<TransformComponent>().position = at;
    e.Add<TriggerComponent>();                              // a box of 2 m
    SceneDoorComponent d;
    d.scene = to;
    d.arriveAt = arrive;
    d.fade = 0.5f;
    d.colour = { 1.0f, 0.5f, 0.25f };
    e.Add<SceneDoorComponent>(d);
    return e;
}

static std::string Text(Scene& scene)
{
    Files files;
    const SceneSerializer::SaveResult r = SceneSerializer::Save(scene, files);
    CHECK(r.warnings.empty());
    return r.text;
}

// A fort with a door at x = 5 to the crypt, and the crypt with one back, its arrivals right in the doorways.
static void MakeWorld()
{
    g_Files.clear();
    Scene fort;
    Player(fort, { 0, 0, 0 });
    Door(fort, { 5, 0, 0 }, "scenes/crypt.dxscene", "From the fort");
    Entity back = fort.CreateEntity("From the crypt");
    back.Get<TransformComponent>().position = { 5, 0, 0 };
    g_Files["scenes/fort.dxscene"] = Text(fort);

    Scene crypt;
    Player(crypt, { 100, 0, 100 }, "Somebody");
    Door(crypt, { 20, 1, 30 }, "scenes/fort.dxscene", "From the crypt");
    Entity stairs = crypt.CreateEntity("Stairs");
    stairs.Get<TransformComponent>().position = { 20, 0, 0 };
    Entity from = crypt.CreateEntity("From the fort", stairs);
    from.Get<TransformComponent>().position = { 0, 1, 30 };
    from.Get<TransformComponent>().SetEulerDegrees(20, 90, 0);
    g_Files["scenes/crypt.dxscene"] = Text(crypt);
}

struct Game
{
    Scene scene;
    GameRuntime runtime;
    SceneChanger doors;
    SceneChanger::Host host;
    PlayerInput keys;
    std::vector<std::string> warnings;
    int changes = 0, builds = 0;
    bool settled = true;

    Game()
    {
        GameSystems::RegisterBuiltIn(runtime, [this] { return doors.IsUnderWay() ? PlayerInput() : keys; });
        host.bridge = [] { return std::make_unique<Files>(); };
        host.log = [this](const std::string& line, bool warning) { if (warning) warnings.push_back(line); };
        host.build = [this](Scene& s) { CHECK(&s == &scene && !runtime.IsRunning()); ++builds; };
        host.changed = [this] { ++changes; CHECK(builds == changes); };
        host.settled = [this] { return settled; };
    }
    void Open(const std::string& file)
    {
        Files files;
        CHECK(SceneSerializer::Load(g_Files[file], scene, files).ok);
        TransformSystem::Update(scene);
        CHECK(runtime.Start(scene));
    }
    void Step(float dt = 0.05f)
    {
        doors.Update(scene, runtime, dt, host);
        CHECK(runtime.Update(scene, doors.HoldTheGame() ? 0.0f : dt));
        TransformSystem::Update(scene);
    }
    Entity Who() { return SceneChanger::Player(scene); }
    XMFLOAT3 At() { return Who().Get<TransformComponent>().position; }
};

static void TestThereAndBack()
{
    MakeWorld();
    Game game;
    game.Open("scenes/fort.dxscene");
    for (int i = 0; i < 5; ++i) game.Step();
    CHECK(game.doors.Cover() == 0.0f && !game.doors.IsUnderWay() && game.changes == 0);

    // walking there (+x is to the right, and the character looks along +z)
    game.keys.moveX = 1.0f;
    int frames = 0;
    while (game.doors.Cover() == 0.0f && frames++ < 200) game.Step();
    CHECK(Near(game.At().x, 5.0f - 1.0f - 0.3f, 0.5f));      // as it touched the doorway
    CHECK(game.doors.IsUnderWay() && game.doors.Colour().y == 0.5f);
    // the fade out: half a second, never brighter again
    float before = game.doors.Cover();
    frames = 1;
    while (game.doors.Cover() < 1.0f && frames < 100) { game.Step(); ++frames; CHECK(game.doors.Cover() > before); before = game.doors.Cover(); }
    CHECK(frames >= 9 && frames <= 11 && game.changes == 0);
    CHECK(game.scene.FindByName("From the crypt").IsValid());   // still the old one: this picture stands there while the other loads
    const float stoodAt = game.At().x;
    CHECK(stoodAt < 4.5f);                                      // the keys were let go of
    game.Step();
    CHECK(game.changes == 1 && game.doors.Cover() == 1.0f && game.doors.Current() == "scenes/crypt.dxscene" && game.warnings.empty());
    CHECK(game.scene.FindByName("Stairs").IsValid() && !game.scene.FindByName("From the crypt").IsValid());
    // its own character stands at the arrival, upright, turned as that is
    const TransformComponent& t = game.Who().Get<TransformComponent>();
    CHECK(game.Who().Get<NameComponent>().name == "Somebody" && Near(t.position.x, 20) && Near(t.position.y, 1) && Near(t.position.z, 30));
    XMFLOAT3 ahead, up;
    XMStoreFloat3(&ahead, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), XMLoadFloat4(&t.rotation)));
    XMStoreFloat3(&up, XMVector3Rotate(XMVectorSet(0, 1, 0, 0), XMLoadFloat4(&t.rotation)));
    CHECK(Near(ahead.x, 1.0f) && Near(ahead.y, 0.0f) && Near(up.y, 1.0f));

    // covered until the background is done, then it fades in; the doorway it stands in does not send it back
    game.settled = false;
    game.keys = {};
    for (int i = 0; i < 20; ++i) game.Step();
    CHECK(game.doors.Cover() == 1.0f && game.doors.IsUnderWay());
    game.settled = true;
    for (int i = 0; i < 40; ++i) game.Step();
    CHECK(game.doors.Cover() == 0.0f && !game.doors.IsUnderWay() && game.changes == 1);

    // out of the doorway and in again: back in the fort, where the door says. (It looks along +x: back is -x.)
    game.keys.moveZ = 1.0f;
    for (int i = 0; i < 20; ++i) game.Step();
    CHECK(game.At().x > 22.0f && game.changes == 1);
    game.keys.moveZ = -1.0f;
    for (int i = 0; i < 40 && game.changes == 1; ++i) game.Step();
    CHECK(game.changes == 2 && game.doors.Current() == "scenes/fort.dxscene" && Near(game.At().x, 5.0f) && game.Who().Get<NameComponent>().name == "Player");
    CHECK(game.warnings.empty() && game.runtime.IsRunning());
}

// Behind the cover nothing goes on: a scene is seen from its first moment. A doorway one falls into as it begins leads on all the same.
static void TestNothingIsMissed()
{
    g_Files.clear();
    Scene first, second, third;
    Player(first, { 0, 0, 0 });
    g_Files["first"] = Text(first);
    Entity falling = Player(second, { 0, 6, 0 });
    falling.Get<CharacterControllerComponent>().gravity = 18.0f;
    second.CreateEntity("floor").Add<ColliderComponent>().shape = ColliderShape::Box;
    Entity lift = second.CreateEntity("lift");
    lift.Add<MoverComponent>().offset = { 0, 10, 0 };
    lift.Get<TransformComponent>().position = { 50, 0, 0 };
    Door(second, { 0, 0, 0 }, "third", "");
    g_Files["second"] = Text(second);
    Player(third, { 7, 0, 0 });
    g_Files["third"] = Text(third);
    Game game;
    game.Open("first");
    game.doors.GoTo({ "second", "", 0.5f, {} });
    game.settled = false;
    for (int i = 0; i < 60; ++i) game.Step();
    CHECK(game.changes == 1 && game.doors.Cover() == 1.0f && Near(game.At().y, 6.0f) && Near(game.scene.FindByName("lift").Get<TransformComponent>().position.y, 0.0f));
    game.settled = true;
    for (int i = 0; i < 60 && game.changes == 1; ++i) game.Step();
    CHECK(game.changes == 2 && game.doors.Current() == "third" && Near(game.At().x, 7.0f));
    // one that is entered at the moment it is not seen yet
    for (int i = 0; i < 40; ++i) game.Step();
    game.doors.GoTo({ "second", "", 0.0f, {} });
    for (int i = 0; i < 60 && game.changes == 2; ++i) game.Step();
    CHECK(game.changes == 3);
    game.scene.FindByName("Door").Runtime<SceneDoorComponent>().entered = true;
    for (int i = 0; i < 60 && game.changes == 3; ++i) game.Step();
    CHECK(game.changes == 4 && game.doors.Current() == "third");
}

static void TestRefused()
{
    MakeWorld();
    Game game;
    // a scene that is not there, one that is no scene, one whose arrival is gone, a door that leads nowhere
    g_Files["scenes/broken.dxscene"] = "{ not json";
    for (const char* to : { "scenes/none.dxscene", "scenes/broken.dxscene" })
    {
        game.runtime.Stop(game.scene);
        game.Open("scenes/fort.dxscene");
        game.doors.Reset();
        game.warnings.clear();
        game.doors.GoTo({ to, "", 0.2f, {} });
        for (int i = 0; i < 40; ++i) game.Step();
        CHECK(game.changes == 0 && game.warnings.size() == 1 && !game.doors.Error().empty() && game.doors.Cover() == 0.0f);
        CHECK(game.scene.FindByName("From the crypt").IsValid() && game.runtime.IsRunning() && game.doors.Current().empty());
    }
    game.warnings.clear();
    game.doors.GoTo({ "scenes/crypt.dxscene", "nowhere", 0.0f, {} });
    CHECK(game.doors.Error().empty());
    for (int i = 0; i < 10; ++i) game.Step();
    CHECK(game.changes == 1 && game.warnings.size() == 1 && Near(game.At().x, 100.0f) && game.doors.Cover() == 0.0f);      // (no fade: at once)

    // no character at all: the scene is shown all the same
    Scene empty;
    empty.CreateEntity("place");
    g_Files["scenes/view.dxscene"] = Text(empty);
    game.warnings.clear();
    game.doors.GoTo({ "scenes/view.dxscene", "place", 0.0f, {} });
    for (int i = 0; i < 10; ++i) game.Step();
    CHECK(game.changes == 2 && game.warnings.size() == 1 && !game.Who().IsValid());
    game.doors.GoTo({ "", "", 0.0f, {} });
    CHECK(!game.doors.IsUnderWay());
}

static void TestBegin()
{
    MakeWorld();
    Game game;
    CHECK(game.runtime.Start(game.scene));                        // the game starts with nothing, covered, and one picture of that is shown
    game.doors.Begin({ "scenes/fort.dxscene" });
    game.Step();
    CHECK(game.changes == 0 && game.doors.Cover() == 1.0f);
    game.Step(2.0f);
    CHECK(game.changes == 1 && Near(game.At().x, 0.0f));
    // slow pictures (shaders being made) are waited for, but not for ever
    for (int i = 0; i < 5; ++i) { game.Step(0.5f); CHECK(game.doors.Cover() == 1.0f); }
    for (int i = 0; i < 30; ++i) game.Step(0.5f);
    CHECK(game.doors.Cover() < 1.0f);
}

static void TestTheEditedScene()
{
    MakeWorld();
    Game game;
    game.Open("scenes/crypt.dxscene");
    // the scene that is being edited comes from memory, not from its file
    Scene edited;
    Player(edited, { 7, 0, 0 }, "Unsaved");
    Files files;
    const std::string text = SceneSerializer::Save(edited, files, { .snapshot = true }).text;
    game.host.text = [&](const std::string& scene, std::string& out, bool& snapshot) { if (scene != "scenes/fort.dxscene") return false; out = text; snapshot = true; return true; };
    game.doors.GoTo({ "scenes/fort.dxscene", "", 0.0f, {} });
    for (int i = 0; i < 4; ++i) game.Step();
    CHECK(game.changes == 1 && game.Who().Get<NameComponent>().name == "Unsaved");
    game.doors.Reset();
    for (int i = 0; i < 10; ++i) game.Step();
    game.doors.GoTo({ "scenes/crypt.dxscene", "", 0.0f, {} });
    for (int i = 0; i < 4; ++i) game.Step();
    CHECK(game.changes == 2 && game.Who().Get<NameComponent>().name == "Somebody");
}

static void TestWhoGoes()
{
    // a door that uses another object's Trigger, a crate that falls through it, somebody quick
    Scene scene;
    GameRuntime runtime;
    GameSystems::RegisterBuiltIn(runtime, {});
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>().things = true;
    Entity door = Door(scene, { 500, 0, 0 }, "scenes/a.dxscene", "");
    door.Remove<TriggerComponent>();
    door.Get<SceneDoorComponent>().trigger = scene.GetUuid(area);
    Entity crate = scene.CreateEntity("crate");
    crate.Get<TransformComponent>().position = { 0, 4, 0 };
    ColliderComponent box;
    box.shape = ColliderShape::Box;
    box.size = { 0.5f, 0.5f, 0.5f };
    crate.Add<ColliderComponent>(box);
    crate.Add<RigidBodyComponent>();
    Entity who = Player(scene, { -3, 0, 0 });
    TransformSystem::Update(scene);
    CHECK(runtime.Start(scene));
    bool fell = false;
    for (int i = 0; i < 80; ++i) { runtime.Update(scene, 1.0f / 60.0f); fell |= !area.Runtime<TriggerComponent>().inside.empty(); }
    CHECK(fell && !door.Runtime<SceneDoorComponent>().entered);
    who.Get<TransformComponent>().position = { 1.4f, 0, 0 };      // through it in one frame
    runtime.Update(scene, 1.0f / 60.0f);
    CHECK(door.Runtime<SceneDoorComponent>().entered);
    runtime.Stop(scene);
    CHECK(!door.Runtime<SceneDoorComponent>().entered && !door.Runtime<SceneDoorComponent>().ready);
}

static void TestArrive()
{
    Scene scene;
    Entity rig = scene.CreateEntity("rig");
    rig.Get<TransformComponent>().position = { 10, 0, 0 };
    rig.Get<TransformComponent>().SetEulerDegrees(0, 90, 0);
    Entity who = scene.CreateEntity("who", rig);
    Entity place = scene.CreateEntity("place");
    place.Get<TransformComponent>().position = { 3, 2, 1 };
    place.Get<TransformComponent>().SetEulerDegrees(0, -45, 0);
    CHECK(SceneChanger::Arrive(scene, who, place));
    TransformSystem::Update(scene);
    const XMFLOAT4X4& w = who.Get<TransformComponent>().world;
    const float s = std::sqrt(0.5f);
    CHECK(Near(w._41, 3) && Near(w._42, 2) && Near(w._43, 1) && Near(w._31, -s) && Near(w._33, s));

    // the one the camera belongs to is the player's, not the first
    Player(scene, { 0, 0, 0 }, "first");
    Entity second = Player(scene, { 0, 0, 0 }, "second");
    CHECK(SceneChanger::Player(scene).Get<NameComponent>().name == "first" || SceneChanger::Player(scene) == second);      // (no camera: either)
    Entity eyes = scene.CreateEntity("eyes", scene.CreateEntity("arm", second));
    CameraComponent camera;
    camera.primary = true;
    eyes.Add<CameraComponent>(camera);
    CHECK(SceneChanger::Player(scene) == second);
}

static void TestSavedCopiedNamed()
{
    Scene scene;
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>();
    Entity door = Door(scene, { 0, 0, 0 }, "assets/scenes/crypt.dxscene", "gate/left.png");
    door.Get<SceneDoorComponent>().trigger = scene.GetUuid(area);
    door.Runtime<SceneDoorComponent>().ready = true;
    const std::string text = Text(scene);
    Scene back;
    Files files;
    const SceneSerializer::LoadResult r = SceneSerializer::Load(text, back, files);
    CHECK(r.ok && r.warnings.empty());
    const SceneDoorComponent& d = back.FindByName("Door").Get<SceneDoorComponent>();
    CHECK(d.scene == "assets/scenes/crypt.dxscene" && d.arriveAt == "gate/left.png" && Near(d.fade, 0.5f) && d.colour.y == 0.5f && d.trigger == scene.GetUuid(area) && !back.FindByName("Door").Runtime<SceneDoorComponent>().ready);
    CHECK(Text(back) == text);

    // a copy of both: its door waits for its own area
    Entity area2 = scene.CreateEntity("area 2"), door2 = scene.CreateEntity("door 2");
    area2.Add<TriggerComponent>();
    door2.Add<SceneDoorComponent>(door.Get<SceneDoorComponent>());
    Triggers::Copied(scene, { { area, area2 }, { door, door2 } });
    CHECK(door2.Get<SceneDoorComponent>().trigger == scene.GetUuid(area2));

    // the scene is a file it names (Build Game, renamed files, "used by"); the arrival is not, whatever it is called
    std::vector<std::string> named;
    AssetReferences::ForEach(Json::Parse(text).value, [&](const AssetReferences::Reference& ref) { named.push_back(ref.file); });
    CHECK(named.size() == 1 && named[0] == "assets/scenes/crypt.dxscene" && AssetReferences::LooksLikeAsset(named[0]));

    // values that make no sense
    Scene odd;
    const SceneSerializer::LoadResult o = SceneSerializer::Load(R"({ "format": "dxengine.scene", "version": 1, "entities": [
        { "name": "a", "sceneDoor": { "scene": 5, "fade": -3, "colour": [1], "trigger": "x" } }, { "name": "b", "sceneDoor": 4 } ] })", odd, files);
    CHECK(o.ok && o.warnings.size() >= 3 && !odd.FindByName("b").Has<SceneDoorComponent>());
    CHECK(odd.FindByName("a").Get<SceneDoorComponent>().fade == 0.0f && odd.FindByName("a").Get<SceneDoorComponent>().scene.empty());
}

int main()
{
    UseBuiltinComponents();
    struct { const char* name; void (*run)(); } tests[] = {
        { "there and back",          TestThereAndBack },
        { "nothing is missed",       TestNothingIsMissed },
        { "what is refused",         TestRefused },
        { "the first scene",         TestBegin },
        { "the edited scene",        TestTheEditedScene },
        { "who goes",                TestWhoGoes },
        { "arriving",                TestArrive },
        { "saved, copied, named",    TestSavedCopiedNamed },
    };
    for (const auto& t : tests) { std::printf("%s\n", t.name); t.run(); }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
