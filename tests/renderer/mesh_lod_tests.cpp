// Mesh levels of detail, without a GPU: the levels a mesh gets (fewer triangles over the same vertices, appended to its index buffer),
// what drops them, submeshes that still meet, and the level SceneExtraction picks for an object (by on-screen error, bias, forced,
// frozen), for its shadow, and with the "colour by level" view.
#include "renderer/Systems/SceneExtraction.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "resources/mesh/IndexData.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/mesh/VertexAttribute.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static std::shared_ptr<MeshResource> Sphere(uint32_t segments = 64)
{
    return std::shared_ptr<MeshResource>(MeshResource::CreateSphere("sphere", 1.0f, segments));
}

static std::vector<uint32_t> Indices(const MeshResource& r)
{
    std::vector<uint32_t> out(r.GetIndexData()->GetIndexCount());
    for (size_t i = 0; i < out.size(); ++i) out[i] = r.GetIndexData()->GetIndex(i);
    return out;
}

// the vertices a range of the index buffer uses
static std::set<uint32_t> VerticesOf(const MeshResource& r, IndexRange range)
{
    std::set<uint32_t> out;
    for (uint32_t i = range.start; i < range.start + range.count; ++i) out.insert(r.GetIndexData()->GetIndex(i));
    return out;
}

// ------------------------------------------------------------ the levels
static void TestLevelsGetCoarser()
{
    auto sphere = Sphere();
    const std::vector<uint32_t> before = Indices(*sphere);
    const size_t vertices = sphere->GetVertexData()->GetVertexCount();
    const DXEngine::BoundingBox box = sphere->GetBoundingBox();

    const uint32_t made = sphere->GenerateLods();
    CHECK(made >= 3);
    CHECK(sphere->GetLodCount() == 1 + made);
    CHECK(sphere->GetBaseIndexCount() == before.size());
    CHECK(sphere->GetIndexData()->GetIndexCount() > before.size());

    // level 0 is the mesh, untouched; every level has fewer triangles and a larger (or equal) error than the one before
    const std::vector<uint32_t> after = Indices(*sphere);
    CHECK(std::equal(before.begin(), before.end(), after.begin()));
    CHECK(sphere->GetLodTriangleCount(0) == before.size() / 3);
    CHECK(sphere->GetLodError(0) == 0.0f);
    for (uint32_t l = 1; l < sphere->GetLodCount(); ++l)
    {
        CHECK(sphere->GetLodTriangleCount(l) < sphere->GetLodTriangleCount(l - 1));
        CHECK(sphere->GetLodError(l) >= sphere->GetLodError(l - 1));
        CHECK(sphere->GetLodError(l) < 0.5f);                                  // a unit sphere: never off by half its radius
        const IndexRange range = sphere->GetIndexRange(0, l);
        CHECK(range.count % 3 == 0 && range.count / 3 == sphere->GetLodTriangleCount(l));
        CHECK(range.start >= before.size() && range.start + range.count <= after.size());
        // (as an algorithm: written as a loop, the Release compiler made it read outside the list)
        CHECK(std::all_of(after.begin() + range.start, after.begin() + range.start + range.count, [&](uint32_t v) { return v < vertices; }));                                                          // the same vertices: nothing was added
    }
    // the first level aims at half the triangles
    CHECK(sphere->GetLodTriangleCount(1) < sphere->GetLodTriangleCount(0) * 6 / 10);

    // ranges: level 0 is the whole mesh; a level past the last is the last
    const IndexRange whole = sphere->GetIndexRange(0, 0);
    CHECK(whole.start == 0 && whole.count == before.size());
    const IndexRange last = sphere->GetIndexRange(0, sphere->GetLodCount() - 1), past = sphere->GetIndexRange(0, 99);
    CHECK(past.start == last.start && past.count == last.count);
    CHECK(sphere->GetLodTriangleCount(99) == sphere->GetLodTriangleCount(sphere->GetLodCount() - 1));
    CHECK(sphere->GetVertexData()->GetVertexCount() == vertices);
    CHECK(sphere->GetBoundingBox().min.x == box.min.x && sphere->GetBoundingBox().max.y == box.max.y);

    // the same mesh gives the same levels
    auto again = Sphere();
    again->GenerateLods();
    CHECK(Indices(*again) == after);

    // fewer levels asked for, fewer made
    auto two = Sphere();
    LodSettings settings;
    settings.levels = 2;
    CHECK(two->GenerateLods(settings) == 2 && two->GetLodCount() == 3);
}

static void TestWhatDropsTheLevels()
{
    auto sphere = Sphere();
    const std::vector<uint32_t> before = Indices(*sphere);
    sphere->GenerateLods();
    sphere->ClearLods();
    CHECK(sphere->GetLodCount() == 1 && Indices(*sphere) == before);

    sphere->GenerateLods();
    sphere->GenerateLods();                                                     // again: replaces, does not stack
    auto once = Sphere();
    once->GenerateLods();
    CHECK(Indices(*sphere) == Indices(*once));

    sphere->OptimizeForRendering();                                             // reorders level 0: the old levels would be wrong
    CHECK(sphere->GetLodCount() == 1 && sphere->GetIndexData()->GetIndexCount() == before.size());

    sphere->GenerateLods();
    auto indices = std::make_unique<IndexData>(IndexType::UInt32);
    indices->SetIndices(before);
    sphere->SetIndexData(std::move(indices));                                   // new triangles: the levels belonged to the old ones
    CHECK(sphere->GetLodCount() == 1 && sphere->GetBaseIndexCount() == before.size());

    // a small mesh gets none, and every level is level 0
    auto cube = std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f));
    CHECK(cube->GenerateLods() == 0 && cube->GetLodCount() == 1);
    CHECK(cube->GetIndexRange(0, 3).count == cube->GetIndexRange(0, 0).count);
}

static void TestSixteenBitIndicesStay()
{
    auto sphere = Sphere();
    const std::vector<uint32_t> wide = Indices(*sphere);
    auto narrow = std::make_unique<IndexData>(IndexType::UInt16);
    narrow->SetIndices(std::vector<uint16_t>(wide.begin(), wide.end()));
    sphere->SetIndexData(std::move(narrow));
    CHECK(sphere->GenerateLods() > 0);
    CHECK(sphere->GetIndexData()->GetIndexType() == IndexType::UInt16);
    sphere->ClearLods();
    CHECK(sphere->GetIndexData()->GetIndexType() == IndexType::UInt16 && Indices(*sphere) == wide);
}

// Normals and tangents are made from level 0 only: the levels' triangles would otherwise count twice.
static void TestNormalsComeFromLevelZero()
{
    auto plain = Sphere(32), levelled = Sphere(32);
    levelled->GenerateLods();
    plain->GenerateNormals();
    levelled->GenerateNormals();
    bool same = true;
    for (size_t v = 0; v < plain->GetVertexData()->GetVertexCount(); ++v)
    {
        const XMFLOAT3 a = plain->GetVertexData()->GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Normal);
        const XMFLOAT3 b = levelled->GetVertexData()->GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Normal);
        same = same && std::fabs(a.x - b.x) < 1e-5f && std::fabs(a.y - b.y) < 1e-5f && std::fabs(a.z - b.z) < 1e-5f;
    }
    CHECK(same);
}

// Two submeshes (two materials) are simplified apart, but where they meet they keep the same vertices at every level: no crack opens.
static void TestSubmeshesStillMeet()
{
    auto plane = std::shared_ptr<MeshResource>(MeshResource::CreatePlane("plane", 10.0f, 10.0f, 40, 40));
    // a bump in the middle so there is something to keep, then two submeshes: the triangles left and right of x = 0
    VertexData& vertices = *plane->GetVertexData();
    for (size_t v = 0; v < vertices.GetVertexCount(); ++v)
    {
        XMFLOAT3 p = vertices.GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Position);
        p.y = std::exp(-(p.x * p.x + p.z * p.z) * 0.2f);
        vertices.SetAttribute(v, RHI::VertexAttributeType::Position, p);
    }
    const std::vector<uint32_t> all = Indices(*plane);
    std::vector<uint32_t> left, right;
    for (size_t t = 0; t < all.size(); t += 3)
    {
        float x = 0.0f;
        for (int k = 0; k < 3; ++k) x += vertices.GetAttribute<XMFLOAT3>(all[t + k], RHI::VertexAttributeType::Position).x;
        (x < 0.0f ? left : right).insert((x < 0.0f ? left : right).end(), all.begin() + t, all.begin() + t + 3);
    }
    std::vector<uint32_t> ordered = left;
    ordered.insert(ordered.end(), right.begin(), right.end());
    auto indices = std::make_unique<IndexData>(IndexType::UInt32);
    indices->SetIndices(ordered);
    plane->SetIndexData(std::move(indices));
    plane->AddSubMesh("left", 0, static_cast<uint32_t>(left.size()), 0);
    plane->AddSubMesh("right", static_cast<uint32_t>(left.size()), static_cast<uint32_t>(right.size()), 1);

    std::set<uint32_t> seam;
    {
        const std::set<uint32_t> a = VerticesOf(*plane, plane->GetIndexRange(0, 0)), b = VerticesOf(*plane, plane->GetIndexRange(1, 0));
        for (uint32_t v : a) if (b.count(v)) seam.insert(v);
    }
    CHECK(seam.size() > 10);

    CHECK(plane->GenerateLods() > 0);
    for (uint32_t l = 1; l < plane->GetLodCount(); ++l)
    {
        CHECK(plane->GetLods()[l - 1].ranges.size() == 2);
        const std::set<uint32_t> a = VerticesOf(*plane, plane->GetIndexRange(0, l)), b = VerticesOf(*plane, plane->GetIndexRange(1, l));
        std::set<uint32_t> seamA, seamB;
        for (uint32_t v : a) if (seam.count(v)) seamA.insert(v);
        for (uint32_t v : b) if (seam.count(v)) seamB.insert(v);
        CHECK(seamA == seamB && seamA.size() == seam.size());                   // every seam vertex, on both sides
        CHECK(plane->GetIndexRange(0, l).count < left.size());
    }
}

// ------------------------------------------------------------ choosing the level
static ExtractionCamera Camera(XMFLOAT3 eye, XMFLOAT3 target, float height = 1080.0f)
{
    ExtractionCamera c;
    XMStoreFloat4x4(&c.view, XMMatrixLookAtLH(XMLoadFloat3(&eye), XMLoadFloat3(&target), XMVectorSet(0, 1, 0, 0)));
    XMStoreFloat4x4(&c.projection, XMMatrixPerspectiveFovLH(XM_PIDIV4, 16.0f / 9.0f, 0.1f, 100000.0f));
    c.position = eye;
    c.viewportHeight = height;
    return c;
}

static void TestTheLevelFollowsTheScreen()
{
    auto sphere = Sphere();
    sphere->GenerateLods();
    const uint32_t last = sphere->GetLodCount() - 1;
    const ExtractionCamera camera = Camera({ 0, 0, 0 }, { 0, 0, 1 });
    ExtractionConfig config;

    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 0.0f, camera, config) == 0);          // inside it: full detail
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 1.0e5f, camera, config) == last);     // a speck: the coarsest
    uint32_t previous = 0;
    bool monotonic = true;
    for (float d = 0.5f; d < 5000.0f; d *= 1.5f)
    {
        const uint32_t l = SceneExtraction::SelectLod(*sphere, 1.0f, d, camera, config);
        monotonic = monotonic && l >= previous;
        previous = l;
    }
    CHECK(monotonic && previous == last);

    // the chosen level is within the error asked for, the next one is not
    const float d = 40.0f;
    const uint32_t l = SceneExtraction::SelectLod(*sphere, 1.0f, d, camera, config);
    const float pixels = SceneExtraction::PixelsPerMetre(camera, d);
    CHECK(sphere->GetLodError(l) * pixels <= config.meshLodPixels);
    if (l < last) CHECK(sphere->GetLodError(l + 1) * pixels > config.meshLodPixels);

    // a bigger object (scale) or a bigger window: finer, never coarser
    CHECK(SceneExtraction::SelectLod(*sphere, 10.0f, d, camera, config) <= l);
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, d, Camera({ 0, 0, 0 }, { 0, 0, 1 }, 4320.0f), config) <= l);

    // no viewport height known, or no error allowed: level 0
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 1.0e5f, Camera({ 0, 0, 0 }, { 0, 0, 1 }, 0.0f), config) == 0);
    ExtractionConfig exact;
    exact.meshLodPixels = 0.0f;
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 1.0e5f, camera, exact) == 0);

    // bias (global and the object's own), clamped to the levels there are; forced
    ExtractionConfig biased;
    biased.lodBias = 1;
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 0.0f, camera, biased) == 1);
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 0.0f, camera, biased, 1) == 2);
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 1.0e5f, camera, config, -99) == 0);
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 0.0f, camera, config, 99) == last);
    ExtractionConfig forced;
    forced.forcedLod = 2;
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 1.0e5f, camera, forced, 1) == 2);
    forced.forcedLod = 99;
    CHECK(SceneExtraction::SelectLod(*sphere, 1.0f, 0.0f, camera, forced) == last);

    // a mesh without levels is always level 0
    auto cube = std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f));
    CHECK(SceneExtraction::SelectLod(*cube, 1.0f, 1.0e5f, camera, forced) == 0);
}

// ------------------------------------------------------------ in the scene
static std::shared_ptr<Mesh> SphereMesh()
{
    auto resource = Sphere();
    resource->GenerateLods();
    return std::make_shared<Mesh>(resource, nullptr);
}

static Entity Add(Scene& scene, const char* name, XMFLOAT3 position, const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& material)
{
    Entity e = scene.CreateEntity(name);
    e.Get<TransformComponent>().position = position;
    auto& r = e.Add<MeshRendererComponent>();
    r.mesh = mesh;
    r.materials = { material };
    return e;
}

static const DrawItem* DrawAt(const BatchQueue& q, float x)
{
    for (const DrawItem& d : q.opaque)
        for (uint32_t k = 0; k < d.instanceCount; ++k)
            if (std::fabs(q.instances[d.firstInstance + k].world._41 - x) < 0.01f) return &d;
    return nullptr;
}

static void TestExtractionDrawsEachObjectAtItsLevel()
{
    Scene scene;
    auto mesh = SphereMesh();
    const uint32_t last = mesh->GetResource()->GetLodCount() - 1;
    auto material = std::make_shared<Material>("m", ShadingModel::Lit);
    Entity nearA = Add(scene, "near a", { 1.0f, 0, 5 }, mesh, material);
    Add(scene, "near b", { -1.0f, 0, 5 }, mesh, material);
    Add(scene, "far", { 0.0f, 0, 3000 }, mesh, material);
    TransformSystem::Update(scene);
    const ExtractionCamera camera = Camera({ 0, 0, 0 }, { 0, 0, 1 });

    SceneExtraction extraction;
    BatchQueue q;
    RenderStatistics stats;
    extraction.Extract(scene, camera, q, stats);
    CHECK(q.opaque.size() == 2);                                                // the two near ones are one instanced draw
    const DrawItem* nearDraw = DrawAt(q, 1.0f);
    const DrawItem* farDraw = DrawAt(q, 0.0f);
    CHECK(nearDraw && farDraw && nearDraw != farDraw);
    if (nearDraw && farDraw)
    {
        CHECK(nearDraw->lod == 0 && nearDraw->instanceCount == 2);
        CHECK(farDraw->lod == last && farDraw->instanceCount == 1);
    }
    CHECK(stats.objectsCoarser == 1);

    // the object's own bias splits it from its twin
    nearA.Get<MeshRendererComponent>().lodBias = 1;
    extraction.Extract(scene, camera, q, stats = {});
    CHECK(q.opaque.size() == 3);
    if (const DrawItem* d = DrawAt(q, 1.0f)) CHECK(d->lod == 1);
    nearA.Get<MeshRendererComponent>().lodBias = 0;

    // frozen far away: the near ones are chosen as if from there
    ExtractionConfig frozen;
    frozen.lodFrozen = true;
    frozen.lodFrozenAt = { 0.0f, 0.0f, 6000.0f };
    extraction.SetConfig(frozen);
    extraction.Extract(scene, camera, q, stats = {});
    if (const DrawItem* d = DrawAt(q, 1.0f)) CHECK(d->lod > 0);

    // colour by level: the draw's material is its level's colour
    ExtractionConfig coloured;
    for (int i = 0; i < 3; ++i) coloured.lodColours.push_back(std::make_shared<Material>("lod", ShadingModel::Lit));
    extraction.SetConfig(coloured);
    extraction.Extract(scene, camera, q, stats = {});
    if (const DrawItem* d = DrawAt(q, 1.0f)) CHECK(d->material == coloured.lodColours[0]);
    if (const DrawItem* d = DrawAt(q, 0.0f)) CHECK(d->material == coloured.lodColours[2]);      // deeper levels share the last colour

    // too small to see: not drawn, but it still casts
    ExtractionConfig tiny;
    tiny.minScreenSize = 0.01f;
    extraction.SetConfig(tiny);
    extraction.Extract(scene, camera, q, stats = {});
    CHECK(DrawAt(q, 0.0f) == nullptr && stats.objectsTooSmall == 1);

    // shadows: one level coarser than what the camera sees; without a camera, level 0
    extraction.SetConfig(ExtractionConfig{});
    std::vector<ShadowCaster> casters;
    std::vector<DirectX::BoundingSphere> bounds;
    extraction.ExtractShadowCasters(scene, casters, bounds, &camera);
    CHECK(casters.size() == 3);
    for (const ShadowCaster& c : casters)
        CHECK(c.lod == (c.world._43 > 100.0f ? last : 1u));
    extraction.ExtractShadowCasters(scene, casters, bounds, nullptr);
    for (const ShadowCaster& c : casters) CHECK(c.lod == 0);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);      // (a crash must not take the lines before it along)
    struct { const char* name; void (*fn)(); } tests[] = {
        { "levels: fewer triangles, same vertices, appended",      TestLevelsGetCoarser },
        { "levels: cleared, replaced, dropped with new indices",    TestWhatDropsTheLevels },
        { "levels: 16-bit index buffers stay 16-bit",                TestSixteenBitIndicesStay },
        { "levels: normals are made from level 0",                   TestNormalsComeFromLevelZero },
        { "levels: two submeshes still meet at every level",         TestSubmeshesStillMeet },
        { "choice: by on-screen error, bias, forced",                TestTheLevelFollowsTheScreen },
        { "extraction: levels, bias, freeze, colours, small, shadows", TestExtractionDrawsEachObjectAtItsLevel },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    if (g_failed) { std::printf("%d check(s) failed\n", g_failed); return 1; }
    std::printf("mesh_lod_tests: all passed\n");
    return 0;
}
