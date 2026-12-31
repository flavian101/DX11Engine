// Things planted in a Scatter (ScatterPlanted), and a scene from before there were Scatters, whose terrains had foliage of their own: it
// becomes a Scatter when it is loaded, with every rock and plant exactly where it was. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/Ray.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterFromFoliage.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterPreset.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <random>
#include <set>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

struct Project
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge{ nullptr, models, importer, log, std::filesystem::current_path().generic_string() };
};

static void SetHeight(Heightfield& ground, uint32_t column, uint32_t row, float height) { ground.WriteRect(column, row, 1, 1, &height); }

static void Settle(Scene& scene)
{
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);
}

// ---------------------------------------------------------------- how it was
// Where a plant stood when terrains had foliage, in the terrain's own space: size, turn, tipped towards the ground's slope, on the ground.
static XMMATRIX AsItStood(const FoliageInstance& i, float lean, const Heightfield& ground)
{
    XMMATRIX m = XMMatrixScaling(i.scale, i.scale, i.scale) * XMMatrixRotationY(i.yaw);
    if (lean > 0.0f)
    {
        float nx, ny, nz;
        ground.NormalAt(i.x, i.z, nx, ny, nz);
        const XMVECTOR up = XMVectorSet(0, 1, 0, 0), leaned = XMVector3Normalize(XMVectorLerp(up, XMVectorSet(nx, ny, nz, 0), lean));
        const XMVECTOR axis = XMVector3Cross(up, leaned);
        if (XMVectorGetX(XMVector3LengthSq(axis)) > 1e-8f)
            m = m * XMMatrixRotationAxis(axis, std::acos(std::clamp(XMVectorGetX(XMVector3Dot(up, leaned)), -1.0f, 1.0f)));
    }
    return m * XMMatrixTranslation(i.x, ground.HeightAt(i.x, i.z), i.z);
}

// The types of the scenes below, as such a scene wrote them. "Pines" has its own model colours, the last is a file that is not there.
static const char* kTypes = R"("foliage": { "types": [
    { "name": "Stones", "shape": "rock", "rule": { "spacing": 3, "minScale": 0.5, "maxScale": 1.5, "maxSlope": 50, "lean": 0.7, "underWater": true, "viewDistance": 220, "castsShadows": true } },
    { "name": "Pines", "shape": "pine", "rule": { "spacing": 6, "minScale": 0.8, "maxScale": 1.4, "maxSlope": 25, "lean": 0, "underWater": false, "minHeight": 1, "maxHeight": 40, "layer": 0, "viewDistance": 700, "castsShadows": false },
      "materials": [ null, { "material": %d } ] } ] })";

struct OldTerrain { uint64_t id; float x, y, z; float sx, sy, sz; float turn; int material; std::string more; };

static std::string OldScene(const std::vector<OldTerrain>& terrains, uint64_t firstData, int version = 1)
{
    std::string text = R"({ "format": "dxengine.scene", "version": )" + std::to_string(version) + R"(, "materials": [
      { "name": "needles", "shading": "Lit", "diffuse": [0.9, 0.2, 0.1, 1] }, { "name": "needles", "shading": "Lit", "diffuse": [0.9, 0.2, 0.1, 1] } ], "entities": [ )";
    for (size_t i = 0; i < terrains.size(); ++i)
    {
        const OldTerrain& t = terrains[i];
        char types[2048], place[1024];
        std::snprintf(types, sizeof types, kTypes, t.material);
        std::snprintf(place, sizeof place, R"("transform": { "position": [%g, %g, %g], "rotation": [0, %.9g, 0, %.9g], "scale": [%g, %g, %g] })", t.x, t.y, t.z,
                      std::sin(t.turn * 0.5f), std::cos(t.turn * 0.5f), t.sx, t.sy, t.sz);
        text += std::string(i ? ", " : "") + R"({ "id": ")" + Uuid{ t.id }.ToString() + R"(", "name": "Ground )" + std::to_string(i + 1) + R"(", )" + place
              + R"(, "terrain": { "source": "data", "columns": 129, "rows": 129, "spacing": 1, "dataId": ")" + Uuid{ firstData + i }.ToString() + R"(", "revision": 1 }, )"
              + R"("meshRenderer": { "terrainMesh": true, "materials": [] })" + t.more + ", " + types + " }";
    }
    return text + " ] }";
}

// Hills, with a hole; and plants all over them
static void PutGround(uint64_t data, uint32_t seed, FoliageMap& plants, std::shared_ptr<Heightfield>& ground, size_t count = 3000)
{
    ground = std::make_shared<Heightfield>(129, 129, 1.0f);
    for (uint32_t r = 0; r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c) SetHeight(*ground, c, r, 6.0f * std::sin(c * 0.11f) * std::cos(r * 0.07f) + 5.0f);
    ground->SetHole(40, 40, true);
    std::mt19937 random(seed);
    const auto unit = [&] { return static_cast<float>(random() & 0xFFFFFF) / 16777216.0f; };
    for (size_t i = 0; i < count; ++i)
        plants.Add({ (unit() - 0.5f) * 128.0f, (unit() - 0.5f) * 128.0f, unit() * 6.28f, 0.5f + unit(), static_cast<uint16_t>(i % 3 == 0 ? 1 : 0) });
    plants.Add({ 40.5f - 64.0f, 40.5f - 64.0f, 1.0f, 1.0f, 0 });          // over the hole: it is not seen
    TerrainDataStore::Instance().Put(data, 1, *ground, nullptr, &plants);
}

static Entity TheScatter(Scene& scene, size_t* count = nullptr)
{
    Entity one;
    size_t n = 0;
    for (auto [id, s] : scene.Registry().view<ScatterComponent>().each()) { one = scene.Wrap(id); ++n; }
    if (count) *count = n;
    return one;
}

struct Seen { XMFLOAT4X4 world; uint32_t item; uint64_t id; Uuid surface; };
static std::vector<Seen> All(const ScatterRuntime& now)
{
    std::vector<Seen> out;
    for (const auto& draw : now.draws)
        for (const ScatterPatch::Tiles* tiles : draw.patch->All())
            for (const auto& tile : *tiles)
                for (size_t v = 0; tile && v < tile->matrices.size(); ++v)
                    for (size_t i = 0; i < tile->matrices[v].size(); ++i)
                    {
                        Seen one{ {}, draw.patch->item, tile->ids[v][i], draw.patch->surface };
                        XMStoreFloat4x4(&one.world, XMLoadFloat4x4(&tile->matrices[v][i]) * XMLoadFloat4x4(&draw.world));
                        out.push_back(one);
                    }
    return out;
}
static std::vector<Seen> All(Entity e) { return All(e.Runtime<ScatterComponent>()); }

static float Off(const XMFLOAT4X4& a, const XMFLOAT4X4& b)
{
    float off = 0.0f;
    for (int i = 0; i < 16; ++i) off = std::max(off, std::fabs((&a._11)[i] - (&b._11)[i]));
    return off;
}

// Each plant of the old map against what the Scatter draws: the farthest any number of its matrix is off. FLT_MAX: one is missing or too many.
static float Compare(const std::vector<Seen>& seen, Uuid surface, const std::vector<uint32_t>& items, const FoliageMap& plants, const Heightfield& ground,
                     const std::vector<float>& leans, const XMMATRIX& world)
{
    std::map<std::pair<uint32_t, std::pair<int, int>>, std::vector<const Seen*>> by;
    size_t here = 0, expected = 0;
    for (const Seen& s : seen)
        if (s.surface == surface) { by[{ s.item, { static_cast<int>(std::floor(s.world._41)), static_cast<int>(std::floor(s.world._43)) } }].push_back(&s); ++here; }
    float worst = 0.0f;
    for (const auto& [key, tile] : plants.GetTiles())
        for (const FoliageInstance& i : *tile)
        {
            if (ground.HoleAt(i.x, i.z)) continue;
            ++expected;
            XMFLOAT4X4 was;
            XMStoreFloat4x4(&was, AsItStood(i, leans[i.type], ground) * world);
            float best = FLT_MAX;
            for (int dx = -1; dx <= 1; ++dx)
                for (int dz = -1; dz <= 1; ++dz)
                    if (const auto it = by.find({ items[i.type], { static_cast<int>(std::floor(was._41)) + dx, static_cast<int>(std::floor(was._43)) + dz } }); it != by.end())
                        for (const Seen* s : it->second) best = std::min(best, Off(s->world, was));
            worst = std::max(worst, best);
        }
    return here == expected ? worst : FLT_MAX;
}

// ---------------------------------------------------------------- the conversion
static void TestOldFoliageBecomesAScatter()
{
    Project p;
    FoliageMap plants[2];
    std::shared_ptr<Heightfield> ground[2];
    PutGround(0xF001, 1, plants[0], ground[0]);
    PutGround(0xF002, 2, plants[1], ground[1]);
    // the first is stretched, turned and lifted; the second stands apart
    const std::vector<OldTerrain> terrains{ { 0xA1, 10, 3, -20, 2.0f, 1.5f, 2.0f, 0.6f, 0, {} }, { 0xA2, 900, 0, 0, 1, 1, 1, 0, 1, {} } };
    const std::string text = OldScene(terrains, 0xF001);

    Scene scene;
    const auto r = SceneSerializer::Load(text, scene, p.bridge);
    CHECK(r.ok && r.warnings.empty());
    for (const std::string& w : r.warnings) std::printf("    %s\n", w.c_str());
    CHECK(r.entities == 4);                                  // the two terrains, and a Scatter for each: they are not joined
    Settle(scene);
    std::vector<Entity> scatters;
    for (auto [id, s] : scene.Registry().view<ScatterComponent>().each()) scatters.push_back(scene.Wrap(id));
    CHECK(scatters.size() == 2);
    if (scatters.size() != 2) return;

    for (int n = 0; n < 2; ++n)
    {
        Entity terrain = scene.FindByUuid(Uuid{ terrains[n].id });
        Entity e;
        for (Entity o : scatters) if (o.Get<ScatterComponent>().surfaces[0].value == terrains[n].id) e = o;
        CHECK(e.IsValid());
        if (!e) return;
        const ScatterComponent& s = e.Get<ScatterComponent>();
        CHECK(s.surfaces.size() == 1 && s.items.size() == 2 && s.planted.size() == 2 && s.edits.empty() && s.masks.empty());
        CHECK(s.planted[0].Count() + s.planted[1].Count() == plants[n].Count());
        CHECK(e.Runtime<ScatterComponent>().Count() + 1 == plants[n].Count());           // (the one over the hole)
        const float worst = Compare(All(e), Uuid{ terrains[n].id }, { s.items[0].id, s.items[1].id }, plants[n], *ground[n], { 0.7f, 0.0f }, terrain.Get<TransformComponent>().World());
        std::printf("    %zu plants of terrain %d: the farthest off by %g\n", e.Runtime<ScatterComponent>().Count(), n + 1, worst);
        CHECK(worst < (n == 0 ? 2e-4f : 1e-4f));             // (a tenth of a millimetre: rounding, 900 m from the middle of the world)

        // what each type said
        const ScatterItem& stones = s.items[0];
        const ScatterItem& pines = s.items[1];
        const float across = terrains[n].sx;
        CHECK(stones.name == "Stones" && stones.variants[0].shape == "rock" && stones.density == 0.0f && stones.sink == 0.0f && stones.lean == 0.7f && stones.castsShadows);
        CHECK(stones.viewDistance == 220.0f && std::fabs(stones.spacing - 3.0f * across) < 1e-3f && std::fabs(stones.maxScale - 1.5f * across) < 1e-3f);
        CHECK(stones.rules.size() == 1 && stones.rules[0].Get("most") == 50.0f);
        CHECK(pines.name == "Pines" && !pines.castsShadows && pines.rules.size() == 4);
        for (const ScatterRule& rule : pines.rules)
            if (std::string(rule.type->key) == "height")
                CHECK(std::fabs(rule.Get("lowest") - (terrains[n].y + terrains[n].sy * 1.0f)) < 1e-3f && std::fabs(rule.Get("highest") - (terrains[n].y + terrains[n].sy * 40.0f)) < 1e-3f);
        CHECK(pines.variants[0].materials.size() == 2 && !pines.variants[0].materials[0] && pines.variants[0].materials[1]
              && std::fabs(pines.variants[0].materials[1]->GetProperties().diffuseColor.x - 0.9f) < 1e-3f);
    }

    // loaded again it gets the same ids; and it is not changed twice: saved, it is a scene of today
    Scene twin;
    CHECK(SceneSerializer::Load(text, twin, p.bridge).ok && twin.FindByUuid(scene.GetUuid(scatters[0])).IsValid() && twin.FindByUuid(scene.GetUuid(scatters[1])).IsValid());
    const auto saved = SceneSerializer::Save(scene, p.bridge);
    CHECK(saved.warnings.empty() && saved.text.find("\"version\": 2") != std::string::npos && saved.text.find("\"foliage\"") == std::string::npos);
    Scene again;
    const auto r2 = SceneSerializer::Load(saved.text, again, p.bridge);
    CHECK(r2.ok && r2.warnings.empty() && r2.entities == 4);
    Settle(again);
    for (Entity e : scatters)
    {
        Entity o = again.FindByUuid(scene.GetUuid(e));
        CHECK(o.IsValid() && o.Get<ScatterComponent>().planted == e.Get<ScatterComponent>().planted);
        const std::vector<Seen> a = All(e), b = o ? All(o) : std::vector<Seen>();
        CHECK(a.size() == b.size() && !a.empty());
        float worst = 0.0f;
        for (size_t i = 0; i < a.size() && i < b.size(); ++i) worst = a[i].id == b[i].id ? std::max(worst, Off(a[i].world, b[i].world)) : FLT_MAX;
        CHECK(worst == 0.0f);
    }
    CHECK(SceneSerializer::Save(again, p.bridge).text == saved.text);

    // The .terrain file keeps the older plants for another scene that has them still, also once the ground is sculpted
    Entity terrain = scene.FindByUuid(Uuid{ 0xA1 });
    CHECK(TerrainEditing::MakeSculptable(scene, terrain));
    CHECK(terrain.Get<TerrainComponent>().foliage && terrain.Get<TerrainComponent>().foliage->SameAs(plants[0]));
}

// Joined terrains with the same types are one Scatter, and its materials may be separate objects that say the same.
static void TestJoinedTerrainsShareOne()
{
    Project p;
    FoliageMap plants[3];
    std::shared_ptr<Heightfield> ground[3];
    for (int i = 0; i < 3; ++i) PutGround(0xF011 + i, 10 + i, plants[i], ground[i], 500);
    std::vector<OldTerrain> terrains{ { 0xB1, 0, 0, 0, 1, 1, 1, 0, 0, {} }, { 0xB2, 128, 0, 0, 1, 1, 1, 0, 1, {} }, { 0xB3, 256, 0, 0, 1, 1, 1, 0, 0, {} } };
    std::string text = OldScene(terrains, 0xF011);
    {
        Scene scene;
        CHECK(SceneSerializer::Load(text, scene, p.bridge).ok);
        Settle(scene);
        size_t count = 0;
        Entity e = TheScatter(scene, &count);
        CHECK(count == 1);
        if (!e) return;
        CHECK(e.Get<NameComponent>().name == "Foliage" && e.Get<ScatterComponent>().surfaces.size() == 3 && e.Runtime<ScatterComponent>().Count() == plants[0].Count() + plants[1].Count() + plants[2].Count() - 3);
    }
    // the last one's stones are another size: a Scatter of its own
    const size_t at = text.rfind("\"spacing\": 3, \"minScale\": 0.5");
    CHECK(at != std::string::npos);
    text.replace(at, std::strlen("\"spacing\": 3"), "\"spacing\": 4");
    Scene scene;
    CHECK(SceneSerializer::Load(text, scene, p.bridge).ok);
    size_t count = 0;
    TheScatter(scene, &count);
    CHECK(count == 2);
}

// Scenes older still: four kinds, by number. And what has nothing to keep gets no Scatter.
static void TestOldestForms()
{
    Project p;
    FoliageMap plants;
    std::shared_ptr<Heightfield> ground;
    PutGround(0xF021, 5, plants, ground, 200);
    const auto scene = [&](const std::string& terrain, int version = 1)
    { return R"({ "format": "dxengine.scene", "version": )" + std::to_string(version) + R"(, "entities": [ { "id": "00000000000000c1", "name": "old", "terrain": )" + terrain + " } ] }"; };
    const std::string data = R"({ "source": "data", "columns": 129, "rows": 129, "spacing": 1, "dataId": "000000000000f021", "revision": 1)";
    const std::string bare = R"({ "source": "noise", "columns": 33, "rows": 33, "spacing": 1, "amplitude": 0)";
    const std::string kinds = R"(, "foliage": [ { "kind": 1, "spacing": 7, "minScale": 0.5, "maxScale": 2, "maxSlope": 20, "viewDistance": 900, "castsShadows": false }, { "kind": 9 } ])";
    size_t count = 0;

    Scene planted;
    auto r = SceneSerializer::Load(scene(data + "}"), planted, p.bridge);
    CHECK(r.ok && r.warnings.empty());
    Settle(planted);
    Entity e = TheScatter(planted, &count);
    CHECK(count == 1 && e && e.Get<ScatterComponent>().items.size() == 4 && e.Runtime<ScatterComponent>().Count() == plants.Count() - 1);

    Scene ruled;                                             // no plants, but a rule somebody changed
    r = SceneSerializer::Load(scene(bare + kinds + "}"), ruled, p.bridge);
    CHECK(r.ok && r.warnings.size() == 1);                   // (there is no kind 9)
    e = TheScatter(ruled, &count);
    CHECK(count == 1);
    if (e)
    {
        const ScatterItem& pine = e.Get<ScatterComponent>().items[1];
        CHECK(pine.name == "Pine" && pine.spacing == 7.0f && pine.minScale == 0.5f && pine.maxScale == 2.0f && pine.viewDistance == 900.0f && !pine.castsShadows && pine.rules[0].Get("most") == 20.0f);
        CHECK(e.Runtime<ScatterComponent>().Count() == 0);
    }
    Scene empty;
    CHECK(SceneSerializer::Load(scene(bare + "}"), empty, p.bridge).ok);
    TheScatter(empty, &count);
    CHECK(count == 0);
    Scene today;                                             // a scene of today whose ground's file still has the older plants
    CHECK(SceneSerializer::Load(scene(data + "}", 2), today, p.bridge).ok);
    TheScatter(today, &count);
    CHECK(count == 0);
}

// ---------------------------------------------------------------- the list itself
static void TestTheList()
{
    ScatterPlanted a(3, Uuid{ 7 });
    CHECK(a.Empty() && !a.Add({ NAN, 0, 0, 1 }) && !a.Add({ 0, 0, 0, 0 }) && a.Empty());
    for (int i = 0; i < 500; ++i) CHECK(a.Add({ static_cast<float>(i % 50) * 3.0f - 70.0f, static_cast<float>(i / 50) * 9.0f, 0.1f * i, 1.0f + 0.001f * i }));
    CHECK(a.Count() == 500 && a.Find(1) && a.Find(500) && !a.Find(501) && a.Find(250)->scale == 1.0f + 0.001f * 249);

    ScatterPlanted b = a;
    CHECK(a == b);
    CHECK(b.Change(-10, -10, 10, 10, [](ScatterPlant&) { return true; }) == 0 && a == b);      // nothing done: the same version
    const size_t moved = b.Change([](ScatterPlant& p) { p.x += 100.0f; p.number = 9999; return true; });
    CHECK(moved == 500 && b.Count() == 500 && !(a == b) && b.Find(1)->x == a.Find(1)->x + 100.0f && a.Find(1)->x == -70.0f);
    for (const auto& [key, tile] : b.GetTiles()) for (const ScatterPlant& p : *tile) CHECK(ScatterPlanted::KeyOf(p.x, p.z) == key);
    CHECK(b.Change([](ScatterPlant& p) { p.x -= 100.0f; return p.number % 2 == 0; }) == 500 && b.Count() == 250);
    // a number is never given twice
    CHECK(b.Add({ 0, 0, 0, 1 }) && b.Find(501));

    ScatterPlanted c(3, Uuid{ 7 });
    CHECK(c.Unpack(b.Pack()) && c == b && c.Add({ 1, 1, 0, 1 }) && c.Find(502));
    std::vector<uint32_t> cut = a.Pack();
    cut.resize(cut.size() - 7);
    CHECK(!c.Unpack(cut) && c.Count() == 498);
    CHECK(!c.Unpack({}) && c.Empty() && !c.Unpack({ 5, 0xFFFFFFFFu }) && c.Empty());
    std::vector<uint32_t> twice = a.Pack();
    twice[6] = twice[11];                                    // two with one number
    CHECK(!c.Unpack(twice) && c.Count() == 500);
    std::set<uint32_t> numbers;
    for (const auto& [key, tile] : c.GetTiles()) for (const ScatterPlant& p : *tile) numbers.insert(p.number);
    CHECK(numbers.size() == 500);

    ScatterPlanted d;
    CHECK(ScatterPlanted::Kept(a.Keep(), d) && d == a && !ScatterPlanted::Kept(~0ull, d));
}

// ---------------------------------------------------------------- working with them
struct Field
{
    Scene scene;
    Entity ground, e;
    ScatterComponent& S() { return e.Get<ScatterComponent>(); }
    uint32_t Item() { return S().items[0].id; }
    Uuid Ground() { return scene.GetUuid(ground); }

    explicit Field(float density = 0.0f)
    {
        ground = SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
        e = scene.CreateEntity("Scatter");
        ScatterComponent& s = e.Add<ScatterComponent>();
        s.surfaces = { scene.GetUuid(ground) };
        ScatterItem item;
        item.name = "Stone";
        item.spacing = 4.0f;
        item.density = density;
        s.AddItem(item);
        ScatterPlanted& planted = *s.PlantedOf(s.items[0].id, scene.GetUuid(ground), true);
        for (int i = 0; i < 20; ++i) for (int k = 0; k < 20; ++k) planted.Add({ i * 6.0f - 57.0f, k * 6.0f - 57.0f, 0.3f * i, 0.8f + 0.02f * k });
        Settle(scene);
    }
    size_t Rules() { size_t n = 0; for (const Seen& s : All(e)) n += !ScatterPlanted::IsId(s.id); return n; }
};

static void TestTheRulesLeaveThemRoom()
{
    Field f;
    CHECK(f.e.Runtime<ScatterComponent>().Count() == 400 && f.Rules() == 0);
    const size_t made = f.e.Runtime<ScatterComponent>().placed->tilesMade;
    CHECK(made > 0);

    // filled up by the rules: those keep off the planted, which do not move
    f.S().items[0].density = 1.0f;
    Settle(f.scene);
    const std::vector<Seen> all = All(f.e);
    size_t planted = 0;
    float least = FLT_MAX;
    for (const Seen& a : all)
    {
        if (!ScatterPlanted::IsId(a.id)) continue;
        ++planted;
        for (const Seen& b : all)
            if (!ScatterPlanted::IsId(b.id)) least = std::min(least, std::hypot(a.world._41 - b.world._41, a.world._43 - b.world._43));
    }
    CHECK(planted == 400 && f.Rules() > 0 && least >= 3.99f);

    // one taken away gives its room back, and only the tiles about it are worked out again
    f.S().planted[0].Change(-57.5f, -57.5f, -56.5f, -56.5f, [](ScatterPlant& p) { return !(p.x == -57.0f && p.z == -57.0f); });
    Settle(f.scene);
    CHECK(f.e.Runtime<ScatterComponent>().placed->tilesMade <= 5 && f.e.Runtime<ScatterComponent>().placed->tilesMade > 0);

    // they follow the ground, and only where it changed
    Heightfield& ground = *f.ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 90; r < 100; ++r) for (uint32_t c = 90; c < 100; ++c) SetHeight(ground, c, r, 5.0f);
    Settle(f.scene);
    size_t lifted = 0;
    for (const Seen& s : All(f.e)) if (ScatterPlanted::IsId(s.id)) { lifted += s.world._42 > 1.0f; CHECK(std::fabs(s.world._42 - ground.HeightAt(s.world._41, s.world._43)) < 1e-3f); }
    CHECK(lifted > 0 && f.e.Runtime<ScatterComponent>().placed->tilesMade < f.e.Runtime<ScatterComponent>().placed->tilesKept);

    // a rule about others counts them too
    ScatterItem moss;
    moss.name = "Moss";
    moss.spacing = 1.0f;
    moss.rules = { ScatterRule::Make("follow", { { "useLeast", 0.0f }, { "most", 1.5f }, { "fade", 0.0f } }) };
    moss.rules[0].items = { f.Item() };
    f.S().items[0].density = 0.0f;
    const uint32_t mossId = f.S().AddItem(moss)->id;
    Settle(f.scene);
    CHECK(f.e.Runtime<ScatterComponent>().Count(mossId) > 100);
}

static void TestOneByHand()
{
    Field f;
    // clicked from above, moved, and put back
    const Ray down(XMVectorSet(-57.0f, 20.0f, -57.0f, 1), XMVectorSet(0, -1, 0, 0));
    ScatterEditing::Hit hit = ScatterEditing::Raycast(f.scene, down, FLT_MAX, {}, true);
    CHECK(hit && ScatterPlanted::IsId(hit.thing.id) && hit.thing.edit == 0);
    if (!hit) return;
    ScatterThing thing = hit.thing;
    ScatterEditing::Standing was, now;
    CHECK(ScatterEditing::Find(f.e, thing, was) && !was.byHand);
    XMFLOAT4X4 to = was.world;
    to._41 += 3.0f; to._42 += 2.0f;
    CHECK(ScatterEditing::Place(f.e, thing, to) && thing.edit != 0 && f.S().edits.size() == 1);
    Settle(f.scene);
    CHECK(f.e.Runtime<ScatterComponent>().Count() == 400 && ScatterEditing::Find(f.e, thing, now) && now.byHand && Off(now.world, to) < 1e-3f);
    size_t there = 0;
    for (const Seen& s : All(f.e)) there += Off(s.world, to) < 1e-3f;
    CHECK(there == 1);
    CHECK(ScatterEditing::Reset(f.S(), thing));
    Settle(f.scene);
    thing.edit = 0;
    CHECK(ScatterEditing::Find(f.e, thing, now) && Off(now.world, was.world) < 1e-6f && f.e.Runtime<ScatterComponent>().Count() == 400);

    // taken away: gone, nothing remembers it, whether it was changed before or not
    CHECK(ScatterEditing::Place(f.e, thing, to) && ScatterEditing::Remove(f.e, thing) && f.S().edits.empty() && f.S().planted[0].Count() == 399);
    CHECK(!ScatterEditing::Find(f.e, thing, now) && !ScatterEditing::Remove(f.e, thing));
    Settle(f.scene);
    CHECK(f.e.Runtime<ScatterComponent>().Count() == 399);

    // the item goes: so do they
    f.S().RemoveItem(0);
    CHECK(f.S().planted.empty());
}

static void TestTheBrush()
{
    Field f;
    const uint32_t items[]{ f.Item() };
    ScatterThing thing = ScatterEditing::Raycast(f.scene, Ray(XMVectorSet(-57.0f, 20.0f, -57.0f, 1), XMVectorSet(0, -1, 0, 0)), FLT_MAX, {}, true).thing;
    ScatterEditing::Standing at;
    CHECK(ScatterEditing::Find(f.e, thing, at));
    at.world._41 = 0.0f; at.world._43 = 0.0f;                // one from far away, put under the brush
    CHECK(ScatterEditing::Place(f.e, thing, at.world));
    Settle(f.scene);
    ScatterPainting::Dab dab;
    dab.point = { 0, 0, 0 };
    dab.radius = 13.0f;
    dab.hardness = 1.0f;
    dab.tool = ScatterPainting::Tool::Erase;
    CHECK(ScatterPainting::Apply(f.e, items, dab));
    Settle(f.scene);
    CHECK(f.S().edits.empty() && f.S().planted[0].Count() < 400 && f.S().planted[0].Count() > 370);
    for (const Seen& s : All(f.e)) CHECK(std::hypot(s.world._41, s.world._43) > 12.0f);
    const size_t left = f.S().planted[0].Count();

    // painting puts new ones where there is room; the planted stay
    dab.tool = ScatterPainting::Tool::Clear;
    ScatterPainting::Apply(f.e, items, dab);
    dab.tool = ScatterPainting::Tool::Paint;
    CHECK(ScatterPainting::Apply(f.e, items, dab));
    Settle(f.scene);
    CHECK(f.Rules() > 5 && f.S().planted[0].Count() == left);
}

static void TestUndo()
{
    Project p;
    Field f;
    SceneSnapshot snapshot;
    CHECK(snapshot.Take(f.scene, p.bridge).ok);
    CHECK(snapshot.Text().find("things") == std::string::npos && snapshot.Text().find("kept") != std::string::npos);      // only named
    const std::string file = SceneSerializer::Save(f.scene, p.bridge).text;
    CHECK(file.find("things") != std::string::npos && file.find("kept") == std::string::npos);
    const Uuid id = f.scene.GetUuid(f.e);
    const std::vector<Seen> was = All(f.e);

    f.S().planted[0].Change([](ScatterPlant& o) { o.scale *= 2.0f; return o.x > 0.0f; });
    Settle(f.scene);
    CHECK(f.e.Runtime<ScatterComponent>().Count() == 200);
    CHECK(snapshot.Restore(f.scene, p.bridge).ok);
    f.e = f.scene.FindByUuid(id);
    CHECK(f.S().planted[0].Count() == 400);
    Settle(f.scene);
    const std::vector<Seen> back = All(f.e);
    CHECK(back.size() == was.size());
    for (size_t i = 0; i < back.size() && i < was.size(); ++i) CHECK(back[i].id == was[i].id && Off(back[i].world, was[i].world) == 0.0f);

    // nothing changed: nothing is worked out again
    CHECK(snapshot.Take(f.scene, p.bridge).ok && snapshot.Restore(f.scene, p.bridge).ok);
    f.e = f.scene.FindByUuid(id);
    Settle(f.scene);
    CHECK(f.e.Runtime<ScatterComponent>().Count() == 400 && f.e.Runtime<ScatterComponent>().placed->tilesMade == 0);
}

// ---------------------------------------------------------------- materials of an item's own
static void TestMaterials()
{
    Project p;
    Field f;
    const FoliageModel* model = f.S().items[0].ModelOf(0, f.e.Runtime<ScatterComponent>().shapes.get());
    CHECK(model && !model->materials.empty());
    if (!model) return;
    std::shared_ptr<Material> red = MaterialFactory::CreateOverride(model->materials[0]);
    red->SetDiffuseColor({ 1, 0, 0, 1 });
    f.S().items[0].variants[0].materials = { red };

    const auto saved = SceneSerializer::Save(f.scene, p.bridge);
    Scene again;
    const auto r = SceneSerializer::Load(saved.text, again, p.bridge);
    CHECK(saved.warnings.empty() && r.ok && r.warnings.empty());
    const ScatterVariant& back = again.FindByUuid(f.scene.GetUuid(f.e)).Get<ScatterComponent>().items[0].variants[0];
    CHECK(back.materials.size() == 1 && back.materials[0] && back.materials[0]->GetProperties().diffuseColor.y == 0.0f);

    // a copy has its own, and so has what a preset gives
    Entity copy = f.scene.CreateEntity("copy");
    ComponentRegistry::Get().CopyComponents(f.scene, f.e.Id(), f.scene, copy.Id());
    const auto& own = copy.Get<ScatterComponent>().items[0].variants[0].materials;
    CHECK(own.size() == 1 && own[0] && own[0] != red && own[0]->GetProperties().diffuseColor.y == 0.0f);
    const ScatterPreset::Written written = ScatterPreset::ToText(f.S(), p.bridge);
    const ScatterPreset::Read read = ScatterPreset::FromText(p.bridge, written.text);
    CHECK(written.warnings.empty() && read.ok && read.items.size() == 1 && read.items[0].variants[0].materials.size() == 1);
    CHECK(read.ok && read.items[0].variants[0].materials[0] && read.items[0].variants[0].materials[0]->GetProperties().diffuseColor.y == 0.0f);
}

int main()
{
    UseBuiltinComponents();
    struct { const char* name; void (*run)(); } tests[] = {
        { "old foliage becomes a Scatter", TestOldFoliageBecomesAScatter }, { "joined terrains share one", TestJoinedTerrainsShareOne }, { "the oldest forms", TestOldestForms },
        { "the list", TestTheList }, { "the rules leave them room", TestTheRulesLeaveThemRoom }, { "one by hand", TestOneByHand }, { "the brush", TestTheBrush },
        { "undo", TestUndo }, { "materials", TestMaterials } };
    for (const auto& t : tests) { std::printf("%s\n", t.name); std::fflush(stdout); t.run(); }
    std::printf(g_failed ? "%d check(s) FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
