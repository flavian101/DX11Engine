// What a model file has beside its meshes, as pure numbers: its lights (LightImport), the levels of detail an artist made (LodImport), the
// lights on an instance, and what a glTF says that is not read. No file, no GPU. Real files: model_loader_tests.
#include "assets/model/GltfNotes.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/processors/CollisionImport.h"
#include "assets/model/processors/LightImport.h"
#include "assets/model/processors/LodImport.h"
#include "assets/model/processors/MaterialMapPlan.h"
#include "physics/ColliderComponent.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failures; } } while (0)
static bool Near(float a, float b, float by = 1e-3f) { return std::fabs(a - b) <= by; }

static SourceLight Lamp(SourceLight::Kind kind, float strength)
{
    SourceLight l;
    l.kind = kind;
    l.color = { strength, strength * 0.5f, 0.0f };
    return l;
}

static void TestLights()
{
    using Kind = SourceLight::Kind;
    // Blender's glTF: a sun of 3 and a lamp of 1000 W, times 683. The whole file is brought down alike
    auto made = ImportedLights({ Lamp(Kind::Directional, 3.0f * 683.0f), Lamp(Kind::Point, 1000.0f / (4.0f * 3.14159265f) * 683.0f), Lamp(Kind::Point, 68.3f) }, true, 1.0f);
    CHECK(made.size() == 3 && Near(made[0].intensity, 3.0f) && Near(made[1].intensity, 79.577f, 0.01f) && Near(made[2].intensity, 0.1f));
    CHECK(made[0].kind == ModelLight::Kind::Directional && Near(made[0].color.x, 1.0f) && Near(made[0].color.y, 0.5f) && made[0].color.z == 0.0f);
    CHECK(made[1].inverseSquare && Near(made[1].range, std::sqrt(7957.7f), 0.1f) && Near(made[2].range, std::sqrt(10.0f)));
    // small numbers are taken as they are; the setting multiplies
    made = ImportedLights({ Lamp(Kind::Point, 8.0f), Lamp(Kind::Directional, 2.0f) }, true, 0.5f);
    CHECK(Near(made[0].intensity, 4.0f) && Near(made[1].intensity, 1.0f));
    // the file's own reach counts
    SourceLight reach = Lamp(Kind::Point, 8.0f);
    reach.range = 7.0f;
    CHECK(ImportedLights({ reach }, true, 1.0f)[0].range == 7.0f);

    // FBX: watts from Blender, a usual lamp from elsewhere, and what it says about fading
    SourceLight fading = Lamp(Kind::Point, 1.0f);
    fading.quadratic = 1.0f;
    made = ImportedLights({ Lamp(Kind::Point, 1000.0f), Lamp(Kind::Point, 1.0f), fading, Lamp(Kind::Directional, 100.0f) }, false, 1.0f);
    CHECK(Near(made[0].intensity, 79.577f, 0.01f) && made[0].inverseSquare);
    CHECK(made[1].intensity == 1.0f && !made[1].inverseSquare && made[1].range == 10.0f && Near(made[2].range, 10.0f) && made[3].intensity == 100.0f);

    // spots: radians from the middle; an area light shines to one side; nonsense does no harm
    SourceLight spot = Lamp(Kind::Spot, 1.0f), odd = Lamp(Kind::Spot, NAN);
    spot.innerAngle = 0.8f; spot.outerAngle = 0.5f;
    spot.direction = { 0, -2, 0 };
    odd.outerAngle = INFINITY; odd.direction = { 0, 0, 0 }; odd.quadratic = INFINITY; odd.range = NAN;
    made = ImportedLights({ spot, Lamp(Kind::Area, 1.0f), odd }, false, 1.0f);
    CHECK(Near(made[0].outerConeDegrees, 28.648f, 0.01f) && made[0].innerConeDegrees == made[0].outerConeDegrees && made[0].direction.y == -1.0f);
    CHECK(made[1].kind == ModelLight::Kind::Spot && made[1].outerConeDegrees == 80.0f);
    CHECK(made[2].intensity == 0.0f && made[2].direction.z == 1.0f && std::isfinite(made[2].range) && made[2].range > 0.0f && made[2].outerConeDegrees > 0.0f);
}

static void TestLightsInAScene()
{
    auto asset = std::make_shared<ModelAsset>();
    ModelNode root, lantern;
    root.name = "root";
    lantern.name = "lantern"; lantern.parent = 0; lantern.position = { 1, 2, 3 };
    asset->nodes = { root, lantern };
    for (const XMFLOAT3 direction : { XMFLOAT3{ 0, 0, 1 }, XMFLOAT3{ 0, -1, 0 }, XMFLOAT3{ 0, 0, -1 }, XMFLOAT3{ 0.6f, 0, -0.8f } })
    {
        ModelLight light;
        light.name = "beam"; light.node = 1; light.kind = ModelLight::Kind::Spot; light.direction = direction; light.intensity = 5.0f; light.inverseSquare = true;
        asset->lights.push_back(light);
    }
    CHECK(asset->Validate().empty());
    Scene scene;
    const Entity instance = SceneFactory::Instantiate(scene, asset, "Lamp");
    TransformSystem::Update(scene);
    size_t found = 0;
    for (auto [id, transform, light] : scene.Registry().view<TransformComponent, LightComponent>().each())
    {
        const XMFLOAT3 forward = transform.WorldForward(), at = transform.WorldPosition();
        bool known = false;
        for (const ModelLight& l : asset->lights) known |= Near(l.direction.x, forward.x) && Near(l.direction.y, forward.y) && Near(l.direction.z, forward.z);
        CHECK(known && Near(at.x, 1.0f) && Near(at.z, 3.0f));
        CHECK(light.type == LightType::Spot && light.intensity == 5.0f && light.falloff == LightFalloff::InverseSquare && !light.castsShadows);
        ++found;
    }
    CHECK(instance.IsValid() && found == 4);
    asset->lights[0].node = 9;
    CHECK(asset->Validate().size() == 1);
}

static void TestSolidNames()
{
    const auto is = [](const char* name, ModelSolid solid, bool seen) { const SolidName s = ParseSolidName(name); return s.solid == solid && s.seen == seen; };
    CHECK(is("COL_Wall", ModelSolid::Exact, false) && is("UCX_Wall_01", ModelSolid::Wrap, false) && is("UBX_Box", ModelSolid::Wrap, false));
    CHECK(is("Wall-colonly", ModelSolid::Exact, false) && is("Wall-convcolonly", ModelSolid::Wrap, false) && is("Wall-col", ModelSolid::Exact, true) && is("Wall-convcol", ModelSolid::Wrap, true));
    CHECK(is("Wall-col.001", ModelSolid::Exact, true) && is("COL_Wall.012", ModelSolid::Exact, false));
    CHECK(is("Wall", ModelSolid::No, true) && is("Column", ModelSolid::No, true) && is("Protocol", ModelSolid::No, true) && is("-col", ModelSolid::No, true) && is("", ModelSolid::No, true));
}

// What a copy of a model gets that is not a picture: Colliders and Particle emitters.
static void TestSolidsAndEffectsInAScene()
{
    const auto cube = [] { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 2.0f)), nullptr); };
    auto asset = std::make_shared<ModelAsset>();
    ModelNode root, wall, shape, wrap, fire;
    root.name = "root";
    wall.name = "Wall"; wall.parent = 0; wall.meshes = { 0 };
    shape.name = "COL_Wall"; shape.parent = 0; shape.meshes = { 1 }; shape.solid = ModelSolid::Exact; shape.seen = false; shape.position = { 50, 0, 0 };
    wrap.name = "Rock-convcol"; wrap.parent = 0; wrap.meshes = { 0 }; wrap.solid = ModelSolid::Wrap;
    fire.name = "fire"; fire.parent = 0; fire.position = { 0, 3, 0 };
    asset->nodes = { root, wall, shape, wrap, fire };
    asset->AddMesh("wall", cube());
    asset->AddMesh("shape", cube());
    asset->meshes[1].seen = false;
    ModelEffect flame;
    flame.name = "flame"; flame.node = 4; flame.settings.spawnRate = 7.0f;
    asset->effects = { flame, flame };                             // two on one object: the second on one below it
    asset->effects.push_back(flame); asset->effects[2].node = 1;    // on one that is drawn: below it as well
    CHECK(asset->Validate().empty() && asset->GetSolidCount() == 2 && asset->GetTotalTriangleCount() == 12);
    XMFLOAT3 lo, hi;
    CHECK(asset->ComputeBounds(lo, hi) && hi.x < 2.0f);             // the shape does not count

    Scene scene;
    SceneFactory::Instantiate(scene, asset, "House");
    size_t solids = 0, emitters = 0, below = 0;
    for (auto [id, name, collider, renderer] : scene.Registry().view<NameComponent, ColliderComponent, MeshRendererComponent>().each())
    {
        ++solids;
        if (name.name == "COL_Wall") CHECK(collider.shape == ColliderShape::Triangles && collider.tolerance == 0.0f && !renderer.visible && !renderer.castsShadows && renderer.mesh == asset->meshes[1].mesh);
        else                         CHECK(name.name == "Rock-convcol" && collider.shape == ColliderShape::Hull && renderer.visible && renderer.castsShadows);
    }
    for (auto [id, name, emitter] : scene.Registry().view<NameComponent, ParticleEmitterComponent>().each()) { ++emitters; below += name.name == "flame"; CHECK(emitter.settings.spawnRate == 7.0f); }
    CHECK(solids == 2 && emitters == 3 && below == 2);
    asset->effects[0].node = 9;
    CHECK(asset->Validate().size() == 1);
}

// The tree of a copy: parts by their materials, and many lamps, fires and collision shapes in folders.
static void TestNamesAndFolders()
{
    const auto cube = [](const char* material)
    {
        auto mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 2.0f)), nullptr);
        if (material) mesh->SetMaterial(std::make_shared<Material>(material));
        return mesh;
    };
    const auto build = [&](int each, bool apart = false)
    {
        auto asset = std::make_shared<ModelAsset>();
        ModelNode root, bed, merged;
        root.name = "root";
        bed.name = "Bed"; bed.parent = 0; bed.meshes = { 0, 1 };
        merged.name = "$MergedNode_0"; merged.parent = 0; merged.meshes = { 1, 2, 3 };
        asset->nodes = { root, bed, merged };
        ModelNode kept;                                             // (assimp's, for what it must not merge)
        kept.name = "ROOT"; kept.parent = 0;
        const int under = apart ? 3 : 0;
        if (apart) asset->nodes.push_back(kept);
        asset->AddMesh("Bed-0", cube("Oak"));
        asset->AddMesh("Bed-1.Chair-0", cube("Linen"));
        asset->AddMesh(std::string(200, 'x'), cube("Iron"));
        asset->AddMesh("again", cube("Iron"));
        asset->AddMesh("shape", cube(nullptr));
        asset->meshes[4].seen = false;
        for (int i = 0; i < each; ++i)
        {
            ModelNode lamp, shape, fire;
            lamp.name = "lamp"; lamp.parent = under; lamp.position = { 0, 1.0f, 0 };
            shape.name = "COL_x"; shape.parent = under; shape.meshes = { 4 }; shape.solid = ModelSolid::Exact; shape.seen = false; shape.position = { 5, 0, 0 };
            fire.name = "fire"; fire.parent = under;
            const uint32_t at = static_cast<uint32_t>(asset->nodes.size());
            asset->nodes.push_back(lamp); asset->nodes.push_back(shape); asset->nodes.push_back(fire);
            ModelLight light; light.node = at; asset->lights.push_back(light);
            ModelEffect effect; effect.node = at + 2; asset->effects.push_back(effect);
        }
        return asset;
    };
    const auto children = [](Scene& scene, Entity e) { std::vector<std::string> names; for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) names.push_back(c.Get<NameComponent>().name); return names; };
    using Names = std::vector<std::string>;
    for (const bool apart : { false, true })
    {
        Scene scene;
        const Entity root = SceneFactory::Instantiate(scene, build(5, apart), "House");
        CHECK((children(scene, root) == Names{ "Bed", "Merged parts", "Lights", "Effects", "Collision" }));
        const Entity bed = scene.FirstChild(root), merged = scene.NextSibling(bed), lights = scene.NextSibling(merged), solid = scene.NextSibling(scene.NextSibling(lights));
        CHECK((children(scene, bed) == Names{ "Oak", "Linen" }));
        const Names parts = children(scene, merged);                // two of one material: their own names, not without end
        CHECK(parts.size() == 3 && parts[0] == "Linen" && parts[1].size() == 64 && parts[2] == "again");
        CHECK(children(scene, lights) == Names(5, "lamp") && children(scene, solid) == Names(5, "COL_x"));
        TransformSystem::Update(scene);
        CHECK(Near(scene.FirstChild(solid).Get<TransformComponent>().WorldPosition().x, 5.0f));
    }
    {
        Scene scene;                                                // a few: where they are
        const Entity root = SceneFactory::Instantiate(scene, build(1), "House");
        CHECK((children(scene, root) == Names{ "Bed", "Merged parts", "lamp", "COL_x", "fire" }));
    }
}

static void TestSuns()
{
    auto asset = std::make_shared<ModelAsset>();
    ModelNode root;
    root.name = "root";
    asset->nodes = { root };
    for (const float strength : { 1.0f, 3.0f, 2.0f }) { ModelLight l; l.kind = ModelLight::Kind::Directional; l.intensity = strength; asset->lights.push_back(l); }
    Scene scene;
    SceneFactory::Instantiate(scene, asset, "Suns");
    for (auto [id, light] : scene.Registry().view<LightComponent>().each()) CHECK(light.castsShadows == (light.intensity == 3.0f));
}

static void TestLodNames()
{
    const auto is = [](const char* name, const char* base, int level) { std::string b; int l = -1; return ParseLodName(name, b, l) && b == base && l == level; };
    const auto none = [](const char* name) { std::string b; int l = -1; return !ParseLodName(name, b, l); };
    CHECK(is("Rock_LOD0", "Rock", 0) && is("rock.lod2", "rock", 2) && is("Rock LOD 3", "Rock", 3) && is("LOD1", "", 1) && is("big_rock-Lod_10", "big_rock", 10));
    CHECK(is("Rock_LOD2.001", "Rock.001", 2));
    CHECK(none("Rock") && none("Clod1") && none("Rock_LOD") && none("") && none("1") && none("od1") && none("Rock_LOD100") && none("Rock_LOD0_wall") && none(".001"));
}

static void TestLodLevels()
{
    std::shared_ptr<MeshResource> full = MeshResource::CreateSphere("full", 1.0f, 32);
    const std::shared_ptr<const MeshResource> middle = MeshResource::CreateSphere("middle", 1.0f, 16), coarse = MeshResource::CreateSphere("coarse", 1.0f, 8);
    const size_t own = full->GetVertexData()->GetVertexCount(), triangles = full->GetLodTriangleCount(0);
    const BoundingBox box = full->GetBoundingBox();

    XMFLOAT4X4 same, moved, mirrored;
    XMStoreFloat4x4(&same, XMMatrixIdentity());
    XMStoreFloat4x4(&moved, XMMatrixTranslation(0, 5, 0));
    XMStoreFloat4x4(&mirrored, XMMatrixScaling(-1, 1, 1));
    // the one with more triangles than the one before is no level
    CHECK(AddLodLevels(*full, { { middle, same }, { MeshResource::CreateSphere("fine", 1.0f, 24), same }, { coarse, mirrored } }) == 2);
    CHECK(full->GetLodCount() == 3 && full->GetLodTriangleCount(0) == triangles && full->GetLodTriangleCount(1) == middle->GetLodTriangleCount(0) &&
          full->GetLodTriangleCount(2) == coarse->GetLodTriangleCount(0));
    CHECK(full->GetLodError(1) > 0.0f && full->GetLodError(2) >= full->GetLodError(1) && full->GetLodError(2) < 1.0f);
    CHECK(full->GetBoundingBox().max.y == box.max.y && full->GetVertexData()->GetVertexCount() == own + middle->GetVertexData()->GetVertexCount() + coarse->GetVertexData()->GetVertexCount());

    // each level reads its own vertices, which lie on the same ball, and its triangles face outwards, also the mirrored ones
    for (uint32_t level = 0; level < 3; ++level)
    {
        const IndexRange range = full->GetIndexRange(0, level);
        CHECK(range.count == full->GetLodTriangleCount(level) * 3);
        int out = 0, in = 0;
        for (uint32_t i = range.start; i < range.start + range.count; i += 3)
        {
            XMVECTOR p[3];
            for (uint32_t k = 0; k < 3; ++k)
            {
                const uint32_t v = full->GetIndexData()->GetIndex(i + k);
                CHECK(level == 0 ? v < own : v >= own);
                const XMFLOAT3 at = full->GetVertexData()->GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Position);
                p[k] = XMLoadFloat3(&at);
                CHECK(Near(XMVectorGetX(XMVector3Length(p[k])), 1.0f));
            }
            const float side = XMVectorGetX(XMVector3Dot(XMVector3Cross(p[1] - p[0], p[2] - p[0]), p[0] + p[1] + p[2]));
            if (side > 1e-6f) ++out; else if (side < -1e-6f) ++in;
        }
        CHECK((out == 0) != (in == 0));
        static bool outwards = false;
        if (level == 0) outwards = out > 0; else CHECK(outwards == (out > 0));
    }

    std::shared_ptr<MeshResource> other = MeshResource::CreateSphere("other", 1.0f, 32);
    CHECK(AddLodLevels(*other, { { coarse, moved } }) == 1);
    const XMFLOAT3 last = other->GetVertexData()->GetAttribute<XMFLOAT3>(other->GetVertexData()->GetVertexCount() - 1, RHI::VertexAttributeType::Position);
    CHECK(last.y >= 4.0f - 1e-3f);
    CHECK(AddLodLevels(*other, {}) == 0 && AddLodLevels(*MeshResource::CreateSphere("small", 1.0f, 8), { { middle, same } }) == 0);
}

static void TestGltf()
{
    CHECK(GltfUnreadable(R"({"extensionsRequired":["KHR_draco_mesh_compression"]})").find("Draco") != std::string::npos);
    CHECK(GltfUnreadable(R"({"extensionsRequired":["KHR_texture_transform","KHR_mesh_quantization"]})").find("quantized") != std::string::npos);
    CHECK(GltfUnreadable(R"({"extensionsUsed":["KHR_draco_mesh_compression"]})").empty() && GltfUnreadable("").empty());       // (it has them uncompressed too)

    const auto notes = ParseGltfNotes(R"({"materials":[
        {"name":"leaf","extensions":{"KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.4,"diffuseTransmissionColorFactor":[1,0.5,0]}}},
        {"name":"wall","normalTexture":{"index":0,"extensions":{"KHR_texture_transform":{"scale":[3,2]}}},
                       "occlusionTexture":{"index":1,"texCoord":1,"extensions":{"KHR_texture_transform":{"scale":[3,2]}}}},
        {"name":"mixed","pbrMetallicRoughness":{"baseColorTexture":{"index":0}},"normalTexture":{"index":0,"extensions":{"KHR_texture_transform":{"scale":[4,4]}}}},
        {"name":"velvet","extensions":{"KHR_materials_sheen":{"sheenColorFactor":[1,0,0]},"KHR_materials_clearcoat":{"clearcoatFactor":1,"clearcoatTexture":{"index":0}}}},
        {"name":"plain","extensions":{"KHR_materials_sheen":{"sheenColorFactor":[0,0,0]}}}]})");
    CHECK(notes.size() == 5);
    if (notes.size() != 5) return;
    CHECK(Near(notes[0].lightThrough, 0.4f) && notes[0].throughColor[1] == 0.5f && notes[0].left.empty());
    CHECK(notes[1].tile[0] == 3.0f && notes[1].tile[1] == 2.0f && notes[1].left.size() == 1 && notes[1].left[0].find("occlusion") != std::string::npos);
    CHECK(notes[2].tile[0] == 1.0f && notes[2].left.size() == 1 && notes[2].left[0].find("normal") != std::string::npos);
    CHECK(notes[3].left.size() == 2 && notes[4].left.empty());

    // a sheet of frames, and what burns: as an object, as a text (Blender's custom property), as nonsense
    const auto sheets = ParseGltfNotes(R"({"materials":[{"name":"flame","extras":{"flipbook":{"columns":4,"rows":4,"frames":99,"fps":12}}},{"name":"wall"}]})");
    CHECK(sheets.size() == 2 && sheets[0].columns == 4 && sheets[0].frames == 16 && sheets[0].fps == 12.0f && sheets[1].fps == 0.0f);
    const std::string burning = R"J({"asset":{"version":"2.0"},"images":[{"uri":"wood.png"}],"nodes":[{"name":"log"},{"name":"fire","extras":{"particles":{"spawnRate":5,"render":{"texture":"fx/fire.png"}}}},
        {"name":"smoke","extras":{"particles":"{\"spawnRate\":2,\"render\":{\"texture\":\"fx/fire.png\"}}"}},{"name":"odd","extras":{"particles":"many"}}]})J";
    const auto lamps = ParseGltfLights(R"({"extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","color":[1,0.5,0],"intensity":3,"range":4},{"type":"spot","spot":{"innerConeAngle":0.1}}]}}})");
    CHECK(lamps.size() == 2 && lamps[0].type == "point" && lamps[0].color[1] == 0.5f && lamps[0].intensity == 3.0f && lamps[0].range == 4.0f && lamps[1].range == 0.0f && lamps[1].innerAngle == 0.1f &&
          std::fabs(lamps[1].outerAngle - 0.7853982f) < 1e-6f && ParseGltfLights("{}").empty());
    std::vector<std::string> problems, uris;
    const auto effects = ParseGltfEffects(burning, &problems);
    CHECK(effects.size() == 2 && effects[0].node == "fire" && effects[1].node == "smoke" && problems.size() == 1 && problems[0].find("odd") != std::string::npos);
    CHECK(ParseGltfFiles(burning, uris) && uris == (std::vector<std::string>{ "wood.png", "fx/fire.png" }));

    CHECK(Near(RoughnessFromShininess(0.0f), 1.0f) && RoughnessFromShininess(10.0f) > RoughnessFromShininess(100.0f) && RoughnessFromShininess(1.0e9f) == 0.05f);
}

int main()
{
    TestLights();
    TestLightsInAScene();
    TestSuns();
    TestSolidNames();
    TestSolidsAndEffectsInAScene();
    TestNamesAndFolders();
    TestLodNames();
    TestLodLevels();
    TestGltf();
    if (g_failures) { std::printf("model_parts_tests: %d failures\n", g_failures); return 1; }
    std::printf("model_parts_tests: all passed\n");
    return 0;
}
