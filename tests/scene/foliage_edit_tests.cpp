// Editing the rocks and plants that stand on a terrain already (FoliageEdit, TerrainEditing's hand edits): changing instances found by
// value (moved to another tile, taken away, the map's copies untouched), picking and selecting, one revision per edit and none for an edit
// that changes nothing, placing one, Reapply (a new size and turn, gone where the rule no longer lets it stand) and Replace, at once and
// under a brush (each one once a stroke). No GPU, no window.
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageComponent.h"
#include "scene/foliage/FoliageEdit.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/WorldSystems.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

constexpr uint16_t kRock = 0, kPine = 1, kBush = 2;     // the built-in types UseFoliage gives: rock, pine, bush, grass

// A flat 32 x 32 m terrain (x and z from -16 to 16: four foliage tiles) with the built-in types.
static Entity MakeTerrain(Scene& scene)
{
    TerrainSettings s = TerrainEditing::FlatSettings(33, 33, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    TerrainEditing::UseFoliage(ground);
    return ground;
}

static void Forget(Entity ground) { TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId); }

// Rocks on a 2 m grid from -15 to 15 (256 of them), each turned and sized by its place.
static void PutRocks(Scene& scene, Entity ground)
{
    TerrainEditing::FoliageChange change(scene, ground);
    for (int a = 0; a < 16; ++a)
        for (int b = 0; b < 16; ++b)
            change.Map().Add(FoliageInstance{ -15.0f + 2.0f * a, -15.0f + 2.0f * b, 0.1f * a, 1.0f + 0.01f * b, kRock });
}

static bool Has(const FoliageMap& map, const FoliageInstance& i)
{
    const auto tile = map.GetTiles().find(FoliageMap::KeyOf(i.x, i.z));
    return tile != map.GetTiles().end() && std::find(tile->second->begin(), tile->second->end(), i) != tile->second->end();
}

static void TestChangeByValue()
{
    FoliageMap map;
    const FoliageInstance a{ -10.0f, -10.0f, 0.0f, 1.0f, kRock }, b{ 5.0f, 5.0f, 1.0f, 1.2f, kPine }, c{ 6.0f, 5.0f, 2.0f, 0.9f, kBush };
    map.Add(a); map.Add(b); map.Add(c);
    const FoliageMap before = map;                                         // shares the tiles until one is written

    const FoliageInstance missing{ 1.0f, 1.0f, 0.0f, 1.0f, kRock };
    size_t found = 0;
    const std::vector<FoliageInstance> after = map.Change({ a, missing, b, c }, [&](size_t k, FoliageInstance& i)
    {
        if (k == 0) { i.x = 20.0f; i.z = 20.0f; return true; }             // a moves into another tile
        if (k == 2) { i.scale = 2.0f; return true; }                      // b grows
        return false;                                                      // c goes
    }, &found);
    CHECK(found == 3);
    CHECK(after.size() == 2 && after[0].x == 20.0f && after[0].z == 20.0f && after[1].scale == 2.0f);
    CHECK(map.Count() == 2 && !Has(map, a) && Has(map, after[0]) && Has(map, after[1]) && !Has(map, c));
    CHECK(FoliageMap::KeyOf(20.0f, 20.0f) != FoliageMap::KeyOf(-10.0f, -10.0f));
    CHECK(before.Count() == 3 && Has(before, a) && Has(before, b) && Has(before, c));     // the older version is as it was

    // two equal instances: each value in 'which' matches one of them
    FoliageMap twins;
    twins.Add(a); twins.Add(a);
    twins.Change({ a }, [](size_t, FoliageInstance&) { return false; });
    CHECK(twins.Count() == 1);
}

static void TestPickingAndSelecting()
{
    Scene scene;
    Entity ground = MakeTerrain(scene);
    PutRocks(scene, ground);
    FoliageSystem::Update(scene);                                          // the models: how far one can be picked
    const FoliageComponent& f = ground.Get<FoliageComponent>();
    const FoliageMap& map = *ground.Get<TerrainComponent>().foliage;
    const std::vector<float> reach = FoliageEdit::Reach(f);
    CHECK(reach.size() == f.types.size() && reach[kRock] >= 0.3f && reach[kPine] > reach[kRock]);

    FoliageInstance picked;
    CHECK(FoliageEdit::Pick(map, -14.9f, -14.8f, reach, {}, picked) && picked.x == -15.0f && picked.z == -15.0f);
    CHECK(reach[kRock] < 1.4f && !FoliageEdit::Pick(map, -14.0f, -14.0f, reach, {}, picked));                   // between four: none reaches
    CHECK(!FoliageEdit::Pick(map, -14.9f, -14.8f, reach, { kPine }, picked));                                  // not of the types asked
    CHECK(FoliageEdit::Within(map, 0.0f, 0.0f, 1.5f, {}).size() == 4);     // (-1, -1), (1, -1), (-1, 1), (1, 1)
    CHECK(FoliageEdit::Within(map, 0.0f, 0.0f, 1.5f, { kPine }).empty());
    CHECK(FoliageEdit::OfTypes(map, { kRock }).size() == 256 && FoliageEdit::OfTypes(map, {}).size() == 256);

    FoliageEdit::Set selection;
    for (const FoliageInstance& i : FoliageEdit::Within(map, 0.0f, 0.0f, 1.5f, {})) selection.insert(i);
    selection.insert(FoliageInstance{ 100.0f, 100.0f, 0.0f, 1.0f, kRock });                                   // not there
    CHECK(selection.size() == 5 && FoliageEdit::StillThere(map, selection).size() == 4);
    CHECK(FoliageEdit::Hash{}(FoliageInstance{ 0.0f, 1.0f }) == FoliageEdit::Hash{}(FoliageInstance{ -0.0f, 1.0f }));
    Forget(ground);
}

static void TestOneRevisionAnEdit()
{
    Scene scene;
    Entity ground = MakeTerrain(scene);
    PutRocks(scene, ground);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    const uint32_t revision = t.settings.revision;
    const FoliageMap* map = t.foliage.get();

    {
        TerrainEditing::FoliageChange nothing(scene, ground);              // begun and left as it was: no revision, the same map
        CHECK(nothing.valid());
        CHECK(!nothing.Finish());
    }
    CHECK(t.settings.revision == revision && t.foliage.get() == map);

    const std::vector<FoliageInstance> near = FoliageEdit::Within(*t.foliage, 0.0f, 0.0f, 1.5f, {});
    bool changed = false;
    const std::vector<FoliageInstance> turned = TerrainEditing::EditFoliage(scene, ground, near, [](size_t, FoliageInstance& i) { i.yaw += 1.0f; return true; }, &changed);
    CHECK(changed && turned.size() == 4 && t.settings.revision > revision && t.foliage->Count() == 256);
    CHECK(TerrainDataStore::Instance().Has(t.settings.dataId, t.settings.revision));
    const uint32_t afterTurn = t.settings.revision;

    // the revision before still has them as they were (what undo goes back to)
    CHECK(TerrainDataStore::Instance().Has(t.settings.dataId, revision));
    TerrainEditing::EditFoliage(scene, ground, turned, [](size_t, FoliageInstance&) { return false; }, &changed);
    CHECK(changed && t.foliage->Count() == 252 && t.settings.revision > afterTurn);
    TerrainEditing::EditFoliage(scene, ground, turned, [](size_t, FoliageInstance&) { return false; }, &changed);       // gone already
    CHECK(!changed && t.foliage->Count() == 252);

    // Single: one where nothing of its type stands close; not off the ground, not twice in one place
    FoliageInstance one;
    CHECK(TerrainEditing::PlaceFoliage(scene, ground, kPine, 0.3f, 0.2f, 7, &one));
    const FoliageRule& pine = ground.Get<FoliageComponent>().types[kPine].rule;
    CHECK(one.type == kPine && one.x == 0.3f && one.scale >= pine.minScale && one.scale <= pine.maxScale && t.foliage->Count(kPine) == 1);
    CHECK(!TerrainEditing::PlaceFoliage(scene, ground, kPine, 0.3f, 0.2f, 8));
    CHECK(!TerrainEditing::PlaceFoliage(scene, ground, kPine, 40.0f, 0.0f, 8));
    CHECK(!TerrainEditing::PlaceFoliage(scene, ground, 99, 0.0f, 0.0f, 8));
    Forget(ground);
}

static void TestReapplyAndReplace()
{
    Scene scene;
    Entity ground = MakeTerrain(scene);
    PutRocks(scene, ground);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    FoliageComponent& f = ground.Get<FoliageComponent>();
    FoliageRule& rock = f.types[kRock].rule;
    rock.minScale = 2.0f;                                                   // the rule changed after they were placed
    rock.maxScale = 3.0f;

    FoliageEdit::Reapply sizeOnly;
    sizeOnly.turn = sizeOnly.ground = false;
    bool changed = false;
    const std::vector<FoliageInstance> all = FoliageEdit::OfTypes(*t.foliage, { kRock });
    std::vector<FoliageInstance> after = TerrainEditing::ReapplyFoliage(scene, ground, all, sizeOnly, 3, &changed);
    CHECK(changed && after.size() == 256);
    bool inRange = true, turnKept = true, differ = false;
    for (size_t k = 0; k < after.size(); ++k)
    {
        inRange &= after[k].scale >= 2.0f && after[k].scale <= 3.0f;
        turnKept &= after[k].yaw == all[k].yaw && after[k].x == all[k].x;
        differ |= k > 0 && after[k].scale != after[0].scale;
    }
    CHECK(inRange && turnKept && differ);

    // the ground: a height band they are all out of takes them away
    rock.useMaxHeight = true;
    rock.maxHeight = -5.0f;
    FoliageEdit::Reapply ground_;
    after = TerrainEditing::ReapplyFoliage(scene, ground, FoliageEdit::Within(*t.foliage, 0.0f, 0.0f, 1.5f, {}), ground_, 4, &changed);
    CHECK(changed && after.empty() && t.foliage->Count(kRock) == 252);
    rock.useMaxHeight = false;

    // replace: the same place and turn, the new type's size
    const std::vector<FoliageInstance> some = FoliageEdit::Within(*t.foliage, -15.0f, -15.0f, 2.5f, {});
    after = TerrainEditing::ReplaceFoliage(scene, ground, some, kPine, 5, &changed);
    const FoliageRule& pine = f.types[kPine].rule;
    CHECK(changed && !some.empty() && after.size() == some.size());
    for (size_t k = 0; k < after.size() && k < some.size(); ++k)
        CHECK(after[k].type == kPine && after[k].x == some[k].x && after[k].yaw == some[k].yaw
              && after[k].scale >= pine.minScale && after[k].scale <= pine.maxScale);
    CHECK(t.foliage->Count(kPine) == some.size());
    Forget(ground);
}

static void TestToolStrokes()
{
    Scene scene;
    Entity ground = MakeTerrain(scene);
    PutRocks(scene, ground);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    const uint32_t revision = t.settings.revision;
    TerrainBrush brush;
    brush.radius = 3.5f;

    // Replace: rocks under the brush become bushes, each once; the stroke is one revision
    TerrainEditing::FoliageToolStroke::Settings replace;
    replace.replace = true;
    replace.types = { kRock };
    replace.to = kBush;
    TerrainEditing::FoliageToolStroke stroke(scene, ground, replace, brush);
    CHECK(stroke.valid());
    CHECK(stroke.Move(0.0f, 0.0f, 0.016f));
    const size_t bushes = t.foliage->Count(kBush);
    CHECK(bushes == FoliageEdit::Within(*t.foliage, 0.0f, 0.0f, 3.5f, {}).size() && bushes == 12);
    CHECK(!stroke.Move(0.0f, 0.0f, 0.016f));                                // nothing left there to do
    CHECK(stroke.Move(6.0f, 0.0f, 0.016f) && t.foliage->Count(kBush) > bushes);
    CHECK(t.settings.revision == revision);                                 // not until it ends
    CHECK(stroke.Finish() && t.settings.revision > revision);
    CHECK(t.foliage->Count() == 256);

    // Reapply: each one once a stroke (a second pass over the same place changes nothing)
    TerrainEditing::FoliageToolStroke::Settings again;
    again.types = { kRock };
    again.reapply.ground = false;
    TerrainEditing::FoliageToolStroke reapply(scene, ground, again, brush);
    CHECK(reapply.Move(-10.0f, -10.0f, 0.016f));
    const std::vector<FoliageInstance> once = FoliageEdit::Within(*t.foliage, -10.0f, -10.0f, 3.5f, {});
    CHECK(!reapply.Move(-10.0f, -10.0f, 0.016f));
    CHECK(FoliageEdit::Within(*t.foliage, -10.0f, -10.0f, 3.5f, {}) == once);
    CHECK(reapply.Finish());

    // nothing to work on: not valid
    TerrainEditing::FoliageToolStroke::Settings none;
    none.replace = true;
    none.types = { kBush };
    none.to = kBush;                                                        // (what they would become is left alone)
    CHECK(!TerrainEditing::FoliageToolStroke(scene, ground, none, brush).valid());
    Forget(ground);
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "foliage edit: changed by value",          TestChangeByValue },
        { "foliage edit: picking and selecting",     TestPickingAndSelecting },
        { "foliage edit: one revision an edit",      TestOneRevisionAnEdit },
        { "foliage edit: reapply and replace",       TestReapplyAndReplace },
        { "foliage edit: the tool strokes",          TestToolStrokes },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
