// The same game at 20, 30, 60, 144 and 240 pictures a second, and at an uneven rate: who jumps, runs, climbs, turns or rides gets to the same place.
// No GPU and no window.  --show prints what each came to.
#include "game/BuiltinComponents.h"
#include "game/GameSystems.h"
#include "scene/ColliderComponent.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Components.h"
#include "scene/GameRuntime.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
static bool g_show = false;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// The length of picture number i
struct Rate { const char* name; std::function<float(int)> seconds; };
static const std::vector<Rate> kRates = {
    { "60",     [](int) { return 1.0f / 60.0f; } },                 // (the one the others are held against)
    { "20",     [](int) { return 1.0f / 20.0f; } },
    { "30",     [](int) { return 1.0f / 30.0f; } },
    { "144",    [](int) { return 1.0f / 144.0f; } },
    { "240",    [](int) { return 1.0f / 240.0f; } },
    { "uneven", [](int i) { constexpr float k[] = { 0.012f, 0.031f, 0.008f, 0.019f, 0.045f, 0.010f, 0.025f }; return k[i % 7]; } },
};

struct World
{
    Scene scene;
    GameRuntime game;
    PlayerInput keys;
    Entity player;
    float time = 0.0f;

    World()
    {
        GameSystems::RegisterBuiltIn(game, [this] { return keys; });
        Box("floor", { 0, -0.5f, 0 }, { 400, 1, 400 });
        player = scene.CreateEntity("player");
        player.Add<CharacterControllerComponent>();
        player.Get<TransformComponent>().position = { 0, 0.01f, 0 };
    }
    Entity Box(const char* name, XMFLOAT3 at, XMFLOAT3 size, float tilt = 0.0f)
    {
        Entity e = scene.CreateEntity(name);
        TransformComponent& t = e.Get<TransformComponent>();
        t.position = at;
        t.SetEulerDegrees(tilt, 0.0f, 0.0f);
        ColliderComponent& c = e.Add<ColliderComponent>();
        c.shape = ColliderShape::Box;
        c.size = size;
        return e;
    }
    CharacterControllerComponent& Body() { return player.Get<CharacterControllerComponent>(); }
    XMFLOAT3 At() { return player.Get<TransformComponent>().position; }
    // On for 'seconds' and not a moment longer: the last picture is as long as what is left. 'each' after every picture.
    void Go(const Rate& rate, float seconds, const std::function<void()>& each = {})
    {
        for (int i = 0; seconds > 1e-5f; ++i)
        {
            const float dt = std::min(rate.seconds(i), seconds);
            seconds -= dt;
            time += dt;
            if (!game.Update(scene, dt)) { std::printf("  the game stopped: %s\n", game.LastError().c_str()); ++g_failed; return; }
            TransformSystem::Update(scene);
            if (each) each();
        }
    }
    void Start(const Rate& rate) { TransformSystem::Update(scene); CHECK(game.Start(scene)); Go(rate, 0.5f); time = 0.0f; }
};

// What came of it: numbers with a name, and how far one may be from the same at 60
struct Result { const char* what; float value, off; };
struct Case { const char* name; std::function<std::vector<Result>(const Rate&)> run; };

static std::vector<Result> Jump(const Rate& rate)
{
    World w;
    w.Start(rate);
    w.keys.moveZ = 1.0f; w.keys.run = true; w.keys.jump = true;
    const float from = w.At().z;
    float highest = 0.0f, landed = 0.0f, far = 0.0f;
    w.Go(rate, 0.8f, [&]
    {
        w.keys.jump = false;
        highest = std::max(highest, w.At().y);
        if (landed == 0.0f && w.time > 0.1f && w.player.Runtime<CharacterControllerComponent>().grounded) { landed = w.time; far = w.At().z - from; }
    });
    return { { "height", highest, 0.02f }, { "in the air", landed, 0.05f }, { "far after 0.8 s", w.At().z - from, 0.05f } };
}

static std::vector<Result> Run(const Rate& rate)
{
    World w;
    w.Body().facing = CharacterFacing::Movement;
    w.Body().acceleration = 6.0f; w.Body().braking = 9.0f;
    w.Start(rate);
    w.keys.moveZ = 1.0f; w.keys.run = true;
    w.Go(rate, 2.0f);
    const float gone = w.At().z;
    w.keys = {};
    w.Go(rate, 1.5f);
    return { { "getting going", gone, 0.05f }, { "and stopping", w.At().z, 0.05f } };
}

static std::vector<Result> Horse(const Rate& rate)
{
    World w;
    w.Body().facing = CharacterFacing::Steered;
    w.Body().acceleration = 5.0f; w.Body().braking = 7.0f; w.Body().turnSpeed = 120.0f; w.Body().runTurnSpeed = 60.0f; w.Body().runSpeed = 12.0f;
    w.Start(rate);
    w.keys.moveZ = 1.0f; w.keys.run = true;
    w.Go(rate, 3.0f);
    w.keys.moveZ = 0.0f; w.keys.moveX = 1.0f;
    w.Go(rate, 2.0f);
    return { { "x", w.At().x, 0.25f }, { "z", w.At().z, 0.25f } };
}

static std::vector<Result> Stairs(const Rate& rate)
{
    World w;
    for (int i = 0; i < 20; ++i) w.Box("step", { 0, 0.1f + 0.2f * i, 2.0f + 0.35f * i + 5.0f }, { 4, 0.2f, 10 });
    w.Start(rate);
    w.keys.moveZ = 1.0f;
    w.Go(rate, 1.6f);
    return { { "far", w.At().z, 0.15f }, { "high", w.At().y, 0.25f } };
}

static std::vector<Result> Hill(const Rate& rate)
{
    World w;
    w.Box("hill", { 0, 3.8f, 12 }, { 4, 0.5f, 20 }, -25.0f);
    w.Start(rate);
    w.keys.moveZ = 1.0f;
    w.Go(rate, 3.0f);
    return { { "far", w.At().z, 0.1f }, { "high", w.At().y, 0.1f } };
}

static std::vector<Result> Fall(const Rate& rate)
{
    World w;
    w.Box("tower", { 0, 5, 0 }, { 2, 10, 2 });
    w.player.Get<TransformComponent>().position = { 0, 10.01f, 0 };
    w.Start(rate);
    w.keys.moveZ = 1.0f;
    float landed = 0.0f;
    w.Go(rate, 2.0f, [&] { if (landed == 0.0f && w.time > 0.5f && w.player.Runtime<CharacterControllerComponent>().grounded) landed = w.time; });
    return { { "down after", landed, 0.07f }, { "far", w.At().z, 0.05f } };      // (a picture late twice: that the edge was passed, and that it is down)
}

static std::vector<Result> Lift(const Rate& rate)
{
    World w;
    Entity lift = w.Box("lift", { 0, 0.05f, 0 }, { 3, 0.1f, 3 });
    MoverComponent& m = lift.Add<MoverComponent>();
    m.offset = { 6.0f, 3.0f, 0.0f }; m.duration = 3.0f; m.pingPong = false; m.smooth = true;
    w.player.Get<TransformComponent>().position = { 0, 0.11f, 0 };
    w.Start(rate);
    w.Go(rate, 1.5f);
    return { { "x", w.At().x, 0.05f }, { "high", w.At().y, 0.05f } };
}

static std::vector<Result> Crate(const Rate& rate)
{
    World w;
    Entity crate = w.Box("crate", { 0, 0.5f, 2.0f }, { 1, 1, 1 });
    crate.Add<RigidBodyComponent>().mass = 20.0f;
    w.Start(rate);
    w.keys.moveZ = 1.0f;
    w.Go(rate, 1.5f);
    return { { "crate", crate.Get<TransformComponent>().position.z, 0.3f }, { "who pushes", w.At().z, 0.3f } };
}

static std::vector<Result> Arm(const Rate& rate)
{
    World w;
    Entity arm = w.scene.CreateEntity("arm", w.player), camera = w.scene.CreateEntity("camera", arm);
    arm.Add<SpringArmComponent>().lagSpeed = 6.0f;
    arm.Get<SpringArmComponent>().maxLag = 3.0f;
    camera.Add<CameraComponent>();
    w.Start(rate);
    w.keys.moveZ = 1.0f;
    w.Go(rate, 1.0f);
    return { { "behind", w.At().z - camera.Get<TransformComponent>().WorldPosition().z, 0.1f } };
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    g_show = argc > 1 && !std::strcmp(argv[1], "--show");
    const Case cases[] = { { "a jump while running", Jump }, { "getting going and stopping", Run }, { "a horse in a bend", Horse }, { "stairs", Stairs }, { "a hill", Hill },
                           { "off a tower", Fall }, { "on a lift", Lift }, { "a crate that is pushed", Crate }, { "the camera on its arm", Arm } };
    for (const Case& c : cases)
    {
        std::vector<Result> right;
        for (const Rate& rate : kRates)
        {
            const std::vector<Result> now = c.run(rate);
            if (right.empty()) right = now;
            for (size_t i = 0; i < now.size(); ++i)
            {
                const float off = now[i].value - right[i].value;
                const bool good = std::fabs(off) <= right[i].off;
                if (!good) { ++g_failed; }
                if (g_show || !good) std::printf("%s %-28s %-16s at %-6s %8.3f  (%+.3f, may be %.2f)\n", good ? "      " : "FAILED", c.name, right[i].what, rate.name, now[i].value, off, right[i].off);
            }
        }
    }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
