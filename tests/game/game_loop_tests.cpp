// A frame of a scene (game/GameLoop), which Game.exe and the editor's Play share: what comes after what, what a menu holds, what goes on, the way to
// another scene, how a game ends. No GPU and no sound; the window is never shown. Without a screen it prints SKIPPED.
#include "events/KeyEvent.h"
#include "events/MouseEvent.h"
#include "game/BuiltinComponents.h"
#include "game/GameLoop.h"
#include "core/GameClock.h"
#include "platform/windows/Window.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "scene/Components.h"
#include "scene/GameRuntime.h"
#include "scene/ParticleSystem.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/water/WaterWavesComponent.h"
#include "ui/ScreenComponents.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <windows.h>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

using Outcome = GameLoop::Outcome;
static constexpr float kFrame = 1.0f / 60.0f;

// A gameplay system that notes what it is given.
struct Seen { int updates = 0, starts = 0; float seconds = 0.0f; PlayerInput input; std::function<void(Scene&)> does; };
struct Watcher : IGameSystem
{
    Watcher(Seen& s, GameLoop& l) : seen(s), loop(l) {}
    void OnStart(Scene&) override { ++seen.starts; }
    void OnUpdate(Scene& scene, float dt) override { ++seen.updates; seen.seconds += dt; seen.input = loop.Input(); if (seen.does) seen.does(scene); }
    Seen& seen;
    GameLoop& loop;
};

struct Game
{
    Scene scene;
    GameLoop loop;
    GameLoop::Host host;
    Seen seen;
    GameRuntime runtime;

    explicit Game(Window* window = nullptr) { host.window = window; runtime.Add(std::make_unique<Watcher>(seen, loop)); }
    Outcome Frame(float dt = kFrame)
    {
        loop.BeginFrame(dt);
        const Outcome outcome = loop.Play(scene, runtime, host);
        loop.Advance(scene, host);
        return outcome;
    }
    void Press(int key) { KeyPressedEvent e(key, false); loop.OnEvent(e); CHECK(!e.Handled); }
    void Look(float x) { MouseMovedEvent e(x, 0.0f); e.SetIsCaptured(true); loop.OnEvent(e); }
};

static Entity Sparks(Scene& scene)
{
    Entity e = scene.CreateEntity("sparks");
    ParticleEmitterComponent p;
    p.settings.spawnRate = 600.0f;
    p.settings.lifetimeMin = p.settings.lifetimeMax = 100.0f;
    p.settings.maxParticles = 1000;
    p.settings.startVelocity = { 0, 0, 0 };
    p.settings.gravity = { 0, 0, 0 };
    e.Add<ParticleEmitterComponent>(p);
    return e;
}
static size_t Alive(Entity e) { return ParticleSystem::AliveCount(e.Get<ParticleEmitterComponent>()); }

static Entity Menu(Scene& scene, ButtonDoes does)
{
    Entity menu = scene.CreateEntity("menu");
    menu.Add<ScreenRectComponent>();
    menu.Add<ScreenMenuComponent>();
    Entity button = scene.CreateEntity("button", menu);
    button.Add<ScreenRectComponent>().size = { 0.0f, 0.0f };                    // (nothing the real mouse could be on)
    button.Add<ScreenButtonComponent>().does = does;
    return menu;
}

// What the gameplay does is seen in the same frame: the light of the new hour, the matrices of what moved, the particles where their emitter is now.
static void TestTheOrder()
{
    Game g;
    Entity sparks = Sparks(g.scene);
    Environment::EnsureCelestialLights(g.scene);
    SceneEnvironment day = g.scene.GetEnvironment();
    day.sky = SceneEnvironment::Sky::Procedural;                               // (the one the hour drives)
    Environment::SetTimeOfDay(day, 9.0f);
    g.scene.SetEnvironment(day);
    CHECK(g.runtime.Start(g.scene));
    CHECK(g.Frame() == Outcome::GoesOn);
    const Entity sun = g.scene.FindByName(Environment::kSunLightName);
    CHECK(sun.IsValid());
    if (!sun.IsValid()) return;
    const DirectX::XMFLOAT4 before = Entity(sun).Get<TransformComponent>().rotation;
    const size_t born = Alive(sparks);

    g.seen.does = [&](Scene& scene)
    {
        sparks.Get<TransformComponent>().position = { 50.0f, 0.0f, 0.0f };
        SceneEnvironment later = scene.GetEnvironment();
        Environment::SetTimeOfDay(later, 17.0f);
        scene.SetEnvironment(later);
    };
    CHECK(g.Frame() == Outcome::GoesOn);
    CHECK(TransformSystem::IsCurrent(g.scene));
    CHECK(std::fabs(sparks.Get<TransformComponent>().WorldPosition().x - 50.0f) < 1e-3f);
    const DirectX::XMFLOAT4 after = Entity(sun).Get<TransformComponent>().rotation;
    CHECK(std::fabs(before.x - after.x) + std::fabs(before.y - after.y) + std::fabs(before.z - after.z) + std::fabs(before.w - after.w) > 0.01f);
    CHECK(Alive(sparks) > born);
    size_t there = 0;
    for (const Particles::Float3& at : sparks.Get<ParticleEmitterComponent>().runtime.emitter->Positions()) there += at.x > 25.0f;
    CHECK(there > 0);
}

// A menu holds the gameplay, the animations, the particles and the waves, and has the keys; closed, all of it goes on where it was.
static void TestAMenuHoldsIt(Window& window)
{
    Game g(&window);
    Entity sparks = Sparks(g.scene), menu = Menu(g.scene, ButtonDoes::CloseMenu);
    Entity lake = g.scene.CreateEntity("lake");
    lake.Add<WaterWavesComponent>();
    const WaterWavesRuntime& waves = lake.Get<WaterWavesComponent>().runtime;
    CHECK(g.runtime.Start(g.scene));
    g.Look(12.0f);
    CHECK(g.Frame() == Outcome::GoesOn && g.seen.input.lookX == 12.0f && g.loop.Input().lookX == 12.0f);
    CHECK(g.Frame() == Outcome::GoesOn && g.seen.input.lookX == 0.0f);          // a movement counts once
    for (int i = 0; i < 10; ++i) g.Frame();
    const size_t before = Alive(sparks);
    const float played = g.seen.seconds;
    CHECK(before > 0 && std::fabs(played - 12 * kFrame) < 1e-4f && !g.loop.Clock().Held() && g.loop.Clock().Step() == kFrame);
    CHECK(waves.time == g.loop.Clock().Now() && std::fabs(waves.time - 12 * kFrame) < 1e-4);

    g.Press(VK_ESCAPE);
    g.Look(30.0f);
    CHECK(g.Frame() == Outcome::GoesOn && GameScreen::IsOpen(menu));
    const double held = g.loop.Clock().Now();
    CHECK(g.loop.Clock().Held() && g.loop.Clock().Step() == 0.0f && g.loop.Clock().Real() == kFrame && g.seen.input.lookX == 0.0f && g.loop.Input().lookX == 0.0f);
    for (int i = 0; i < 10; ++i) g.Frame();
    CHECK(Alive(sparks) == before && g.seen.seconds == played && g.loop.Clock().Now() == held && waves.time == held);

    g.Press(VK_ESCAPE);
    for (int i = 0; i < 10; ++i) g.Frame();
    CHECK(!GameScreen::IsOpen(menu) && Alive(sparks) > before && g.seen.seconds > played);
    CHECK(waves.time > held && waves.time < held + 11 * kFrame);                // from where it was: not by how long the menu was open

    // the game ends with a menu open: nothing of it is left, and an edited scene moves
    g.Press(VK_ESCAPE);
    g.Frame();
    CHECK(g.loop.Screen().Paused());
    g.Look(30.0f);
    g.runtime.Stop(g.scene);
    g.loop.Reset();
    CHECK(!g.loop.Screen().Paused() && g.loop.Input().lookX == 0.0f);
    const size_t left = Alive(sparks);
    const double then = waves.time;
    for (int i = 0; i < 10; ++i) { g.loop.BeginFrame(kFrame); g.loop.Advance(g.scene, g.host); }
    CHECK(Alive(sparks) > left && std::fabs(waves.time - then - 10 * kFrame) < 1e-4);
    CHECK(g.runtime.Start(g.scene));
    g.host.window = nullptr;
    g.Frame();
    CHECK(g.seen.input.lookX == 0.0f);                                          // what was moved before is not the next game's
}

// After a hitch everything goes on by the same little, whoever would have taken more.
static void TestAHitch()
{
    GameClock clock;
    clock.BeginFrame(kFrame);
    CHECK(clock.Step() == kFrame && clock.Now() == static_cast<double>(kFrame) && !clock.Held());
    clock.Hold();
    CHECK(clock.Step() == 0.0f && clock.Real() == kFrame && clock.Now() == 0.0 && clock.Held());
    clock.BeginFrame(3.0f);
    CHECK(clock.Step() == GameClock::kLongestStep && clock.Real() == 3.0f && !clock.Held());
    for (const float odd : { -1.0f, NAN, INFINITY }) { clock.BeginFrame(odd); CHECK(clock.Step() == 0.0f && clock.Real() == 0.0f && std::fabs(clock.Now() - 0.1) < 1e-6); }

    Game g;
    Entity sparks = Sparks(g.scene), lake = g.scene.CreateEntity("lake");
    lake.Add<WaterWavesComponent>();
    CHECK(g.runtime.Start(g.scene));
    CHECK(g.Frame(3.0f) == Outcome::GoesOn);
    CHECK(std::fabs(g.seen.seconds - 0.1f) < 1e-6f && std::fabs(lake.Get<WaterWavesComponent>().runtime.time - 0.1) < 1e-6);
    CHECK(Alive(sparks) >= 58 && Alive(sparks) <= 61);                          // 600 a second
}

static void TestHowItEnds(Window& window)
{
    Game g(&window);
    Menu(g.scene, ButtonDoes::Quit);
    CHECK(g.runtime.Start(g.scene));
    g.Frame();
    g.Press(VK_ESCAPE);
    g.Frame();
    const int updates = g.seen.updates;
    g.Press(VK_DOWN); g.Press(VK_RETURN);
    CHECK(g.Frame() == Outcome::Quit && g.seen.updates == updates);             // said, and nothing moved any more: ending it is the program's

    Game broken;
    CHECK(broken.runtime.Start(broken.scene));
    broken.seen.does = [](Scene&) { throw std::runtime_error("no such key"); };
    CHECK(broken.Frame() == Outcome::Failed && broken.runtime.LastError() == "no such key" && !broken.runtime.IsRunning());
    CHECK(broken.Frame() == Outcome::GoesOn && broken.seen.updates == 1);       // said once
}

// Scenes are texts in memory; there are no assets.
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
        if (name != "b.dxscene") return false;
        bytes = R"({ "format": "dxengine.scene", "version": 2, "entities": [ { "id": "00000000000000b1", "name": "Cellar" } ] })";
        return true;
    }
};

static void TestToAnotherScene()
{
    Game g;
    g.scene.CreateEntity("Garden");
    int changed = 0, pictures = 0;
    g.host.bridge = [] { return std::make_unique<Files>(); };
    g.host.changed = [&] { ++changed; CHECK(g.scene.FindByName("Cellar").IsValid()); };
    g.host.loadingPicture = [&]() -> std::shared_ptr<RHI::ITexture> { ++pictures; return nullptr; };
    CHECK(g.runtime.Start(g.scene) && g.seen.starts == 1);
    g.loop.Begin({ "b.dxscene" });
    CHECK(g.loop.Doors().Cover() == 1.0f);
    bool waited = false;
    int frames = 0;
    for (; frames < 200 && (frames == 0 || g.loop.Doors().Cover() > 0.0f); ++frames)
    {
        g.Look(5.0f);
        const float played = g.seen.seconds;
        CHECK(g.Frame() == Outcome::GoesOn);
        g.loop.ShowCover(g.host);
        if (g.loop.Doors().IsUnderWay()) CHECK(g.loop.Input().lookX == 0.0f);   // nobody is steered on the way
        if (changed && g.loop.Doors().IsUnderWay()) { waited = true; CHECK(g.seen.seconds == played && g.loop.Clock().Held()); }      // it is there, not seen yet, and waits
    }
    CHECK(frames < 200 && waited && changed == 1 && pictures == 1 && g.seen.starts == 2);
    CHECK(g.loop.Doors().Current() == "b.dxscene" && !g.scene.FindByName("Garden").IsValid());
    g.Look(5.0f);
    g.Frame();
    CHECK(g.loop.Input().lookX == 5.0f);

    // one that is not there changes nothing, and says why
    g.loop.Begin({ "c.dxscene" });
    for (int i = 0; i < 120; ++i) g.Frame();
    CHECK(!g.loop.Doors().Error().empty() && g.loop.Doors().Current().empty() && changed == 1 && g.scene.FindByName("Cellar").IsValid() && g.loop.Doors().Cover() == 0.0f);
}

int main()
{
    UseBuiltinComponents();
    TestTheOrder();
    TestToAnotherScene();
    TestAHitch();
    if (GetSystemMetrics(SM_CXSCREEN) <= 0) std::printf("SKIPPED: what needs a window (no screen)\n");
    else
    {
        Window window(GetModuleHandleW(nullptr), SW_HIDE, L"test", L"DxGameLoopTest", 1000, 640);
        TestAMenuHoldsIt(window);
        TestHowItEnds(window);
    }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
