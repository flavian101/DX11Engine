// The Scatter system: things placed on surfaces by rules (scene/scatter). What it promises: nothing closer than the spacing, on any surface;
// a place keeps its id, so thinning takes some away and moves none; reshaping one spot changes nothing elsewhere; things go along with
// what they stand on; only the settings are saved and the same comes back; an undo works out nothing again; one instanced draw per tile
// run. No GPU, no window.
#include "assets/EngineAssetBridge.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include "scene/water/WaterSheets.h"
#include "scene/WorldSystems.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

struct Project
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge{ nullptr, models, importer, log, std::filesystem::current_path().generic_string() };
};

static Entity MakeGround(Scene& scene, uint32_t samples = 129)
{
    return SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(samples, samples, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
}

static Entity MakeBall(Scene& scene, float radius, XMFLOAT3 at)
{
    Entity e = scene.CreateEntity("Ball");
    e.Add<MeshRendererComponent>().mesh = Mesh::CreateSphere(nullptr, radius, 48);
    e.Get<TransformComponent>().position = at;
    return e;
}

// An item without rules
static ScatterItem Plain(float spacing)
{
    ScatterItem item;
    item.name = "Thing";
    item.spacing = spacing;
    return item;
}

static Entity MakeScatter(Scene& scene, std::vector<Entity> surfaces, ScatterItem item)
{
    Entity e = scene.CreateEntity("Scatter");
    ScatterComponent& s = e.Add<ScatterComponent>();
    for (Entity o : surfaces) s.surfaces.push_back(scene.GetUuid(o));
    s.AddItem(std::move(item));
    return e;
}

static void Settle(Scene& scene)
{
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);
}

struct Thing { XMFLOAT4X4 world; uint32_t item = 0; Uuid surface; size_t variant = 0; XMFLOAT3 At() const { return { world._41, world._42, world._43 }; } };

// Everything that is drawn, by its id
static std::map<uint64_t, Thing> Things(Entity scatter)
{
    std::map<uint64_t, Thing> out;
    size_t n = 0;
    for (const auto& draw : scatter.Get<ScatterComponent>().runtime.draws)
        for (const auto& tile : draw.patch->tiles)
            for (size_t v = 0; tile && v < tile->matrices.size(); ++v)
                for (size_t i = 0; i < tile->matrices[v].size(); ++i, ++n)
                {
                    Thing t;
                    XMStoreFloat4x4(&t.world, XMLoadFloat4x4(&tile->matrices[v][i]) * XMLoadFloat4x4(&draw.world));
                    t.item = draw.patch->item;
                    t.surface = draw.patch->surface;
                    t.variant = v;
                    out[tile->ids[v][i]] = t;
                }
    CHECK(out.size() == n);                              // no id twice
    return out;
}

static float Closest(const std::map<uint64_t, Thing>& things)
{
    std::vector<XMFLOAT3> p;
    for (const auto& [id, t] : things) p.push_back(t.At());
    std::sort(p.begin(), p.end(), [](const XMFLOAT3& a, const XMFLOAT3& b) { return a.x < b.x; });
    float best = FLT_MAX;
    for (size_t i = 0; i < p.size(); ++i)
        for (size_t j = i + 1; j < p.size() && p[j].x - p[i].x < best; ++j)
            best = std::min(best, std::sqrt((p[i].x - p[j].x) * (p[i].x - p[j].x) + (p[i].y - p[j].y) * (p[i].y - p[j].y) + (p[i].z - p[j].z) * (p[i].z - p[j].z)));
    return best;
}

static bool SameThing(const Thing& a, const Thing& b)
{
    for (int i = 0; i < 16; ++i) if (!Near((&a.world._11)[i], (&b.world._11)[i], 1e-3f)) return false;
    return a.variant == b.variant;
}

// Every one of 'few' is in 'many', and stands the same way
static bool PartOf(const std::map<uint64_t, Thing>& few, const std::map<uint64_t, Thing>& many)
{
    for (const auto& [id, t] : few)
        if (const auto it = many.find(id); it == many.end() || !SameThing(t, it->second)) return false;
    return true;
}

// ---------------------------------------------------------------- the rules
static void TestRules()
{
    ScatterPlace flat;
    const ScatterRule slope = ScatterRule::Make("slope", { { "least", 10.0f }, { "most", 40.0f }, { "fade", 10.0f } });
    CHECK(slope.type && slope.Likely(flat) == 0.0f);
    ScatterPlace p;
    p.slope = 25.0f; CHECK(slope.Likely(p) == 1.0f);
    p.slope = 35.0f; CHECK(Near(slope.Likely(p), 0.5f, 0.01f));
    p.slope = 15.0f; CHECK(Near(slope.Likely(p), 0.5f, 0.01f));
    p.slope = 41.0f; CHECK(slope.Likely(p) == 0.0f);
    CHECK(ScatterRule::Make("slope", { { "most", 0.0f }, { "fade", 0.0f } }).Likely(flat) == 1.0f);       // only flat ground: flat ground counts

    ScatterRule height = ScatterRule::Make("height", { { "lowest", 10.0f }, { "highest", 20.0f }, { "fade", 0.0f } });
    p.position.y = 500.0f;
    CHECK(height.Likely(p) == 1.0f);                     // neither limit is on
    height.Set("useHighest", 1.0f);
    CHECK(height.Likely(p) == 0.0f);
    p.position.y = 5.0f;
    CHECK(height.Likely(p) == 1.0f);
    height.Set("useLowest", 1.0f);
    CHECK(height.Likely(p) == 0.0f);
    height.on = false;
    CHECK(height.Likely(p) == 1.0f);

    // settings are kept to their limits; what is not a number becomes the starting value
    ScatterRule odd = ScatterRule::Make("slope", { { "most", 900.0f } });
    CHECK(odd.Get("most") == 180.0f);
    odd.values = { NAN };
    odd.Sanitize();
    CHECK(odd.values.size() == 3 && odd.Get("least") == 0.0f && odd.Get("most") == 35.0f);
    CHECK(!odd.Set("nothing", 1.0f) && !ScatterRule::Make("nothing").type && ScatterRule::Make("nothing").Likely(flat) == 1.0f);

    // a kind of its own: one call, and it works like the others
    ScatterRuleType west{ "west", "West", "Only in the west.", { { "limit", "Limit", "", ScatterRuleField::Kind::Number, 0.0f, -100.0f, 100.0f } },
                          [](const float* v, const ScatterPlace& place) { return place.position.x < v[0] ? 1.0f : 0.0f; } };
    CHECK(ScatterRules::Register(west) && !ScatterRules::Register(west));
    CHECK(ScatterRules::All().back()->key == std::string("west"));
}

static void TestSplit()
{
    const auto check = [](FXMMATRIX m)
    {
        XMFLOAT4X4 world, rigid;
        XMFLOAT3X3 stretch;
        XMStoreFloat4x4(&world, m);
        ScatterGenerator::Split(world, rigid, stretch);
        XMFLOAT4X4 back, square;
        XMStoreFloat4x4(&back, XMLoadFloat3x3(&stretch) * XMLoadFloat4x4(&rigid));
        XMMATRIX turn = XMLoadFloat4x4(&rigid);
        turn.r[3] = XMVectorSet(0, 0, 0, 1);
        XMStoreFloat4x4(&square, turn * XMMatrixTranspose(turn));
        bool same = true, unit = true;
        for (int i = 0; i < 16; ++i)
        {
            same &= Near((&back._11)[i], (&world._11)[i], 1e-3f);
            unit &= Near((&square._11)[i], i % 5 == 0 ? 1.0f : 0.0f, 1e-4f);
        }
        return same && unit && XMVectorGetX(XMMatrixDeterminant(turn)) > 0.99f;
    };
    CHECK(check(XMMatrixIdentity()));
    CHECK(check(XMMatrixScaling(2, 3, 4) * XMMatrixRotationRollPitchYaw(0.4f, 1.0f, 2.0f) * XMMatrixTranslation(5, 6, 7)));
    CHECK(check(XMMatrixScaling(-2, 3, 4) * XMMatrixRotationY(1.0f)));                                              // mirrored
    CHECK(check(XMMatrixScaling(1, 3, 1) * XMMatrixRotationZ(0.7f) * XMMatrixScaling(2, 1, 1)));                    // skewed (under a stretched parent)
}

// ---------------------------------------------------------------- on a terrain
static void TestOnATerrain()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity e = MakeScatter(scene, { ground }, Plain(4.0f));
    Settle(scene);
    const auto all = Things(e);
    std::printf("    128 x 128 m at 4 m: %zu things, the closest two %.2f m apart\n", all.size(), Closest(all));
    CHECK(all.size() > 128u * 128u / 16u * 0.55f);       // well filled ...
    CHECK(Closest(all) >= 3.999f);                       // ... and never closer than asked for
    CHECK(e.Get<ScatterComponent>().Count() == all.size() && e.Get<ScatterComponent>().Count(1) == all.size());
    std::set<int> corners;
    for (const auto& [id, t] : all)
    {
        CHECK(std::fabs(t.At().x) <= 64.0f && std::fabs(t.At().z) <= 64.0f && Near(t.At().y, 0.0f));
        corners.insert((t.At().x > 0) + 2 * (t.At().z > 0));
        const float size = std::sqrt(t.world._21 * t.world._21 + t.world._22 * t.world._22 + t.world._23 * t.world._23);
        CHECK(size >= 0.799f && size <= 1.301f);
    }
    CHECK(corners.size() == 4);

    // the same settings give the same things, in another scene, a machine or a year later
    ScatterComponent again = e.Get<ScatterComponent>();
    again.runtime = {};
    Entity other = scene.CreateEntity("Other");
    other.Add<ScatterComponent>(again);
    Settle(scene);
    CHECK(Things(other).size() == all.size() && PartOf(Things(other), all));

    // thinned: some go, the others stay exactly where they were; and another seed is another pattern
    ScatterComponent& s = e.Get<ScatterComponent>();
    s.items[0].density = 0.4f;
    Settle(scene);
    const auto thin = Things(e);
    CHECK(thin.size() > all.size() * 0.3f && thin.size() < all.size() * 0.5f && PartOf(thin, all));
    s.items[0].density = 1.0f;
    s.seed = 2;
    Settle(scene);
    size_t shared = 0;
    for (const auto& [id, t] : Things(e)) shared += all.count(id);
    CHECK(shared == 0 && Things(e).size() > all.size() * 0.9f);

    // a name or a distance is no reason to work anything out
    const auto placed = s.runtime.placed;
    s.items[0].name = "Renamed";
    s.items[0].viewDistance = 77.0f;
    s.items[0].castsShadows = false;
    Settle(scene);
    CHECK(s.runtime.placed == placed);

    // an item that is off, and one that is gone, is not there
    s.items[0].enabled = false;
    Settle(scene);
    CHECK(Things(e).empty() && s.Count() == 0);
    s.items[0].enabled = true;
    Settle(scene);
    CHECK(!Things(e).empty());
    s.items.clear();
    Settle(scene);
    CHECK(Things(e).empty());
}

static void TestTwoItemsAndTooMany()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity e = MakeScatter(scene, { ground }, Plain(5.0f));
    Settle(scene);
    const auto one = Things(e);
    ScatterComponent& s = e.Get<ScatterComponent>();
    CHECK(s.AddItem(Plain(9.0f))->id == 2);
    Settle(scene);
    CHECK(PartOf(one, Things(e)) && s.Count(1) == one.size() && s.Count(2) > 0);       // another item moves nothing of the first
    const uint32_t kept = s.items[1].id;
    s.items.erase(s.items.begin());
    Settle(scene);
    CHECK(s.items[0].id == kept && s.Count(kept) == Things(e).size());
    CHECK(s.AddItem(Plain(9.0f))->id == 3);              // an id is not given twice

    // far too close: the spacing is widened and it is said, instead of filling the memory
    s.items.resize(1);
    s.items[0].spacing = 0.1f;
    s.items[0].density = 0.05f;
    Settle(scene);
    CHECK(s.runtime.placed->patches[0].limited && s.runtime.placed->patches[0].spacing > 0.15f);
    CHECK(s.runtime.placed->patches[0].count < ScatterGenerator::kMaxCells * 0.05);
}

static void TestRulesOnAHill()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    // a cone, 30 m high in the middle: 45 degrees out to 30 m, flat beyond
    for (uint32_t r = 0; r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c)
            t.heightfield->At(c, r) = std::max(30.0f - std::hypot(t.heightfield->SampleX(c), t.heightfield->SampleZ(r)), 0.0f);
    ScatterItem item = Plain(3.0f);
    Entity e = MakeScatter(scene, { ground }, item);
    Settle(scene);
    const auto all = Things(e);
    for (const auto& [id, thing] : all) CHECK(Near(thing.At().y, t.heightfield->HeightAt(thing.At().x, thing.At().z), 0.01f));      // on the ground

    ScatterComponent& s = e.Get<ScatterComponent>();
    const auto out = [](const Thing& thing) { return std::hypot(thing.At().x, thing.At().z); };
    s.items[0].rules = { ScatterRule::Make("slope", { { "most", 30.0f }, { "fade", 0.0f } }) };
    Settle(scene);
    const auto flat = Things(e);
    CHECK(!flat.empty() && flat.size() < all.size() && PartOf(flat, all));
    for (const auto& [id, thing] : flat) CHECK(out(thing) > 28.0f || out(thing) < 2.0f);        // (the very top is round)
    s.items[0].rules = { ScatterRule::Make("height", { { "useLowest", 1.0f }, { "lowest", 10.0f }, { "fade", 0.0f } }) };
    Settle(scene);
    const auto high = Things(e);
    CHECK(!high.empty() && PartOf(high, all));
    for (const auto& [id, thing] : high) CHECK(thing.At().y >= 9.99f);

    // leaning: square to the slope at 1, straight at 0, and sunk along the way it stands
    s.items[0].rules = { ScatterRule::Make("slope", { { "least", 40.0f }, { "most", 90.0f }, { "fade", 0.0f } }) };
    s.items[0].lean = 1.0f;
    s.items[0].sink = 0.5f;
    s.items[0].minScale = s.items[0].maxScale = 2.0f;
    Settle(scene);
    CHECK(!Things(e).empty());
    for (const auto& [id, thing] : Things(e))
    {
        const XMFLOAT3 at = all.at(id).At();
        float nx, ny, nz;
        t.heightfield->NormalAt(at.x, at.z, nx, ny, nz);
        CHECK(Near(thing.world._21, 2 * nx, 0.01f) && Near(thing.world._22, 2 * ny, 0.01f) && Near(thing.world._23, 2 * nz, 0.01f));
        CHECK(Near(thing.At().x, at.x - nx, 0.01f) && Near(thing.At().y, at.y - ny, 0.01f) && Near(thing.At().z, at.z - nz, 0.01f));
    }

    // sculpted in one place: only the tiles there are worked out again, and what is elsewhere is untouched
    s.items[0] = Plain(3.0f);
    s.items[0].id = 1;
    Settle(scene);
    const auto before = Things(e);
    const size_t tiles = s.runtime.placed->patches[0].tiles.size();
    t.heightfield->At(4, 4) = 3.0f;
    Settle(scene);
    std::printf("    one sample raised: %zu of %zu tiles worked out again\n", s.runtime.placed->tilesMade, tiles);
    CHECK(s.runtime.placed->tilesMade > 0 && s.runtime.placed->tilesMade <= 9 && s.runtime.placed->tilesKept >= tiles - 9);
    CHECK(s.runtime.placed->patches[0].spots != nullptr && Things(e).size() == before.size());
    for (const auto& [id, thing] : Things(e))
    {
        const float away = std::hypot(thing.At().x - t.heightfield->SampleX(4), thing.At().z - t.heightfield->SampleZ(4));
        CHECK(before.count(id) && (away < 3.0f || SameThing(thing, before.at(id))));
        CHECK(Near(thing.At().y, t.heightfield->HeightAt(thing.At().x, thing.At().z), 0.01f));
    }

    // a hole in the ground: nothing hangs over it
    for (uint32_t r = 60; r < 68; ++r) for (uint32_t c = 20; c < 40; ++c) t.heightfield->SetHole(c, r, true);
    t.heightfield->At(0, 0) = t.heightfield->At(0, 0);   // (a hole is written with the ground: a new version)
    Settle(scene);
    CHECK(Things(e).size() < before.size());
    for (const auto& [id, thing] : Things(e)) CHECK(!t.heightfield->HoleAt(thing.At().x, thing.At().z));
}

static void TestPaintAndWater()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    ScatterItem item = Plain(3.0f);
    item.rules = { ScatterRule::Make("layer", { { "layer", 1.0f } }) };
    Entity ball = MakeBall(scene, 6.0f, { 0, 20, 0 });
    Entity e = MakeScatter(scene, { ground, ball }, item);
    Settle(scene);
    for (const auto& [id, thing] : Things(e)) CHECK(thing.surface == scene.GetUuid(ball));       // never painted: layer 0 everywhere; a ball has no paint
    CHECK(!Things(e).empty());

    t.splat = std::make_shared<Splatmap>(129, 129, 1.0f);
    for (uint32_t r = 0; r < 129; ++r) for (uint32_t c = 0; c < 64; ++c) t.splat->Set(c, r, Splatmap::Single(1));       // the west
    Settle(scene);
    size_t west = 0;
    for (const auto& [id, thing] : Things(e))
        if (thing.surface == scene.GetUuid(ground)) { ++west; CHECK(thing.At().x < 0.01f); }
    CHECK(west > 100);
    // painted on, in place: it follows
    for (uint32_t r = 0; r < 129; ++r) for (uint32_t c = 64; c < 129; ++c) t.splat->Set(c, r, Splatmap::Single(1));
    Settle(scene);
    CHECK(e.Get<ScatterComponent>().Count() > west * 1.8);

    // water half a metre deep over the west
    Entity water = scene.CreateEntity("Water");
    auto& look = water.Add<MeshRendererComponent>();
    look.mesh = Mesh::CreatePlane(nullptr, 64.0f, 128.0f);
    look.materials = { MaterialFactory::CreateWaterMaterial("water") };
    water.Get<TransformComponent>().position = { -32.0f, 0.5f, 0.0f };
    TransformSystem::Update(scene);
    CHECK(!ScatterSystem::IsSurface(water) && ScatterSystem::IsSurface(ground) && ScatterSystem::IsSurface(ball));
    CHECK(WaterSheets::StampOf(scene) != 0 && WaterSheets::Over(scene, { -10, -10, 10, 10 }) && !WaterSheets::Over(scene, { 10, 10, 20, 20 }));
    ScatterComponent& s = e.Get<ScatterComponent>();
    s.items[0].rules = { ScatterRule::Make("water") };
    const auto wet = [&]
    {
        size_t n = 0;
        for (const auto& [id, thing] : Things(e)) n += thing.surface == scene.GetUuid(ground) && thing.At().x < 0.0f;
        return n;
    };
    Settle(scene);
    CHECK(wet() == 0 && !Things(e).empty());
    water.Get<TransformComponent>().position.y = -1.0f;  // it drains: they come back by themselves
    Settle(scene);
    CHECK(wet() > 100);
    s.items[0].rules[0].Set("above", 1.5f);              // but not within a metre and a half above it
    Settle(scene);
    CHECK(wet() == 0);
    s.items[0].rules[0].Set("above", 0.0f);
    scene.DestroyEntity(water);
    Settle(scene);
    CHECK(wet() > 100);
}

static void TestInAnArea()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity e = MakeScatter(scene, { ground }, Plain(2.0f));
    Settle(scene);
    const auto all = Things(e);
    ScatterComponent& s = e.Get<ScatterComponent>();
    s.useArea = true;
    s.area = { 30.0f, 10.0f };
    e.Get<TransformComponent>().position = { 20.0f, 55.0f, -10.0f };       // however high it is
    e.Get<TransformComponent>().SetEulerDegrees(0.0f, 30.0f, 0.0f);
    Settle(scene);
    const auto some = Things(e);
    size_t expected = 0;
    const XMMATRIX toArea = XMMatrixInverse(nullptr, e.Get<TransformComponent>().World());
    for (const auto& [id, thing] : all)
    {
        const XMFLOAT3 at = thing.At();
        XMFLOAT3 p;
        XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&at), toArea));
        const bool in = std::fabs(p.x) <= 15.0f && std::fabs(p.z) <= 5.0f;
        expected += in;
        CHECK(in == (some.count(id) != 0));              // exactly the ones that would stand there without an area
    }
    CHECK(expected > 20 && some.size() == expected);
    CHECK(s.runtime.placed->patches[0].cells[2] - s.runtime.placed->patches[0].cells[0] < 40);      // and nothing far away was looked at
    e.Get<TransformComponent>().position = { 500.0f, 0.0f, 0.0f };
    Settle(scene);
    CHECK(Things(e).empty());
}

// ---------------------------------------------------------------- on models
static void TestOnAModel()
{
    Scene scene;
    Entity ball = MakeBall(scene, 5.0f, { 10, 8, 0 });
    ScatterItem item = Plain(1.0f);
    item.lean = 1.0f;
    Entity e = MakeScatter(scene, { ball }, item);
    Settle(scene);
    const auto all = Things(e);
    std::printf("    a 5 m ball at 1 m: %zu things, the closest two %.2f m apart\n", all.size(), Closest(all));
    CHECK(all.size() > 4.0f * XM_PI * 25.0f * 0.5f && Closest(all) >= 0.999f);
    for (const auto& [id, thing] : all)
    {
        const XMFLOAT3 p{ thing.At().x - 10, thing.At().y - 8, thing.At().z };
        const float r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), size = std::sqrt(thing.world._21 * thing.world._21 + thing.world._22 * thing.world._22 + thing.world._23 * thing.world._23);
        CHECK(r > 4.95f && r < 5.01f);                                                          // on it
        CHECK((thing.world._21 * p.x + thing.world._22 * p.y + thing.world._23 * p.z) / (r * size) > 0.99f);       // standing out from it, not into it
    }

    // only where it is flat: the top, not the underside
    ScatterComponent& s = e.Get<ScatterComponent>();
    s.items[0].rules = { ScatterRule::Make("slope", { { "most", 45.0f } }) };
    Settle(scene);
    const auto top = Things(e);
    CHECK(!top.empty() && PartOf(top, all));
    for (const auto& [id, thing] : top) CHECK(thing.At().y > 8.0f + 5.0f * 0.65f);

    // moved: they are there the same frame, before anything is worked out, and nothing is
    const auto spots = s.runtime.placed->patches[0].spots;
    ball.Get<TransformComponent>().position = { -30, 2, 7 };
    TransformSystem::Update(scene);
    ScatterSystem::Update(scene, const_cast<std::shared_ptr<const FoliageModels>&>(s.runtime.shapes), nullptr);
    const auto moved = Things(e);
    CHECK(moved.size() == top.size());
    for (const auto& [id, thing] : moved) CHECK(Near(thing.At().x, top.at(id).At().x - 40.0f) && Near(thing.At().y, top.at(id).At().y - 6.0f) && Near(thing.At().z, top.at(id).At().z + 7.0f));
    Settle(scene);
    CHECK(s.runtime.placed->patches[0].spots == spots);
    // turned upside down: the places are the same ones, and now others of them are on top
    ball.Get<TransformComponent>().SetEulerDegrees(180.0f, 0.0f, 0.0f);
    Settle(scene);
    CHECK(s.runtime.placed->patches[0].spots == spots && !Things(e).empty());
    for (const auto& [id, thing] : Things(e)) CHECK(thing.At().y > 2.0f + 5.0f * 0.65f && !top.count(id));

    // scaled: metres stay metres (twice as big, four times as many), and a mirrored one still has them on its outside
    ball.Get<TransformComponent>().SetEulerDegrees(0.0f, 0.0f, 0.0f);
    ball.Get<TransformComponent>().position = { 0, 0, 0 };
    ball.Get<TransformComponent>().scale = { -2, 2, 2 };
    s.items[0].rules.clear();
    Settle(scene);
    const auto big = Things(e);
    CHECK(big.size() > all.size() * 3.5f && big.size() < all.size() * 4.5f && Closest(big) >= 0.999f);
    for (const auto& [id, thing] : big) CHECK(thing.world._21 * thing.At().x + thing.world._22 * thing.At().y + thing.world._23 * thing.At().z > 0.0f);

    // taken away: gone at once; put back it is all there again
    ball.Get<MeshRendererComponent>().mesh = nullptr;
    Settle(scene);
    CHECK(Things(e).empty());
}

// A rock on a terrain, both at once: the phase's goal. And what of the rock is under the ground has nothing on it.
static void TestATerrainAndARockAtOnce()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity rock = RockSystem::Create(scene, nullptr, "Boulder", 5);
    rock.Get<TransformComponent>().scale = { 6, 6, 6 };
    rock.Get<TransformComponent>().position = { 5, -1, 5 };
    ScatterItem item = ScatterComponent::ItemOf("rock");
    item.spacing = 1.0f;
    item.sink = 0.0f;
    Entity e = MakeScatter(scene, { ground, rock }, item);
    Settle(scene);
    std::map<Uuid, size_t> on;
    for (const auto& [id, thing] : Things(e)) { ++on[thing.surface]; CHECK(thing.At().y >= -1e-3f); }
    std::printf("    %zu on the ground, %zu on the rock\n", on[scene.GetUuid(ground)], on[scene.GetUuid(rock)]);
    CHECK(on[scene.GetUuid(ground)] > 1000 && on[scene.GetUuid(rock)] > 10);

    ScatterComponent& s = e.Get<ScatterComponent>();
    s.items[0].on = ScatterItem::On::Models;
    Settle(scene);
    CHECK(s.Count() == on[scene.GetUuid(rock)]);
    s.items[0].on = ScatterItem::On::Terrain;
    Settle(scene);
    CHECK(s.Count() == on[scene.GetUuid(ground)]);

    // sculpted somewhere on one side: what is on the rest of the rock stays
    s.items[0].on = ScatterItem::On::Models;
    Settle(scene);
    const auto before = Things(e);
    RockComponent& r = rock.Get<RockComponent>();
    r.sculpt.detail = r.shape.detail;
    r.sculpt.offsets.assign(Rocks::BallAt(r.shape.detail)->directions.size(), XMFLOAT3{ 0, 0, 0 });
    const auto& directions = Rocks::BallAt(r.shape.detail)->directions;
    for (size_t i = 0; i < directions.size(); ++i) if (directions[i].x > 0.95f) r.sculpt.offsets[i] = { 0.1f, 0.0f, 0.0f };
    ++r.sculpt.version;
    CHECK(RockSystem::Update(scene, nullptr));
    Settle(scene);
    size_t stayed = 0;
    const auto after = Things(e);
    for (const auto& [id, thing] : before) if (const auto it = after.find(id); it != after.end() && SameThing(thing, it->second)) ++stayed;
    std::printf("    one side of the rock sculpted: %zu of %zu stayed as they were\n", stayed, before.size());
    CHECK(stayed > before.size() * 0.7f);

    // a parent stands for what is below it; naming both does not double anything
    Entity parent = scene.CreateEntity("Group");
    scene.SetParent(rock, parent);
    s.surfaces = { scene.GetUuid(parent), scene.GetUuid(rock), scene.GetUuid(parent) };
    Settle(scene);
    CHECK(Things(e).size() == after.size());
    // a surface that is destroyed takes its things with it
    scene.DestroyEntity(parent);
    Settle(scene);
    CHECK(Things(e).empty() && s.surfaces.size() == 3);
}

static void TestVariants()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    ScatterItem item = Plain(2.0f);
    item.variants.resize(3);
    item.variants[0].weight = 3.0f;
    item.variants[1].weight = 1.0f;
    item.variants[1].shape = "bush";
    item.variants[2].weight = 0.0f;
    Entity e = MakeScatter(scene, { ground }, item);
    Settle(scene);
    size_t n[3] = {};
    for (const auto& [id, thing] : Things(e)) ++n[thing.variant];
    CHECK(n[2] == 0 && n[0] > n[1] * 2.5f && n[0] < n[1] * 3.6f);
}

// ---------------------------------------------------------------- saved, undone, drawn
static void TestSavedAndLoaded()
{
    Project p;
    Scene scene;
    Entity ground = MakeGround(scene);
    ScatterItem item = ScatterComponent::ItemOf("pine");
    item.name = "Old pines";
    item.on = ScatterItem::On::Terrain;
    item.density = 0.7f;
    item.variants.push_back({ "bush", "", 0.25f, nullptr });
    item.rules.push_back(ScatterRule::Make("height", { { "useHighest", 1.0f }, { "highest", 33.5f } }));
    item.rules.back().on = false;
    Entity e = MakeScatter(scene, { ground }, item);
    ScatterComponent& s = e.Get<ScatterComponent>();
    s.seed = 4000000000u;
    s.useArea = true;
    s.area = { 50.0f, 60.0f };
    s.AddItem(Plain(6.0f));
    s.items[1].enabled = false;
    Settle(scene);
    const auto before = Things(e);
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, p.bridge);
    CHECK(saved.warnings.empty() && saved.text.size() < 12000);          // the settings, not the things

    Scene loaded;
    CHECK(SceneSerializer::Load(saved.text, loaded, p.bridge).ok);
    Entity back = loaded.FindByUuid(scene.GetUuid(e));
    CHECK(back.IsValid() && back.Has<ScatterComponent>());
    const ScatterComponent& b = back.Get<ScatterComponent>();
    CHECK(b.seed == s.seed && b.surfaces == s.surfaces && b.useArea && b.area.y == 60.0f && b.nextItem == 3 && b.items.size() == 2 && !b.items[1].enabled);
    CHECK(b.items[0].name == "Old pines" && b.items[0].on == ScatterItem::On::Terrain && b.items[0].rules == s.items[0].rules && !b.items[0].rules.back().on);
    CHECK(b.items[0].variants.size() == 2 && b.items[0].variants[1].shape == "bush" && b.items[0].variants[1].weight == 0.25f);
    Settle(loaded);
    CHECK(!before.empty() && Things(back).size() == before.size() && PartOf(Things(back), before));

    // a file from a newer engine: a rule nobody knows is left out and said, the rest is there; wrong numbers are put right
    std::string text = saved.text;
    const auto swap = [&](const std::string& a, const std::string& with) { const size_t at = text.find(a); CHECK(at != std::string::npos); if (at != std::string::npos) text.replace(at, a.size(), with); };
    swap("\"water\"", "\"moonlight\"");
    swap("\"density\": 0.7", "\"density\": -5");
    Scene odd;
    const SceneSerializer::LoadResult result = SceneSerializer::Load(text, odd, p.bridge);
    bool said = false;
    for (const std::string& w : result.warnings) said |= w.find("moonlight") != std::string::npos;
    const ScatterComponent& o = odd.FindByUuid(scene.GetUuid(e)).Get<ScatterComponent>();
    CHECK(result.ok && said && o.items[0].rules.size() == s.items[0].rules.size() - 1 && o.items[0].density == 0.0f);
}

static void TestUndoWorksOutNothingAgain()
{
    Project p;
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity ball = MakeBall(scene, 5.0f, { 0, 20, 0 });
    Entity rock = RockSystem::Create(scene, nullptr, "Boulder", 5);
    Entity water = scene.CreateEntity("Water");
    water.Add<MeshRendererComponent>().mesh = Mesh::CreatePlane(nullptr, 20.0f, 20.0f);
    water.Get<MeshRendererComponent>().materials = { MaterialFactory::CreateWaterMaterial("water") };
    water.Get<TransformComponent>().position = { -40.0f, 0.5f, 0.0f };
    ScatterItem item = Plain(2.0f);
    item.rules = { ScatterRule::Make("water") };
    Entity e = MakeScatter(scene, { ground, ball, rock }, item);
    const Uuid id = scene.GetUuid(e), ballId = scene.GetUuid(ball);
    TransformSystem::Update(scene);
    WorldSystems world;
    world.Update(scene, nullptr);
    Settle(scene);
    const auto before = Things(e);
    const auto placedBefore = e.Get<ScatterComponent>().runtime.placed;
    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, p.bridge).ok);
    CHECK(snapshot.Restore(scene, p.bridge).ok);
    CHECK(ScatterSystem::KeptCount(scene) == 1);
    world.Update(scene, nullptr);
    Entity back = scene.FindByUuid(id);
    CHECK(Things(back).size() == before.size() && PartOf(Things(back), before));       // there in the very first frame
    CHECK(ScatterSystem::KeptCount(scene) == 0);
    Settle(scene);
    CHECK(PartOf(Things(back), before) && Things(back).size() == before.size());
    // the very same tiles: none was made again (the ball's mesh is read anew, so its places may be checked again)
    for (const ScatterPatch& now : back.Get<ScatterComponent>().runtime.placed->patches)
        for (const ScatterPatch& was : placedBefore->patches)
            if (now.surface == was.surface && now.item == was.item)
            {
                size_t same = 0;
                for (size_t i = 0; i < now.tiles.size() && i < was.tiles.size(); ++i) same += now.tiles[i] == was.tiles[i];
                CHECK(now.tiles.size() == was.tiles.size() && same == now.tiles.size());
            }

    // undone to before the ball moved: right again
    scene.FindByUuid(ballId).Get<TransformComponent>().position = { 40, 20, 0 };
    Settle(scene);
    CHECK(!PartOf(Things(back), before));
    CHECK(snapshot.Restore(scene, p.bridge).ok);
    Settle(scene);
    CHECK(PartOf(Things(scene.FindByUuid(id)), before));
}

// Settings that change while the work is under way are not lost, and the frame does not wait for the work.
static void TestChangesWhileItWorks()
{
    Scene scene;
    Entity ground = MakeGround(scene, 257);
    Entity e = MakeScatter(scene, { ground }, Plain(1.0f));
    ScatterComponent& s = e.Get<ScatterComponent>();
    TransformSystem::Update(scene);
    std::shared_ptr<const FoliageModels> shapes;
    ScatterSystem::Update(scene, shapes, nullptr);
    CHECK(s.Working() && s.runtime.draws.empty());
    s.items[0].density = 0.5f;
    ScatterSystem::Update(scene, shapes, nullptr);
    s.items[0].density = 0.1f;
    Settle(scene);
    CHECK(!s.Working());
    const size_t tenth = s.Count();
    s.items[0].density = 1.0f;
    Settle(scene);
    CHECK(tenth > 0 && tenth < s.Count() * 0.13f);
    // destroyed in the middle of it
    s.seed = 9;
    ScatterSystem::Update(scene, shapes, nullptr);
    scene.DestroyEntity(e);
    Settle(scene);
}

static void TestDrawn()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity ball = MakeBall(scene, 5.0f, { 0, 10, 0 });
    ScatterItem item = Plain(2.0f);
    item.variants[0].shape = "pine";
    item.viewDistance = 1000.0f;
    Entity e = MakeScatter(scene, { ground, ball }, item);
    Settle(scene);
    const ScatterComponent& s = e.Get<ScatterComponent>();
    const auto& parts = s.runtime.shapes->Shape("pine")->parts;

    ExtractionCamera above;
    XMStoreFloat4x4(&above.view, XMMatrixLookAtLH(XMVectorSet(0, 200, 0, 1), XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0)));
    XMStoreFloat4x4(&above.projection, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 1000.0f));
    above.position = { 0, 200, 0 };
    SceneExtraction extraction;
    BatchQueue batches;
    RenderStatistics stats;
    const auto drawn = [&](const std::shared_ptr<Mesh>& mesh)
    {
        batches = {};
        extraction.Extract(scene, above, batches, stats);
        size_t n = 0;
        for (const DrawItem& d : batches.opaque) if (d.mesh == mesh) n += d.instanceCount;
        return n;
    };
    CHECK(parts.size() == 2 && s.Count() > 0 && drawn(parts[0].mesh) == s.Count() && drawn(parts[1].mesh) == s.Count());
    // each where it stands
    std::set<std::pair<int, int>> where;
    for (const auto& [id, thing] : Things(e)) where.insert({ static_cast<int>(std::lround(thing.At().x * 100)), static_cast<int>(std::lround(thing.At().z * 100)) });
    size_t right = 0;
    for (const DrawItem& d : batches.opaque)
        if (d.mesh == parts[0].mesh)
            for (uint32_t i = 0; i < d.instanceCount; ++i)
            {
                const XMFLOAT4X4& w = batches.instances[d.firstInstance + i].world;
                right += where.count({ static_cast<int>(std::lround(w._41 * 100)), static_cast<int>(std::lround(w._43 * 100)) });
            }
    CHECK(right == s.Count());

    std::vector<ShadowCaster> casters; std::vector<DirectX::BoundingSphere> bounds;
    const auto shadows = [&]
    {
        extraction.ExtractShadowCasters(scene, casters, bounds, &above);
        size_t n = 0;
        for (const ShadowCaster& c : casters) if (c.mesh == parts[0].mesh.get()) n += c.InstanceCount();
        return n;
    };
    CHECK(shadows() == s.Count());
    e.Get<ScatterComponent>().items[0].castsShadows = false;
    CHECK(shadows() == 0);

    // the Scatter hidden, or one of the things it stands on
    HiddenSet hidden{ static_cast<uint32_t>(e.Id()) };
    extraction.SetHidden(&hidden);
    CHECK(drawn(parts[0].mesh) == 0);
    hidden = { static_cast<uint32_t>(ball.Id()) };
    size_t onGround = 0;
    for (const auto& [id, thing] : Things(e)) onGround += thing.surface == scene.GetUuid(ground);
    CHECK(onGround < s.Count() && drawn(parts[0].mesh) == onGround);
    extraction.SetHidden(nullptr);
    e.Get<ScatterComponent>().items[0].viewDistance = 50.0f;               // the camera is 200 m up
    CHECK(drawn(parts[0].mesh) == 0);
}

int main()
{
    const struct { const char* name; void (*run)(); } tests[] = {
        { "rules answer how likely a place is; a new kind is one call", TestRules },
        { "a world matrix split into a turn and a stretch", TestSplit },
        { "on a terrain: the spacing, the same every time, thinning moves nothing", TestOnATerrain },
        { "two items, and far too many", TestTwoItemsAndTooMany },
        { "slope, height, lean, sink; sculpting one place", TestRulesOnAHill },
        { "paint layers and water", TestPaintAndWater },
        { "in an area", TestInAnArea },
        { "on a model: all round, on top, moved, turned, scaled", TestOnAModel },
        { "a terrain and a rock at once", TestATerrainAndARockAtOnce },
        { "variants by weight", TestVariants },
        { "saved and loaded", TestSavedAndLoaded },
        { "undo works out nothing again", TestUndoWorksOutNothingAgain },
        { "changes while it works", TestChangesWhileItWorks },
        { "drawn, with shadows, hidden, far away", TestDrawn },
    };
    for (const auto& t : tests) { std::printf("%s\n", t.name); t.run(); }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
