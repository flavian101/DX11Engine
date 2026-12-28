// What a model file has beside its meshes, as pure numbers: its lights (LightImport), the levels of detail an artist made (LodImport), the
// lights on an instance, and what a glTF says that is not read. No file, no GPU. Real files: model_loader_tests.
#include "assets/model/GltfNotes.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/processors/LightImport.h"
#include "assets/model/processors/LodImport.h"
#include "assets/model/processors/MaterialMapPlan.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>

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

    CHECK(Near(RoughnessFromShininess(0.0f), 1.0f) && RoughnessFromShininess(10.0f) > RoughnessFromShininess(100.0f) && RoughnessFromShininess(1.0e9f) == 0.05f);
}

int main()
{
    TestLights();
    TestLightsInAScene();
    TestLodNames();
    TestLodLevels();
    TestGltf();
    if (g_failures) { std::printf("model_parts_tests: %d failures\n", g_failures); return 1; }
    std::printf("model_parts_tests: all passed\n");
    return 0;
}
