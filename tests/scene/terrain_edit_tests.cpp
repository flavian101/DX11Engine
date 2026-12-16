// What the sculpt tools do to a terrain ENTITY: the first stroke makes it sculpted data, a stroke rebuilds only the chunks it touched,
// finishing publishes a revision that a scene can name again, a duplicate gets its own data. No GPU: meshes are built without a device.
#include "scene/terrain/Heightfield.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainPaint.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

static Entity MakeFlatTerrain(Scene& scene, const char* name = "ground")
{
    TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);      // 128 m across, centred on the origin
    s.chunkCells = 32;                                                       // 4 x 4 chunks
    return SceneFactory::CreateTerrain(scene, nullptr, name, s, MaterialFactory::CreateLitMaterial("grass"));
}

// a frame's time: the stroke ignores more than a quarter of a second per move (a hitch must not dig a crater)
static constexpr float kFrame = 0.25f;
static constexpr float kStepHeight = kFrame * TerrainBrush::kRaiseSpeed;     // what one full-strength stamp at the centre raises

static TerrainBrush Brush(float radius = 10.0f)
{
    TerrainBrush b; b.radius = radius; b.strength = 1.0f; b.hardness = 0.5f;
    return b;
}

static void TestFirstStrokeMakesTheTerrainSculptedData()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(t.settings.source == TerrainSettings::Source::Noise && t.settings.dataId == 0 && t.chunks.size() == 16);

    TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, Brush(), 0, 0, nullptr);
    CHECK(stroke.valid());
    CHECK(t.settings.source == TerrainSettings::Source::Data && t.settings.dataId != 0 && t.settings.revision == 1);
    CHECK(TerrainDataStore::Instance().Has(t.settings.dataId, 1));           // the ground as it was is the first version
    CHECK(stroke.Move(0.0f, 0.0f, kFrame));
    CHECK(Near(t.heightfield->HeightAt(0, 0), kStepHeight));
    CHECK(t.settings.revision == 1);                                         // not published until the stroke ends
    CHECK(stroke.Finish());
    CHECK(t.settings.revision == 2 && TerrainDataStore::Instance().Has(t.settings.dataId, 2));

    // the two versions are two grounds: the one before and the one after
    const auto before = TerrainDataStore::Instance().Get(t.settings.dataId, 1);
    const auto after = TerrainDataStore::Instance().Get(t.settings.dataId, 2);
    CHECK(before && after && Near(before->HeightAt(0, 0), 0.0f) && Near(after->HeightAt(0, 0), kStepHeight));
    CHECK(before->SharesTileWith(*after, 128, 128));                         // a tile the brush never reached: the same tile, not a copy
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestOnlyTouchedChunksAreRebuilt()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    const auto before = t.chunks;

    TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, Brush(10.0f), 0, 0, nullptr);
    stroke.Move(0.0f, 0.0f, kFrame);

    // the brush at the centre reaches samples 54..74; the chunk borders are at 32, 64, 96: the four chunks around the middle
    int rebuilt = 0;
    for (size_t i = 0; i < t.chunks.size(); ++i)
    {
        const bool changed = t.chunks[i].mesh != before[i].mesh;
        const uint32_t ix = t.chunks[i].chunk.indexX, iz = t.chunks[i].chunk.indexZ;
        const bool central = (ix == 1 || ix == 2) && (iz == 1 || iz == 2);
        CHECK(changed == central);
        if (changed) ++rebuilt;
        CHECK(t.chunks[i].chunk.indexX == before[i].chunk.indexX && t.chunks[i].chunk.firstColumn == before[i].chunk.firstColumn);
    }
    CHECK(rebuilt == 4);
    for (const TerrainChunkMesh& c : t.chunks)                               // the height range of a rebuilt chunk follows the new ground
        if (c.chunk.indexX == 1 && c.chunk.indexZ == 1) CHECK(c.chunk.maxHeight > 1.0f);
    stroke.Finish();
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestCoarseLevelsFollowTheStroke()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    for (const TerrainChunkMesh& c : t.chunks) CHECK(c.lods[0].mesh && c.lods[0].error == 0.0f);      // flat: the coarse one loses nothing
    const auto before = t.chunks;

    TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, Brush(10.0f), 0, 0, nullptr);
    stroke.Move(0.0f, 0.0f, kFrame);
    for (size_t i = 0; i < t.chunks.size(); ++i)                             // while sculpting the touched chunks are drawn in full
        CHECK(static_cast<bool>(t.chunks[i].lods[0].mesh) == (t.chunks[i].mesh == before[i].mesh));

    stroke.Finish();
    for (size_t i = 0; i < t.chunks.size(); ++i)
    {
        CHECK(t.chunks[i].lods[0].mesh);
        if (t.chunks[i].mesh == before[i].mesh) CHECK(t.chunks[i].lods[0].mesh == before[i].lods[0].mesh);       // untouched: kept
    }
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestAStrokeThatChangesNothingPublishesNothing()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, Brush(), 0, 0, nullptr);
    CHECK(!stroke.Move(5000.0f, 5000.0f, kFrame));                             // off the ground
    CHECK(!stroke.changed() && !stroke.Finish());
    CHECK(t.settings.revision == 1);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestUndoAndRedoCanRebuildEveryRevision()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();

    const auto stroke = [&](float x)
    {
        TerrainEditing::Stroke s(scene, ground, TerrainTool::Raise, Brush(8.0f), x, 0, nullptr);
        s.Move(x, 0.0f, kFrame);
        return s.Finish();
    };
    CHECK(stroke(-20.0f) && stroke(20.0f) && stroke(0.0f));
    CHECK(t.settings.revision == 4);                                         // 1 = flat, then one version per stroke

    // what Undo does: the scene's text names an earlier version and the terrain is built from the store again
    for (uint32_t revision = 1; revision <= 4; ++revision)
    {
        TerrainSettings named = t.settings; named.revision = revision;
        const TerrainBuild built = TerrainBuilder::Build(named, nullptr, nullptr);
        CHECK(built.ok());
        if (!built.ok()) continue;
        const bool left = built.heightfield->HeightAt(-20, 0) > 1.0f, right = built.heightfield->HeightAt(20, 0) > 1.0f, middle = built.heightfield->HeightAt(0, 0) > 1.0f;
        CHECK(left == (revision >= 2) && right == (revision >= 3) && middle == (revision >= 4));
    }

    // go back to version 2 and sculpt again: the new version is 5, so redo's 3 and 4 are not overwritten
    TerrainSettings back = t.settings; back.revision = 2;
    SceneFactory::SetTerrain(ground, back, TerrainBuilder::Build(back, nullptr, nullptr));
    CHECK(stroke(40.0f) && t.settings.revision == 5);
    CHECK(TerrainDataStore::Instance().Has(t.settings.dataId, 3) && TerrainDataStore::Instance().Has(t.settings.dataId, 4));
    CHECK(t.heightfield->HeightAt(-20, 0) > 1.0f && t.heightfield->HeightAt(20, 0) < 0.5f && t.heightfield->HeightAt(40, 0) > 1.0f);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestADuplicateGetsItsOwnGroundWhenSculpted()
{
    Scene scene;
    Entity a = MakeFlatTerrain(scene, "a");
    {
        TerrainEditing::Stroke s(scene, a, TerrainTool::Raise, Brush(), 0, 0, nullptr);
        s.Move(0, 0, kFrame);
        s.Finish();
    }
    // a duplicate shares the settings, the heightfield and the chunks of its original
    Entity b = scene.CreateEntity("b");
    b.Add<TerrainComponent>(a.Get<TerrainComponent>());
    b.Add<MeshRendererComponent>(a.Get<MeshRendererComponent>());
    const uint64_t shared = a.Get<TerrainComponent>().settings.dataId;
    CHECK(b.Get<TerrainComponent>().settings.dataId == shared);

    {
        TerrainEditing::Stroke s(scene, b, TerrainTool::Lower, Brush(), 0, 0, nullptr);
        s.Move(0, 0, kFrame);
        CHECK(s.Finish());
    }
    const TerrainComponent& ta = a.Get<TerrainComponent>();
    const TerrainComponent& tb = b.Get<TerrainComponent>();
    CHECK(tb.settings.dataId != shared && ta.settings.dataId == shared);     // the one that was sculpted forked
    CHECK(Near(ta.heightfield->HeightAt(0, 0), kStepHeight));                                // the original is as it was
    CHECK(tb.heightfield->HeightAt(0, 0) < ta.heightfield->HeightAt(0, 0));
    CHECK(tb.settings.revision == 2);                                        // its own history starts with its own first version
    TerrainDataStore::Instance().Forget(shared);
    TerrainDataStore::Instance().Forget(tb.settings.dataId);
}

static void TestFlattenUsesTheHeightWhereTheStrokeStarted()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    {   // a plateau of 6 m at x = -30
        TerrainEditing::Stroke s(scene, ground, TerrainTool::Raise, Brush(10.0f), -30, 0, nullptr);
        for (int i = 0; i < 3; ++i) s.Move(-30, 0, kFrame);                  // standing still digs in: 3 stamps
        s.Finish();
    }
    const float plateau = t.heightfield->HeightAt(-30, 0);
    CHECK(Near(plateau, 3.0f * kStepHeight, 0.01f));
    {   // start on the plateau, drag across the flat ground: the ground is pulled to the plateau's height
        TerrainEditing::Stroke s(scene, ground, TerrainTool::Flatten, Brush(8.0f), -30, 0, nullptr);
        for (int i = 0; i <= 30; ++i) s.Move(-30.0f + float(i), 0.0f, 0.1f);
        s.Finish();
    }
    CHECK(Near(t.heightfield->HeightAt(-5, 0), plateau, 0.6f));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// ------------------------------------------------------------------------------------------------ texture layers
// a texture that is only a handle: enough for a Material to hold
struct HandleTexture : RHI::ITexture
{
    std::string name = "handle";
    const std::string& GetDebugName() const override { return name; }
    void SetDebugName(const std::string& n) override { name = n; }
    uint64_t GetGPUHandle() const override { return 0; }
    size_t GetMemoryUsage() const override { return 0; }
    bool IsValid() const override { return true; }
    RHI::TextureType GetType() const override { return RHI::TextureType::Texture2D; }
    RHI::TextureFormat GetFormat() const override { return RHI::TextureFormat::RGBA8_UNORM; }
    uint32_t GetWidth() const override { return 1; }
    uint32_t GetHeight() const override { return 1; }
    uint32_t GetDepth() const override { return 1; }
    uint32_t GetMipLevels() const override { return 1; }
    uint32_t GetArraySize() const override { return 1; }
    uint32_t GetSampleCount() const override { return 1; }
    bool Update(const void*, uint32_t, uint32_t) override { return true; }
    bool GenerateMips() override { return true; }
    bool ReadPixels(void*, uint32_t, uint32_t) override { return true; }
    void* GetNativeHandle() const override { return nullptr; }
};

static void TestPaintStrokeMakesLayersAndRevisions()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(t.splat == nullptr);

    TerrainEditing::PaintStroke stroke(scene, ground, 2, Brush(10.0f), nullptr);
    CHECK(stroke.valid());
    CHECK(t.settings.source == TerrainSettings::Source::Data && t.splat && t.splat->Columns() == 129 && t.splat->Rows() == 129);
    CHECK(t.splat->At(64, 64) == Splatmap::Single(0));                       // nothing painted yet: layer 0 everywhere
    CHECK(stroke.Move(0.0f, 0.0f, kFrame));                                  // a quarter second at full strength: half of the centre
    CHECK(Near(static_cast<float>(t.splat->Weight(64, 64, 2)) / Splatmap::kOne, 0.5f, 0.01f));
    CHECK(t.splat->Weight(64, 64, 0) + t.splat->Weight(64, 64, 2) == static_cast<int>(Splatmap::kOne));
    CHECK(t.splat->At(0, 0) == Splatmap::Single(0));                         // far from the brush
    CHECK(t.settings.revision == 1);                                         // not published until the stroke ends
    CHECK(stroke.Finish() && t.settings.revision == 2);
    CHECK(Near(t.heightfield->HeightAt(0, 0), 0.0f));                        // painting does not touch the heights

    TerrainDataStore& store = TerrainDataStore::Instance();
    CHECK(store.GetSplat(t.settings.dataId, 1) == nullptr);                  // the version before the paint has none
    const auto painted = store.GetSplat(t.settings.dataId, 2);
    CHECK(painted && painted->Weight(64, 64, 2) == t.splat->Weight(64, 64, 2));

    // what Undo / Redo do: the text names a revision and the terrain is built from the store again
    TerrainSettings named = t.settings; named.revision = 1;
    CHECK(TerrainBuilder::Build(named, nullptr, nullptr).splat == nullptr);
    named.revision = 2;
    const TerrainBuild built = TerrainBuilder::Build(named, nullptr, nullptr);
    CHECK(built.ok() && built.splat && built.splat->Weight(64, 64, 2) == t.splat->Weight(64, 64, 2));
    CHECK(built.splat.get() != painted.get());                               // its own copy: painting it does not change the kept version

    // a second stroke is a second revision with both
    TerrainEditing::PaintStroke again(scene, ground, 1, Brush(10.0f), nullptr);
    again.Move(30.0f, 0.0f, kFrame);
    CHECK(again.Finish() && t.settings.revision == 3);
    CHECK(store.GetSplat(t.settings.dataId, 2)->Weight(94, 64, 1) == 0 && store.GetSplat(t.settings.dataId, 3)->Weight(94, 64, 1) > 0);
    store.Forget(t.settings.dataId);
}

static void TestSculptingKeepsThePaint()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    {
        TerrainEditing::PaintStroke paint(scene, ground, 3, Brush(10.0f), nullptr);
        paint.Move(0.0f, 0.0f, kFrame);
        CHECK(paint.Finish());
    }
    const uint16_t painted = t.splat->Weight(64, 64, 3);
    CHECK(painted > 0);
    {
        TerrainEditing::Stroke sculpt(scene, ground, TerrainTool::Raise, Brush(10.0f), 0, 0, nullptr);
        sculpt.Move(0.0f, 0.0f, kFrame);
        CHECK(sculpt.Finish());
    }
    // the new revision holds the raised ground AND the paint: undoing the sculpt later, or the paint, never loses the other
    const auto version = TerrainDataStore::Instance().GetSplat(t.settings.dataId, t.settings.revision);
    CHECK(version && version->Weight(64, 64, 3) == painted);
    CHECK(Near(TerrainDataStore::Instance().Get(t.settings.dataId, t.settings.revision)->HeightAt(0, 0), kStepHeight));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestAPaintStrokeThatChangesNothingPublishesNothing()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainEditing::PaintStroke s(scene, ground, 1, Brush(5.0f), nullptr);
    CHECK(s.valid() && !s.Move(5000.0f, 5000.0f, kFrame));                   // far off the ground
    CHECK(!s.Finish() && t.settings.revision == 1);
    TerrainEditing::PaintStroke bad(scene, Entity{}, 1, Brush(), nullptr);
    CHECK(!bad.valid() && !bad.Move(0, 0, 1.0f) && !bad.Finish());
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestUseLayersGivesATerrainMaterial()
{
    Scene scene;
    Entity a = MakeFlatTerrain(scene, "a");
    CHECK(a.Get<MeshRendererComponent>().materials[0]->GetShadingModel() == ShadingModel::Lit);
    CHECK(TerrainEditing::UseLayers(scene, a));
    const std::shared_ptr<Material> first = a.Get<MeshRendererComponent>().materials[0];
    CHECK(first->GetShadingModel() == ShadingModel::Terrain && first->GetName() == "grass");
    CHECK(!TerrainEditing::UseLayers(scene, a));                             // nothing to do the second time
    CHECK(a.Get<MeshRendererComponent>().materials[0] == first);

    // two terrains must not share the material: the paint weights are bound to it
    Entity b = MakeFlatTerrain(scene, "b");
    b.Get<MeshRendererComponent>().materials[0] = first;
    first->SetTexture(TerrainAlbedoSlot(1), std::make_shared<HandleTexture>());
    CHECK(TerrainEditing::UseLayers(scene, b));
    const std::shared_ptr<Material> own = b.Get<MeshRendererComponent>().materials[0];
    CHECK(own != first && own->GetShadingModel() == ShadingModel::Terrain && own->GetTexture(TerrainAlbedoSlot(1)) == first->GetTexture(TerrainAlbedoSlot(1)));
    CHECK(!TerrainEditing::UseLayers(scene, b) && a.Get<MeshRendererComponent>().materials[0] == first);   // and now each has its own

    CHECK(!TerrainEditing::UseLayers(scene, Entity{}));
    Entity plain = scene.CreateEntity("plain");
    CHECK(!TerrainEditing::UseLayers(scene, plain));
}

static void TestUseLayersBringsTheUvRepeatToOne()
{
    Scene scene;
    TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);
    s.chunkCells = 32;
    s.uvRepeat = 4.0f;                                                       // the terrain's one texture repeated 4 times: not what a layered terrain reads
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "g", s, MaterialFactory::CreateLitMaterial("m"));
    TerrainComponent& t = e.Get<TerrainComponent>();
    const auto before = t.chunks;
    CHECK(TerrainEditing::UseLayers(scene, e));
    CHECK(t.settings.uvRepeat == 1.0f);
    for (size_t i = 0; i < t.chunks.size(); ++i) CHECK(t.chunks[i].mesh != before[i].mesh);     // every chunk was built again with texture coordinates 0..1
}

// A terrain's texture layers are data on the terrain (TerrainComponent::layers); its material is derived from them.
static void TestLayersAreDataAndTheMaterialFollows()
{
    // an older terrain kept its layers in its material: they are read from there (colour, tile, images; at least one layer)
    auto m = MaterialFactory::CreateTerrainMaterial("g");
    CHECK(TerrainLayers::FromMaterial(*m, TerrainLayerRules{}, {}).size() == 1);
    const auto image = std::make_shared<HandleTexture>();
    m->SetTexture(TerrainNormalSlot(2), image);
    m->SetTexture(TextureSlot::TerrainSplat1, std::make_shared<HandleTexture>());          // the weight images are not layers
    m->SetTerrainColor(1, { 0.5f, 0.25f, 0.125f });
    std::vector<TerrainLayer> layers = TerrainLayers::FromMaterial(*m, TerrainLayerRules{}, {});
    CHECK(layers.size() == 3 && layers[2].normal == image && layers[1].color.y == 0.25f && layers[0].name == TerrainLayers::Default(0).name);
    TerrainLayerRules rules{};
    rules[5].enabled = true;
    CHECK(TerrainLayers::FromMaterial(*m, rules, {}).size() == 6);                       // a rule names a layer too
    CHECK(TerrainLayers::FromMaterial(*m, TerrainLayerRules{}, "Desert")[0].name == "Sand");

    // the material shows the layers, and the defaults past the last one
    layers[0].tile = 9.0f;
    layers[1].albedo = image;
    auto shown = MaterialFactory::CreateTerrainMaterial("shown");
    shown->SetTexture(TerrainAlbedoSlot(6), image);                                      // nothing past the layers stays
    TerrainLayers::SyncMaterial(layers, *shown);
    const MaterialProperties& p = shown->GetProperties();
    CHECK(p.terrainTileA.x == 9.0f && p.terrainTileA.y == 4.0f && p.terrainColor[1].z == 0.125f);
    // (the images reach the shader as the layer arrays, TerrainLayerArrays: the material's old one-slot-per-image places stay empty)
    CHECK(!shown->GetTexture(TerrainAlbedoSlot(1)) && !shown->GetTexture(TerrainNormalSlot(2)) && p.terrainColor[0].w == layers[0].roughness);
    CHECK(!shown->GetTexture(TerrainAlbedoSlot(6)) && p.terrainColor[6].x == TerrainLayers::Default(6).r);

    // values out of range are repaired; there are never more layers than the shader draws
    layers[1].color.x = std::nanf("");
    layers[0].tile = 0.0f;
    TerrainLayers::Grow(layers, 20);
    layers.push_back(TerrainLayers::MakeDefault(8));
    TerrainLayers::Sanitize(layers);
    CHECK(layers.size() == TerrainLayers::kMaxLayers && layers[0].tile == TerrainLayers::kMinTile && layers[1].color.x == TerrainLayers::Default(1).r);

    // a rule on a layer the terrain does not have yet adds it
    std::vector<TerrainLayer> few(1);
    TerrainLayers::SetRules(few, rules);
    CHECK(few.size() == 6 && few[5].rule.enabled && TerrainLayers::AnyRule(few));

    // a terrain with a plain material gets layers and its own Terrain material; an edited layer reaches that material
    Scene scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(33, 33, 1.0f), MaterialFactory::CreateLitMaterial("plain"));
    TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(t.layers.empty());
    CHECK(TerrainEditing::UseLayers(scene, ground) && t.layers.size() == 1);
    t.layers[0].color = { 0.0f, 1.0f, 0.0f };
    TerrainEditing::SyncLayers(scene, ground);
    const Material& own = *ground.Get<MeshRendererComponent>().materials[0];
    CHECK(own.GetShadingModel() == ShadingModel::Terrain && own.GetProperties().terrainColor[0].y == 1.0f);
    CHECK(!TerrainEditing::UseLayers(scene, ground));                                    // nothing more to do

    // a terrain made with a Terrain material has the layers that material shows
    Entity made = SceneFactory::CreateTerrain(scene, nullptr, "made", TerrainEditing::FlatSettings(33, 33, 1.0f), m);
    CHECK(made.Get<TerrainComponent>().layers.size() == 3);
}

// Undo and the end of a play session build the terrain again: what did not change is taken over, not made again.
static void TestRebuildingTakesOverWhatDidNotChange()
{
    Scene scene;
    Entity ground = MakeFlatTerrain(scene);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    const auto replaced = [&] { return std::vector<TerrainPrevious>{ { t.settings, TerrainBuild{ t.heightfield, t.chunks, t.splat, t.splatTextures, {} } } }; };

    TerrainEditing::MakeSculptable(scene, ground);
    const TerrainSettings flat = t.settings;
    TerrainEditing::PaintStroke paint(scene, ground, 2, Brush(), nullptr);
    paint.Move(0.0f, 0.0f, kFrame);
    CHECK(paint.Finish());

    // the paint undone: not one chunk is built again
    auto previous = replaced();
    TerrainBuild build = TerrainBuilder::Build(flat, {}, nullptr, &previous);
    CHECK(build.ok() && build.chunks.size() == t.chunks.size());
    for (size_t i = 0; i < build.chunks.size() && i < t.chunks.size(); ++i) CHECK(build.chunks[i].mesh == t.chunks[i].mesh);

    // a sculpt stroke undone: the four middle chunks are, the twelve around them are taken over
    TerrainEditing::Stroke raise(scene, ground, TerrainTool::Raise, Brush(10.0f), 0, 0, nullptr);
    raise.Move(0.0f, 0.0f, kFrame);
    CHECK(raise.Finish());
    previous = replaced();
    build = TerrainBuilder::Build(flat, {}, nullptr, &previous);
    CHECK(build.ok() && build.chunks.size() == t.chunks.size());
    int taken = 0;
    for (size_t i = 0; i < build.chunks.size() && i < t.chunks.size(); ++i)
        if (build.chunks[i].mesh == t.chunks[i].mesh) ++taken;
    CHECK(taken == 12);
    CHECK(Near(build.heightfield->HeightAt(0, 0), 0.0f));
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

static void TestNonTerrainsAreRefused()
{
    Scene scene;
    Entity plain = scene.CreateEntity("plain");
    CHECK(!TerrainEditing::MakeSculptable(scene, plain));
    TerrainEditing::Stroke s(scene, plain, TerrainTool::Raise, Brush(), 0, 0, nullptr);
    CHECK(!s.valid() && !s.Move(0, 0, 1.0f) && !s.Finish());
    CHECK(!TerrainEditing::MakeSculptable(scene, Entity{}));
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "edit: the first stroke makes the terrain sculpted data", TestFirstStrokeMakesTheTerrainSculptedData },
        { "edit: only the touched chunks are rebuilt",            TestOnlyTouchedChunksAreRebuilt },
        { "edit: a stroke that changes nothing publishes nothing",TestAStrokeThatChangesNothingPublishesNothing },
        { "edit: undo and redo can rebuild every revision",       TestUndoAndRedoCanRebuildEveryRevision },
        { "edit: sculpting a duplicate forks its ground",         TestADuplicateGetsItsOwnGroundWhenSculpted },
        { "edit: flatten pulls to the starting height",           TestFlattenUsesTheHeightWhereTheStrokeStarted },
        { "edit: things that are no terrain are refused",         TestNonTerrainsAreRefused },
        { "paint: a stroke makes layers and revisions",           TestPaintStrokeMakesLayersAndRevisions },
        { "paint: sculpting afterwards keeps the paint",          TestSculptingKeepsThePaint },
        { "paint: a stroke that changes nothing publishes nothing", TestAPaintStrokeThatChangesNothingPublishesNothing },
        { "paint: a terrain gets its own layer material",         TestUseLayersGivesATerrainMaterial },
        { "paint: layers bring the texture repeat to 1",          TestUseLayersBringsTheUvRepeatToOne },
        { "paint: layers are data, the material follows",         TestLayersAreDataAndTheMaterialFollows },
        { "edit: coarse levels follow the stroke",              TestCoarseLevelsFollowTheStroke },
        { "edit: rebuilding takes over what did not change",      TestRebuildingTakesOverWhatDidNotChange },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll terrain edit tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
