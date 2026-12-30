// Layer rules: the ground's own shape says where rock, sand and snow go; applying them writes the paint the brush writes (undoable,
// paintable over), and the rules are saved with the scene. No GPU.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "scene/Components.h"
#include "scene/terrain/Heightfield.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainRules.h"
#include "resources/material/Material.h"
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// From x = -64: a hollow 3 m deep, flat ground at 0, a 45 degree cliff up 20 m, a plateau on top.
static Heightfield Steps()
{
    Heightfield ground(129, 129, 1.0f);
    for (uint32_t row = 0; row < ground.Rows(); ++row)
        for (uint32_t column = 0; column < ground.Columns(); ++column)
        {
            const float x = ground.SampleX(column);
            ground.At(column, row) = x < -32.0f ? -3.0f : x < 0.0f ? 0.0f : x < 20.0f ? x : 20.0f;
        }
    return ground;
}

static uint32_t Column(float x) { return static_cast<uint32_t>(x + 64.0f); }

static TerrainLayerRules CliffSandSnow(float ragged)
{
    TerrainLayerRules rules;
    rules[2].enabled = true; rules[2].minSlope = 35.0f;
    rules[3].enabled = true; rules[3].maxSlope = 22.0f; rules[3].useMaxHeight = true; rules[3].maxHeight = -1.5f; rules[3].heightFade = 1.0f;
    rules[4].enabled = true; rules[4].maxSlope = 30.0f; rules[4].useMinHeight = true; rules[4].minHeight = 15.0f;
    for (auto& r : rules) r.ragged = ragged;
    return rules;
}

static void TestCoverage()
{
    TerrainLayerRule open;
    CHECK(TerrainRules::Coverage(open, 0.0f, 0.0f, 0.0f) == 1.0f);            // no limit means everywhere, with no soft edge at 0 or 90
    CHECK(TerrainRules::Coverage(open, 90.0f, -500.0f, 0.0f) == 1.0f);

    TerrainLayerRule steep;
    steep.minSlope = 35.0f; steep.slopeFade = 10.0f;
    CHECK(TerrainRules::Coverage(steep, 20.0f, 0.0f, 0.0f) == 0.0f);
    CHECK(TerrainRules::Coverage(steep, 50.0f, 0.0f, 0.0f) == 1.0f);
    CHECK(std::fabs(TerrainRules::Coverage(steep, 35.0f, 0.0f, 0.0f) - 0.5f) < 1e-4f);

    TerrainLayerRule high;
    high.useMinHeight = true; high.minHeight = 10.0f; high.heightFade = 0.0f;
    CHECK(TerrainRules::Coverage(high, 0.0f, 9.9f, 0.0f) == 0.0f && TerrainRules::Coverage(high, 0.0f, 10.0f, 0.0f) == 1.0f);

    // noise moves an edge and nothing else
    high.ragged = 1.0f;
    CHECK(TerrainRules::Coverage(high, 0.0f, 8.0f, 1.0f) == 1.0f && TerrainRules::Coverage(high, 0.0f, 12.0f, -1.0f) == 0.0f);
    CHECK(TerrainRules::Coverage(high, 0.0f, 100.0f, -1.0f) == 1.0f);
}

static void TestTheGroundChoosesTheLayers()
{
    const Heightfield ground = Steps();
    Splatmap splat(ground.Columns(), ground.Rows(), ground.Spacing());
    TerrainRules::Fill(ground, CliffSandSnow(0.0f), splat);

    CHECK(splat.Weight(Column(-48), 64, 3) == Splatmap::kOne);       // the hollow: sand
    CHECK(splat.Weight(Column(-16), 64, 0) == Splatmap::kOne);       // flat ground no rule wants: the first layer
    CHECK(splat.Weight(Column(10), 64, 2) == Splatmap::kOne);        // the cliff: rock
    CHECK(splat.Weight(Column(40), 64, 4) == Splatmap::kOne);        // the plateau: snow
    CHECK(splat.Weight(Column(17), 64, 4) == 0);                     // above the snow line, but too steep to hold it

    // the same ground and rules give the same paint, also with ragged edges, which leave the middle of each region alone
    Splatmap a(ground.Columns(), ground.Rows(), ground.Spacing()), b = a;
    TerrainRules::Fill(ground, CliffSandSnow(0.3f), a);
    TerrainRules::Fill(ground, CliffSandSnow(0.3f), b);
    CHECK(a.SameAs(b));
    CHECK(a.Weight(Column(10), 64, 2) == Splatmap::kOne && a.Weight(Column(40), 64, 4) == Splatmap::kOne);

    // a later layer lies on top of an earlier one, and the first layer's rule is not read
    TerrainLayerRules both;
    both[1].enabled = true; both[2].enabled = true;
    TerrainRules::Fill(ground, both, splat);
    CHECK(splat.Weight(Column(10), 64, 2) == Splatmap::kOne && splat.Weight(Column(10), 64, 1) == 0);
    TerrainLayerRules first;
    first[0].enabled = true;
    CHECK(!TerrainRules::Any(first));
}

static void TestSuggestedRules()
{
    const Heightfield hills = Steps();
    Splatmap splat(hills.Columns(), hills.Rows(), hills.Spacing());
    float lowest = 0.0f, highest = 0.0f;
    hills.RangeIn(0, 0, hills.Columns() - 1, hills.Rows() - 1, lowest, highest);
    TerrainRules::Fill(hills, TerrainRules::Suggested(lowest, highest), splat);
    CHECK(splat.Weight(Column(10), 64, 2) == Splatmap::kOne);       // rock on the cliff

    // a flat ground has no low shore and no snow line yet: nothing changes
    const Heightfield flat(65, 65, 1.0f);
    Splatmap none(65, 65, 1.0f), painted = none;
    TerrainRules::Fill(flat, TerrainRules::Suggested(0.0f, 0.0f), painted);
    CHECK(painted.SameAs(none));
}

static Entity MakeFlatTerrain(Scene& scene)
{
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateTerrainMaterial("ground"));
    TerrainLayers::Grow(e.Get<TerrainComponent>().layers, 5);       // layer 4 is snow
    return e;
}

static void TestApplyingIsOneUndoableStep()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();

    CHECK(!TerrainEditing::ApplyRules(scene, ground, nullptr));               // no rule
    t.layers[4].rule.enabled = true; t.layers[4].rule.useMinHeight = true; t.layers[4].rule.minHeight = 100.0f;
    CHECK(!TerrainEditing::ApplyRules(scene, ground, nullptr));               // a rule that claims nothing here
    CHECK(t.settings.source == TerrainSettings::Source::Noise && !t.splat);   // and the terrain was left alone

    t.layers[4].rule.minHeight = -5.0f;
    CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr));
    CHECK(t.splat && t.splat->Weight(32, 32, 4) == Splatmap::kOne);
    CHECK(t.settings.source == TerrainSettings::Source::Data);
    const uint32_t applied = t.settings.revision;
    CHECK(!TerrainEditing::ApplyRules(scene, ground, nullptr) && t.settings.revision == applied);

    // painted over by hand, then applied again: the hand paint goes, and its revision still has it (that is what Ctrl+Z returns to)
    TerrainBrush brush; brush.radius = 5.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainEditing::PaintStroke stroke(scene, ground, 1, brush, nullptr);
    for (int i = 0; i < 8; ++i) stroke.Move(0.0f, 0.0f, 0.25f);
    CHECK(stroke.Finish());
    const uint32_t painted = t.settings.revision;
    CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr));
    CHECK(t.splat->Weight(32, 32, 4) == Splatmap::kOne && t.settings.revision > painted);
    const auto before = TerrainDataStore::Instance().GetSplat(t.settings.dataId, painted);
    CHECK(before && before->Weight(32, 32, 1) == Splatmap::kOne);
    TerrainDataStore::Instance().Forget(t.settings.dataId);

    Entity plain = scene.CreateEntity("plain");
    CHECK(!TerrainEditing::ApplyRules(scene, plain, nullptr) && !TerrainEditing::ApplyRules(scene, Entity{}, nullptr));
}

static void TestTheRulesCanBeDragged()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(TerrainEditing::PaintFollowsRules(t));                              // nothing painted yet

    t.layers[4].rule.enabled = true; t.layers[4].rule.useMinHeight = true; t.layers[4].rule.minHeight = -5.0f;
    CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr));                 // the drag's first change
    CHECK(t.paintFromRules && TerrainEditing::PaintFollowsRules(t));
    const uint32_t first = t.settings.revision;

    // the rest of the drag writes over that revision: one drag is one version
    t.layers[4].rule.minHeight = 100.0f;
    CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr, true));
    CHECK(t.settings.revision == first && t.splat->IsBlank());
    CHECK(TerrainDataStore::Instance().GetSplat(t.settings.dataId, first)->IsBlank());

    // switching the last rule off takes its paint away again
    t.layers[4].rule.minHeight = -5.0f;
    CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr));
    t.layers[4].rule.enabled = false;
    CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr) && t.splat->IsBlank());

    // painted by hand: the paint no longer follows by itself, until the rules are applied over it on purpose
    TerrainBrush brush; brush.radius = 5.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainEditing::PaintStroke stroke(scene, ground, 1, brush, nullptr);
    for (int i = 0; i < 8; ++i) stroke.Move(0.0f, 0.0f, 0.25f);
    CHECK(stroke.Finish());
    CHECK(!t.paintFromRules && !TerrainEditing::PaintFollowsRules(t));
    CHECK(!TerrainEditing::ApplyRules(scene, ground, nullptr));                // and with no rule on, the hand paint stays
    CHECK(t.splat->Weight(32, 32, 1) == Splatmap::kOne);
    t.layers[4].rule.enabled = true;
    CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr) && TerrainEditing::PaintFollowsRules(t));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestThePaintFollowsSculpting()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    t.layers[4].rule.enabled = true; t.layers[4].rule.useMinHeight = true; t.layers[4].rule.minHeight = 3.0f; t.layers[4].rule.ragged = 0.0f; t.layers[4].rule.heightFade = 0.0f;

    TerrainBrush brush; brush.radius = 8.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainEditing::Stroke raise(scene, ground, TerrainTool::Raise, brush, 0.0f, 0.0f, nullptr);
    CHECK(raise.Move(0.0f, 0.0f, 0.25f));                                     // 2 m: still under the snow line
    CHECK(!t.splat || t.splat->IsBlank());
    CHECK(raise.Move(0.0f, 0.0f, 0.25f) && raise.Move(0.0f, 0.0f, 0.25f));     // 6 m: snow while the mouse is still down
    CHECK(t.splat && t.splat->Weight(32, 32, 4) == Splatmap::kOne && t.splat->Weight(2, 2, 4) == 0);
    CHECK(raise.Finish());
    const uint32_t raised = t.settings.revision;
    CHECK(t.paintFromRules && TerrainDataStore::Instance().GetSplat(t.settings.dataId, raised)->SameAs(*t.splat));

    // a second stroke redoes only the tiles under it, and the result is what the rules give for the whole ground
    TerrainEditing::Stroke again(scene, ground, TerrainTool::Raise, brush, 20.0f, 20.0f, nullptr);
    for (int i = 0; i < 4; ++i) again.Move(20.0f, 20.0f, 0.25f);
    CHECK(again.Finish());
    Splatmap whole(65, 65, 1.0f);
    TerrainRules::Fill(*t.heightfield, TerrainLayers::RulesOf(t.layers), whole);
    CHECK(t.splat->SameAs(whole) && whole.Weight(52, 52, 4) == Splatmap::kOne);

    // painted by hand: sculpting leaves the paint alone
    TerrainEditing::PaintStroke paint(scene, ground, 1, brush, nullptr);
    for (int i = 0; i < 8; ++i) paint.Move(0.0f, 0.0f, 0.25f);
    CHECK(paint.Finish());
    TerrainEditing::Stroke lower(scene, ground, TerrainTool::Lower, brush, 0.0f, 0.0f, nullptr);
    for (int i = 0; i < 4; ++i) lower.Move(0.0f, 0.0f, 0.25f);
    CHECK(lower.Finish());
    CHECK(t.splat->Weight(32, 32, 1) == Splatmap::kOne && !t.paintFromRules);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestWhatDidNotChangeIsNotStoredAgain()
{
    const Heightfield ground = Steps();
    Splatmap before(ground.Columns(), ground.Rows(), ground.Spacing()), after = before;
    TerrainLayerRules rules = CliffSandSnow(0.0f);
    TerrainRules::Fill(ground, rules, before);
    rules[4].enabled = false;                                                 // only the plateau (the far side) changes
    TerrainRules::Fill(ground, rules, after, &before);
    CHECK(after.SharesTileWith(before, 0, 0));
    CHECK(!after.SharesTileWith(before, Column(40), 64));
}

static void TestRulesAreSavedWithTheScene()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();

    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    {
        SceneSnapshot plain;
        EngineAssetBridge bridge(nullptr, models, importer, log, root);
        CHECK(plain.Take(scene, bridge).ok);
        CHECK(plain.Text().find("\"rule\"") == std::string::npos);             // no rules: no rule is written
    }

    TerrainLayerRules rules = CliffSandSnow(0.25f);
    rules[7].maxHeight = 3.5f;                                                  // switched off, but set up: kept too
    TerrainLayers::Grow(ground.Get<TerrainComponent>().layers, 8);
    TerrainLayers::SetRules(ground.Get<TerrainComponent>().layers, rules);
    ground.Get<TerrainComponent>().paintFromRules = true;

    SceneSnapshot snapshot;
    EngineAssetBridge take(nullptr, models, importer, log, root);
    CHECK(snapshot.Take(scene, take).ok);
    TerrainLayers::SetRules(ground.Get<TerrainComponent>().layers, TerrainLayerRules{});
    ground.Get<TerrainComponent>().paintFromRules = false;
    EngineAssetBridge back(nullptr, models, importer, log, root);
    const auto restored = snapshot.Restore(scene, back);
    CHECK(restored.ok && restored.warnings.empty());

    int terrains = 0;
    for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each()) { CHECK(TerrainLayers::RulesOf(terrain.layers) == rules && terrain.paintFromRules); ++terrains; }
    CHECK(terrains == 1);
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "rules: coverage",                          TestCoverage },
        { "rules: the ground chooses the layers",     TestTheGroundChoosesTheLayers },
        { "rules: suggested",                         TestSuggestedRules },
        { "rules: applying is one undoable step",     TestApplyingIsOneUndoableStep },
        { "rules: dragged, and hand paint kept",      TestTheRulesCanBeDragged },
        { "rules: the paint follows sculpting",       TestThePaintFollowsSculpting },
        { "rules: unchanged tiles are shared",        TestWhatDidNotChangeIsNotStoredAgain },
        { "rules: saved with the scene",              TestRulesAreSavedWithTheScene },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll terrain rule tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
