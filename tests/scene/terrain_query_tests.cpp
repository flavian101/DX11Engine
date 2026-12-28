// TerrainQuery: the ground of the whole scene, whatever the terrains' transforms. A ray and a height ask the same ground, a filter
// keeps a brush on the terrains it may touch, and holes are seen through only when asked. No GPU, no window.
#include "resources/material/Material.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static bool Near(float a, float b, float within = 1e-3f) { return std::fabs(a - b) <= within; }

// 64 m square, centred on its entity, at 'height' everywhere.
static Entity Flat(Scene& scene, float x, float y, float z, float height = 0.0f, const char* name = "ground")
{
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, name, s, MaterialFactory::CreateLitMaterial("grass"));
    Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < ground.Rows(); ++r)
        for (uint32_t c = 0; c < ground.Columns(); ++c) ground.At(c, r) = height;
    e.Get<TransformComponent>().position = { x, y, z };
    return e;
}

static void TestARayFindsTheNearestTerrain()
{
    Scene scene;
    Entity low = Flat(scene, 0.0f, 0.0f, 0.0f);
    Entity high = Flat(scene, 64.0f, 5.0f, 0.0f, 2.0f, "high");
    TransformSystem::Update(scene);

    TerrainHit hit;
    CHECK(TerrainQuery::Raycast(scene, { 10.0f, 50.0f, 3.0f }, { 0.0f, -2.0f, 0.0f }, hit));     // the direction need not be a unit
    CHECK(hit.entity == low && Near(hit.point.y, 0.0f) && Near(hit.distance, 50.0f) && Near(hit.local.x, 10.0f) && Near(hit.local.z, 3.0f));

    CHECK(TerrainQuery::Raycast(scene, { 70.0f, 50.0f, -4.0f }, { 0.0f, -1.0f, 0.0f }, hit));
    CHECK(hit.entity == high && Near(hit.point.y, 7.0f) && Near(hit.local.x, 6.0f) && Near(hit.local.y, 2.0f));

    CHECK(!TerrainQuery::Raycast(scene, { 10.0f, 50.0f, 3.0f }, { 0.0f, -1.0f, 0.0f }, hit, 20.0f));   // too far
    CHECK(!TerrainQuery::Raycast(scene, { 500.0f, 50.0f, 3.0f }, { 0.0f, -1.0f, 0.0f }, hit));         // no ground there

    // a filter keeps the ray on the terrains it names
    const std::vector<Entity> onlyHigh{ high };
    CHECK(!TerrainQuery::Raycast(scene, { 10.0f, 50.0f, 3.0f }, { 0.0f, -1.0f, 0.0f }, hit, 1.0e9f, TerrainQuery::Filter{ &onlyHigh }));
}

static void TestTurnedAndScaledTerrains()
{
    Scene scene;
    Entity ground = Flat(scene, 100.0f, 10.0f, -20.0f, 1.0f);
    TransformComponent& t = ground.Get<TransformComponent>();
    t.SetEulerDegrees(0.0f, 90.0f, 0.0f);
    t.scale = { 2.0f, 3.0f, 2.0f };
    TransformSystem::Update(scene);

    float h = 0.0f;
    Entity which;
    CHECK(TerrainQuery::HeightAt(scene, 150.0f, 0.0f, h, {}, &which) && which == ground && Near(h, 13.0f));      // 10 + 3 x 1
    CHECK(!TerrainQuery::HeightAt(scene, 170.0f, 0.0f, h));                                                       // past its 128 m

    TerrainHit hit;
    CHECK(TerrainQuery::Raycast(scene, { 150.0f, 40.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, hit) && Near(hit.point.y, 13.0f));
    CHECK(Near(std::fabs(hit.local.x), 10.0f) && Near(std::fabs(hit.local.z), 25.0f) && Near(hit.local.y, 1.0f));   // turned and halved

    // tilted ground is still found, by dropping a ray onto it
    t.SetEulerDegrees(10.0f, 0.0f, 0.0f);
    t.scale = { 1.0f, 1.0f, 1.0f };
    TransformSystem::Update(scene);
    float tilted = 0.0f;
    CHECK(TerrainQuery::HeightAt(scene, 100.0f, -20.0f, tilted) && Near(tilted, 10.0f + 1.0f / std::cos(0.17453292f), 0.01f));   // the plane 1 m over the tilted grid
    CHECK(TerrainQuery::TerrainAt(scene, 100.0f, -20.0f) == ground && !TerrainQuery::TerrainAt(scene, 900.0f, 0.0f).IsValid());
}

static void TestTheGroundOnTopWhereTerrainsOverlap()
{
    Scene scene;
    Entity a = Flat(scene, 0.0f, 0.0f, 0.0f, 4.0f, "a");
    Entity b = Flat(scene, 10.0f, 0.0f, 0.0f, 1.0f, "b");
    TransformSystem::Update(scene);
    float h = 0.0f;
    Entity which;
    CHECK(TerrainQuery::HeightAt(scene, 5.0f, 0.0f, h, {}, &which) && Near(h, 4.0f) && which == a);
    CHECK(TerrainQuery::HeightAt(scene, 40.0f, 0.0f, h, {}, &which) && Near(h, 1.0f) && which == b);       // past the edge of the other
    a.Get<TerrainComponent>().heightfield->SetHole(37, 32, true);                                          // x 5..6: one looks down on the lower one
    CHECK(TerrainQuery::HeightAt(scene, 5.5f, 0.5f, h, {}, &which) && Near(h, 1.0f) && which == b);
    b.Get<TransformComponent>().position.x = 500.0f;
    TransformSystem::Update(scene);
    CHECK(TerrainQuery::HeightAt(scene, 5.5f, 0.5f, h, {}, &which) && Near(h, 4.0f) && which == a);       // nothing below: a hole has a height all the same
}

static void TestHolesAreSeenThroughOnlyWhenAsked()
{
    Scene scene;
    Entity ground = Flat(scene, 0.0f, 0.0f, 0.0f);
    Flat(scene, 0.0f, -10.0f, 0.0f, 0.0f, "cave floor");
    Heightfield& g = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 30; r < 34; ++r)
        for (uint32_t c = 30; c < 34; ++c) g.SetHole(c, r, true);
    TransformSystem::Update(scene);

    TerrainHit hit;
    CHECK(TerrainQuery::Raycast(scene, { 0.5f, 20.0f, 0.5f }, { 0.0f, -1.0f, 0.0f }, hit) && hit.entity == ground);   // a brush reaches the hole
    TerrainQuery::Filter picking;
    picking.throughHoles = true;
    CHECK(TerrainQuery::Raycast(scene, { 0.5f, 20.0f, 0.5f }, { 0.0f, -1.0f, 0.0f }, hit, 1.0e9f, picking) && Near(hit.point.y, -10.0f));
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "query: a ray finds the nearest terrain",           TestARayFindsTheNearestTerrain },
        { "query: turned, scaled and tilted terrains",        TestTurnedAndScaledTerrains },
        { "query: the ground on top where terrains overlap",  TestTheGroundOnTopWhereTerrainsOverlap },
        { "query: holes are seen through only when asked",    TestHolesAreSeenThroughOnlyWhenAsked },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll terrain query tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
