// Water bodies (TerrainWater): a sea and a lake cut to the ground (none under hills or past the land), a river that runs downhill in a
// carved bed and falls over a cliff, and all of it saved with the scene. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/terrain/Heightfield.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/water/TerrainWater.h"
#include "physics/PhysicsWorld.h"
#include "physics/ScatterPhysics.h"
#include "scene/Ray.h"
#include <algorithm>
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// 129 x 129 samples 1 m apart (128 m, centred on the origin), shaped by 'height(x, z)'
static Entity MakeGround(Scene& scene, const std::function<float(float, float)>& height)
{
    TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    TerrainEditing::MakeSculptable(scene, e);
    Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < ground.Rows(); ++r)
        for (uint32_t c = 0; c < ground.Columns(); ++c)
            ground.At(c, r) = height(ground.SampleX(c), ground.SampleZ(r));
    return e;
}

// two hollows 2 m below zero, west and east, in ground 5 m high
static float TwoHollows(float x, float z)
{
    return std::hypot(x + 30.0f, z) < 12.0f || std::hypot(x - 30.0f, z) < 12.0f ? -2.0f : 5.0f;
}

// A lake and a sea have stones on their shores when they are asked for: at the water's edge, the same every time, solid when they are to be, saved.
static void TestStonesOnAShore()
{
    Scene scene;
    MakeGround(scene, [](float x, float z) { return std::hypot(x, z) * 0.1f - 3.0f; });              // a bowl: at 0 the shore is a ring 30 m out
    Entity lake = TerrainWater::CreateLake(scene, 0.0f, 0.0f, 0.0f, nullptr);
    CHECK(TerrainWater::Build(scene, lake).stones.empty() && !lake.Runtime<WaterComponent>().stones);
    lake.Get<LakeComponent>().stones = 0.6f;
    lake.Get<LakeComponent>().stoneSize = 0.5f;
    WaterBodies bodies;
    TransformSystem::Update(scene);
    CHECK(bodies.Update(scene, nullptr) && !bodies.Update(scene, nullptr));
    const std::vector<LooseStone> stones = TerrainWater::Build(scene, lake).stones, again = TerrainWater::Build(scene, lake).stones;
    CHECK(stones.size() > 60 && stones.size() == again.size());
    std::printf("  %zu stones on 190 m of shore\n", stones.size());
    size_t quarter[4] = {};
    for (size_t i = 0; i < stones.size(); ++i)
    {
        const float out = std::hypot(stones[i].at.x, stones[i].at.z);
        CHECK(out > 18.0f && out < 46.0f && std::fabs(stones[i].at.y - (out * 0.1f - 3.0f)) < 0.35f);      // at the edge, and on the ground
        CHECK(again[i].at.x == stones[i].at.x && again[i].half.y == stones[i].half.y);
        ++quarter[(stones[i].at.x > 0.0f ? 1 : 0) + (stones[i].at.z > 0.0f ? 2 : 0)];
    }
    for (const size_t n : quarter) CHECK(n > stones.size() / 8);                                     // all round
    CHECK(lake.Runtime<WaterComponent>().stones && lake.Runtime<WaterComponent>().stones->now.Count() == stones.size());

    // nobody runs into them, unless that is asked for
    PhysicsWorld world;
    ScatterPhysics solids;
    solids.Update(scene, world, { { 30.0f, 0.0f, 0.0f } });
    CHECK(solids.Count() == 0);
    lake.Get<LakeComponent>().stonesSolid = true;
    CHECK(bodies.Update(scene, nullptr));
    solids.Update(scene, world, { { 30.0f, 0.0f, 0.0f } });
    CHECK(solids.Count() > 5 && solids.Count() <= stones.size());

    // a copy has its own, and the first one's stay
    Entity copy = scene.CreateEntity("copy");
    copy.Get<TransformComponent>().position.y = -1.0f;
    copy.Add<WaterComponent>();
    copy.Add<MeshRendererComponent>();
    copy.Add<LakeComponent>(lake.Get<LakeComponent>());
    TransformSystem::Update(scene);
    CHECK(bodies.Update(scene, nullptr));
    CHECK(copy.Runtime<WaterComponent>().stones && copy.Runtime<WaterComponent>().stones != lake.Runtime<WaterComponent>().stones);
    CHECK(lake.Runtime<WaterComponent>().stones->now.draws[0].world._42 == 0.0f && copy.Runtime<WaterComponent>().stones->now.draws[0].world._42 == -1.0f);

    // what is not to be seen is not drawn, nor are its stones
    lake.Get<MeshRendererComponent>().visible = false;
    bodies.Update(scene, nullptr);
    CHECK(lake.Runtime<WaterComponent>().stones->now.draws[0].item >= 1);

    // the open sea
    Entity sea = TerrainWater::CreateSea(scene, -1.0f, 300.0f, nullptr);
    sea.Get<SeaComponent>().stones = 1.0f;
    CHECK(!TerrainWater::Build(scene, sea).stones.empty());
}

struct Extent { float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f; bool empty() const { return x1 < x0; } };

static Extent Of(Scene& scene, Entity water)
{
    TransformSystem::Update(scene);
    const auto at = water.Get<TransformComponent>().WorldPosition();
    Extent out;
    for (const auto& p : TerrainWater::Build(scene, water).positions)
    {
        out.x0 = std::min(out.x0, at.x + p.x); out.x1 = std::max(out.x1, at.x + p.x);
        out.z0 = std::min(out.z0, at.z + p.z); out.z1 = std::max(out.z1, at.z + p.z);
    }
    return out;
}

static void TestASeaIsOnlyWhereTheGroundIsBelowIt()
{
    Scene scene;
    MakeGround(scene, TwoHollows);
    Entity sea = TerrainWater::CreateSea(scene, 0.0f, 0.0f, nullptr);
    CHECK(sea.IsValid() && sea.Get<MeshRendererComponent>().mesh != nullptr);
    const WaterSurface surface = TerrainWater::Build(scene, sea);
    CHECK(!surface.indices.empty());
    for (const auto& p : surface.positions)                // every corner is at a hollow: none under the high ground
        CHECK(std::hypot(std::fabs(p.x) - 30.0f, p.z) < 15.0f && p.y == 0.0f);

    sea.Get<TransformComponent>().position.y = -10.0f;     // below all the ground: no water at all
    CHECK(Of(scene, sea).empty());
    sea.Get<TransformComponent>().position.y = 8.0f;       // above all of it: the whole land, and not a metre past it
    const Extent all = Of(scene, sea);
    CHECK(all.x0 == -64.0f && all.x1 == 64.0f && all.z0 == -64.0f && all.z1 == 64.0f);

    sea.Get<SeaComponent>().reach = 100.0f;                // an ocean goes on round the land
    const Extent open = Of(scene, sea);
    CHECK(open.x0 == -164.0f && open.x1 == 164.0f && open.z1 == 164.0f);
}

static void TestALakeFillsOnlyItsOwnHollow()
{
    Scene scene;
    MakeGround(scene, TwoHollows);
    Entity lake = TerrainWater::CreateLake(scene, -30.0f, 0.0f, 0.0f, nullptr);
    const Extent e = Of(scene, lake);
    CHECK(!e.empty() && e.x1 < 0.0f && e.x0 < -38.0f && e.x1 > -22.0f);

    lake.Get<TransformComponent>().position.y = 6.0f;      // over the ground between them: one water
    const Extent full = Of(scene, lake);
    CHECK(full.x1 == 64.0f && full.x0 == -64.0f);

    lake.Get<TransformComponent>().position = { 0.0f, 0.0f, 0.0f };      // its place is above the water: nothing to fill
    CHECK(Of(scene, lake).empty());
}

static std::vector<float> Heights(Entity ground)
{
    const Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    std::vector<float> out;
    for (uint32_t r = 0; r < h.Rows(); ++r)
        for (uint32_t c = 0; c < h.Columns(); ++c) out.push_back(h.At(c, r));
    return out;
}

// every sample whose world z is below 'z1' is as it was
static bool SameGround(Entity ground, const std::vector<float>& before, float z1 = 1e9f)
{
    const Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < h.Rows(); ++r)
        for (uint32_t c = 0; c < h.Columns(); ++c)
            if (h.SampleZ(r) < z1 && std::fabs(h.At(c, r) - before[r * h.Columns() + c]) > 1e-3f) return false;
    return true;
}

// high ground in the west, a cliff, low ground in the east
static float Cliff(float x, float) { return std::clamp(11.0f - x * 3.0f, 2.0f, 20.0f); }

static void TestARiverRunsDownAndFalls()
{
    Scene scene;
    Entity ground = MakeGround(scene, Cliff);
    const std::vector<float> before = Heights(ground);
    const uint32_t revision = ground.Get<TerrainComponent>().settings.revision;

    Entity empty = TerrainWater::CreateRiver(scene, {}, nullptr);          // a river whose course is still to be placed
    CHECK(empty.IsValid() && empty.Has<RiverComponent>() && !empty.Get<MeshRendererComponent>().mesh);

    // clicked from the low end: it still runs from the high one
    Entity river = TerrainWater::CreateRiver(scene, { { 50, 0, 0 }, { 0, 0, 6 }, { -50, 0, 0 } }, nullptr);
    CHECK(river.IsValid() && river.Get<MeshRendererComponent>().mesh != nullptr);
    CHECK(ground.Get<TerrainComponent>().settings.revision != revision);      // the dug bed is one new version of the ground

    const RiverShape shape = TerrainWater::ShapeOf(scene, river);
    const std::vector<RiverNode>& nodes = shape.nodes;
    CHECK(nodes.size() > 30 && shape.reversed);
    if (nodes.size() <= 30) return;
    CHECK(nodes.front().centre.x < -49.0f && nodes.back().centre.x > 49.0f);

    // it wanders between its points and passes through each of them
    const auto at = river.Get<TransformComponent>().WorldPosition();
    const auto& points = river.Get<RiverComponent>().points;
    CHECK(shape.pointNode.size() == 3);
    for (size_t i = 0; i < points.size() && i < shape.pointNode.size(); ++i)
    {
        const RiverNode& n = nodes[shape.pointNode[i]];
        CHECK(std::hypot(n.centre.x - at.x - points[i].x, n.centre.z - at.z - points[i].z) < 0.05f);
    }

    float steepest = 0.0f, foam = 0.0f, narrowest = 1e9f, widest = 0.0f;
    for (size_t i = 0; i < nodes.size(); ++i)
    {
        const RiverNode& n = nodes[i];
        foam = std::max(foam, n.foam);
        narrowest = std::min(narrowest, n.half);
        widest = std::max(widest, n.half);
        float height = 0.0f;
        CHECK(TerrainQuery::HeightAt(scene, n.centre.x, n.centre.z, height));
        if (std::fabs(n.centre.x) > 14.0f) CHECK(height < n.centre.y - 0.6f && height > n.centre.y - 6.0f);      // the bed, under the water
        if (i == 0) continue;
        CHECK(n.centre.y <= nodes[i - 1].centre.y + 1e-3f);                                                        // never uphill
        steepest = std::max(steepest, n.slope);
    }
    CHECK(steepest > 0.7f && foam > 0.8f && nodes[2].foam < 0.1f);             // the fall at the cliff, white only from there on
    CHECK(widest > narrowest * 1.25f);                                          // pinches and pools

    const RiverNode& high = nodes[6];                                           // the banks hold it
    float bank = 0.0f, farAway = 0.0f;
    CHECK(TerrainQuery::HeightAt(scene, high.centre.x + high.side.x * (high.half + 2.5f), high.centre.z + high.side.y * (high.half + 2.5f), bank)
          && bank > high.centre.y - 0.15f);
    CHECK(TerrainQuery::HeightAt(scene, -40.0f, 55.0f, farAway) && farAway == 20.0f);              // and the rest is as it was

    const WaterSurface surface = TerrainWater::Build(scene, river);
    CHECK(surface.waterIndices > 0 && surface.indices.size() > surface.waterIndices);              // with the fall
    CHECK(surface.stones.size() > 100);
    {
        // they are placed as scattered things are, by tile
        const std::shared_ptr<PlacedStones> placed = river.Runtime<WaterComponent>().stones;
        CHECK(placed && placed->now.placed && placed->now.placed->count == surface.stones.size());
        size_t seen = 0;
        EachScatter(scene.Registry(), [&](entt::entity id, const ScatterComponent&, const ScatterRuntime& now) { if (id == river.Id()) seen += now.placed->count; });
        CHECK(seen == surface.stones.size());
        // a click on one is a click on the river, and its normal points out of it
        const LooseStone& one = *std::max_element(surface.stones.begin(), surface.stones.end(), [](const LooseStone& a, const LooseStone& b) { return a.half.y < b.half.y; });
        const DirectX::XMFLOAT3 at = river.Get<TransformComponent>().WorldPosition();
        const Ray down(DirectX::XMVectorSet(at.x + one.at.x, at.y + one.at.y + 50.0f, at.z + one.at.z, 1), DirectX::XMVectorSet(0, -1, 0, 0));
        const ScatterEditing::Hit hit = ScatterEditing::Raycast(scene, down, FLT_MAX, {}, true, true);
        CHECK(hit && hit.scatter == river && !hit.thing && hit.normal.y > 0.3f && std::fabs(hit.distance - (50.0f - one.half.y)) < one.half.y);
        CHECK(!ScatterEditing::Raycast(scene, down, FLT_MAX, {}, true));                           // (the scatter tools do not take it for one of theirs)
    }
    CHECK(surface.colors.size() == surface.positions.size());

    // moved, its old bed is put back and a new one dug
    CHECK(!TerrainWater::DigChanged(scene, nullptr));
    river.Get<TransformComponent>().position.z += 40.0f;
    river.Get<TransformComponent>().MarkDirty();
    CHECK(TerrainWater::DigChanged(scene, nullptr));
    CHECK(SameGround(ground, before, 10.0f));
    CHECK(!SameGround(ground, before));

    // what was sculpted over the bed since stays when the river goes
    const RiverNode moved = TerrainWater::ShapeOf(scene, river).nodes[6];
    Heightfield& heights = *ground.Get<TerrainComponent>().heightfield;
    const uint32_t c = static_cast<uint32_t>(std::lround(moved.centre.x - heights.SampleX(0)));
    const uint32_t r = static_cast<uint32_t>(std::lround(moved.centre.z - heights.SampleZ(0)));
    heights.At(c, r) = static_cast<const Heightfield&>(heights).At(c, r) + 3.0f;
    const uint32_t columns = heights.Columns();           // healing gives the terrain a new heightfield: 'heights' is gone
    CHECK(TerrainWater::Heal(scene, river, nullptr));
    std::vector<float> wanted = before;
    wanted[r * columns + c] += 3.0f;
    CHECK(SameGround(ground, wanted));
    CHECK(!river.Get<RiverComponent>().bed);
}


// A second terrain far below, as a coarse one that carries the mountains around: the river and the lake are the same as without it, and
// it is not dug into.
static void TestTerrainFarBelowDoesNotMatter()
{
    std::vector<float> dug[2];
    std::vector<RiverNode> course[2];
    Extent lake[2];
    for (const bool below : { false, true })
    {
        Scene scene;
        Entity deep;
        std::vector<float> was;
        if (below)
        {
            deep = MakeGround(scene, [](float x, float z) { return 0.3f * std::sin(x * 0.2f) * std::cos(z * 0.2f); });
            deep.Get<TransformComponent>().position.y = -30.0f;
            TransformSystem::Update(scene);
            was = Heights(deep);
        }
        Entity ground = MakeGround(scene, [](float x, float z) { return std::hypot(x + 40.0f, z - 45.0f) < 10.0f ? Cliff(x, z) - 3.0f : Cliff(x, z); });
        lake[below] = Of(scene, TerrainWater::CreateLake(scene, -40.0f, 45.0f, 19.0f, nullptr));
        Entity river = TerrainWater::CreateRiver(scene, { { -50, 0, 0 }, { 0, 0, 6 }, { 50, 0, 0 } }, nullptr);
        dug[below] = Heights(ground);
        course[below] = TerrainWater::ShapeOf(scene, river).nodes;
        if (below) CHECK(Heights(deep) == was);
    }
    CHECK(dug[0] == dug[1] && course[0].size() > 30 && course[0].size() == course[1].size());
    for (size_t i = 0; i < std::min(course[0].size(), course[1].size()); ++i) CHECK(std::fabs(course[0][i].centre.y - course[1][i].centre.y) < 1e-4f);
    CHECK(!lake[0].empty() && std::fabs(lake[0].x0 - lake[1].x0) < 1e-3f && std::fabs(lake[0].x1 - lake[1].x1) < 1e-3f);
}

// The river is changed while its ground is not loaded (the file is missing): when it is there again, the old bed is put back and the new one dug.
static void TestARiverWaitsForItsGround()
{
    Scene scene;
    Entity ground = MakeGround(scene, TwoHollows);
    const std::vector<float> before = Heights(ground);
    Entity river = TerrainWater::CreateRiver(scene, { { 0, 0, -40 }, { 0, 0, 40 } }, nullptr);
    CHECK(river.Get<RiverComponent>().bed && !SameGround(ground, before));
    const TerrainComponent land = ground.Get<TerrainComponent>();
    char file[48];
    std::snprintf(file, sizeof file, "terrains/%016llx.terrain", static_cast<unsigned long long>(land.settings.dataId));
    ground.Remove<TerrainComponent>();
    ground.Add<UnloadedComponent>().parts.push_back({ "terrain", "{}", { file } });

    river.Get<TransformComponent>().position.x += 20.0f;
    river.Get<TransformComponent>().MarkDirty();
    TransformSystem::Update(scene);
    TerrainWater::DigChanged(scene, nullptr);
    const auto bed = river.Get<RiverComponent>().bed;
    CHECK(bed && bed->terrains.size() == 1 && bed->terrains[0].stale);
    CHECK(!TerrainWater::DigChanged(scene, nullptr));                            // nothing to do until it is there

    ground.Remove<UnloadedComponent>();
    ground.Add<TerrainComponent>(land);
    CHECK(TerrainWater::DigChanged(scene, nullptr, true) && !TerrainWater::DigChanged(scene, nullptr));      // (as when the scene is opened)
    const auto dug = river.Get<RiverComponent>().bed;
    CHECK(dug && dug->terrains.size() == 1 && !dug->terrains[0].stale && !SameGround(ground, before));
    CHECK(TerrainWater::Heal(scene, river, nullptr) && SameGround(ground, before));

    // deleted while the ground is away: what it dug is filled in when that is there again
    CHECK(TerrainWater::Dig(scene, river, nullptr) && !SameGround(ground, before));
    const TerrainComponent with = ground.Get<TerrainComponent>();
    std::snprintf(file, sizeof file, "terrains/%016llx.terrain", static_cast<unsigned long long>(with.settings.dataId));
    ground.Remove<TerrainComponent>();
    ground.Add<UnloadedComponent>().parts.push_back({ "terrain", "{}", { file } });
    Entity twin = scene.CreateEntity("twin");                                    // (duplicated meanwhile: the same ground)
    twin.Get<TransformComponent>().position.x = 500.0f;
    twin.Add<UnloadedComponent>() = ground.Get<UnloadedComponent>();
    CHECK(!TerrainWater::Heal(scene, river, nullptr) && !river.Get<RiverComponent>().bed);
    scene.DestroyEntity(river);
    CHECK(ground.Get<UnloadedComponent>().Find("riverBeds"));
    CHECK(!TerrainWater::DigChanged(scene, nullptr));
    ground.Add<TerrainComponent>(with);
    twin.Add<TerrainComponent>(with);
    CHECK(TerrainWater::DigChanged(scene, nullptr, true) && !TerrainWater::DigChanged(scene, nullptr) && SameGround(ground, before) && SameGround(twin, before));
    CHECK(!ground.Get<UnloadedComponent>().Find("riverBeds"));
}

// A lake set higher than its hollow holds runs no further than its reach, and says so; LakeLevel finds the highest level that stays
// in. On a slope there is no hollow at all. Its reach is saved; a lake saved before it had one ("lake": true) has no limit.
static void TestALakeStaysWithinItsReach()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();

    Scene scene;
    MakeGround(scene, TwoHollows);                          // a hollow at -2 m, its rim at 5 m
    Entity lake = TerrainWater::CreateLake(scene, -30.0f, 0.0f, 6.0f, nullptr);
    lake.Get<LakeComponent>().reach = 20.0f;
    const Extent cut = Of(scene, lake);
    CHECK(TerrainWater::Build(scene, lake).spills);
    CHECK(!cut.empty() && cut.x0 >= -52.0f && cut.x1 <= -8.0f && cut.z0 >= -22.0f && cut.z1 <= 22.0f);

    lake.Get<LakeComponent>().reach = 0.0f;                 // no limit: the whole land
    const Extent all = Of(scene, lake);
    CHECK(!TerrainWater::Build(scene, lake).spills && all.x0 == -64.0f && all.x1 == 64.0f);

    lake.Get<LakeComponent>().reach = 20.0f;
    WaterBodies bodies;
    CHECK(bodies.Update(scene, nullptr) && lake.Runtime<WaterComponent>().spills);
    lake.Get<TransformComponent>().position.y = 1.0f;       // in its hollow
    lake.Get<TransformComponent>().MarkDirty();
    TransformSystem::Update(scene);
    CHECK(bodies.Update(scene, nullptr) && !lake.Runtime<WaterComponent>().spills);

    const float rim = TerrainWater::LakeLevel(scene, -30.0f, 0.0f, 6.0f, 20.0f);
    CHECK(rim > 4.9f && rim <= 5.0f);                        // filled to the rim, not over it
    CHECK(TerrainWater::LakeLevel(scene, -30.0f, 0.0f, 3.0f, 20.0f) == 3.0f);       // fits as asked
    CHECK(TerrainWater::LakeLevel(scene, -30.0f, 0.0f, 6.0f, 0.0f) == 6.0f);        // no limit: as asked

    {
        Scene slope;
        MakeGround(slope, [](float x, float) { return x * 0.2f; });
        float ground = 0.0f;
        CHECK(TerrainQuery::HeightAt(slope, 10.0f, 0.0f, ground));
        CHECK(TerrainWater::LakeLevel(slope, 10.0f, 0.0f, ground + 3.0f, 20.0f) < ground + 0.1f);   // the water would run away
    }

    SceneSnapshot saved;
    {
        EngineAssetBridge bridge(nullptr, models, importer, log, root);
        CHECK(saved.Take(scene, bridge).ok);
    }
    EngineAssetBridge bridge(nullptr, models, importer, log, root);
    CHECK(saved.Restore(scene, bridge).ok);
    float reach = -1.0f;
    for (const auto id : scene.Registry().view<LakeComponent>()) reach = scene.Registry().get<LakeComponent>(id).reach;
    CHECK(reach == 20.0f);

    std::string old = saved.Text();                          // the earlier form
    const size_t at = old.find("\"lake\"");
    CHECK(at != std::string::npos);
    if (at == std::string::npos) return;
    old.replace(at, old.find('}', at) + 1 - at, "\"lake\": true");
    CHECK(SceneSnapshot::RestoreText(old, scene, bridge).ok);
    reach = -1.0f;
    for (const auto id : scene.Registry().view<LakeComponent>()) reach = scene.Registry().get<LakeComponent>(id).reach;
    CHECK(reach == 0.0f);
}
static void TestWaterIsSavedAndBuiltAgain()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();

    Scene scene;
    Entity ground = MakeGround(scene, TwoHollows);
    const std::vector<float> before = Heights(ground);
    Entity sea = TerrainWater::CreateSea(scene, -1.0f, 250.0f, nullptr);
    sea.Get<WaterComponent>() = TerrainWater::LookNamed("Tropical sea");
    sea.Get<WaterComponent>().clarity = 9.5f;
    sea.Get<SeaComponent>().stones = 0.25f;
    sea.Get<SeaComponent>().stoneSize = 1.5f;
    sea.Get<SeaComponent>().stoneMoss = 0.5f;
    sea.Get<SeaComponent>().stonesSolid = true;
    TerrainWater::CreateLake(scene, 30.0f, 0.0f, 0.5f, nullptr);
    Entity river = TerrainWater::CreateRiver(scene, { { -10, 0, -40 }, { 10, 0, 40 } }, nullptr);
    river.Get<RiverComponent>().width = 6.0f;
    river.Get<RiverComponent>().stones = 0.7f;
    river.Get<RiverComponent>().stoneColor = { 0.5f, 0.25f, 0.125f };
    TerrainWater::DigChanged(scene, nullptr);

    SceneSnapshot saved;
    {
        EngineAssetBridge bridge(nullptr, models, importer, log, root);
        CHECK(saved.Take(scene, bridge).ok);
        CHECK(saved.Text().find("\"water\"") != std::string::npos && saved.Text().find("\"river\"") != std::string::npos);
    }
    EngineAssetBridge bridge(nullptr, models, importer, log, root);
    const auto restored = saved.Restore(scene, bridge);
    CHECK(restored.ok && restored.warnings.empty());
    TransformSystem::Update(scene);

    WaterBodies bodies;
    CHECK(!bodies.Update(scene, nullptr, true));             // not in the middle of a stroke
    CHECK(bodies.Update(scene, nullptr));
    CHECK(!bodies.Update(scene, nullptr));                   // nothing changed, nothing built
    int seas = 0, lakes = 0, rivers = 0;
    Entity again, land;
    for (const auto id : scene.Registry().view<TerrainComponent>()) land = scene.Wrap(id);
    for (auto [id, water, renderer] : scene.Registry().view<WaterComponent, MeshRendererComponent>().each())
    {
        Entity e = scene.Wrap(id);
        CHECK(renderer.mesh != nullptr && !renderer.materials.empty() && renderer.materials[0]);
        CHECK(renderer.materials[0]->GetShadingModel() == ShadingModel::Water);
        if (const SeaComponent* s = e.TryGet<SeaComponent>()) { ++seas; CHECK(s->reach == 250.0f && water.clarity == 9.5f && s->stones == 0.25f && s->stoneSize == 1.5f && s->stoneMoss == 0.5f && s->stonesSolid); }
        if (const LakeComponent* l = e.TryGet<LakeComponent>()) { ++lakes; CHECK(l->stones == 0.0f && !e.Runtime<WaterComponent>().stones); }
        if (const RiverComponent* r = e.TryGet<RiverComponent>())
        {
            ++rivers;
            again = e;
            CHECK(r->width == 6.0f && r->stones == 0.7f && r->stoneColor.y == 0.25f && !r->stonesSolid && e.Runtime<WaterComponent>().stones && r->points.size() == 2 && r->bed && !r->bed->terrains.empty());
            CHECK(renderer.materials.size() == 2 && renderer.materials[1]);                  // water and falls
            CHECK(renderer.materials[1] && renderer.materials[1]->GetShadingModel() == ShadingModel::Waterfall);
            CHECK(renderer.materials[0]->GetProperties().metallic > 0.0f);                   // it runs
        }
    }
    CHECK(seas == 1 && lakes == 1 && rivers == 1);
    CHECK(!TerrainWater::DigChanged(scene, nullptr));        // loaded as it was saved: nothing to dig again
    if (again.IsValid()) CHECK(TerrainWater::Heal(scene, again, nullptr));                   // the saved record still puts the land back
    CHECK(SameGround(land, before));
}

// Undo / leaving the game puts the scene back from text: a lake over the same ground, at the same place, takes back the mesh already
// made; one whose ground or place differs is made again.
static void TestUndoTakesBackTheWaterMade()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, std::filesystem::current_path().generic_string());

    Scene scene;
    Entity land = MakeGround(scene, TwoHollows);
    {
        // the heights written are made the terrain's next revision, as a stroke's are (a snapshot names the revision)
        const Heightfield& h = *land.Get<TerrainComponent>().heightfield;
        SampleRect all;
        all.column0 = 0; all.row0 = 0; all.column1 = h.Columns() - 1; all.row1 = h.Rows() - 1;
        TerrainEditing::Publish(scene, land, all, nullptr);
    }
    Entity lake = TerrainWater::CreateLake(scene, 30.0f, 0.0f, 0.5f, nullptr);
    lake.Get<LakeComponent>().stones = 1.0f;
    lake.Get<LakeComponent>().stoneSize = 2.0f;
    const Uuid id = scene.GetUuid(lake);
    TransformSystem::Update(scene);
    WaterBodies bodies;
    bodies.Update(scene, nullptr);
    const std::shared_ptr<PlacedStones> strewn = lake.Runtime<WaterComponent>().stones;
    CHECK(strewn != nullptr);
    const std::shared_ptr<Mesh> made = lake.Get<MeshRendererComponent>().mesh;
    CHECK(made != nullptr);

    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, bridge).ok);
    CHECK(snapshot.Restore(scene, bridge).ok);
    CHECK(TerrainWater::KeptCount(scene) == 1);
    CHECK(!bodies.Update(scene, nullptr));                            // nothing made
    CHECK(TerrainWater::KeptCount(scene) == 0);
    CHECK(scene.FindByUuid(id).Get<MeshRendererComponent>().mesh == made && scene.FindByUuid(id).Runtime<WaterComponent>().stones == strewn);
    CHECK(!bodies.Update(scene, nullptr));

    // put back, then the ground under it changed before the next update: made again
    CHECK(snapshot.Restore(scene, bridge).ok);
    for (auto [e, terrain] : scene.Registry().view<TerrainComponent>().each())
        terrain.heightfield->At(terrain.heightfield->Columns() / 2, terrain.heightfield->Rows() / 2) += 1.0f;
    CHECK(bodies.Update(scene, nullptr));
    CHECK(scene.FindByUuid(id).Get<MeshRendererComponent>().mesh != made);

    // moved after the snapshot: put back where it was, it is made again for that place
    Entity moved = scene.FindByUuid(id);
    const std::shared_ptr<Mesh> here = moved.Get<MeshRendererComponent>().mesh;
    moved.Get<TransformComponent>().position.x = -30.0f;
    TransformSystem::Update(scene);
    CHECK(bodies.Update(scene, nullptr));
    CHECK(snapshot.Restore(scene, bridge).ok);
    CHECK(bodies.Update(scene, nullptr));
    CHECK(scene.FindByUuid(id).Get<MeshRendererComponent>().mesh != here);
}

int main()
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("TestASeaIsOnlyWhereTheGroundIsBelowIt\n");
    TestASeaIsOnlyWhereTheGroundIsBelowIt();
    std::printf("TestALakeFillsOnlyItsOwnHollow\n");
    TestALakeFillsOnlyItsOwnHollow();
    std::printf("TestALakeStaysWithinItsReach\n");
    TestALakeStaysWithinItsReach();
    std::printf("TestTerrainFarBelowDoesNotMatter\n");
    TestTerrainFarBelowDoesNotMatter();
    std::printf("TestStonesOnAShore\n");
    TestStonesOnAShore();
    std::printf("TestARiverWaitsForItsGround\n");
    TestARiverWaitsForItsGround();
    std::printf("TestARiverRunsDownAndFalls\n");
    TestARiverRunsDownAndFalls();
    std::printf("TestWaterIsSavedAndBuiltAgain\n");
    TestWaterIsSavedAndBuiltAgain();
    std::printf("TestUndoTakesBackTheWaterMade\n");
    TestUndoTakesBackTheWaterMade();
    if (g_failed) { std::printf("%d check(s) failed\n", g_failed); return 1; }
    std::printf("all passed\n");
    return 0;
}
