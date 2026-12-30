// Biome blending (TerrainBlend): the biome mix and its maths, the rules filling the paint with every biome mixed, the mix kept in the store,
// the .terrain file and a scene snapshot, two joined terrains of different biomes blending across the join so that they agree where they
// meet, a blend taken back when both become one biome, and the Biome blend brush. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/terrain/TerrainBlend.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/terrain/TerrainStitch.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static float Hills(float x, float z) { return 10.0f * std::sin(x / 11.0f) + 8.0f * std::cos(z / 6.0f) + 0.2f * x; }

// 65 x 65 samples 1 m apart, centred on (x, z), shaped by Hills in the world (so two side by side make one ground)
static Entity MakeTerrain(Scene& scene, float x, float z)
{
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    e.Get<TransformComponent>().position = { x, 0.0f, z };
    TransformSystem::Update(scene);
    TerrainEditing::MakeSculptable(scene, e);
    Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
    for (uint32_t row = 0; row < ground.Rows(); ++row)
        for (uint32_t column = 0; column < ground.Columns(); ++column)
            ground.At(column, row) = Hills(x + ground.SampleX(column), z + ground.SampleZ(row));
    return e;
}

static const TerrainBiome& Biome(const char* name) { return *TerrainBiomes::Find(name); }

static float ShareOf(const TerrainComponent& t, uint32_t column, uint32_t row, uint32_t set)
{
    return TerrainBlend::Share(t.mix.get(), column, row, set);
}

static void TestTheMaths()
{
    // a share set exactly, the rest kept in proportion
    const Splatmap::Weights own = Splatmap::Single(0);
    Splatmap::Weights w = TerrainBlend::WithShare(own, 1, 0.3f);
    CHECK(std::abs(static_cast<int>(w[1]) - static_cast<int>(0.3f * Splatmap::kOne)) <= 1 && w[0] + w[1] == Splatmap::kOne);
    w = TerrainBlend::WithShare(w, 2, 0.5f);                           // half to set 2: sets 0 and 1 keep 7 : 3 of the other half
    CHECK(std::abs(w[2] - 0.5f * Splatmap::kOne) <= 1 && std::abs(w[0] - 0.35f * Splatmap::kOne) <= 2 && std::abs(w[1] - 0.15f * Splatmap::kOne) <= 2);
    w = TerrainBlend::WithShare(w, 2, 0.0f);
    CHECK(w[2] == 0 && std::abs(w[0] - 0.7f * Splatmap::kOne) <= 2);
    CHECK(TerrainBlend::WithShare(own, 0, 0.0f) == own);               // nothing else to give it to: it stays its own
    CHECK(TerrainBlend::WithShare(own, 7, 0.5f) == own);               // no such set

    // across a join: nothing at one end of the band, all at the other, never outside 0..1, more the further past the join
    for (float x = -300.0f; x <= 300.0f; x += 37.0f)
    {
        CHECK(TerrainBlend::AcrossJoin(-20.0f, 20.0f, x, 5.0f) == 0.0f);
        CHECK(TerrainBlend::AcrossJoin(20.0f, 20.0f, x, 5.0f) == 1.0f);
        CHECK(TerrainBlend::AcrossJoin(-50.0f, 20.0f, x, 5.0f) == 0.0f);
        float last = 0.0f;
        for (float d = -20.0f; d <= 20.0f; d += 1.0f)
        {
            const float t = TerrainBlend::AcrossJoin(d, 20.0f, x, 5.0f);
            CHECK(t >= 0.0f && t <= 1.0f && t >= last - 1e-6f);
            last = t;
        }
    }
    // the middle wanders with the place (a ragged band, not a straight one)
    float lowest = 1.0f, highest = 0.0f;
    for (float x = 0.0f; x < 400.0f; x += 3.0f)
    {
        const float t = TerrainBlend::AcrossJoin(0.0f, 20.0f, x, 0.0f);
        lowest = std::min(lowest, t);
        highest = std::max(highest, t);
    }
    CHECK(highest - lowest > 0.2f);
}

// The rules fill with a mix: all its own = the own rules exactly, all another biome = that biome's rules, and between the two a mix of both.
static void TestTheRulesFollowTheMix()
{
    Scene scene;
    Entity e = MakeTerrain(scene, 0, 0);
    const Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
    const std::vector<TerrainLayerRules> rules{ TerrainBiomes::Rules(Biome("Temperate"), -20, 20), TerrainBiomes::Rules(Biome("Desert"), -20, 20) };

    Splatmap plain(65, 65, 1.0f), own(65, 65, 1.0f), other(65, 65, 1.0f), half(65, 65, 1.0f), desert(65, 65, 1.0f);
    TerrainRules::Fill(ground, rules[0], plain);
    TerrainRules::Fill(ground, rules[1], desert);
    Splatmap mix(65, 65, 1.0f);
    TerrainBlend::FillMixed(ground, rules, &mix, own);                  // a mix that is all its own
    TerrainBlend::FillMixed(ground, rules, nullptr, half);              // no mix
    CHECK(own.SameAs(plain) && half.SameAs(plain));

    mix.Fill(1);
    TerrainBlend::FillMixed(ground, rules, &mix, other);
    int bigDifference = 0, compared = 0;
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 0; column < 65; ++column)
            for (uint32_t l = 0; l < Splatmap::kLayers; ++l)
                bigDifference += std::abs(other.Weight(column, row, l) - desert.Weight(column, row, l)) > 2;
    CHECK(bigDifference == 0);

    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 0; column < 65; ++column)
            mix.Set(column, row, TerrainBlend::WithShare(Splatmap::Single(0), 1, 0.5f));
    TerrainBlend::FillMixed(ground, rules, &mix, half);
    int off = 0;
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 0; column < 65; ++column)
            for (uint32_t l = 0; l < Splatmap::kLayers; ++l)
            {
                const float expected = 0.5f * (plain.Weight(column, row, l) + desert.Weight(column, row, l));
                off += std::fabs(half.Weight(column, row, l) - expected) > 3.0f;
                ++compared;
            }
    CHECK(off == 0 && compared > 0);
}

static void TestTheMixIsKept()
{
    Heightfield ground(65, 65, 1.0f);
    Splatmap mix(65, 65, 1.0f);
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 40; column < 65; ++column)
            mix.Set(column, row, TerrainBlend::WithShare(Splatmap::Single(0), column > 55 ? 2 : 1, (column - 39) / 26.0f));

    // the file: version 5, the mix back as it was (to 8 bits a share)
    const std::vector<uint8_t> bytes = TerrainFile::Write(ground, 4, nullptr, nullptr, &mix);
    CHECK(bytes[4] == 5);
    const TerrainFile::Loaded back = TerrainFile::Read(bytes);
    CHECK(back.ok() && back.mix && !back.splat && !back.foliage);
    if (back.mix)
    {
        std::vector<uint8_t> a, b;
        TerrainBlend::CopyOut(mix, a);
        TerrainBlend::CopyOut(*back.mix, b);
        CHECK(a == b);
        CHECK(TerrainFile::Write(ground, 4, nullptr, nullptr, back.mix.get()) == bytes);
    }
    std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 10);
    CHECK(!TerrainFile::Read(cut).ok());
    // all its own: no mix written, the file as old programs read it
    Splatmap blank(65, 65, 1.0f);
    CHECK(TerrainFile::Write(ground, 4, nullptr, nullptr, &blank) == TerrainFile::Write(ground, 4));

    // the store: a version keeps its mix; one that is all its own keeps none
    TerrainDataStore& store = TerrainDataStore::Instance();
    const uint64_t id = store.NewId();
    store.Put(id, 1, ground, nullptr, nullptr, &blank);
    store.Put(id, 2, ground, nullptr, nullptr, &mix);
    CHECK(!store.GetMix(id, 1));
    CHECK(store.GetMix(id, 2) && store.GetMix(id, 2)->SameAs(mix));
    store.Forget(id);
}

// Two joined terrains of different biomes: each takes the other's layers, and they agree on the samples they share.
static void TestJoinedBiomesBlend()
{
    Scene scene;
    Entity west = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    CHECK(TerrainEditing::ApplyBiome(scene, west, Biome("Temperate"), true, nullptr));
    CHECK(TerrainEditing::ApplyBiome(scene, east, Biome("Desert"), true, nullptr));
    TerrainSeams seams;
    seams.Update(scene, nullptr);                                          // the aprons: the slope at the shared samples looks over the join
    const uint32_t westRevision = west.Get<TerrainComponent>().settings.revision, eastRevision = east.Get<TerrainComponent>().settings.revision;

    CHECK(TerrainEditing::BlendJoins(scene, west, 16.0f, nullptr) == 2);
    const TerrainComponent& w = west.Get<TerrainComponent>();
    const TerrainComponent& e = east.Get<TerrainComponent>();
    CHECK(w.blends.size() == 1 && e.blends.size() == 1);
    if (w.blends.size() != 1 || e.blends.size() != 1) return;
    CHECK(w.blends[0].biome == "Desert" && TerrainBlend::SameLayers(w.blends[0].layers, e.layers));
    CHECK(e.blends[0].biome == "Temperate" && TerrainBlend::SameLayers(e.blends[0].layers, w.layers));
    CHECK(w.settings.revision != westRevision && e.settings.revision != eastRevision);
    CHECK(TerrainDataStore::Instance().GetMix(w.settings.dataId, w.settings.revision) != nullptr);

    // the shared column (west 64 = east 0): the same share of each biome on both sides, and the same paint
    int disagree = 0, paintDiffers = 0, between = 0;
    for (uint32_t row = 0; row < 65; ++row)
    {
        const float westDesert = ShareOf(w, 64, row, 1), eastDesert = ShareOf(e, 0, row, 0);
        disagree += std::fabs(westDesert - eastDesert) > 2.0f / Splatmap::kOne;
        between += westDesert > 0.05f && westDesert < 0.95f;
        for (uint32_t l = 0; l < Splatmap::kLayers; ++l)
            paintDiffers += std::abs(w.splat->Weight(64, row, l) - e.splat->Weight(0, row, l)) > 3;
    }
    CHECK(disagree == 0);
    CHECK(paintDiffers == 0);
    CHECK(between > 32);                                                   // a blend, not a step

    // inside the band the other biome fades in toward the join; beyond the band each is all its own
    float before = -1.0f;
    for (uint32_t column = 40; column <= 64; ++column)
    {
        float sum = 0.0f;
        for (uint32_t row = 0; row < 65; ++row) sum += ShareOf(w, column, row, 1);
        CHECK(sum >= before - 0.5f);
        before = sum;
    }
    for (uint32_t row = 0; row < 65; ++row)
    {
        CHECK(ShareOf(w, 47, row, 0) == 1.0f && ShareOf(w, 0, row, 0) == 1.0f);      // 17 m and more from the join
        CHECK(ShareOf(e, 17, row, 0) == 1.0f && ShareOf(e, 64, row, 0) == 1.0f);
    }

    // again: nothing changes
    CHECK(TerrainEditing::BlendJoins(scene, west, 16.0f, nullptr) == 0);

    // both one biome: the blend goes on both sides, sets and mix with it
    CHECK(TerrainEditing::ApplyBiome(scene, east, Biome("Temperate"), true, nullptr));
    CHECK(TerrainEditing::BlendJoins(scene, east, 16.0f, nullptr) == 2);
    CHECK(w.blends.empty() && !w.mix && e.blends.empty() && !e.mix);
}

// A terrain's biome changes: its neighbour's set that stood for it along the join takes the new layers (no fourth set, no stale band).
static void TestANeighbourChangesBiome()
{
    Scene scene;
    Entity west = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    TerrainEditing::ApplyBiome(scene, west, Biome("Temperate"), true, nullptr);
    TerrainEditing::ApplyBiome(scene, east, Biome("Desert"), true, nullptr);
    TerrainEditing::BlendJoins(scene, west, 16.0f, nullptr);
    TerrainEditing::ApplyBiome(scene, east, Biome("Snowfield"), true, nullptr);
    TerrainEditing::BlendJoins(scene, east, 16.0f, nullptr);
    const TerrainComponent& w = west.Get<TerrainComponent>();
    CHECK(w.blends.size() == 1 && w.blends[0].biome == "Snowfield");
    CHECK(east.Get<TerrainComponent>().blends.size() == 1);
}

// The Biome blend brush: another biome painted in where it passes, taken back by painting the own biome, one revision a stroke.
static void TestTheBlendBrush()
{
    Scene scene;
    Entity e = MakeTerrain(scene, 0, 0);
    TerrainEditing::ApplyBiome(scene, e, Biome("Temperate"), true, nullptr);
    const int set = TerrainEditing::AddBlendSet(e, TerrainEditing::PresetBlendSet(scene, e, Biome("Swamp")));
    CHECK(set == 1);
    CHECK(TerrainEditing::AddBlendSet(e, TerrainEditing::PresetBlendSet(scene, e, Biome("Swamp"))) == 1);     // the same: found, not added
    TerrainComponent& t = e.Get<TerrainComponent>();
    const std::shared_ptr<Splatmap> paintBefore = t.splat;
    const uint32_t revision = t.settings.revision;

    TerrainBrush brush; brush.radius = 10.0f; brush.strength = 1.0f; brush.hardness = 0.5f;
    {
        TerrainEditing::BlendStroke stroke(scene, e, 1, brush, nullptr);
        CHECK(stroke.valid());
        for (int i = 0; i < 30; ++i) stroke.Move(0.0f, 0.0f, 1.0f / 30.0f);
        CHECK(stroke.Finish());
    }
    CHECK(t.settings.revision != revision);
    CHECK(ShareOf(t, 32, 32, 1) > 0.9f && ShareOf(t, 2, 2, 1) == 0.0f);
    CHECK(!t.splat->SameAs(*paintBefore));                                 // the paint followed: the swamp's rules where it is
    CHECK(TerrainDataStore::Instance().GetMix(t.settings.dataId, t.settings.revision) != nullptr);

    // painted back to its own all over: the set is no longer used, so it goes
    brush.radius = 80.0f; brush.hardness = 1.0f;
    {
        TerrainEditing::BlendStroke stroke(scene, e, 0, brush, nullptr);
        for (int i = 0; i < 60; ++i) stroke.Move(0.0f, 0.0f, 1.0f / 30.0f);
        CHECK(stroke.Finish());
    }
    CHECK(t.blends.empty() && !t.mix);
    CHECK(t.splat->SameAs(*paintBefore));                                  // the rules' paint as it was

    // no such biome: no stroke
    TerrainEditing::BlendStroke none(scene, e, 2, brush, nullptr);
    CHECK(!none.valid());
}

// The sets in the scene's text, the mix in the store: a snapshot (what undo and play take) brings both back.
static void TestTheBlendIsSavedWithTheScene()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();

    Scene scene;
    Entity west = MakeTerrain(scene, 0, 0);
    Entity east = MakeTerrain(scene, 64, 0);
    TerrainEditing::ApplyBiome(scene, west, Biome("Temperate"), true, nullptr);
    TerrainEditing::ApplyBiome(scene, east, Biome("Volcanic"), true, nullptr);
    TerrainEditing::BlendJoins(scene, west, 16.0f, nullptr);
    const std::vector<TerrainBlendSet> sets = west.Get<TerrainComponent>().blends;
    const std::shared_ptr<Splatmap> mix = west.Get<TerrainComponent>().mix;
    CHECK(sets.size() == 1 && mix);

    SceneSnapshot snapshot;
    EngineAssetBridge take(nullptr, models, importer, log, root);
    CHECK(snapshot.Take(scene, take).ok);
    CHECK(snapshot.Text().find("\"blends\"") != std::string::npos);
    TerrainEditing::ApplyBiome(scene, east, Biome("Temperate"), true, nullptr);
    TerrainEditing::BlendJoins(scene, east, 16.0f, nullptr);                // (gone again)
    CHECK(west.Get<TerrainComponent>().blends.empty());

    EngineAssetBridge back(nullptr, models, importer, log, root);
    const auto restored = snapshot.Restore(scene, back);
    CHECK(restored.ok && restored.warnings.empty());
    int found = 0;
    for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
    {
        if (terrain.biome != "Temperate") continue;
        ++found;
        CHECK(terrain.blends.size() == 1 && terrain.blends[0].biome == "Volcanic");
        if (!terrain.blends.empty() && !sets.empty()) CHECK(TerrainBlend::SameLayers(terrain.blends[0].layers, sets[0].layers));
        CHECK(terrain.mix && terrain.mix->SameAs(*mix));
    }
    CHECK(found == 1);
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "blend: the maths",                          TestTheMaths },
        { "blend: the rules follow the mix",           TestTheRulesFollowTheMix },
        { "blend: the mix is kept (file, store)",      TestTheMixIsKept },
        { "blend: joined biomes blend and agree",      TestJoinedBiomesBlend },
        { "blend: a neighbour changes biome",          TestANeighbourChangesBiome },
        { "blend: the brush",                          TestTheBlendBrush },
        { "blend: saved with the scene",               TestTheBlendIsSavedWithTheScene },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll terrain blend tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
