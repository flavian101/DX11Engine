// The Scatter system: things placed on surfaces by rules (scene/scatter). What it promises: nothing closer than the spacing, on any surface;
// a place keeps its id, so thinning takes some away and moves none; reshaping one spot changes nothing elsewhere; things go along with
// what they stand on; only the settings are saved and the same comes back; an undo works out nothing again; one instanced draw per tile
// run. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/EditorFlags.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockComponent.h"
#include "scene/Ray.h"
#include "scene/ScenePicking.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterObjectModel.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterPoints.h"
#include "scene/scatter/ScatterPreset.h"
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
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <random>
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
    for (const auto& draw : scatter.Runtime<ScatterComponent>().draws)
        for (const auto* tiles : draw.patch->All())
        for (const auto& tile : *tiles)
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
    CHECK(e.Runtime<ScatterComponent>().Count() == all.size() && e.Runtime<ScatterComponent>().Count(1) == all.size());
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
    const auto placed = e.Runtime<ScatterComponent>().placed;
    s.items[0].name = "Renamed";
    s.items[0].viewDistance = 77.0f;
    s.items[0].castsShadows = false;
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().placed == placed);

    // an item that is off, and one that is gone, is not there
    s.items[0].enabled = false;
    Settle(scene);
    CHECK(Things(e).empty() && e.Runtime<ScatterComponent>().Count() == 0);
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
    CHECK(PartOf(one, Things(e)) && e.Runtime<ScatterComponent>().Count(1) == one.size() && e.Runtime<ScatterComponent>().Count(2) > 0);       // another item moves nothing of the first
    const uint32_t kept = s.items[1].id;
    s.items.erase(s.items.begin());
    Settle(scene);
    CHECK(s.items[0].id == kept && e.Runtime<ScatterComponent>().Count(kept) == Things(e).size());
    CHECK(s.AddItem(Plain(9.0f))->id == 3);              // an id is not given twice

    // far too close: the spacing is widened and it is said, instead of filling the memory
    s.items.resize(1);
    s.items[0].spacing = 0.1f;
    s.items[0].density = 0.05f;
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().placed->patches[0].limited && e.Runtime<ScatterComponent>().placed->patches[0].spacing > 0.15f);
    CHECK(e.Runtime<ScatterComponent>().placed->patches[0].count < ScatterGenerator::kMaxCells * 0.05);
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
    const size_t tiles = e.Runtime<ScatterComponent>().placed->patches[0].tiles.size();
    t.heightfield->At(4, 4) = 3.0f;
    Settle(scene);
    std::printf("    one sample raised: %zu of %zu tiles worked out again\n", e.Runtime<ScatterComponent>().placed->tilesMade, tiles);
    CHECK(e.Runtime<ScatterComponent>().placed->tilesMade > 0 && e.Runtime<ScatterComponent>().placed->tilesMade <= 9 && e.Runtime<ScatterComponent>().placed->tilesKept >= tiles - 9);
    CHECK(e.Runtime<ScatterComponent>().placed->patches[0].spots != nullptr && Things(e).size() == before.size());
    for (const auto& [id, thing] : Things(e))
    {
        const float away = std::hypot(thing.At().x - t.heightfield->SampleX(4), thing.At().z - t.heightfield->SampleZ(4));
        CHECK(before.count(id) && (away < 3.0f || SameThing(thing, before.at(id))));
        CHECK(Near(thing.At().y, t.heightfield->HeightAt(thing.At().x, thing.At().z), 0.01f));
    }

    // a hole in the ground: nothing hangs over it
    for (uint32_t r = 60; r < 68; ++r) for (uint32_t c = 20; c < 40; ++c) t.heightfield->SetHole(c, r, true);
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
    CHECK(e.Runtime<ScatterComponent>().Count() > west * 1.8);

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
    CHECK(e.Runtime<ScatterComponent>().placed->patches[0].cells[2] - e.Runtime<ScatterComponent>().placed->patches[0].cells[0] < 40);      // and nothing far away was looked at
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
    const auto spots = e.Runtime<ScatterComponent>().placed->patches[0].spots;
    ball.Get<TransformComponent>().position = { -30, 2, 7 };
    TransformSystem::Update(scene);
    ScatterSystem::Update(scene, const_cast<std::shared_ptr<const FoliageModels>&>(e.Runtime<ScatterComponent>().shapes), nullptr);
    const auto moved = Things(e);
    CHECK(moved.size() == top.size());
    for (const auto& [id, thing] : moved) CHECK(Near(thing.At().x, top.at(id).At().x - 40.0f) && Near(thing.At().y, top.at(id).At().y - 6.0f) && Near(thing.At().z, top.at(id).At().z + 7.0f));
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().placed->patches[0].spots == spots);
    // turned upside down: the places are the same ones, and now others of them are on top
    ball.Get<TransformComponent>().SetEulerDegrees(180.0f, 0.0f, 0.0f);
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().placed->patches[0].spots == spots && !Things(e).empty());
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
    CHECK(e.Runtime<ScatterComponent>().Count() == on[scene.GetUuid(rock)]);
    s.items[0].on = ScatterItem::On::Terrain;
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().Count() == on[scene.GetUuid(ground)]);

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
    const auto placedBefore = e.Runtime<ScatterComponent>().placed;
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
    for (const ScatterPatch& now : back.Runtime<ScatterComponent>().placed->patches)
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
    CHECK(e.Runtime<ScatterComponent>().Working() && e.Runtime<ScatterComponent>().draws.empty());
    s.items[0].density = 0.5f;
    ScatterSystem::Update(scene, shapes, nullptr);
    s.items[0].density = 0.1f;
    Settle(scene);
    CHECK(!e.Runtime<ScatterComponent>().Working());
    const size_t tenth = e.Runtime<ScatterComponent>().Count();
    s.items[0].density = 1.0f;
    Settle(scene);
    CHECK(tenth > 0 && tenth < e.Runtime<ScatterComponent>().Count() * 0.13f);
    // nobody waits for it any more: it stops where it is
    {
        ScatterInputs in = e.Runtime<ScatterComponent>().placed->inputs;
        CHECK(ScatterGenerator::Generate(in) != nullptr);
        std::atomic<int> asked = 0;
        CHECK(ScatterGenerator::Generate(in, nullptr, {}, [&] { return ++asked > 40; }) == nullptr && asked < 4000);
        CHECK(ScatterGenerator::Generate(in, nullptr, {}, [] { return true; }) == nullptr);
    }
    // destroyed in the middle of it
    s.seed = 9;
    ScatterSystem::Update(scene, shapes, nullptr);
    scene.DestroyEntity(e);
    Settle(scene);
}

// ---- one thing, by hand
static ScatterThing Named(const std::map<uint64_t, Thing>& things, uint64_t id) { const Thing& t = things.at(id); return { t.surface, t.item, id, 0 }; }

static uint64_t NearestTo(const std::map<uint64_t, Thing>& things, XMFLOAT3 p)
{
    uint64_t id = 0;
    float best = FLT_MAX;
    for (const auto& [i, t] : things)
        if (const float d = std::hypot(t.At().x - p.x, t.At().y - p.y, t.At().z - p.z); d < best) { best = d; id = i; }
    return id;
}

// How far the nearest thing other than 'self' is, seen from above
static float Room(const std::map<uint64_t, Thing>& things, XMFLOAT3 p, uint64_t self = 0)
{
    float best = FLT_MAX;
    for (const auto& [i, t] : things) if (i != self) best = std::min(best, std::hypot(t.At().x - p.x, t.At().z - p.z));
    return best;
}

static bool SameMatrix(const XMFLOAT4X4& a, const XMFLOAT4X4& b, float e = 2e-3f)
{
    for (int i = 0; i < 16; ++i) if (!Near((&a._11)[i], (&b._11)[i], e)) return false;
    return true;
}

static void TestEditedOnATerrain()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity e = MakeScatter(scene, { ground }, Plain(4.0f));
    ScatterComponent& s = e.Get<ScatterComponent>();
    s.items[0].variants.push_back({ "pine", "", 1.0f, nullptr });
    Settle(scene);
    const auto rules = Things(e);
    CHECK(rules.size() > 400);

    // turned and resized where it stands: it alone changes
    ScatterThing thing = Named(rules, NearestTo(rules, { 10, 0, 10 }));
    const XMFLOAT3 stood = rules.at(thing.id).At();
    ScatterEditing::Standing at;
    CHECK(ScatterEditing::Find(e, thing, at) && !at.byHand && SameMatrix(at.world, rules.at(thing.id).world) && at.variant == rules.at(thing.id).variant);
    XMFLOAT4X4 to;
    XMStoreFloat4x4(&to, XMMatrixScaling(2.0f, 3.0f, 2.5f) * XMMatrixRotationRollPitchYaw(0.3f, 1.0f, 0.1f) * XMMatrixTranslation(stood.x, stood.y + 0.5f, stood.z));
    CHECK(ScatterEditing::Place(e, thing, to) && thing.edit == 1 && s.edits.size() == 1);
    CHECK(ScatterEditing::Find(e, thing, at) && at.byHand && SameMatrix(at.world, to));       // at once, before it is shown
    CHECK(ScatterEditing::DrawnAs(s, e.Runtime<ScatterComponent>(), thing).tile != nullptr);                                         // (until then: as it was)
    Settle(scene);
    auto now = Things(e);
    CHECK(now.size() == rules.size() && !now.contains(thing.id) && SameMatrix(now.at(thing.edit).world, to));
    auto others = rules;
    others.erase(thing.id);
    CHECK(PartOf(others, now));
    CHECK(e.Runtime<ScatterComponent>().placed->tilesMade <= 1);

    // moved next to another: that one makes room, and comes back when it is moved on
    const uint64_t neighbour = NearestTo(others, { -20, 0, 5 });
    const XMFLOAT3 n = rules.at(neighbour).At();
    XMStoreFloat4x4(&to, XMMatrixTranslation(n.x + 1.0f, 0.0f, n.z));
    CHECK(ScatterEditing::Place(e, thing, to) && s.edits.size() == 1);
    Settle(scene);
    now = Things(e);
    CHECK(!now.contains(neighbour) && !now.contains(thing.id) && Room(now, { n.x + 1.0f, 0, n.z }, thing.edit) > 3.99f);
    CHECK(Room(now, stood) > 2.0f);                                                                   // its old place stays empty

    // whatever is done to the rules, it stands there
    const auto stands = [&](int line)
    {
        Settle(scene);
        const auto all = Things(e);
        const auto it = all.find(thing.edit);
        const bool ok = it != all.end() && SameMatrix(it->second.world, to) && Room(all, { to._41, 0, to._43 }, thing.edit) >= s.items[0].spacing * 0.99f;
        if (!ok) std::printf("  (line %d)\n", line);
        return ok;
    };
    ScatterItem& item = s.items[0];
    for (const uint32_t seed : { 2u, 77u, 1u }) { s.seed = seed; CHECK(stands(__LINE__)); }
    for (const float spacing : { 1.5f, 4.1f, 9.0f, 45.0f, 4.0f }) { item.spacing = spacing; CHECK(stands(__LINE__)); }
    item.density = 0.0f; CHECK(stands(__LINE__) && e.Runtime<ScatterComponent>().Count() == 1); item.density = 1.0f;
    item.rules = { ScatterRule::Make("height", { { "useLowest", 1.0f }, { "lowest", 50.0f } }) }; CHECK(stands(__LINE__) && e.Runtime<ScatterComponent>().Count() == 1); item.rules.clear();
    item.minScale = item.maxScale = 5.0f; CHECK(stands(__LINE__));
    item.lean = 1.0f; item.sink = 1.0f; item.turn = 0.0f; CHECK(stands(__LINE__));
    item.on = ScatterItem::On::Models; CHECK(stands(__LINE__) && e.Runtime<ScatterComponent>().Count() == 1); item.on = ScatterItem::On::Anything;
    s.useArea = true; s.area = { 2.0f, 2.0f }; CHECK(stands(__LINE__) && e.Runtime<ScatterComponent>().Count() <= 3); s.useArea = false;
    item.variants[0].weight = 0.0f; CHECK(stands(__LINE__));

    // it goes along with its terrain, and with the ground under it
    ground.Get<TransformComponent>().position = { 5, 3, 0 };
    ground.Get<TransformComponent>().MarkDirty();
    to._41 += 5; to._42 += 3;
    CHECK(stands(__LINE__));

    // back to the rules
    ground.Get<TransformComponent>().position = {};
    ground.Get<TransformComponent>().MarkDirty();
    s.items[0] = Plain(4.0f);
    s.items[0].id = 1;
    s.items[0].variants.push_back({ "pine", "", 1.0f, nullptr });
    CHECK(ScatterEditing::Reset(s, thing) && s.edits.empty() && !ScatterEditing::Reset(s, thing));
    Settle(scene);
    CHECK(Things(e).size() == rules.size() && PartOf(rules, Things(e)));
}

static void TestRemovedAndAdded()
{
    Scene scene;
    Entity e = MakeScatter(scene, { MakeGround(scene) }, Plain(4.0f));
    ScatterComponent& s = e.Get<ScatterComponent>();
    Settle(scene);
    const auto rules = Things(e);
    ScatterThing thing = Named(rules, NearestTo(rules, { -8, 0, 12 }));
    const ScatterThing first = thing;
    const XMFLOAT3 stood = rules.at(thing.id).At();
    CHECK(ScatterEditing::Remove(e, thing));
    ScatterEditing::Standing at;
    CHECK(!ScatterEditing::Find(e, thing, at) && !ScatterEditing::Remove(e, thing));
    ScatterThing again = first;                                    // still drawn, and clicked once more
    CHECK(!ScatterEditing::Remove(e, again) && s.edits.size() == 1);
    Settle(scene);
    CHECK(Things(e).size() == rules.size() - 1 && !Things(e).contains(first.id));

    // other places: the one nearest to there stays away, no other
    int nearby = 0;
    for (uint32_t seed = 2; seed < 14; ++seed)
        for (const float spacing : { 4.0f, 3.0f })
        {
            s.seed = seed;
            s.items[0].spacing = spacing;
            const std::vector<ScatterEdit> edits = std::exchange(s.edits, {});
            Settle(scene);
            const auto without = Things(e);
            s.edits = edits;
            Settle(scene);
            const auto with = Things(e);
            CHECK(PartOf(with, without));
            CHECK(Room(with, stood) > 0.5f * spacing);
            const bool one = Room(without, stood) <= 0.5f * spacing;
            CHECK(without.size() - with.size() == (one ? 1u : 0u));
            nearby += one;
        }
    CHECK(nearby > 0);                                             // (the case was there)
    s.seed = 1;
    s.items[0].spacing = 4.0f;
    CHECK(ScatterEditing::ResetAll(s, 0, ScatterEditing::What::Removed) == 1);
    Settle(scene);
    CHECK(PartOf(rules, Things(e)));

    // one more of it: beside the first, both stay
    thing = first;
    CHECK(ScatterEditing::Duplicate(e, thing) && !(thing == first) && s.edits.back().added);
    XMFLOAT4X4 to;
    XMStoreFloat4x4(&to, XMMatrixTranslation(stood.x + 4.5f, 0, stood.z));
    CHECK(ScatterEditing::Place(e, thing, to) && s.edits.size() == 1);
    Settle(scene);
    CHECK(Things(e).contains(first.id) && SameMatrix(Things(e).at(thing.edit).world, to));
    const ScatterEditing::Counts n = ScatterEditing::Count(s);
    CHECK(n.added == 1 && n.changed == 0 && n.removed == 0);
    CHECK(ScatterEditing::Remove(e, thing) && s.edits.empty());      // (nothing to remember)

    // of two items, only the item's own
    s.AddItem(Plain(6.0f));
    Settle(scene);
    for (const uint32_t item : { 1u, 2u })
    {
        const auto all = Things(e);
        for (const auto& [id, t] : all) if (t.item == item) { ScatterThing x = Named(all, id); CHECK(ScatterEditing::Remove(e, x)); break; }
        Settle(scene);
    }
    CHECK(ScatterEditing::Count(s, 1).removed == 1 && ScatterEditing::Count(s, 2).removed == 1);
    s.RemoveItem(0);
    CHECK(s.items.size() == 1 && s.edits.size() == 1 && s.edits[0].item == 2);
    CHECK(ScatterEditing::ResetAll(s, 1) == 0 && ScatterEditing::ResetAll(s, 2) == 1);
}

static void TestEditedOnAModel()
{
    Scene scene;
    Entity ground = MakeGround(scene), ball = MakeBall(scene, 6.0f, { 0, 10, 0 });
    ScatterItem item = Plain(1.5f);
    item.on = ScatterItem::On::Models;
    Entity e = MakeScatter(scene, { ground, ball }, item);
    ScatterComponent& s = e.Get<ScatterComponent>();
    Settle(scene);
    const auto rules = Things(e);
    const uint64_t id = NearestTo(rules, { 0, 16, 0 });
    ScatterThing thing = Named(rules, id);
    XMFLOAT4X4 to;
    XMStoreFloat4x4(&to, XMMatrixScaling(1.5f, 1.5f, 1.5f) * XMMatrixRotationZ(-1.5f) * XMMatrixTranslation(6.0f, 10.0f, 0.5f));
    CHECK(ScatterEditing::Place(e, thing, to));
    Settle(scene);
    CHECK(!Things(e).contains(id) && SameMatrix(Things(e).at(thing.edit).world, to));

    // with the ball: moved and turned at once (no work), and twice as big: the place grows, the thing does not
    const auto turned = [&](XMFLOAT3 at, float y, float size)
    {
        TransformComponent& t = ball.Get<TransformComponent>();
        t.position = at;
        XMStoreFloat4(&t.rotation, XMQuaternionRotationRollPitchYaw(0.4f, y, 0.0f));
        t.scale = { size, size, size };
        t.MarkDirty();
        TransformSystem::Update(scene);
    };
    turned({ 3, 12, 1 }, 0.7f, 1.0f);
    const XMMATRIX ballWas = XMMatrixTranslation(0, 10, 0);
    XMFLOAT4X4 want;
    XMStoreFloat4x4(&want, XMLoadFloat4x4(&to) * XMMatrixInverse(nullptr, ballWas) * ball.Get<TransformComponent>().World());
    Settle(scene);
    CHECK(SameMatrix(Things(e).at(thing.edit).world, want));
    turned({ 3, 12, 1 }, 0.7f, 2.0f);
    Settle(scene);
    const XMFLOAT3 grown = Things(e).at(thing.edit).At();
    CHECK(Near(std::hypot(grown.x - 3, grown.y - 12, grown.z - 1), 2.0f * std::hypot(want._41 - 3, want._42 - 12, want._43 - 1), 0.01f));
    CHECK(Near(XMVectorGetX(XMVector3Length(XMLoadFloat4x4(&Things(e).at(thing.edit).world).r[0])), 1.5f));
    turned({ 0, 10, 0 }, 0.0f, 1.0f);

    // from the ball onto the ground, where its rules never put one; it belongs to the ground then
    XMStoreFloat4x4(&to, XMMatrixTranslation(20, 0, 20));
    CHECK(ScatterEditing::Place(e, thing, to, scene.GetUuid(ground)) && s.edits.size() == 1);
    ball.Get<TransformComponent>().position = { 0, 20, 0 };
    ball.Get<TransformComponent>().MarkDirty();
    Settle(scene);
    CHECK(SameMatrix(Things(e).at(thing.edit).world, to) && Things(e).at(thing.edit).surface == scene.GetUuid(ground));
    CHECK(!Things(e).contains(id));
    CHECK(ScatterEditing::DrawnAs(s, e.Runtime<ScatterComponent>(), thing).tile != nullptr);
    CHECK(!ScatterEditing::Place(e, thing, to, scene.GetUuid(e)) && ScatterEditing::Find(e, thing, *std::make_unique<ScatterEditing::Standing>()));   // no surface: nothing changed

    // another variant; and one taken away under it
    ScatterItem& i = s.items[0];
    i.variants.push_back({ "bush", "", 0.0f, nullptr });
    i.variants.push_back({ "pine", "", 0.0f, nullptr });
    CHECK(!ScatterEditing::SetVariant(e, thing, 3) && ScatterEditing::SetVariant(e, thing, 2));
    Settle(scene);
    CHECK(Things(e).at(thing.edit).variant == 2 && SameMatrix(Things(e).at(thing.edit).world, to));
    s.RemoveVariant(i, 1);
    CHECK(s.edits[0].variant == 1 && i.variants[1].shape == "pine");
    s.RemoveVariant(i, 1);
    CHECK(s.edits[0].variant == 0);
    scene.DestroyEntity(ground);
    ScatterEditing::Standing at;
    CHECK(!ScatterEditing::Find(e, thing, at));
    Settle(scene);
    CHECK(s.edits.size() == 1);                                    // (kept: undoing that brings it back)
}

static void TestEditsSavedAndUndone()
{
    Scene scene;
    Project project;
    Entity ground = MakeGround(scene);
    Entity e = MakeScatter(scene, { ground }, Plain(4.0f));
    const Uuid id = scene.GetUuid(e);
    Settle(scene);
    SceneSnapshot before, after;
    before.Take(scene, project.bridge);
    const auto rules = Things(e);
    {
        ScatterComponent& s = e.Get<ScatterComponent>();
        ScatterThing a = Named(rules, NearestTo(rules, { 3, 0, 3 })), b = Named(rules, NearestTo(rules, { -30, 0, 3 })), c = Named(rules, NearestTo(rules, { 30, 0, -9 }));
        XMFLOAT4X4 to;
        XMStoreFloat4x4(&to, XMMatrixScaling(0.7f, 1.3f, -0.9f) * XMMatrixRotationRollPitchYaw(0.2f, 2.0f, 0.4f) * XMMatrixTranslation(4.123f, 0.77f, 5.4f));
        CHECK(ScatterEditing::Place(e, a, to) && ScatterEditing::Remove(e, b) && ScatterEditing::Duplicate(e, c));
    }
    Settle(scene);
    const auto edited = Things(e);
    const std::vector<ScatterEdit> edits = e.Get<ScatterComponent>().edits;
    after.Take(scene, project.bridge);
    CHECK(edits.size() == 3);

    // saved as text and read: the very same edits, and saving again gives the same text
    const std::string text = SceneSerializer::Save(scene, project.bridge).text;
    {
        Scene other;
        CHECK(SceneSerializer::Load(text, other, project.bridge).ok);
        Entity o = other.FindByUuid(id);
        CHECK(o && o.Get<ScatterComponent>().edits == edits && o.Get<ScatterComponent>().nextEdit == 4);
        Settle(other);
        CHECK(Things(o).size() == edited.size() && PartOf(edited, Things(o)));
        CHECK(SceneSerializer::Save(other, project.bridge).text == text);
    }
    // broken ones are left out, and said so
    {
        std::string bad = text;
        const size_t at = bad.find("\"removed\"");
        CHECK(at != std::string::npos);
        bad.replace(at, 9, "\"vanished\"");
        Scene other;
        const auto read = SceneSerializer::Load(bad, other, project.bridge);
        CHECK(read.ok && other.FindByUuid(id).Get<ScatterComponent>().edits.size() == 2);
        CHECK(std::any_of(read.warnings.begin(), read.warnings.end(), [](const std::string& w) { return w.find("by hand") != std::string::npos; }));
    }

    // undo and redo: only the tiles that differ are made again
    CHECK(before.Restore(scene, project.bridge).ok);
    Settle(scene);
    e = scene.FindByUuid(id);
    CHECK(Things(e).size() == rules.size());
    CHECK(PartOf(rules, Things(e)));
    {
        // (three things, each by its old and its new place, and either may be where tiles meet)
        const ScatterResult& r = *e.Runtime<ScatterComponent>().placed;
        CHECK(r.tilesMade <= 8 && r.tilesKept > r.tilesMade);
        if (r.tilesMade > 3) std::printf("    undo made %zu tiles, kept %zu\n", r.tilesMade, r.tilesKept);
    }
    CHECK(after.Restore(scene, project.bridge).ok);
    Settle(scene);
    e = scene.FindByUuid(id);
    CHECK(PartOf(edited, Things(e)) && Things(e).size() == edited.size());

    // what makes no sense is put right
    ScatterComponent odd;
    odd.AddItem(Plain(4.0f));
    ScatterEdit good;
    good.item = 1; good.surface = good.on = scene.GetUuid(ground); good.id = 9;
    good.turn = { 0, 0, 0, 2 }; good.scale = { 0, -5000, 1 };
    ScatterEdit lost = good, broken = good, nowhere = good;
    lost.item = 7; broken.at.x = NAN; nowhere.on = {};
    odd.edits = { good, good, lost, broken, nowhere };
    odd.Sanitize();
    CHECK(odd.edits.size() == 2 && odd.edits[0].number != 0 && odd.edits[0].number != odd.edits[1].number && odd.nextEdit == 3);
    CHECK(Near(odd.edits[0].turn.w, 1) && odd.edits[0].scale.x == 0.001f && odd.edits[0].scale.y == -1000.0f);
}

static void TestPickedAndOutlined()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    ScatterItem item = ScatterComponent::ItemOf("pine");
    item.rules.clear();
    item.spacing = 6.0f;
    item.minScale = item.maxScale = 1.0f;
    Entity e = MakeScatter(scene, { ground }, item);
    ScatterComponent& s = e.Get<ScatterComponent>();
    Settle(scene);
    const auto rules = Things(e);
    const uint64_t id = NearestTo(rules, { 5, 0, 5 });
    const XMFLOAT3 at = rules.at(id).At();

    // a pine is a trunk (0.2 m) under needles (1.35 m): the ray decides by the triangles
    const auto along = [&](float y, float aside) { return ScenePicking::Raycast(scene, Ray(XMVectorSet(at.x + aside, y, at.z - 2.0f, 1), XMVectorSet(0, 0, 1, 0)), PickFilter::Visible, {}, true); };
    PickResult hit = along(1.5f, 0.0f);
    CHECK(hit && hit.entity == e && hit.thing.id == id && hit.thing.surface == scene.GetUuid(ground) && hit.thing.edit == 0);
    CHECK(hit.distance > 0.7f && hit.distance < 2.0f && hit.normal.z < 0.0f && Near(hit.point.z, at.z - 2.0f + hit.distance));
    hit = along(0.5f, 0.0f);
    CHECK(hit.thing.id == id && hit.distance > 1.75f && hit.distance < 2.0f);
    CHECK(along(0.5f, 0.6f).thing.id != id && along(1.2f, 0.6f).thing.id == id);
    const Ray down(XMVectorSet(at.x + 0.9f, 30, at.z, 1), XMVectorSet(0, -1, 0, 0));
    CHECK(ScenePicking::Raycast(scene, down).thing.id == id);
    CHECK(ScenePicking::Raycast(scene, Ray(XMVectorSet(at.x, 30, at.z, 1), XMVectorSet(0, 1, 0, 0))).entity == Entity());

    // locked: a click goes through to the ground; hidden, or passed over: nothing is there
    EditorFlags::SetLocked(e, true);
    CHECK(ScenePicking::Raycast(scene, down).entity == e && ScenePicking::Raycast(scene, down, PickFilter::Selectable).entity == ground);
    EditorFlags::SetLocked(e, false);
    EditorFlags::SetHidden(e, true);
    CHECK(ScenePicking::Raycast(scene, down).entity == ground);
    EditorFlags::SetHidden(e, false);
    CHECK(ScenePicking::Raycast(scene, down, PickFilter::Visible, [&](entt::entity x) { return x != e.Id(); }).entity == ground);
    s.items[0].viewDistance = 10.0f;                               // not drawn from up there
    CHECK(ScenePicking::Raycast(scene, down).entity == ground);
    s.items[0].viewDistance = 300.0f;

    // ten times as big, and lying down: hit where it is now
    ScatterThing thing = Named(rules, id);
    XMFLOAT4X4 to;
    XMStoreFloat4x4(&to, XMMatrixScaling(10, 10, 10) * XMMatrixRotationX(XM_PIDIV2) * XMMatrixTranslation(at.x, 10.0f, at.z));
    CHECK(ScatterEditing::Place(e, thing, to));
    Settle(scene);
    hit = ScenePicking::Raycast(scene, Ray(XMVectorSet(at.x, 60, at.z + 45, 1), XMVectorSet(0, -1, 0, 0)));
    CHECK(hit.thing == thing && hit.point.y > 9.5f && hit.point.y < 14.0f);

    // outlined: its two parts, once more, with the matrices they are drawn with
    ExtractionCamera camera;
    XMStoreFloat4x4(&camera.view, XMMatrixLookAtLH(XMVectorSet(at.x, 60, at.z - 60, 1), XMVectorSet(at.x, 0, at.z, 1), XMVectorSet(0, 1, 0, 0)));
    XMStoreFloat4x4(&camera.projection, XMMatrixPerspectiveFovLH(1.0f, 1.6f, 0.1f, 1000.0f));
    camera.position = { at.x, 60, at.z - 60 };
    camera.viewportHeight = 720.0f;
    SceneExtraction extraction;
    BatchQueue out;
    RenderStatistics stats;
    auto rest = rules;
    rest.erase(id);
    const uint64_t other = NearestTo(rest, at);
    const std::vector<HighlightedThing> marked{ { static_cast<uint32_t>(e.Id()), thing, HighlightStyle::Primary }, { static_cast<uint32_t>(e.Id()), Named(rules, other), HighlightStyle::Hover } };
    extraction.SetHighlightedThings(&marked);
    extraction.Extract(scene, camera, out, stats);
    CHECK(out.highlighted.size() == 4 && out.highlighted[0].highlight == HighlightStyle::Hover && out.highlighted[3].highlight == HighlightStyle::Primary);
    for (const DrawItem& d : out.highlighted)
        CHECK(d.instanceCount == 1 && SameMatrix(out.instances[d.firstInstance].world, d.highlight == HighlightStyle::Primary ? to : rules.at(other).world, 1e-2f));
    CHECK(out.highlighted.size() < 4 || (out.highlighted[2].mesh != out.highlighted[3].mesh));
    out.Clear();
    extraction.SetHighlightedThings(nullptr);
    extraction.Extract(scene, camera, out, stats);
    CHECK(out.highlighted.empty());
}

// Patches cover the share they say, whatever their size, and hang together; the distance to objects thins, follows the object, and is saved.
static void TestPatchesAndDistance()
{
    ScatterPlace place;
    for (const float cover : { 0.0f, 0.25f, 0.5f, 0.8f, 1.0f })
        for (const float soft : { 0.0f, 0.5f })
        {
            const ScatterRule rule = ScatterRule::Make("noise", { { "size", 10.0f }, { "cover", cover }, { "soft", soft }, { "pattern", 3.0f } });
            double sum = 0.0;
            for (int z = 0; z < 200; ++z)
                for (int x = 0; x < 200; ++x) { place.position = { x * 3.3f, 0.0f, z * 3.3f }; sum += rule.Likely(place); }
            const float share = static_cast<float>(sum / 40000.0);
            CHECK(cover == 0.0f || cover == 1.0f ? share == cover : Near(share, cover, 0.05f));
            if (!(cover == 0.0f || cover == 1.0f ? share == cover : Near(share, cover, 0.05f))) std::printf("    covers %.2f of the ground, wanted %.2f (soft %.1f)\n", share, cover, soft);
        }
    {
        // a hard edged one: one step of a twentieth of its size rarely crosses an edge
        const ScatterRule rule = ScatterRule::Make("noise", { { "size", 10.0f }, { "soft", 0.0f } });
        int crossed = 0;
        for (int i = 0; i < 4000; ++i)
        {
            place.position = { i * 7.7f, 0.0f, i * 3.1f };
            const float a = rule.Likely(place);
            place.position.x += 0.5f;
            crossed += rule.Likely(place) != a;
        }
        CHECK(crossed > 20 && crossed < 800);
    }

    Project p;
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity house = scene.CreateEntity("House");
    Entity wall = scene.CreateEntity("Wall");
    wall.Add<MeshRendererComponent>().mesh = Mesh::CreateCube(nullptr, 1.0f);
    wall.Get<TransformComponent>().scale = { 10, 4, 2 };
    XMStoreFloat4(&wall.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(0, 0.7f, 0));
    scene.SetParent(wall, house);
    house.Get<TransformComponent>().position = { 10, 0, 5 };
    Entity e = MakeScatter(scene, { ground }, Plain(1.5f));
    ScatterComponent& s = e.Get<ScatterComponent>();
    Settle(scene);
    const auto all = Things(e);
    // how far a place is from the wall, along the ground
    const auto away = [&](const XMFLOAT3& at)
    {
        XMFLOAT3 q;
        XMStoreFloat3(&q, XMVector3Rotate(XMVectorSet(at.x - house.Get<TransformComponent>().position.x, 0, at.z - house.Get<TransformComponent>().position.z, 0),
                                          XMQuaternionRotationRollPitchYaw(0, -0.7f, 0)));
        return std::hypot(std::max(std::fabs(q.x) - 5.0f, 0.0f), std::max(std::fabs(q.z) - 1.0f, 0.0f));
    };
    const auto expect = [&](float least, float most)
    {
        const auto now = Things(e);
        size_t want = 0;
        for (const auto& [id, t] : all) want += away(t.At()) >= least && away(t.At()) <= most;
        CHECK(now.size() == want && PartOf(now, all));
        for (const auto& [id, t] : now) if (away(t.At()) < least - 0.01f || away(t.At()) > most + 0.01f) { CHECK(!"inside the distance"); break; }
    };
    s.items[0].rules = { ScatterRule::Make("distance", { { "least", 4.0f }, { "fade", 0.0f } }) };
    Settle(scene);
    CHECK(Things(e).size() == all.size());               // no object chosen: it says nothing
    s.items[0].rules[0].objects = { scene.GetUuid(house) };        // (the house stands for its wall)
    Settle(scene);
    expect(4.0f, FLT_MAX);
    s.items[0].rules[0].Set("useMost", 1.0f);
    s.items[0].rules[0].Set("most", 9.0f);
    Settle(scene);
    expect(4.0f, 9.0f);
    house.Get<TransformComponent>().position = { -20, 0, -12 };    // follows it
    Settle(scene);
    expect(4.0f, 9.0f);

    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, p.bridge);
    Scene again;
    CHECK(SceneSerializer::Load(saved.text, again, p.bridge).ok);
    CHECK(again.FindByUuid(scene.GetUuid(e)).Get<ScatterComponent>().items[0].rules == s.items[0].rules);

    const auto placed = e.Runtime<ScatterComponent>().placed;
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().placed == placed);                   // nothing moved: nothing to do
    scene.DestroyEntity(house);
    Settle(scene);
    CHECK(Things(e).size() == all.size());               // the object is gone: as if it was not chosen
}

static ScatterPainting::Dab DabAt(ScatterPainting::Tool tool, XMFLOAT3 at, float radius, float amount = 1.0f)
{
    ScatterPainting::Dab d;
    d.tool = tool; d.point = at; d.radius = radius; d.amount = amount; d.hardness = 1.0f;
    return d;
}

static void TestMask()
{
    for (const bool flat : { true, false })
    {
        ScatterMask m(1, Uuid{ 7 }, flat, { 0.5f, 0.5f, 2.0f });
        CHECK(m.Valid() && m.At({ 3, 0, 3 }) == 0.0f);
        // a slope of values, across tiles and 0: read back exactly at the samples and blended between them
        CHECK(m.Write({ -30, -3, -30 }, { 30, 3, 30 }, [](const XMFLOAT3& p, float) { return p.x * 0.02f + p.z * 0.01f; }));
        for (const XMFLOAT3 at : { XMFLOAT3{ 0, 0, 0 }, { -7.3f, 1.2f, 4.9f }, { 16.0f, -2.9f, -29.0f }, { -29.9f, 0, 29.9f } })
            CHECK(Near(m.At(at), at.x * 0.02f + at.z * 0.01f, 2e-3f));
        {
            // packed and back, small; anything damaged is noticed and never read past its end
            std::vector<uint32_t> packed = m.Pack();
            ScatterMask back(1, Uuid{ 7 }, flat, m.Cell());
            CHECK(back.Unpack(packed) && back == m);
            const size_t bytes = packed.size() * 4, samples = m.TileCount() * m.SamplesPerTile();
            std::printf("    %zu samples of a slope in %zu bytes\n", samples, bytes);
            CHECK(bytes < samples * 3 / 2);
            for (size_t n = 0; n < packed.size(); n += 1 + packed.size() / 50)
                CHECK(!back.Unpack(std::vector<uint32_t>(packed.begin(), packed.begin() + static_cast<ptrdiff_t>(n))));
            uint32_t random = 12345;
            for (int i = 0; i < 200; ++i)
            {
                auto bad = packed;
                random = random * 1664525u + 1013904223u;
                bad[random % bad.size()] ^= 1u << (random >> 27);
                back.Unpack(bad);
                CHECK(back.TileCount() <= ScatterMask::kMaxTiles);
            }
            // the extremes side by side
            ScatterMask rough(1, Uuid{ 7 }, flat, m.Cell());
            rough.Write({ -9, -3, -9 }, { 9, 3, 9 }, [&](const XMFLOAT3&, float) { random = random * 1664525u + 1013904223u; return random >> 31 ? 1.0f : -1.0f; });
            CHECK(back.Unpack(rough.Pack()) && back == rough);
        }
        const ScatterMask was = m;
        CHECK(was == m && ScatterMask::Differences(was, m).empty());
        CHECK(!m.Write({ -5, -1, -5 }, { 5, 1, 5 }, [](const XMFLOAT3&, float v) { return v; }) && was == m);
        CHECK(m.Write({ 2, 0, 2 }, { 2, 0, 2 }, [](const XMFLOAT3&, float) { return -1.0f; }));
        CHECK(!(was == m) && Near(m.At({ 2, 0, 2 }), -1.0f) && Near(was.At({ 2, 0, 2 }), 0.06f));      // (a copy keeps its own)
        const auto parts = ScatterMask::Differences(was, m);
        CHECK(parts.size() == 1 && parts[0].first.x <= 1.5f && parts[0].second.x >= 2.5f && parts[0].first.z <= 0.0f && parts[0].second.z >= 4.0f && parts[0].second.x - parts[0].first.x < 1.6f);
        m.Write({ -40, -9, -40 }, { 40, 9, 40 }, [](const XMFLOAT3&, float) { return 0.0f; });
        CHECK(m.Empty());
    }
}

// The painted mask on a terrain: density up and down, the rules still asked, only the ground under the brush worked out again.
static void TestPaintedOnATerrain()
{
    Project p;
    Scene scene;
    Entity ground = MakeGround(scene);
    ScatterItem item = Plain(1.5f);
    item.density = 0.3f;
    Entity e = MakeScatter(scene, { ground }, item);
    ScatterComponent& s = e.Get<ScatterComponent>();
    const uint32_t id[] = { s.items[0].id };
    Settle(scene);
    const auto before = Things(e);
    s.items[0].density = 1.0f;
    Settle(scene);
    const auto full = Things(e);
    s.items[0].density = 0.3f;
    Settle(scene);
    const auto inside = [](const std::map<uint64_t, Thing>& things, float x, float z, float r)
    { size_t n = 0; for (const auto& [i, t] : things) n += std::hypot(t.At().x - x, t.At().z - z) < r; return n; };
    const auto outsideAlike = [&](const std::map<uint64_t, Thing>& now, float x, float z, float r)
    {
        std::map<uint64_t, Thing> a, b;
        for (const auto& t : now) if (std::hypot(t.second.At().x - x, t.second.At().z - z) > r) a.insert(t);
        for (const auto& t : before) if (std::hypot(t.second.At().x - x, t.second.At().z - z) > r) b.insert(t);
        return a.size() == b.size() && PartOf(a, b);
    };

    // painted full: every place the spacing leaves; the rest as it was; one tile of the 25 (32 m each)
    CHECK(ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Paint, { 15, 0, 15 }, 8.0f)));
    Settle(scene);
    auto now = Things(e);
    CHECK(inside(now, 15, 15, 6.5f) == inside(full, 15, 15, 6.5f));
    CHECK(inside(now, 15, 15, 6.5f) > inside(before, 15, 15, 6.5f));
    CHECK(outsideAlike(now, 15, 15, 9.5f) && PartOf(before, now));
    std::printf("    a dab of 8 m: %zu of %zu tiles worked out again\n", e.Runtime<ScatterComponent>().placed->tilesMade, e.Runtime<ScatterComponent>().placed->tilesMade + e.Runtime<ScatterComponent>().placed->tilesKept);
    CHECK(e.Runtime<ScatterComponent>().placed->tilesMade == 1);

    // the rules still decide: none on the paint's far side of a height
    s.items[0].rules = { ScatterRule::Make("height", { { "useLowest", 1.0f }, { "lowest", 5.0f } }) };
    Settle(scene);
    CHECK(Things(e).empty());
    s.items[0].rules.clear();

    // half a dab is between; back to the rules is exactly as it was
    CHECK(ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Clear, { 15, 0, 15 }, 12.0f, 0.5f)));
    Settle(scene);
    const size_t half = inside(Things(e), 15, 15, 6.5f);
    CHECK(half < inside(full, 15, 15, 6.5f) && half > inside(before, 15, 15, 6.5f));
    CHECK(ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Clear, { 15, 0, 15 }, 12.0f)));
    CHECK(s.masks.empty());
    Settle(scene);
    CHECK(Things(e).size() == before.size() && PartOf(Things(e), before));

    // erased: none, at the terrain's edge too
    CHECK(ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Erase, { 63, 0, -20 }, 10.0f)));
    Settle(scene);
    now = Things(e);
    CHECK(inside(before, 63, -20, 8.5f) > 0);
    CHECK(inside(now, 63, -20, 8.5f) == 0);
    CHECK(outsideAlike(now, 63, -20, 11.5f));

    // density 0: only where it is painted
    s.items[0].density = 0.0f;
    ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Paint, { -30, 0, 0 }, 6.0f));
    Settle(scene);
    now = Things(e);
    CHECK(!now.empty() && inside(now, -30, 0, 7.5f) == now.size() && inside(now, -30, 0, 4.5f) == inside(full, -30, 0, 4.5f));

    // saved, loaded; an undo works out nothing again; another item is not painted; its copy is
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, p.bridge);
    Scene again;
    const auto loaded = SceneSerializer::Load(saved.text, again, p.bridge);
    CHECK(loaded.ok && loaded.warnings.empty());
    Entity e2 = again.FindByUuid(scene.GetUuid(e));
    CHECK(e2.Get<ScatterComponent>().masks == s.masks);
    Settle(again);
    CHECK(Things(e2).size() == now.size() && PartOf(Things(e2), now));

    SceneSnapshot snapshot;
    const Uuid me = scene.GetUuid(e);
    CHECK(snapshot.Take(scene, p.bridge).ok);
    ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Paint, { 30, 0, 30 }, 6.0f));
    Settle(scene);
    CHECK(Things(e).size() > now.size());
    CHECK(snapshot.Restore(scene, p.bridge).ok);
    Settle(scene);
    ScatterComponent& back = scene.FindByUuid(me).Get<ScatterComponent>();
    CHECK(Things(scene.FindByUuid(me)).size() == now.size() && PartOf(Things(scene.FindByUuid(me)), now));
    CHECK(scene.FindByUuid(me).Runtime<ScatterComponent>().placed->tilesMade <= 4);
    const auto settled = scene.FindByUuid(me).Runtime<ScatterComponent>().placed;
    Settle(scene);
    CHECK(scene.FindByUuid(me).Runtime<ScatterComponent>().placed == settled);
    CHECK(back.masks[0].Tiles().begin()->second == (*settled->inputs.masks)[0].Tiles().begin()->second);       // (shared again)

    ScatterItem second = Plain(3.0f);
    second.density = 0.0f;
    back.AddItem(second);
    CHECK(back.CopyItem(0) && back.items.size() == 3);
    Settle(scene);
    CHECK(scene.FindByUuid(me).Runtime<ScatterComponent>().Count(back.items[1].id) == 0 && scene.FindByUuid(me).Runtime<ScatterComponent>().Count(back.items[2].id) > 10);
    const uint32_t gone = back.items[0].id;
    back.RemoveItem(0);
    CHECK(!ScatterPainting::Painted(back, gone) && ScatterPainting::Painted(back, back.items[1].id));

    // a file with a broken part says so and keeps the rest
    std::string text = saved.text;
    const size_t at = text.find("\"tiles\":");
    CHECK(at != std::string::npos);
    const size_t quote = at == std::string::npos ? at : text.find('"', at + 8);
    CHECK(quote != std::string::npos);
    if (quote != std::string::npos)
        for (const bool cut : { false, true })
        {
            std::string bad = text;
            // not base64 at all: that mask is left out; cut short: the tiles before that stay
            if (cut) { const size_t end = bad.find('"', quote + 1), keep = (end - quote - 1) / 2 / 16 * 16; bad.erase(quote + 1 + keep, end - quote - 1 - keep); }
            else bad.insert(quote + 1, "!");
            Scene broken;
            const auto result = SceneSerializer::Load(bad, broken, p.bridge);
            CHECK(result.ok && !result.warnings.empty());
            const size_t left = broken.FindByUuid(me).Get<ScatterComponent>().masks.size();
            CHECK(cut ? left == 1 : left == 0);
        }
}

// On a model the paint is in the space round it: one side of a ball, and it goes along when the ball is moved, turned and resized. By hand:
// one put where the rules have none, and Erase takes it.
static void TestPaintedOnAModel()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity ball = MakeBall(scene, 5.0f, { 0, 9, 0 });
    ScatterItem item = Plain(0.8f);
    item.density = 0.0f;
    Entity e = MakeScatter(scene, { ground, ball }, item);
    ScatterComponent& s = e.Get<ScatterComponent>();
    const uint32_t id[] = { s.items[0].id };
    Settle(scene);
    CHECK(Things(e).empty());
    ScatterPainting::Dab dab = DabAt(ScatterPainting::Tool::Paint, { 5, 9, 0 }, 3.0f);
    dab.onTerrain = false;
    CHECK(ScatterPainting::Apply(e, id, dab));
    Settle(scene);
    const auto side = Things(e);
    CHECK(side.size() > 15 && s.masks.size() == 1 && s.masks[0].surface == scene.GetUuid(ball));      // (the ground is too far below)
    for (const auto& [i, t] : side)
        if (const XMFLOAT3 a = t.At(); std::sqrt((a.x - 5) * (a.x - 5) + (a.y - 9) * (a.y - 9) + a.z * a.z) > 3.4f || t.surface != scene.GetUuid(ball)) { CHECK(!"near the brush"); break; }

    // turned and moved: the same things, gone along
    ball.Get<TransformComponent>().position = { 20, 12, 0 };
    XMStoreFloat4(&ball.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(0, XM_PIDIV2, 0));
    Settle(scene);
    CHECK(Things(e).size() == side.size());
    for (const auto& [i, t] : Things(e))
        if (std::fabs(t.At().x - 20.0f) > 3.5f || t.At().z > -2.0f) { CHECK(!"on the side that was painted"); break; }
    // twice as big: the painted part is as large a part of it
    ball.Get<TransformComponent>().scale = { 2, 2, 2 };
    Settle(scene);
    size_t outside = 0;
    for (const auto& [i, t] : Things(e)) outside += t.At().z > -4.0f;
    CHECK(Things(e).size() > side.size() * 2 && outside == 0);

    // by hand, beside it on the ground: standing on it, sunk and sized as the item says
    s.items[0].sink = 0.5f;
    s.items[0].minScale = s.items[0].maxScale = 2.0f;
    ScatterThing thing;
    CHECK(ScatterEditing::Add(e, s.items[0].id, scene.GetUuid(ground), { -30, 0, 10 }, { 0, 1, 0 }, thing));
    ScatterEditing::Standing at;
    CHECK(ScatterEditing::Find(e, thing, at) && Near(at.world._41, -30) && Near(at.world._42, -1.0f) && Near(at.world._43, 10) && Near(std::hypot(at.world._11, at.world._13), 2.0f));
    CHECK(ScatterEditing::Add(e, s.items[0].id, scene.GetUuid(ground), { -10, 0, 10 }, { 0, 1, 0 }, thing));
    Settle(scene);
    const size_t with = Things(e).size();
    CHECK(ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Erase, { -30, 0, 11 }, 4.0f, 0.3f)));
    CHECK(s.edits.size() == 2);                          // (not yet)
    ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Erase, { -30, 0, 11 }, 4.0f, 0.3f));
    Settle(scene);
    CHECK(s.edits.size() == 1 && Things(e).size() == with - 1);

    // a brush narrower than the samples are apart still paints, wherever it is held
    for (int i = 0; i < 20; ++i)
    {
        s.masks.clear();
        CHECK(ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Paint, { -30.0f + 0.37f * i, 0, 10.0f + 0.23f * i }, 0.05f)));
    }

    // the join of two surfaces: one dab reaches both
    s.masks.clear();
    ball.Get<TransformComponent>().scale = { 1, 1, 1 };
    ball.Get<TransformComponent>().position = { 20, 2, 0 };
    Settle(scene);
    ScatterPainting::Apply(e, id, DabAt(ScatterPainting::Tool::Paint, { 16, 0, 0 }, 4.0f));
    CHECK(s.masks.size() == 2);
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
    const auto& parts = e.Runtime<ScatterComponent>().shapes->Shape("pine")->parts;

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
    CHECK(parts.size() == 2 && e.Runtime<ScatterComponent>().Count() > 0 && drawn(parts[0].mesh) == e.Runtime<ScatterComponent>().Count() && drawn(parts[1].mesh) == e.Runtime<ScatterComponent>().Count());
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
    CHECK(right == e.Runtime<ScatterComponent>().Count());

    std::vector<ShadowCaster> casters; std::vector<DirectX::BoundingSphere> bounds;
    const auto shadows = [&]
    {
        extraction.ExtractShadowCasters(scene, casters, bounds, &above);
        size_t n = 0;
        for (const ShadowCaster& c : casters) if (c.mesh == parts[0].mesh.get()) n += c.InstanceCount();
        return n;
    };
    CHECK(shadows() == e.Runtime<ScatterComponent>().Count());

    // made of glass: tile by tile, far to near among the other see-through things, and light goes through it
    {
        auto glass = MaterialFactory::CreateGlassMaterial();
        auto& own = e.Get<ScatterComponent>().items[0].variants[0].materials;
        const auto before = own;
        own.assign(16, glass);
        CHECK(shadows() == 0);
        Entity pane = scene.CreateEntity("pane");
        pane.Add<MeshRendererComponent>().mesh = parts[0].mesh;
        pane.Get<MeshRendererComponent>().materials.assign(8, glass);
        pane.Get<TransformComponent>().position = { 0, 150, 0 };       // before all of them
        TransformSystem::Update(scene);
        CHECK(drawn(parts[0].mesh) == 0);
        size_t n = 0, tiles = 0;
        bool sorted = true;
        for (const DrawItem& d : batches.transparent)
        {
            if (d.mesh != parts[0].mesh) continue;
            n += d.instanceCount; ++tiles;
            for (uint32_t i = 0; i < d.instanceCount; ++i)
            {
                const XMFLOAT4X4& w = batches.instances[d.firstInstance + i].world;
                sorted &= d.bounds.Contains(XMVectorSet(w._41, w._42, w._43, 1)) != DirectX::DISJOINT;
            }
        }
        CHECK(n == e.Runtime<ScatterComponent>().Count() + 1 && tiles > 2 && sorted);
        CHECK(batches.instances[batches.transparent.back().firstInstance].world._42 == 150.0f);
        scene.DestroyEntity(pane);
        own = before;
        CHECK(shadows() == e.Runtime<ScatterComponent>().Count());
    }

    e.Get<ScatterComponent>().items[0].castsShadows = false;
    CHECK(shadows() == 0);

    // the Scatter hidden, or one of the things it stands on
    HiddenSet hidden{ static_cast<uint32_t>(e.Id()) };
    extraction.SetHidden(&hidden);
    CHECK(drawn(parts[0].mesh) == 0);
    hidden = { static_cast<uint32_t>(ball.Id()) };
    size_t onGround = 0;
    for (const auto& [id, thing] : Things(e)) onGround += thing.surface == scene.GetUuid(ground);
    CHECK(onGround < e.Runtime<ScatterComponent>().Count() && drawn(parts[0].mesh) == onGround);
    extraction.SetHidden(nullptr);
    e.Get<ScatterComponent>().items[0].viewDistance = 50.0f;               // the camera is 200 m up
    CHECK(drawn(parts[0].mesh) == 0);
}

// ---------------------------------------------------------------- items that follow others
static std::map<uint64_t, Thing> OfItem(const std::map<uint64_t, Thing>& things, uint32_t item)
{
    std::map<uint64_t, Thing> out;
    for (const auto& [id, t] : things) if (t.item == item) out[id] = t;
    return out;
}

static float NearestOf(const std::map<uint64_t, Thing>& things, const XMFLOAT3& at)
{
    float best = FLT_MAX;
    for (const auto& [id, t] : things) { const XMFLOAT3 p = t.At(); best = std::min(best, std::hypot(p.x - at.x, p.y - at.y, p.z - at.z)); }
    return best;
}

// What stands is what the same scene gives when it is worked out from nothing
static bool AsFromNothing(Scene& scene, Entity scatter)
{
    Project p;
    Scene fresh;
    if (!SceneSerializer::Load(SceneSerializer::Save(scene, p.bridge).text, fresh, p.bridge).ok) return false;
    Settle(fresh);
    const auto now = Things(scatter), want = Things(fresh.FindByUuid(scene.GetUuid(scatter)));
    return now.size() == want.size() && PartOf(now, want);
}

static void TestPoints()
{
    std::mt19937 random(7);
    std::uniform_real_distribution<float> at(-50.0f, 50.0f);
    for (const size_t count : { size_t(0), size_t(1), size_t(2), size_t(3), size_t(1000) })
    {
        std::vector<XMFLOAT3> points;
        for (size_t i = 0; i < count; ++i) points.push_back({ at(random), i % 3 ? at(random) : 0.0f, i % 5 ? at(random) : 10.0f });      // (some share a coordinate)
        const ScatterPoints tree(points);
        size_t wrong = 0;
        for (int i = 0; i < 2000; ++i)
        {
            const XMFLOAT3 q{ at(random), at(random) * 0.2f, i % 7 ? at(random) : 10.0f };
            float best = FLT_MAX;
            for (const XMFLOAT3& p : points) best = std::min(best, std::hypot(p.x - q.x, p.y - q.y, p.z - q.z));
            wrong += best == FLT_MAX ? tree.Nearest(q) != FLT_MAX : !Near(tree.Nearest(q), best, 1e-3f);
            if (std::fabs(best - 5.0f) > 1e-3f) wrong += best < 5.0f ? !Near(tree.Nearest(q, 5.0f), best, 1e-3f) : tree.Nearest(q, 5.0f) != FLT_MAX;
        }
        CHECK(wrong == 0 && tree.Count() == count);
    }
}

static void TestFollowing()
{
    Scene scene;
    Entity ground = MakeGround(scene);
    Entity ball = MakeBall(scene, 6.0f, { 30, 3, 30 });
    Entity e = MakeScatter(scene, { ground, ball }, Plain(14.0f));
    ScatterComponent& s = e.Get<ScatterComponent>();
    s.AddItem(Plain(1.5f));
    const uint32_t trees = s.items[0].id, mushrooms = s.items[1].id;
    Settle(scene);
    const auto all = OfItem(Things(e), mushrooms);
    CHECK(!all.empty() && !OfItem(Things(e), trees).empty());
    const auto expect = [&](int line, float least, float most, uint32_t follower, const std::map<uint64_t, Thing>& free, uint32_t followed)
    {
        const auto things = Things(e);
        const auto now = OfItem(things, follower), others = OfItem(things, followed);
        size_t want = 0, close = 0;
        for (const auto& [id, t] : free)
        {
            const float d = NearestOf(others, t.At());
            want += d >= least && d <= most;
            close += std::fabs(d - least) < 1e-3f || std::fabs(d - most) < 1e-3f;        // (either is right)
        }
        const size_t off = now.size() > want ? now.size() - want : want - now.size();
        if (off > close || !PartOf(now, free) || now.empty()) { std::printf("  FAILED line %d: %zu stand, wanted %zu\n", line, now.size(), want); ++g_failed; }
    };

    ScatterRule follow = ScatterRule::Make("follow", { { "useLeast", 0.0f }, { "most", 4.0f }, { "fade", 0.0f } });
    s.items[1].rules = { follow };
    Settle(scene);
    CHECK(OfItem(Things(e), mushrooms).size() == all.size());        // no item chosen: it says nothing
    s.items[1].rules[0].items = { trees };
    Settle(scene);
    expect(__LINE__, 0.0f, 4.0f, mushrooms, all, trees);
    s.items[1].rules[0].Set("useLeast", 1.0f);
    s.items[1].rules[0].Set("least", 2.0f);
    Settle(scene);
    expect(__LINE__, 2.0f, 4.0f, mushrooms, all, trees);
    s.items[1].rules[0].Set("useMost", 0.0f);
    Settle(scene);
    expect(__LINE__, 2.0f, FLT_MAX, mushrooms, all, trees);
    s.items[1].rules[0] = follow;
    s.items[1].rules[0].items = { trees };
    s.items[1].rules[0].Set("fade", 2.0f);
    Settle(scene);
    CHECK(AsFromNothing(scene, e));
    s.items[1].rules[0].Set("fade", 0.0f);
    Settle(scene);

    // the order of the items does not matter
    std::swap(s.items[0], s.items[1]);
    Settle(scene);
    expect(__LINE__, 0.0f, 4.0f, mushrooms, all, trees);
    std::swap(s.items[0], s.items[1]);
    Settle(scene);

    // one tree moved by hand: those round it go along, and only the tiles near its old and its new place are made again
    {
        const auto things = OfItem(Things(e), trees);
        ScatterThing thing;
        for (const auto& [id, t] : things)
            if (t.surface == scene.GetUuid(ground) && (!thing.id || std::hypot(t.At().x + 30, t.At().z + 30) < std::hypot(things.at(thing.id).At().x + 30, things.at(thing.id).At().z + 30)))
            { thing.item = t.item; thing.surface = t.surface; thing.id = id; }
        const XMFLOAT3 stood = things.at(thing.id).At();
        XMFLOAT4X4 to;
        XMStoreFloat4x4(&to, XMMatrixTranslation(stood.x + 5.0f, stood.y, stood.z + 1.0f));
        CHECK(ScatterEditing::Place(e, thing, to));
        Settle(scene);
        const size_t made = e.Runtime<ScatterComponent>().placed->tilesMade, kept = e.Runtime<ScatterComponent>().placed->tilesKept;
        CHECK(made >= 1 && made <= 10 && kept > made);
        expect(__LINE__, 0.0f, 4.0f, mushrooms, all, trees);
        CHECK(AsFromNothing(scene, e));
        CHECK(ScatterEditing::Remove(e, thing));
        Settle(scene);
        expect(__LINE__, 0.0f, 4.0f, mushrooms, all, trees);
        CHECK(NearestOf(OfItem(Things(e), mushrooms), { stood.x + 5.0f, stood.y, stood.z + 1.0f }) > 0.0f && AsFromNothing(scene, e));
        s.edits.clear();
        Settle(scene);
        expect(__LINE__, 0.0f, 4.0f, mushrooms, all, trees);
    }

    // the ball moved with what stands on it, and made larger
    {
        ball.Get<TransformComponent>().position = { -25, 3, 20 };
        Settle(scene);
        CHECK(AsFromNothing(scene, e));
        ball.Get<TransformComponent>().scale = { 1.5f, 1.5f, 1.5f };
        Settle(scene);
        CHECK(AsFromNothing(scene, e));
    }

    // flies round the mushrooms round the trees; and in a circle, which is not followed for ever
    s.AddItem(Plain(1.0f));
    const uint32_t flies = s.items[2].id;
    Settle(scene);
    const auto everyFly = OfItem(Things(e), flies);
    s.items[2].rules = { ScatterRule::Make("follow", { { "useLeast", 0.0f }, { "most", 1.0f }, { "fade", 0.0f } }) };
    s.items[2].rules[0].items = { mushrooms };
    Settle(scene);
    expect(__LINE__, 0.0f, 1.0f, flies, everyFly, mushrooms);
    CHECK(s.Follows(flies, trees) && s.Follows(flies, mushrooms) && !s.Follows(trees, flies) && !s.Follows(trees, trees));
    s.seed = 77;
    Settle(scene);
    CHECK(AsFromNothing(scene, e));
    s.items[0].rules = { ScatterRule::Make("follow", { { "most", 5.0f } }) };
    s.items[0].rules[0].items = { flies };
    Settle(scene);
    CHECK(s.Follows(trees, trees) && !Things(e).empty() && AsFromNothing(scene, e));
    s.items[0].rules[0].on = false;
    Settle(scene);
    CHECK(!s.Follows(trees, trees) && AsFromNothing(scene, e));
    s.items[0].rules.clear();
    s.seed = 1;

    // none of them there: there is nothing to be near, and all the room to keep away from
    s.items[0].enabled = false;
    Settle(scene);
    CHECK(OfItem(Things(e), mushrooms).empty() && OfItem(Things(e), flies).empty());
    s.items[1].rules[0].Set("useMost", 0.0f);
    s.items[1].rules[0].Set("useLeast", 1.0f);
    Settle(scene);
    CHECK(!OfItem(Things(e), mushrooms).empty() && AsFromNothing(scene, e));
    s.items[0].enabled = true;
    s.items[1].rules[0].Set("useMost", 1.0f);
    Settle(scene);
    CHECK(AsFromNothing(scene, e));

    // saved; copied; taken away
    Project p;
    Scene again;
    CHECK(SceneSerializer::Load(SceneSerializer::Save(scene, p.bridge).text, again, p.bridge).ok);
    CHECK(again.FindByUuid(scene.GetUuid(e)).Get<ScatterComponent>().items[1].rules == s.items[1].rules && s.items[1].rules[0].items == std::vector<uint32_t>{ trees });
    CHECK(s.CopyItem(1) && s.items.back().rules[0].items == std::vector<uint32_t>{ trees });
    s.RemoveItem(0);
    CHECK(s.items[0].rules[0].items.empty() && s.items[1].rules[0].items == std::vector<uint32_t>{ mushrooms } && s.items.back().rules[0].items.empty());
    s.items[0].rules[0].items = { 999, s.items[0].id, flies };
    s.Sanitize();
    CHECK(s.items[0].rules[0].items == std::vector<uint32_t>{ flies });
}

// ---------------------------------------------------------------- an object of the scene
static void TestObjectOfTheScene()
{
    Project p;
    Scene scene;
    Entity ground = MakeGround(scene);
    // a post with a head, turned and twice the size, somewhere in the air
    Entity lamp = scene.CreateEntity("Lamp"), post = scene.CreateEntity("Post"), head = scene.CreateEntity("Head");
    scene.SetParent(post, lamp);
    scene.SetParent(head, lamp);
    post.Add<MeshRendererComponent>().mesh = Mesh::CreateCube(nullptr, 1.0f);
    post.Get<MeshRendererComponent>().materials = { MaterialFactory::CreateLitMaterial("iron") };
    post.Get<TransformComponent>().scale = { 0.2f, 3.0f, 0.2f };
    post.Get<TransformComponent>().position = { 0, 1.5f, 0 };
    head.Add<MeshRendererComponent>().mesh = Mesh::CreateSphere(nullptr, 0.4f, 12);
    head.Get<MeshRendererComponent>().materials = { MaterialFactory::CreateLitMaterial("glass") };
    head.Get<TransformComponent>().position = { 0, 3.2f, 0 };
    head.Add<LightComponent>();
    lamp.Get<TransformComponent>().position = { 500, 40, -300 };
    lamp.Get<TransformComponent>().scale = { 2, 2, 2 };
    XMStoreFloat4(&lamp.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(0, 0.6f, 0));
    TransformSystem::Update(scene);

    Entity nothing = scene.CreateEntity("Nothing");
    CHECK(ScatterObjectModel::Possible(scene, lamp) && !ScatterObjectModel::Possible(scene, nothing) && !ScatterObjectModel::Possible(scene, ground) && !ScatterObjectModel::Possible(scene, Entity()));
    ScatterItem item = ScatterObjectModel::ItemOf(scene, lamp);
    CHECK(item.name == "Lamp" && item.variants[0].object == scene.GetUuid(lamp) && item.spacing >= 0.5f && item.spacing < 20.0f);
    item.spacing = 12.0f;
    item.viewDistance = 1000.0f;
    item.minScale = item.maxScale = 1.0f;
    Entity e = MakeScatter(scene, { ground }, item);
    ScatterComponent& s = e.Get<ScatterComponent>();
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().Count() > 0);
    const std::shared_ptr<const FoliageModel> model = s.items[0].variants[0].loaded;
    CHECK(model && model->parts.size() == 2 && model->materials.size() == 2 && Near(model->height, 7.2f, 0.05f));
    CHECK(model && model->parts[0].mesh == post.Get<MeshRendererComponent>().mesh && model->parts[1].material == head.Get<MeshRendererComponent>().materials[0]);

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
    const std::shared_ptr<Mesh> bulb = head.Get<MeshRendererComponent>().mesh;
    CHECK(drawn(bulb) == e.Runtime<ScatterComponent>().Count());                     // (the lamp itself is far out of the picture)
    // each head over its foot, as high as on the lamp
    for (const DrawItem& d : batches.opaque)
        if (d.mesh == bulb)
            for (uint32_t i = 0; i < d.instanceCount; ++i)
            {
                const XMFLOAT4X4& w = batches.instances[d.firstInstance + i].world;
                CHECK(Near(w._42, 6.4f, 0.02f) && Near(NearestOf(Things(e), { w._41, 0.0f, w._43 }), 0.0f, 0.02f));
            }

    // looked at every frame, made anew only when it looks different
    Settle(scene);
    lamp.Get<TransformComponent>().position = { -700, 90, 1200 };
    Settle(scene);
    CHECK(s.items[0].variants[0].loaded == model);
    const auto placed = e.Runtime<ScatterComponent>().placed;
    head.Get<TransformComponent>().position.y = 5.2f;
    Settle(scene);
    CHECK(s.items[0].variants[0].loaded != model && Near(s.items[0].variants[0].loaded->height, 11.2f, 0.05f) && e.Runtime<ScatterComponent>().placed == placed);
    head.Get<MeshRendererComponent>().materials[0] = MaterialFactory::CreateLitMaterial("red glass");
    Settle(scene);
    CHECK(s.items[0].variants[0].loaded->parts[1].material == head.Get<MeshRendererComponent>().materials[0]);
    // one part hidden; all hidden: the original only
    head.Get<MeshRendererComponent>().visible = false;
    Settle(scene);
    CHECK(s.items[0].variants[0].loaded->parts.size() == 1 && !ScatterObjectModel::AllHidden(scene, lamp));
    post.Get<MeshRendererComponent>().visible = false;
    Settle(scene);
    CHECK(s.items[0].variants[0].loaded->parts.size() == 2 && ScatterObjectModel::AllHidden(scene, lamp) && drawn(bulb) == e.Runtime<ScatterComponent>().Count());
    post.Get<MeshRendererComponent>().visible = head.Get<MeshRendererComponent>().visible = true;

    // saved by its id, undone, gone and brought back
    const Uuid id = scene.GetUuid(e), lampId = scene.GetUuid(lamp);
    Scene again;
    CHECK(SceneSerializer::Load(SceneSerializer::Save(scene, p.bridge).text, again, p.bridge).ok);
    Settle(again);
    const ScatterVariant& read = again.FindByUuid(id).Get<ScatterComponent>().items[0].variants[0];
    CHECK(read.object == lampId && read.loaded && read.loaded->parts.size() == 2 && read.loaded->parts[0].mesh == again.FindByUuid(lampId).GetScene()->FindByUuid(scene.GetUuid(post)).Get<MeshRendererComponent>().mesh);
    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, p.bridge).ok);
    scene.DestroyEntity(lamp);
    Settle(scene);
    CHECK(e.Runtime<ScatterComponent>().Count() > 0 && !s.items[0].ModelOf(0, e.Runtime<ScatterComponent>().shapes.get()) && drawn(bulb) == 0);       // nothing, and not a rock in its place
    CHECK(snapshot.Restore(scene, p.bridge).ok);
    Settle(scene);
    const ScatterComponent& back = scene.FindByUuid(id).Get<ScatterComponent>();
    CHECK(back.items[0].ModelOf(0, scene.FindByUuid(id).Runtime<ScatterComponent>().shapes.get()) && back.items[0].variants[0].loaded->parts.size() == 2);
}

// ---------------------------------------------------------------- presets
static void TestPresets()
{
    Project p;
    Scene scene;
    Entity ground = MakeGround(scene), ball = MakeBall(scene, 3.0f, { 0, 3, 0 });
    ScatterItem pine = ScatterComponent::ItemOf("pine");
    pine.name = "Old pines";
    pine.density = 0.6f;
    Entity e = MakeScatter(scene, { ground }, pine);
    ScatterComponent& s = e.Get<ScatterComponent>();
    TransformSystem::Update(scene);
    s.AddItem(ScatterObjectModel::ItemOf(scene, ball));
    s.AddItem(ScatterComponent::ItemOf("bush"));
    ScatterRule follow = ScatterRule::Make("follow", { { "most", 6.0f } }), away = ScatterRule::Make("distance");
    follow.items = { s.items[0].id, s.items[1].id };
    away.objects = { scene.GetUuid(ball) };
    s.items[2].rules = { follow, away };
    s.items[2].variants.push_back({ "grass", "", 0.5f, nullptr });
    s.items[2].variants.push_back(s.items[1].variants[0]);
    Settle(scene);

    const ScatterPreset::Written written = ScatterPreset::ToText(s, p.bridge);
    CHECK(written.items == 2 && written.leftOut.size() == 4 && s.items.size() == 3);       // the ball, as an item, a variant, to measure from and to follow
    CHECK(written.text.find(scene.GetUuid(ball).ToString()) == std::string::npos && written.text.find(scene.GetUuid(ground).ToString()) == std::string::npos);
    const ScatterPreset::Read read = ScatterPreset::FromText(p.bridge, written.text, "forest.dxscatter");
    CHECK(read.ok && read.warnings.empty() && read.items.size() == 2);
    if (read.items.size() != 2) return;
    CHECK(read.items[0].name == "Old pines" && read.items[0].density == 0.6f && read.items[0].rules == s.items[0].rules && read.items[1].variants.size() == 2);

    // into another Scatter that has items: ids of their own, and the rule means the pine that came along
    Scene other;
    Entity land = MakeGround(other);
    Entity to = MakeScatter(other, { land }, Plain(5.0f));
    ScatterComponent& o = to.Get<ScatterComponent>();
    o.AddItem(Plain(9.0f));
    CHECK(ScatterPreset::Use(o, read.items, false) == 2 && o.items.size() == 4);
    CHECK(o.items[2].id == 3 && o.items[3].id == 4 && o.items[3].rules[0].items == std::vector<uint32_t>{ 3 });
    Settle(other);
    CHECK(to.Runtime<ScatterComponent>().Count(3) > 0 && AsFromNothing(other, to));
    CHECK(ScatterPreset::Use(o, read.items, true) == 2 && o.items.size() == 2 && o.items[0].id == 5 && o.items[1].rules[0].items == std::vector<uint32_t>{ 5 });
    CHECK(o.surfaces.size() == 1);
    while (o.items.size() + 1 < ScatterComponent::kMaxItems) o.AddItem(Plain(50.0f));
    CHECK(ScatterPreset::Use(o, read.items, false) == 1 && o.items.size() == ScatterComponent::kMaxItems);

    // what is no preset
    for (const char* text : { "", "{", "[]", "{ \"format\": \"dxengine.rock\", \"version\": 1 }", "{ \"format\": \"dxengine.scatter\", \"version\": 99, \"items\": [ {} ] }",
                              "{ \"format\": \"dxengine.scatter\", \"version\": 1, \"items\": [] }" })
    {
        const ScatterPreset::Read bad = ScatterPreset::FromText(p.bridge, text);
        CHECK(!bad.ok && !bad.error.empty() && bad.items.empty());
    }
    CHECK(!ScatterPreset::Load(p.bridge, "assets/scatter/not there.dxscatter").ok);
    const ScatterPreset::Read odd = ScatterPreset::FromText(p.bridge, "{ \"format\": \"dxengine.scatter\", \"version\": 1, \"items\": [ { \"spacing\": -3, \"rules\": [ { \"type\": \"moonlight\" } ], \"variants\": [ { \"model\": \"assets/none.fbx\" } ] } ] }");
    CHECK(odd.ok && odd.warnings.size() >= 2 && odd.items.size() == 1 && odd.items[0].spacing >= 0.1f && odd.items[0].rules.empty());
}

// With an argument: only the tests whose name has it in it
int main(int argc, char** argv)
{
    UseBuiltinComponents();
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
        { "one thing moved by hand stays put, whatever the rules", TestEditedOnATerrain },
        { "taken away, and one more", TestRemovedAndAdded },
        { "by hand on a model, and from there to the ground", TestEditedOnAModel },
        { "edits saved, undone and redone", TestEditsSavedAndUndone },
        { "one thing under the mouse, and its outline", TestPickedAndOutlined },
        { "patches, and the distance to objects", TestPatchesAndDistance },
        { "a painted mask by itself", TestMask },
        { "painted on a terrain", TestPaintedOnATerrain },
        { "painted on a model, and one put by hand", TestPaintedOnAModel },
        { "drawn, with shadows, hidden, far away", TestDrawn },
        { "the nearest of many points", TestPoints },
        { "items that follow others", TestFollowing },
        { "an object of the scene as an item", TestObjectOfTheScene },
        { "presets", TestPresets },
    };
    for (const auto& t : tests)
        if (argc < 2 || std::string(t.name).find(argv[1]) != std::string::npos) { std::printf("%s\n", t.name); t.run(); }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
