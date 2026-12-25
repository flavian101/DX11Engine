// A mesh's shape alone, for the shadow maps (DepthMesh): the same triangles in the same order, points that are the same are one vertex, and the
// meshes that have no such copy say so. No GPU; that the shadows come out the same is depth_mesh_render_tests' business (GPU).
#include "resources/mesh/DepthMesh.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <cstdio>
#include <cstring>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static bool Same(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// Every corner of every triangle of the copy lies where the mesh's own does (and has its texture coordinate).
static bool SameTriangles(const MeshResource& mesh, const DepthMesh& copy, bool texCoords)
{
    const VertexData& from = *mesh.GetVertexData();
    const IndexData& indices = *mesh.GetIndexData();
    if (copy.indices.GetIndexCount() != indices.GetIndexCount()) return false;
    for (size_t i = 0; i < indices.GetIndexCount(); ++i)
    {
        const uint32_t a = indices.GetIndex(i), b = copy.indices.GetIndex(i);
        if (b >= copy.vertices.GetVertexCount()) return false;
        if (!Same(from.GetAttribute<XMFLOAT3>(a, RHI::VertexAttributeType::Position), copy.vertices.GetAttribute<XMFLOAT3>(b, RHI::VertexAttributeType::Position))) return false;
        if (!texCoords) continue;
        const XMFLOAT2 u = from.GetAttribute<XMFLOAT2>(a, RHI::VertexAttributeType::TexCoord0), v = copy.vertices.GetAttribute<XMFLOAT2>(b, RHI::VertexAttributeType::TexCoord0);
        if (u.x != v.x || u.y != v.y) return false;
    }
    return true;
}

static void TestCube()
{
    const std::shared_ptr<MeshResource> cube = Mesh::CreateCube(nullptr)->GetResource();
    CHECK(cube->GetVertexData()->GetVertexCount() == 24);                 // a corner for each of its three sides
    const std::optional<DepthMesh> solid = DepthMesh::Build(*cube, false), pictured = DepthMesh::Build(*cube, true);
    CHECK(solid && pictured);
    if (!solid || !pictured) return;
    CHECK(solid->vertices.GetVertexCount() == 8 && solid->vertices.GetLayout().GetStride() == 12);
    CHECK(solid->indices.GetIndexType() == IndexType::UInt16 && SameTriangles(*cube, *solid, false));
    CHECK(pictured->vertices.GetVertexCount() > 8 && pictured->vertices.GetLayout().GetStride() == 20 && SameTriangles(*cube, *pictured, true));
    CHECK(solid->vertices.GetLayout().GetHash() == DepthMesh::Layout(false).GetHash() && pictured->vertices.GetLayout().GetHash() == DepthMesh::Layout(true).GetHash());
}

// The levels of detail are ranges of the same index buffer: they mean the same triangles in the copy.
static void TestLevels()
{
    const std::shared_ptr<Mesh> ball = Mesh::CreateSphere(nullptr, 1.0f, 400);
    CHECK(ball->GenerateLods() > 0);
    const MeshResource& mesh = *ball->GetResource();
    CHECK(mesh.GetIndexData()->GetIndexCount() > mesh.GetBaseIndexCount() && mesh.GetVertexData()->GetVertexCount() > 0xffff);
    const std::optional<DepthMesh> copy = DepthMesh::Build(mesh, false);
    CHECK(copy && SameTriangles(mesh, *copy, false));
    if (!copy) return;
    CHECK(copy->vertices.GetVertexCount() < mesh.GetVertexData()->GetVertexCount());
    CHECK(copy->indices.GetIndexType() == (copy->vertices.GetVertexCount() <= 0xffff ? IndexType::UInt16 : IndexType::UInt32));
    // numbered as they are first used: every new one is the next
    uint32_t next = 0;
    bool inOrder = true;
    for (size_t i = 0; i < copy->indices.GetIndexCount(); ++i)
    {
        const uint32_t v = copy->indices.GetIndex(i);
        if (v == next) ++next;
        else if (v > next) inOrder = false;
    }
    CHECK(inOrder && next == copy->vertices.GetVertexCount());
}

// -0 and 0 are one place; two points a hair apart are two.
static void TestWhatIsTheSame()
{
    VertexLayout layout;
    layout.Position();
    layout.Normal();
    layout.Finalize();
    auto vertices = std::make_unique<VertexData>(layout);
    vertices->Resize(6);
    const XMFLOAT3 places[6] = { { 0.0f, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { -0.0f, 0, 0 }, { 1, 0, 0 }, { 0, 1.0000001f, 0 } };
    for (size_t i = 0; i < 6; ++i)
    {
        vertices->SetAttribute(i, RHI::VertexAttributeType::Position, places[i]);
        vertices->SetAttribute(i, RHI::VertexAttributeType::Normal, XMFLOAT3{ static_cast<float>(i), 0, 0 });
    }
    auto indices = std::make_unique<IndexData>();
    indices->AddTriangle(0, 1, 2);
    indices->AddTriangle(3, 4, 5);
    MeshResource mesh("two");
    mesh.SetVertexData(std::move(vertices));
    mesh.SetIndexData(std::move(indices));
    const std::optional<DepthMesh> copy = DepthMesh::Build(mesh, false);
    CHECK(copy && copy->vertices.GetVertexCount() == 4);
    CHECK(!DepthMesh::Suits(mesh, true) && !DepthMesh::Build(mesh, true));             // it has no texture coordinates to keep
    if (copy) CHECK(copy->indices.GetIndex(3) == 0 && copy->indices.GetIndex(4) == 1 && copy->indices.GetIndex(5) == 3);
}

static void TestWhoHasNone()
{
    MeshResource empty("empty");
    CHECK(!DepthMesh::Suits(empty, false) && !DepthMesh::Build(empty, false));
    for (const VertexLayout& layout : { VertexLayout::CreateSkinned(), VertexLayout::CreateTerrainPatch() })
    {
        auto vertices = std::make_unique<VertexData>(layout);
        vertices->Resize(3);
        auto indices = std::make_unique<IndexData>();
        indices->AddTriangle(0, 1, 2);
        MeshResource mesh("other");
        mesh.SetVertexData(std::move(vertices));
        mesh.SetIndexData(std::move(indices));
        CHECK(!DepthMesh::Suits(mesh, false) && !DepthMesh::Build(mesh, false));
    }
    // without a device there are no buffers, and asking again and again is fine
    const std::shared_ptr<Mesh> cube = Mesh::CreateCube(nullptr);
    CHECK(!cube->GetDepthBuffers(false) && !cube->GetDepthBuffers(true) && !cube->GetDepthBuffers(false));
}

int main()
{
    TestCube();
    TestLevels();
    TestWhatIsTheSame();
    TestWhoHasNone();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
