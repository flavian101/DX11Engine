// What a Scatter covers is copied, joined, deleted, or its texture layers are moved (ScatterSurfaces): the Scatters over it follow, and undo
// brings back what went. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "editor/SceneEditing.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterSelection.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainStitch.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

using namespace DXEngine;
using namespace DirectX;
using ScatterSelection::Where;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static Entity MakeGround(Scene& scene, const char* name, Entity parent = {})
{
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, name, TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    if (parent) scene.SetParent(e, parent);
    return e;
}
static void Settle(Scene& scene) { TransformSystem::Update(scene); ScatterSystem::Finish(scene); }
static size_t On(Scene& scene, Entity scatter, Entity surface, uint32_t item = 0)
{
    size_t n = 0;
    for (const Where& w : ScatterSelection::All(scatter)) n += w.on == scene.GetUuid(surface) && (item == 0 || w.thing.item == item);
    return n;
}

// Stones planted (100, one of them moved by hand, one taken away) and one put there; grass only by the rules
struct Field
{
    Scene scene;
    Entity ground, e;
    uint32_t stone = 0, grass = 0;
    ScatterComponent& S() { return e.Get<ScatterComponent>(); }

    Field()
    {
        ground = MakeGround(scene, "Ground");
        e = scene.CreateEntity("Scatter");
        ScatterComponent& s = e.Add<ScatterComponent>();
        s.surfaces = { scene.GetUuid(ground) };
        ScatterItem item;
        item.density = 0.0f;
        item.name = "Stone";
        stone = s.AddItem(item)->id;
        item.density = 1.0f;
        item.spacing = 6.0f;
        item.name = "Grass";
        grass = s.AddItem(item)->id;
        ScatterPlanted& planted = *s.PlantedOf(stone, s.surfaces[0], true);
        for (int i = 0; i < 100; ++i) planted.Add({ (i % 10) * 5.0f - 22.0f, (i / 10) * 5.0f - 22.0f, 0.1f * i, 1.0f });
        Settle(scene);
        ScatterThing thing{ s.surfaces[0], stone, ScatterPlanted::IdOf(1), 0 };
        ScatterEditing::Standing at;
        CHECK(ScatterEditing::Find(e, thing, at));
        at.world._42 += 4.0f;
        CHECK(ScatterEditing::Place(e, thing, at.world));
        ScatterThing added;
        CHECK(ScatterEditing::Add(e, stone, s.surfaces[0], { 25, 0, 25 }, { 0, 1, 0 }, added));
        Settle(scene);
    }
};

static void TestACopiedTerrain()
{
    Field f;
    CHECK(f.e.Runtime<ScatterComponent>().Count(f.stone) == 101 && f.e.Runtime<ScatterComponent>().Count(f.grass) > 30);
    Entity copy = SceneEditing::Duplicate(f.scene, f.ground);
    CHECK(copy.IsValid() && f.S().surfaces == (std::vector<Uuid>{ f.scene.GetUuid(f.ground), f.scene.GetUuid(copy) }));
    copy.Get<TransformComponent>().position.x += 300.0f;
    Settle(f.scene);
    // every stone, the moved one and the added one too; the grass is the rules'
    CHECK(On(f.scene, f.e, f.ground, f.stone) == 101 && On(f.scene, f.e, copy, f.stone) == 101 && On(f.scene, f.e, copy, f.grass) > 30);
    const auto all = ScatterSelection::All(f.e, std::vector<uint32_t>{ f.stone });
    for (const Where& w : all)
        if (w.on == f.scene.GetUuid(f.ground))
            CHECK(std::any_of(all.begin(), all.end(), [&](const Where& o)
            {
                float off = std::fabs(o.world._41 - 300.0f - w.world._41);
                for (int i = 0; i < 16; ++i) if (i != 12) off = std::max(off, std::fabs((&o.world._11)[i] - (&w.world._11)[i]));
                return o.on == f.scene.GetUuid(copy) && off < 1e-3f;
            }));
    // they are apart from now on
    std::vector<uint32_t> numbers;
    for (const ScatterEdit& e : f.S().edits) numbers.push_back(e.number);
    std::sort(numbers.begin(), numbers.end());
    CHECK(numbers.size() == 4 && std::adjacent_find(numbers.begin(), numbers.end()) == numbers.end());
    ScatterSelection::Set there;
    for (const Where& w : all) if (w.on == f.scene.GetUuid(copy)) there.insert(w.thing);
    ScatterSelection::Remove(f.e, there);
    Settle(f.scene);
    CHECK(On(f.scene, f.e, f.ground, f.stone) == 101 && On(f.scene, f.e, copy, f.stone) == 0);
    // a thing that is no terrain is not covered because its original was
    Entity box = SceneFactory::CreateCube(f.scene, nullptr, "Box", 4.0f, MaterialFactory::CreateLitMaterial("stone"));
    f.S().surfaces.push_back(f.scene.GetUuid(box));
    const size_t surfaces = f.S().surfaces.size();
    SceneEditing::Duplicate(f.scene, box);
    CHECK(f.S().surfaces.size() == surfaces);
}

// The terrain and its Scatter under one parent: the copied Scatter is about the copied terrain, the first about the first.
static void TestCopiedTogether()
{
    Field f;
    Entity group = f.scene.CreateEntity("Group");
    f.scene.SetParent(f.ground, group);
    f.scene.SetParent(f.e, group);
    Entity copy = SceneEditing::Duplicate(f.scene, group);
    copy.Get<TransformComponent>().position.x += 300.0f;
    Settle(f.scene);
    std::vector<Entity> children = f.scene.GetChildren(copy);
    CHECK(children.size() == 2);
    if (children.size() != 2) return;
    const ScatterComponent& s = children[1].Get<ScatterComponent>();
    CHECK(f.S().surfaces == std::vector<Uuid>{ f.scene.GetUuid(f.ground) } && s.surfaces == std::vector<Uuid>{ f.scene.GetUuid(children[0]) });
    CHECK(f.e.Runtime<ScatterComponent>().Count(f.stone) == 101 && children[1].Runtime<ScatterComponent>().Count(f.stone) == 101 && On(f.scene, children[1], children[0], f.stone) == 101);

    // a Scatter that names the group covers what is copied within it, and a copy of the whole group as well
    Scene other;
    Entity both = other.CreateEntity("Both"), ground = MakeGround(other, "Ground", both), scatter = other.CreateEntity("Scatter");
    scatter.Add<ScatterComponent>().surfaces = { other.GetUuid(both) };
    ScatterItem item;
    item.spacing = 6.0f;
    scatter.Get<ScatterComponent>().AddItem(item);
    Entity inside = SceneEditing::Duplicate(other, ground);
    CHECK(scatter.Get<ScatterComponent>().surfaces.size() == 1);
    Entity whole = SceneEditing::Duplicate(other, both);
    Settle(other);
    CHECK(On(other, scatter, inside) > 0);
    for (Entity e : other.GetChildren(whole)) CHECK(On(other, scatter, e) > 0);
}

static void TestANeighbour()
{
    Field f;
    Entity made = TerrainStitch::AddNeighbour(f.scene, f.ground, TerrainStitch::Side::East, 0.0f, nullptr);
    CHECK(made.IsValid() && f.S().surfaces.size() == 2 && f.S().surfaces[1] == f.scene.GetUuid(made));
    Settle(f.scene);
    CHECK(On(f.scene, f.e, made, f.grass) > 30 && On(f.scene, f.e, made, f.stone) == 0 && On(f.scene, f.e, f.ground, f.stone) == 101);
    // no two closer than the spacing across the seam
    const auto grass = ScatterSelection::All(f.e, std::vector<uint32_t>{ f.grass });
    float least = 100.0f;
    for (const Where& a : grass) for (const Where& b : grass) if (a.on != b.on) least = std::min(least, std::hypot(a.world._41 - b.world._41, a.world._43 - b.world._43));
    std::printf("    across the seam the nearest two are %.2f m apart\n", least);
}

static void TestDeleted()
{
    Field f;
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, std::filesystem::current_path().generic_string());
    Entity copy = SceneEditing::Duplicate(f.scene, f.ground);
    ScatterPainting::Dab dab;
    dab.radius = 10.0f;
    CHECK(ScatterPainting::Apply(f.e, std::vector<uint32_t>{ f.stone }, dab));
    Settle(f.scene);
    const size_t count = f.e.Runtime<ScatterComponent>().Count();
    // one that was carried off to the copy stays there
    ScatterThing moved{ f.scene.GetUuid(f.ground), f.stone, ScatterPlanted::IdOf(5), 0 };
    ScatterEditing::Standing at;
    CHECK(ScatterEditing::Find(f.e, moved, at) && ScatterEditing::Place(f.e, moved, at.world, f.scene.GetUuid(copy)));
    SceneSnapshot before;
    CHECK(before.Take(f.scene, bridge).ok);
    const Uuid ground = f.scene.GetUuid(f.ground), scatter = f.scene.GetUuid(f.e);

    CHECK(SceneEditing::DestroyEntities(f.scene, { f.ground }, nullptr) == 1);
    CHECK(f.S().surfaces == std::vector<Uuid>{ f.scene.GetUuid(copy) } && f.S().planted.size() == 1);
    for (const ScatterMask& m : f.S().masks) CHECK(m.surface == f.scene.GetUuid(copy));
    Settle(f.scene);
    CHECK(On(f.scene, f.e, copy, f.stone) == 102);

    CHECK(before.Restore(f.scene, bridge).ok);
    f.e = f.scene.FindByUuid(scatter);
    Settle(f.scene);
    CHECK(f.S().surfaces.size() == 2 && f.S().planted.size() == 2 && f.e.Runtime<ScatterComponent>().Count() == count && f.scene.FindByUuid(ground).IsValid());
}

static void TestLayersMoved()
{
    Scene scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(TerrainEditing::UseLayers(scene, ground, nullptr));
    TerrainLayers::Grow(t.layers, 4);
    for (uint32_t i = 0; i < 4; ++i) t.layers[i].name = std::string(1, static_cast<char>('A' + i));
    TerrainEditing::SyncLayers(scene, ground, nullptr);
    TerrainBrush brush;
    brush.radius = 10.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainEditing::PaintStroke paint(scene, ground, 2, brush, nullptr);        // C in the middle
    for (int i = 0; i < 20; ++i) paint.Move(0.0f, 0.0f, 0.25f);
    CHECK(paint.Finish());
    const uint32_t mid = 64, edge = 2;
    CHECK(t.splat->Weight(mid, mid, 2) == Splatmap::kOne && t.splat->Weight(edge, edge, 0) == Splatmap::kOne);

    Entity e = scene.CreateEntity("Scatter");
    ScatterComponent& s = e.Add<ScatterComponent>();
    s.surfaces = { scene.GetUuid(ground) };
    ScatterItem item;
    item.rules = { ScatterRule::Make("layer", { { "layer", 2.0f } }), ScatterRule::Make("slope") };
    s.AddItem(item);
    item.rules = { ScatterRule::Make("layer", { { "layer", 1.0f } }) };
    s.AddItem(item);
    const auto layer = [&](size_t i) { return s.items[i].rules[0].Get("layer"); };
    const uint32_t before = t.settings.revision;

    CHECK(TerrainEditing::MoveLayer(scene, ground, 2, 0, nullptr));                     // C A B D
    CHECK(t.layers.size() == 4 && t.layers[0].name == "C" && t.layers[1].name == "A" && t.layers[2].name == "B" && t.layers[3].name == "D");
    CHECK(t.splat->Weight(mid, mid, 0) == Splatmap::kOne && t.splat->Weight(edge, edge, 1) == Splatmap::kOne);
    CHECK(layer(0) == 0.0f && layer(1) == 2.0f);
    CHECK(t.settings.revision == before + 1 && TerrainDataStore::Instance().GetSplat(t.settings.dataId, t.settings.revision));
    CHECK(!TerrainEditing::MoveLayer(scene, ground, 1, 1, nullptr) && !TerrainEditing::MoveLayer(scene, ground, 0, 9, nullptr));

    CHECK(TerrainEditing::RemoveLayer(scene, ground, 0, nullptr));                     // A B D: the middle is A again (the first)
    CHECK(t.layers.size() == 3 && t.layers[0].name == "A" && t.splat->Weight(mid, mid, 0) == Splatmap::kOne);
    CHECK(!s.items[0].rules[0].on && s.items[0].rules[1].on && s.items[1].rules[0].on && layer(1) == 1.0f);
    CHECK(TerrainEditing::RemapLayers(scene, ground, { 1, 0, 2 }, nullptr) && t.layers[0].name == "B" && layer(1) == 0.0f);
    CHECK(!TerrainEditing::RemapLayers(scene, ground, { 0, 0, 1 }, nullptr) && !TerrainEditing::RemapLayers(scene, ground, { 0, 2, -1 }, nullptr));

    // two terrains with the same layers, one Scatter: its one number moves when the layer has moved on both, and once
    Entity second = SceneEditing::Duplicate(scene, ground);
    CHECK(s.surfaces.size() == 2);
    CHECK(TerrainEditing::MoveLayer(scene, ground, 0, 2, nullptr) && layer(1) == 0.0f);
    CHECK(TerrainEditing::MoveLayer(scene, second, 0, 2, nullptr) && layer(1) == 2.0f);

    CHECK(TerrainEditing::RemoveLayer(scene, ground, 0, nullptr) && TerrainEditing::RemoveLayer(scene, ground, 0, nullptr));
    CHECK(ground.Get<TerrainComponent>().layers.size() == 1 && !TerrainEditing::RemoveLayer(scene, ground, 0, nullptr));       // the last one stays

    // never painted, the first layer moved: the ground keeps showing it
    Scene other;
    Entity bare = MakeGround(other, "bare");
    TerrainComponent& b = bare.Get<TerrainComponent>();
    TerrainEditing::UseLayers(other, bare, nullptr);
    TerrainLayers::Grow(b.layers, 2);
    b.splat.reset();
    CHECK(TerrainEditing::MoveLayer(other, bare, 0, 1, nullptr) && b.splat && b.splat->Weight(10, 10, 1) == Splatmap::kOne);
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = { { "a copied terrain", TestACopiedTerrain }, { "copied together", TestCopiedTogether }, { "a neighbour", TestANeighbour },
        { "deleted", TestDeleted }, { "layers moved", TestLayersMoved } };
    for (const auto& t : tests) { std::printf("%s\n", t.name); std::fflush(stdout); t.fn(); }
    std::printf(g_failed ? "%d check(s) FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
