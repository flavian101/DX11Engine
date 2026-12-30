// A game's own code (game/GameCode.h): the project in tests/data/code_project is built into this program as it is into a game's editor and Game.exe. Its
// components are saved, copied, keyed and shown; its systems run at their places among the engine's, in the game's frame and in the editor's Play; and code
// that fails leaves nothing half known behind. No GPU, no window.
#include "Lanterns.h"
#include "assets/model/ModelAsset.h"
#include "editor/EditorContext.h"
#include "editor/PlayMode.h"
#include "editor/SceneEditing.h"
#include "editor/inspector/ComponentEditor.h"
#include "game/BuiltinComponents.h"
#include "game/GameLoop.h"
#include "game/GameSystems.h"
#include "physics/Triggers.h"
#include "scene/ColliderComponent.h"
#include "physics/ScenePhysics.h"
#include "physics/TriggerComponent.h"
#include "scene/ComponentFields.h"
#include "scene/Components.h"
#include "scene/SceneDoorComponent.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/keyframes/KeyframeProperties.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }
static bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
static constexpr float kFrame = 1.0f / 60.0f;

struct NullBridge : IAssetBridge
{
    std::string NameMesh(const Mesh&) override { return ""; }
    std::string NameMaterial(const Material&) override { return ""; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return ""; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return ""; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string&) override { return nullptr; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
};
static std::string Save(Scene& scene) { NullBridge bridge; return SceneSerializer::Save(scene, bridge).text; }

struct Does : IGameSystem
{
    std::function<void(Scene&)> what;
    explicit Does(std::function<void(Scene&)> w) : what(std::move(w)) {}
    void OnUpdate(Scene& scene, float) override { what(scene); }
};

// The one game of this program, as a host makes it: the engine's systems and the project's own.
static GameRuntime g_Game;
static PlayerInput g_Keys;

// ------------------------------------------------------------------------------------------------ the project's code
// Somebody in a Trigger, a lantern that waits for it, and a cart.
struct World
{
    Scene scene;
    Entity area, lamp, cart, somebody;

    World()
    {
        area = scene.CreateEntity("Area");
        area.Add<TriggerComponent>();
        lamp = scene.CreateEntity("Lamp");
        lamp.Add<LightComponent>().type = LightType::Point;
        LanternComponent& lantern = lamp.Add<LanternComponent>();
        lantern.glow = 77.0f;
        lantern.trigger = scene.GetUuid(area);
        cart = scene.CreateEntity("Cart");
        cart.Add<CartComponent>().speed = 6.0f;
        somebody = scene.CreateEntity("Somebody");
        somebody.Add<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
        somebody.Get<TransformComponent>().position = { 20.0f, 0.0f, 0.0f };
        Entity ground = scene.CreateEntity("Ground");
        ground.Add<ColliderComponent>().size = { 100.0f, 1.0f, 100.0f };
        ground.Get<ColliderComponent>().shape = ColliderShape::Box;
        ground.Get<ColliderComponent>().offset = { 0.0f, -0.5f, 0.0f };
        TransformSystem::Update(scene);
    }
};

static void TestItsComponents()
{
    const ComponentType* type = ComponentRegistry::Get().Find<LanternComponent>();
    CHECK(type && type->name == "Lantern" && type->key == "lanterns.lantern" && ComponentRegistry::Get().Find<CartComponent>());
    if (!type) return;

    // saved and loaded
    World w;
    const std::string text = Save(w.scene);
    CHECK(Has(text, "\"lanterns.lantern\"") && Has(text, "77"));
    Scene again;
    NullBridge bridge;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text, again, bridge);
    CHECK(loaded.ok && loaded.warnings.empty() && loaded.missing.empty() && Save(again) == text);
    Entity lamp = again.FindByName("Lamp");
    CHECK(lamp.IsValid() && lamp.Has<LanternComponent>() && lamp.Get<LanternComponent>().glow == 77.0f);
    CHECK(again.FindByUuid(lamp.Get<LanternComponent>().trigger).Get<NameComponent>().name == "Area");

    // duplicated; and a Trigger knows that the lantern waits for it
    Entity copy = SceneEditing::Duplicate(w.scene, w.lamp);
    CHECK(copy.IsValid() && copy.Has<LanternComponent>() && copy.Get<LanternComponent>().glow == 77.0f);
    CHECK(Triggers::WaitingFor(w.scene, w.area).size() == 2);

    // on the Timeline
    const KeyframeProperty* glow = KeyframeProperties::Find("lanterns.glow");
    CHECK(glow && glow->has(w.lamp, 0) && !glow->has(w.cart, 0) && glow->get(w.lamp, 0).x == 77.0f && glow->highest == 1000.0f);

    // a section of the Inspector
    ComponentEditors editors = ComponentEditors::Default();
    bool lantern = false, cart = false;
    for (const auto& e : editors.All())
    {
        lantern |= std::string(e->Name()) == "Lantern";
        cart |= std::string(e->Name()) == "Cart";
    }
    CHECK(lantern && cart);
}

// In a frame of the game: the cart goes with the player's keys, the lantern burns in the same frame in which somebody comes.
static void TestItsSystems()
{
    World w;
    GameLoop loop;
    GameLoop::Host host;
    const auto frame = [&] { loop.BeginFrame(kFrame); CHECK(loop.Play(w.scene, g_Game, host) == GameLoop::Outcome::GoesOn); loop.Advance(w.scene, host); };
    CHECK(g_Game.Start(w.scene));
    g_Keys = {};
    frame(); frame();
    CHECK(w.lamp.Get<LightComponent>().intensity == 0.0f && w.cart.Get<TransformComponent>().position.x == 0.0f);

    g_Keys.moveX = -1.0f;
    w.somebody.Get<TransformComponent>().position = { 0.0f, 0.0f, 0.0f };
    frame();
    CHECK(w.lamp.Get<LightComponent>().intensity == 77.0f);
    CHECK(Near(w.cart.Get<TransformComponent>().position.x, -6.0f * kFrame));
    g_Keys = {};
    w.somebody.Get<TransformComponent>().position = { 20.0f, 0.0f, 0.0f };
    frame();
    CHECK(w.lamp.Get<LightComponent>().intensity == 0.0f && Near(w.cart.Get<TransformComponent>().position.x, -6.0f * kFrame));
    g_Game.Stop(w.scene);
}

// The editor's Play runs it, and Stop puts the scene back.
static void TestInPlay()
{
    World w;
    w.lamp.Get<LanternComponent>().trigger = {};
    EditorContext ctx;
    ctx.scene = &w.scene;
    const std::string before = Save(w.scene);
    PlayMode play;
    CHECK(play.Start(ctx, &g_Game, std::make_unique<NullBridge>()).ok);
    g_Keys = {};
    g_Keys.moveX = 1.0f;
    for (int i = 0; i < 10; ++i) { CHECK(g_Game.Update(w.scene, kFrame)); TransformSystem::Update(w.scene); }
    g_Keys = {};
    CHECK(w.scene.FindByName("Lamp").Get<LightComponent>().intensity == 77.0f && Near(w.scene.FindByName("Cart").Get<TransformComponent>().position.x, 1.0f, 1e-3f));
    CHECK(play.Stop(ctx, &g_Game, std::make_unique<NullBridge>()).ok);
    CHECK(Save(w.scene) == before);
}

// ------------------------------------------------------------------------------------------------ what any game's code is handed
static struct Noted { float turned[2]{}; bool inside[2]{}; bool doorReady = true; int order = 0, first = 0, second = 0; bool hit = false; float away = 0.0f; PlayerInput keys[2]; } g_Noted;
static std::vector<std::string> g_Asked;

static void NotingCode(GameCode& game)
{
    const auto look = [input = game.input](Scene& scene, int at)
    {
        g_Noted.turned[at] = std::fabs(scene.FindByName("Wheel").Get<TransformComponent>().rotation.y);
        g_Noted.inside[at] = Triggers::Occupied(scene, scene.GetUuid(scene.FindByName("Area")));
        g_Noted.keys[at] = input();
    };
    game.Add(nullptr, GameCode::BeforeMovement);                                   // (nothing)
    game.Add(std::make_unique<Does>([look, physics = game.physics](Scene& scene)
    {
        look(scene, 1);
        g_Noted.first = ++g_Noted.order;
        g_Noted.doorReady = scene.FindByName("Door").Get<SceneDoorComponent>().runtime.ready;
        PhysicsHit hit;
        g_Noted.hit = physics->Raycast({ 30.0f, 5.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 100.0f, hit);
        g_Noted.away = hit.distance;
    }), GameCode::AfterTriggers);
    game.Add(std::make_unique<Does>([look](Scene& scene) { look(scene, 0); }), GameCode::BeforeMovement);       // (added later, and comes first all the same)
    game.Add(std::make_unique<Does>([goTo = game.goTo](Scene&)
    {
        g_Noted.second = ++g_Noted.order;
        if (g_Keys.jump) { SceneChanger::Request to; to.scene = "assets/scenes/crypt.dxscene"; to.fade = 0.0f; goTo(to); }
    }), GameCode::AfterTriggers);
}

static void TestThePlaces()
{
    World w;
    RotatorComponent& turns = w.scene.CreateEntity("Wheel").Add<RotatorComponent>();
    turns.axis = { 0.0f, 1.0f, 0.0f };
    turns.degreesPerSecond = 90.0f;
    SceneDoorComponent& door = w.scene.CreateEntity("Door").Add<SceneDoorComponent>();
    door.scene = "assets/scenes/crypt.dxscene";
    door.trigger = w.scene.GetUuid(w.area);
    w.somebody.Get<TransformComponent>().position = { 0.0f, 0.0f, 0.0f };

    GameRuntime game, plain;
    GameLoop loop;
    int asked = 0;
    GameSystems::RegisterBuiltIn(plain);
    CHECK(GameSystems::RegisterWithGame(game, [&] { ++asked; return g_Keys; }, &NotingCode, [&](const SceneChanger::Request& to) { g_Asked.push_back(to.scene); loop.GoTo(to); }).empty());
    CHECK(game.SystemCount() == plain.SystemCount() + 3);                          // the engine's are the same ones with it and without

    g_Keys = {};
    g_Keys.moveZ = 0.5f;
    CHECK(game.Start(w.scene) && game.Update(w.scene, 0.1f));
    CHECK(asked == 1 && g_Noted.keys[0].moveZ == 0.5f && g_Noted.keys[1].moveZ == 0.5f);        // one frame's keys, for everybody
    CHECK(g_Noted.turned[0] == 0.0f && g_Noted.turned[1] > 0.01f);                // before and after what moves
    CHECK(!g_Noted.inside[0] && g_Noted.inside[1]);                               // who came in this frame is known afterwards
    CHECK(g_Noted.first == 1 && g_Noted.second == 2);                             // as they were added
    CHECK(g_Noted.hit && Near(g_Noted.away, 5.0f, 1e-2f));
    w.somebody.Get<TransformComponent>().position = { 20.0f, 0.0f, 0.0f };
    CHECK(game.Update(w.scene, 0.1f) && !g_Noted.doorReady && g_Noted.inside[0] && !g_Noted.inside[1]);
    CHECK(w.scene.FindByName("Door").Get<SceneDoorComponent>().runtime.ready);     // the Scene doors come after it
    g_Keys = {};
    game.Stop(w.scene);

    // to another scene, as through a door
    CHECK(!loop.Doors().IsUnderWay() && g_Asked.empty() && game.Start(w.scene));
    g_Keys.jump = true;
    CHECK(game.Update(w.scene, 0.1f) && g_Asked.size() == 1 && loop.Doors().IsUnderWay());
    g_Keys = {};
    game.Stop(w.scene);
}

// Nobody gave any keys, nor a way to other scenes: whoever asks gets nothing, and does not fall over.
static void TestWithoutAHost()
{
    GameRuntime game;
    CHECK(GameSystems::RegisterWithGame(game, {}, [](GameCode& own)
    {
        CHECK(own.input && own.goTo && own.physics);
        own.goTo({});
        PhysicsHit hit;
        CHECK(own.input().moveX == 0.0f && !own.physics->Raycast({ 0, 0, 0 }, { 0, -1, 0 }, 10.0f, hit));
    }).empty());
    ComponentRegistry empty;
    GameCode alone(empty, {}, nullptr, {});                                        // (made by hand, with nothing at all)
    CHECK(alone.input && alone.goTo && alone.input().moveX == 0.0f);
    GameRuntime none;
    CHECK(GameSystems::RegisterWithGame(none, {}, nullptr).empty() && none.SystemCount() == game.SystemCount());
}

// ------------------------------------------------------------------------------------------------ code that fails
struct HalfComponent { float one = 1.0f, two = 2.0f; };

static void TestCodeThatFails()
{
    ComponentRegistry& types = ComponentRegistry::Get();
    const size_t known = types.Count();
    GameRuntime plain;
    GameSystems::RegisterBuiltIn(plain);

    // half of a component is described when it fails: nothing of it stays, so what a scene has of it is kept as it is
    GameRuntime half;
    const std::string why = GameSystems::RegisterWithGame(half, {}, [](GameCode& game)
    {
        game.Add(std::make_unique<Does>([](Scene&) { CHECK(false); }), GameCode::AfterTriggers);
        Describe<HalfComponent>(game.components, "Half", "test.half").Number("one", &HalfComponent::one, "One");
        throw std::runtime_error("the ladder is missing");
    });
    CHECK(why == "the ladder is missing" && types.Count() == known && !types.Find<HalfComponent>() && half.SystemCount() == plain.SystemCount());
    Scene scene;
    NullBridge bridge;
    Entity thing = scene.CreateEntity("Thing");
    thing.Add<CartComponent>();
    std::string text = Save(scene);
    const size_t at = text.find("\"lanterns.cart\"");
    CHECK(at != std::string::npos);
    text.replace(at, 15, "\"test.half\"");
    text.replace(text.find("\"speed\""), 7, "\"two\"");
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text, scene, bridge);
    CHECK(loaded.ok && loaded.missing.size() == 1 && Has(Save(scene), "\"test.half\"") && Has(Save(scene), "\"two\""));
    CHECK(half.Start(scene) && half.Update(scene, kFrame));                        // the engine's systems run without it
    half.Stop(scene);

    // a key that is taken (the project's code a second time) says which; and it works when it is put right
    GameRuntime twice;
    const std::string taken = GameSystems::RegisterWithGame(twice, {}, &RegisterGameCode);
    CHECK(Has(taken, "Lantern") && types.Count() == known && types.Find<LanternComponent>() && twice.SystemCount() == plain.SystemCount());
    GameRuntime odd;
    CHECK(!GameSystems::RegisterWithGame(odd, {}, [](GameCode&) { throw 7; }).empty());
    CHECK(!GameSystems::RegisterWithGame(odd, {}, [](GameCode&) { throw std::runtime_error(""); }).empty());

    // a system that throws while it runs ends the game, not the program
    GameRuntime throws;
    CHECK(GameSystems::RegisterWithGame(throws, {}, [](GameCode& game)
    {
        game.Add(std::make_unique<Does>([](Scene&) { throw std::runtime_error("no such key"); }), GameCode::BeforeMovement);
    }).empty());
    CHECK(throws.Start(scene) && !throws.Update(scene, kFrame) && !throws.IsRunning() && throws.LastError() == "no such key");
}

int main()
{
    UseBuiltinComponents();
    // as a host does it, once
    const std::string failed = GameSystems::RegisterWithGame(g_Game, [] { return g_Keys; }, &RegisterGameCode);
    CHECK(failed.empty());

    const struct { const char* name; void (*run)(); } tests[] = {
        { "its components: saved, loaded, duplicated, keyed, in the Inspector", TestItsComponents },
        { "its systems, in a frame of the game", TestItsSystems },
        { "the editor's Play runs it, Stop puts the scene back", TestInPlay },
        { "the two places, the keys, the ground, another scene", TestThePlaces },
        { "without keys or scenes to go to", TestWithoutAHost },
        { "code that fails leaves nothing half known", TestCodeThatFails },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        try { t.run(); }
        catch (const std::exception& e) { std::printf("  FAILED: threw %s\n", e.what()); ++g_failed; }
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    if (g_failed) std::printf("\n%d check(s) FAILED\n", g_failed);
    else std::printf("\nok\n");
    return g_failed ? 1 : 0;
}
