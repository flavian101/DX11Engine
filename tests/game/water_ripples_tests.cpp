// Who makes rings in water while the game runs (game/WaterRipples), where the water is (scene/water/WaterQuery), and that nothing of it is saved
// or left behind. No GPU, no window.
// water_ripples_tests --cost: what a frame of it costs on a lake with a terrain under it.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "game/GameSystems.h"
#include "game/WaterRipples.h"
#include "scene/ColliderComponent.h"
#include "physics/PhysicsShape.h"
#include "physics/RigidBodyComponent.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/ComponentRegistry.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterQuery.h"
#include "scene/water/WaterRipplesComponent.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// A flat sheet of water, 'size' metres across, that answers
static Entity Pond(Scene& scene, float size = 100.0f, const XMFLOAT3& at = { 0, 0, 0 })
{
    Entity e = scene.CreateEntity("Pond");
    e.Get<TransformComponent>().position = at;
    e.Add<WaterComponent>();
    e.Add<MeshRendererComponent>().mesh = Mesh::CreatePlane(nullptr, size, size);
    e.Add<WaterRipplesComponent>();
    return e;
}

static Entity Boat(Scene& scene, const XMFLOAT3& at, float radius = 0.5f)
{
    Entity e = scene.CreateEntity("Boat");
    e.Get<TransformComponent>().position = at;
    e.Add<WaterDisturberComponent>().radius = radius;
    return e;
}

static Entity Eye(Scene& scene, const XMFLOAT3& at = { 0, 5, 0 })
{
    Entity e = scene.CreateEntity("Camera");
    e.Get<TransformComponent>().position = at;
    e.Add<CameraComponent>().primary = true;
    return e;
}

struct Game
{
    Scene scene;
    GameRuntime runtime;
    Game() { runtime.Add(GameSystems::MakeWaterRipplesSystem()); }
    void Start() { TransformSystem::Update(scene); runtime.Start(scene); }
    void Frame(float dt = 1.0f / 60.0f) { runtime.Update(scene, dt); TransformSystem::Update(scene); }
    void Run(float seconds, float dt = 1.0f / 60.0f) { for (int i = 0, n = static_cast<int>(std::lround(seconds / dt)); i < n; ++i) Frame(dt); }
};

static const RippleField* Field(Entity water) { return water.Runtime<WaterRipplesComponent>().field.get(); }

static float Highest(const RippleField* f, float x0, float z0, float x1, float z1)
{
    float most = 0.0f;
    for (float x = x0; f && x <= x1; x += 0.05f) for (float z = z0; z <= z1; z += 0.05f) most = std::max(most, std::fabs(f->HeightAt(x, z)));
    return most;
}

static void TestWhereTheWaterIs()
{
    Scene scene;
    Entity pond = Pond(scene, 10.0f, { 20, 3, 0 });
    CHECK(!WaterQuery::Of(scene.CreateEntity("dry")) && !WaterQuery::Of(Entity()) && WaterQuery::StampOf(Entity()) == 0);
    TransformSystem::Update(scene);
    const auto water = WaterQuery::Of(pond);
    CHECK(water != nullptr);
    if (!water) return;
    float h = 0.0f;
    CHECK(water->HeightAt(20, 0, h) && std::fabs(h - 3.0f) < 1e-5f && water->HeightAt(24.9f, -4.9f, h) && !water->HeightAt(25.1f, 0, h) && !water->HeightAt(20, 5.1f, h));
    CHECK(water->Reaches(24, 4, 30, 30) && !water->Reaches(26, 0, 30, 30));
    // a grid of places says the same as one by one, on a slope too
    const uint64_t stamp = WaterQuery::StampOf(pond);
    CHECK(stamp != 0 && stamp == WaterQuery::StampOf(pond));
    pond.Get<TransformComponent>().SetEulerDegrees(10, 30, 5);
    pond.Get<TransformComponent>().scale = { 30, 1, 30 };                // and large: its triangles are not small any more
    TransformSystem::Update(scene);
    CHECK(stamp != WaterQuery::StampOf(pond));
    const auto slope = WaterQuery::Of(pond);
    std::vector<float> grid(40 * 50);
    slope->Heights(-100, -90, 6.3f, 40, 50, grid.data());
    int wet = 0, wrong = 0;
    for (int r = 0; r < 50; ++r)
        for (int c = 0; c < 40; ++c)
        {
            const bool any = slope->HeightAt(-100 + c * 6.3f, -90 + r * 6.3f, h);
            wet += any;
            wrong += any ? std::fabs(grid[r * 40 + c] - h) > 1e-3f : grid[r * 40 + c] != WaterQuery::kNone;
        }
    CHECK(wet > 300 && wet < 40 * 50 && wrong == 0);
}

// a river: a slope, a fall, and stones that are no water
static void TestARiversSurface()
{
    Scene scene;
    TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    TerrainEditing::MakeSculptable(scene, ground);
    Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < h.Rows(); ++r) for (uint32_t c = 0; c < h.Columns(); ++c) h.At(c, r) = 10.0f - 0.1f * h.SampleX(c);
    Entity river = TerrainWater::CreateRiver(scene, { { -40, 0, 0 }, { 0, 0, 3 }, { 40, 0, 0 } }, nullptr);
    TransformSystem::Update(scene);
    river.Get<RiverComponent>().stones = 1.0f;
    TerrainWater::DigChanged(scene, nullptr);
    WaterBodies bodies;
    bodies.Update(scene, nullptr);
    TransformSystem::Update(scene);
    const auto water = WaterQuery::Of(river);
    float up = 0.0f, down = 0.0f, aside = 0.0f;
    CHECK(water && water->HeightAt(-30, 0.5f, up) && water->HeightAt(30, 0.5f, down) && !water->HeightAt(0, 40, aside));
    CHECK(up > down + 4.0f && up < 13.5f && up > 10.0f);
}

static void TestWhoMakesRings()
{
    {
        Game g;
        Eye(g.scene);
        Entity pond = Pond(g.scene), boat = Boat(g.scene, { 2, 0, 0 }), high = Boat(g.scene, { -4, 3, 0 }), deep = Boat(g.scene, { 0, -3, -5 });
        CHECK(!Field(pond));
        g.Start();
        g.Run(0.5f);
        CHECK(Field(pond) && Field(pond)->AnyWater() && Field(pond)->Calm());           // it was there before, and stands still
        // none of these is at the surface
        for (int i = 0; i < 30; ++i) { high.Get<TransformComponent>().position.x += 0.05f; deep.Get<TransformComponent>().position.x += 0.05f; g.Frame(); }
        CHECK(Field(pond)->Calm());
        const uint64_t rest = pond.Runtime<WaterRipplesComponent>().version;
        g.Run(0.2f);
        CHECK(pond.Runtime<WaterRipplesComponent>().version == rest);               // nothing to upload
        for (int i = 0; i < 60; ++i) { boat.Get<TransformComponent>().position.x += 0.05f; g.Frame(); }
        CHECK(Highest(Field(pond), 1, 0.7f, 4, 3) > 0.004f && pond.Runtime<WaterRipplesComponent>().version > rest);
        g.Run(20.0f);
        CHECK(Field(pond)->Calm());
        // put elsewhere, not moved there
        boat.Get<TransformComponent>().position = { -9, 0, 0 };
        g.Run(0.5f);
        CHECK(Field(pond)->Calm());
        // gone: the water closes over it
        g.scene.DestroyEntity(boat);
        g.Run(0.5f);
        CHECK(Highest(Field(pond), -11, -2, -7, 2) > 0.004f);
        g.runtime.Stop(g.scene);
        CHECK(!Field(pond));
    }
    // half as strong, not at all, and only somebody walking
    const auto wake = [](float strength, float own)
    {
        Game g;
        Eye(g.scene);
        Entity pond = Pond(g.scene), who = g.scene.CreateEntity("somebody");
        pond.Get<WaterRipplesComponent>().strength = strength;
        who.Add<CharacterControllerComponent>();
        who.Get<TransformComponent>().position = { -2, -1, 0 };
        if (own >= 0.0f) who.Add<WaterDisturberComponent>() = { 0.4f, own };
        g.Start();
        for (int i = 0; i < 60; ++i) { who.Get<TransformComponent>().position.x += 4.0f / 60.0f; g.Frame(); }
        return Highest(Field(pond), -2, 0.8f, 2, 4);
    };
    const float whole = wake(1.0f, -1.0f), half = wake(0.5f, -1.0f);
    CHECK(whole > 0.01f && whole < 0.2f && std::fabs(half - 0.5f * whole) < 0.05f * whole);
    CHECK(wake(0.0f, -1.0f) == 0.0f && wake(1.0f, 0.0f) == 0.0f && wake(1.0f, 2.0f) > whole * 1.5f);
}

static void TestAFallingCrate()
{
    Scene scene;
    GameRuntime runtime;
    GameSystems::RegisterBuiltIn(runtime);
    Eye(scene);
    Entity pond = Pond(scene), crate = scene.CreateEntity("Crate");
    crate.Get<TransformComponent>().position = { 1, 2.0f, 1 };
    crate.Add<ColliderComponent>().shape = ColliderShape::Box;
    crate.Add<RigidBodyComponent>();
    TransformSystem::Update(scene);
    runtime.Start(scene);
    float splash = 0.0f;
    for (int i = 0; i < 90; ++i) { runtime.Update(scene, 1.0f / 60.0f); TransformSystem::Update(scene); splash = std::max(splash, Highest(Field(pond), 0, 0, 2, 2)); }
    CHECK(crate.Get<TransformComponent>().position.y < -1.0f && splash > 0.03f && splash < 0.4f);
    CHECK(Highest(Field(pond), 2.0f, 1, 3.5f, 1) > 0.003f);                             // the ring runs outwards
    runtime.Stop(scene);

    XMFLOAT3 lo, hi;
    PhysicsShapes::Bounds(*PhysicsShapes::Box({ 1, 2, 3 }, { 10, 0, 0 }), lo, hi);
    CHECK(std::fabs(lo.x - 9) < 1e-3f && std::fabs(hi.x - 11) < 1e-3f && std::fabs(lo.y + 2) < 1e-3f && std::fabs(hi.z - 3) < 1e-3f);
}

// The same way walked at 25, 60 and 144 pictures a second leaves the same water.
static void TestAnyFrameRate()
{
    const auto walk = [](float dt)
    {
        auto g = std::make_unique<Game>();
        Eye(g->scene);
        Entity pond = Pond(g->scene), boat = Boat(g->scene, { -3, 0, 0 });
        g->Start();
        g->Frame(dt);
        const int n = static_cast<int>(std::lround(1.5f / dt));
        for (int i = 1; i <= n; ++i) { boat.Get<TransformComponent>().position.x = -3.0f + 4.0f * 1.5f * i / n; g->Frame(dt); }
        std::vector<float> h;
        for (float x = -3; x < 3; x += 0.2f) for (float z = 0.6f; z < 3; z += 0.2f) h.push_back(Field(pond)->HeightAt(x, z, pond.Runtime<WaterRipplesComponent>().between));
        return h;
    };
    const std::vector<float> usual = walk(1.0f / 60.0f), slow = walk(1.0f / 25.0f), quick = walk(1.0f / 144.0f);
    double power = 0.0, a = 0.0, b = 0.0;
    for (size_t i = 0; i < usual.size(); ++i) { power += usual[i] * usual[i]; a += std::pow(usual[i] - slow[i], 2); b += std::pow(usual[i] - quick[i], 2); }
    std::printf("  25 and 144 a second against 60: %.1f and %.1f %% off\n", 100.0 * std::sqrt(a / power), 100.0 * std::sqrt(b / power));
    CHECK(power > 0.0 && a < 0.06 * power && b < 0.06 * power);
}

static void TestTheWindowFollows()
{
    Game g;
    Entity pond = Pond(g.scene, 400.0f), who = g.scene.CreateEntity("player");
    who.Add<CharacterControllerComponent>();
    who.Get<TransformComponent>().position = { 0, -1, 0 };
    Entity eye = Eye(g.scene, { 0, 3, -6 });
    g.scene.SetParent(eye, who);
    g.Start();
    g.Frame();
    CHECK(std::fabs(Field(pond)->Left() + 16.0f) < 0.6f && std::fabs(Field(pond)->Front() + 16.0f) < 0.6f);      // round the character, not its camera
    for (int i = 0; i < 300; ++i) { who.Get<TransformComponent>().position.x += 0.1f; g.Frame(); }
    CHECK(std::fabs(Field(pond)->Left() - 14.0f) < 0.6f && Highest(Field(pond), 24, 0.6f, 30, 6) > 0.004f);
    // far from any water there is nothing at all
    who.Get<TransformComponent>().position.x = 1000.0f;
    g.Frame();
    CHECK(!Field(pond));
    who.Get<TransformComponent>().position.x = 190.0f;
    g.Frame();
    float level = 0.0f;
    CHECK(Field(pond) && Field(pond)->LevelAt(199.5f, 0, level) && !Field(pond)->LevelAt(200.5f, 0, level));

    // another detail while it runs is another window
    pond.Get<WaterRipplesComponent>().detail = RippleDetail::Fine;
    g.Frame();
    CHECK(Field(pond)->Cell() == 0.08f);
    // the camera by itself: what it looks at
    who.Remove<CharacterControllerComponent>();
    who.Get<TransformComponent>().position.x = 0.0f;
    g.Frame();
    CHECK(Field(pond) && Field(pond)->Front() > -6.0f - 0.5f * Field(pond)->Width() + 3.0f);
    // no camera, nobody
    g.scene.DestroyEntity(eye);
    g.Frame();
    CHECK(!Field(pond));
    // the component goes in the middle of the game
    Boat(g.scene, { 0, 0, 0 });
    g.Frame();
    CHECK(Field(pond));
    pond.Remove<WaterRipplesComponent>();
    g.Frame();
    CHECK(g.runtime.IsRunning());
}

// Ground under the water: its banks are the walls. The surface goes up and down and the water follows.
static void TestBanksAndLevel()
{
    Game g;
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(g.scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(g.scene);
    TerrainEditing::MakeSculptable(g.scene, ground);
    Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < h.Rows(); ++r) for (uint32_t c = 0; c < h.Columns(); ++c) h.At(c, r) = h.SampleX(c) < 3.0f ? -2.0f : 2.0f;
    Eye(g.scene);
    Entity pond = Pond(g.scene, 60.0f), boat = Boat(g.scene, { 1, 0, 0 });
    g.Start();
    for (int i = 0; i < 90; ++i) { boat.Get<TransformComponent>().position.z = 0.02f * i; g.Frame(); }
    float level = 0.0f;
    CHECK(Field(pond)->LevelAt(2.0f, 0, level) && level == 0.0f && !Field(pond)->LevelAt(4.0f, 0, level));
    CHECK(Highest(Field(pond), 3.6f, -3, 8, 3) == 0.0f && Highest(Field(pond), -2, -3, 1, 3) > 0.004f);
    pond.Get<TransformComponent>().position.y = 3.0f;
    TransformSystem::Update(g.scene);
    g.Frame();
    CHECK(Field(pond)->LevelAt(4.0f, 0, level) && std::fabs(level - 3.0f) < 1e-5f);
}

static void TestRain()
{
    Game g;
    Eye(g.scene);
    Entity pond = Pond(g.scene);
    pond.Get<WaterRipplesComponent>().rain = 2.0f;
    pond.Get<WaterRipplesComponent>().strength = 0.0f;
    g.Start();
    g.Run(1.0f);
    const float wet = Highest(Field(pond), -4, -4, 4, 4);
    CHECK(wet > 0.001f && wet < 0.05f);
    pond.Get<WaterRipplesComponent>().rain = 0.0f;
    g.Run(15.0f);
    CHECK(Field(pond)->Calm());
}

// Saved are the settings, nothing that moves; a copy starts anew, and one shared with linked copies keeps its own rings.
static void TestSavedAndCopied()
{
    Game g;
    Eye(g.scene);
    Entity pond = Pond(g.scene), boat = Boat(g.scene, { 0, 0, 0 }, 0.7f);
    WaterRipplesComponent& r = pond.Get<WaterRipplesComponent>();
    r.strength = 1.5f; r.fade = 6.0f; r.rain = 0.5f; r.detail = RippleDetail::Coarse;
    boat.Get<WaterDisturberComponent>().strength = 0.25f;
    g.Start();
    g.Run(0.3f);
    CHECK(pond.Runtime<WaterRipplesComponent>().field);

    Entity copy = g.scene.CreateEntity("Copy");
    ComponentRegistry::CopyValue<WaterRipplesComponent>(g.scene, pond.Id(), g.scene, copy.Id());
    CHECK(!copy.Runtime<WaterRipplesComponent>().field && copy.Get<WaterRipplesComponent>().fade == 6.0f && copy.Get<WaterRipplesComponent>().detail == RippleDetail::Coarse);
    copy.Remove<WaterRipplesComponent>();
    Scene other;
    Entity twin = other.CreateEntity("twin");
    ComponentRegistry::Get().CopyComponents(g.scene, pond.Id(), other, twin.Id());
    CHECK(twin.Has<WaterRipplesComponent>() && !Field(twin) && twin.Get<WaterRipplesComponent>().strength == 1.5f);
    const ComponentType* type = ComponentRegistry::Get().Find<WaterRipplesComponent>();
    CHECK(type && type->share && type->key == "waterRipples" && ComponentRegistry::Get().Find<WaterDisturberComponent>());
    const RippleField* own = Field(pond);
    twin.Get<WaterRipplesComponent>().strength = 3.0f;
    if (type && type->share) type->share(other, twin.Id(), g.scene, pond.Id());
    CHECK(own && pond.Get<WaterRipplesComponent>().strength == 3.0f);

    g.runtime.Stop(g.scene);
    // through the text of a scene file and back, with numbers out of range put into it
    pond.Get<WaterRipplesComponent>().strength = 1.5f;
    pond.Remove<MeshRendererComponent>();                                          // (a generated mesh is in no file)
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, std::filesystem::temp_directory_path().generic_string());
    SceneSnapshot taken;
    CHECK(taken.Take(g.scene, bridge).ok);
    Scene back;
    CHECK(SceneSnapshot::RestoreText(taken.Text(), back, bridge).ok);
    int found = 0;
    for (auto [id, w] : back.Registry().view<WaterRipplesComponent>().each())
        found += w.strength == 1.5f && w.fade == 6.0f && w.rain == 0.5f && w.detail == RippleDetail::Coarse && !RuntimeOf<WaterRipplesComponent>(back.Registry(), id).field;
    for (auto [id, d] : back.Registry().view<WaterDisturberComponent>().each()) found += d.radius == 0.7f && d.strength == 0.25f;
    CHECK(found == 2);
    std::string text = taken.Text();
    const auto put = [&](const char* from, const char* to) { const size_t at = text.find(from); CHECK(at != std::string::npos); if (at != std::string::npos) text.replace(at, std::strlen(from), to); };
    put("\"fade\": 6", "\"fade\": -8");
    put("\"coarse\"", "\"finest\"");
    CHECK(SceneSnapshot::RestoreText(text, back, bridge).ok);
    for (auto [id, w] : back.Registry().view<WaterRipplesComponent>().each()) CHECK(w.fade == 0.5f && w.detail == RippleDetail::Normal);
}

static int Cost()
{
    using Clock = std::chrono::steady_clock;
    Game g;
    TerrainSettings s = TerrainEditing::FlatSettings(257, 257, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(g.scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(g.scene);
    TerrainEditing::MakeSculptable(g.scene, ground);
    Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < h.Rows(); ++r) for (uint32_t c = 0; c < h.Columns(); ++c) h.At(c, r) = -2.0f;
    Entity who = g.scene.CreateEntity("player");
    who.Add<CharacterControllerComponent>();
    who.Get<TransformComponent>().position = { -100, -1, 0 };
    g.scene.SetParent(Eye(g.scene, { 0, 2, -4 }), who);
    Entity lake = TerrainWater::CreateLake(g.scene, 0, 0, 0.0f, nullptr);
    WaterBodies bodies;
    TransformSystem::Update(g.scene);
    bodies.Update(g.scene, nullptr);
    const bool with = lake.IsValid();
    if (with) lake.Add<WaterRipplesComponent>();
    g.Start();
    const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
    const auto first = Clock::now();
    g.runtime.Update(g.scene, 1.0f / 60.0f);
    std::printf("the first frame (all of the window): %.2f ms\n", ms(Clock::now() - first));
    std::vector<double> frames, writes;
    std::vector<uint32_t> texels;
    for (int i = 0; i < 600; ++i)
    {
        who.Get<TransformComponent>().position.x += 4.0f / 60.0f;
        TransformSystem::Update(g.scene);
        const auto a = Clock::now();
        g.runtime.Update(g.scene, 1.0f / 60.0f);
        const auto b = Clock::now();
        if (Field(lake)) Field(lake)->Write(0.5f, texels);
        const auto c = Clock::now();
        frames.push_back(ms(b - a)); writes.push_back(ms(c - b));
    }
    std::sort(frames.begin(), frames.end()); std::sort(writes.begin(), writes.end());
    std::printf("somebody runs through a lake: a frame %.3f ms (one in twenty %.3f), its picture %.3f ms\n", frames[300], frames[570], writes[300]);
    lake.Remove<WaterRipplesComponent>();
    const auto a = Clock::now();
    for (int i = 0; i < 1000; ++i) g.runtime.Update(g.scene, 1.0f / 60.0f);
    std::printf("without the component: %.5f ms\n", ms(Clock::now() - a) / 1000.0);
    return 0;
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc > 1 && !std::strcmp(argv[1], "--cost")) return Cost();
    TestWhereTheWaterIs();
    TestARiversSurface();
    TestWhoMakesRings();
    TestAFallingCrate();
    TestAnyFrameRate();
    TestTheWindowFollows();
    TestBanksAndLevel();
    TestRain();
    TestSavedAndCopied();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
