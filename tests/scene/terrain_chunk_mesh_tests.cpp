// Terrain chunk meshes: one mesh per chunk, in the terrain's own space, that together are the same ground as one big mesh, with
// no crack and no lighting seam where two chunks meet. No GPU, no window: meshes are built without a device.
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainChunks.h"
#include "resources/mesh/Mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <tuple>
#include <vector>

using namespace DXEngine;
using RHI::VertexAttributeType;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

static DirectX::XMFLOAT3 Pos(const MeshResource& m, size_t v)  { return m.GetVertexData()->GetAttribute<DirectX::XMFLOAT3>(v, VertexAttributeType::Position); }
static DirectX::XMFLOAT3 Nrm(const MeshResource& m, size_t v)  { return m.GetVertexData()->GetAttribute<DirectX::XMFLOAT3>(v, VertexAttributeType::Normal); }
static DirectX::XMFLOAT4 Tan(const MeshResource& m, size_t v)  { return m.GetVertexData()->GetAttribute<DirectX::XMFLOAT4>(v, VertexAttributeType::Tangent); }
static DirectX::XMFLOAT2 Uv(const MeshResource& m, size_t v)   { return m.GetVertexData()->GetAttribute<DirectX::XMFLOAT2>(v, VertexAttributeType::TexCoord0); }

// everything one vertex says, so two vertices can be compared whole
struct Vertex
{
    std::array<float, 3> p, n; std::array<float, 4> t; std::array<float, 2> uv;
    bool operator==(const Vertex& o) const { return p == o.p && n == o.n && t == o.t && uv == o.uv; }
};
static Vertex Read(const MeshResource& m, size_t v)
{
    const auto p = Pos(m, v); const auto n = Nrm(m, v); const auto t = Tan(m, v); const auto uv = Uv(m, v);
    return Vertex{ { p.x, p.y, p.z }, { n.x, n.y, n.z }, { t.x, t.y, t.z, t.w }, { uv.x, uv.y } };
}

static Heightfield Hills(uint32_t columns, uint32_t rows, float spacing = 1.0f)
{
    Heightfield ground(columns, rows, spacing);
    ground.FillNoise(11, 9.0f, 17.0f, 4);
    return ground;
}

// the vertex of a grid sample, as the chunk's mesh holds it (row-major inside the chunk)
static size_t VertexOf(const TerrainChunk& c, uint32_t gridColumn, uint32_t gridRow)
{
    return static_cast<size_t>(gridRow - c.firstRow) * c.columns + (gridColumn - c.firstColumn);
}

static void TestEveryVertexIsTheSampleItStandsFor()
{
    const Heightfield ground = Hills(70, 45, 1.5f);
    const auto meshes = TerrainBuilder::BuildChunkMeshes(ground, 16, 3.0f, nullptr);
    CHECK(meshes.size() == TerrainChunks::CountAlong(70, 16) * TerrainChunks::CountAlong(45, 16));
    for (const auto& cm : meshes)
    {
        const MeshResource& m = *cm.mesh->GetResource();
        CHECK(m.GetVertexData()->GetVertexCount() == static_cast<size_t>(cm.chunk.columns) * cm.chunk.rows);
        for (uint32_t r = 0; r < cm.chunk.rows; ++r)
            for (uint32_t col = 0; col < cm.chunk.columns; ++col)
            {
                const uint32_t gc = cm.chunk.firstColumn + col, gr = cm.chunk.firstRow + r;
                const size_t v = VertexOf(cm.chunk, gc, gr);
                const auto p = Pos(m, v);
                const auto n = Nrm(m, v);
                const auto t = Tan(m, v);
                const auto uv = Uv(m, v);
                CHECK(p.x == ground.SampleX(gc) && p.z == ground.SampleZ(gr) && p.y == ground.At(gc, gr));
                float nx, ny, nz;
                ground.NormalAt(p.x, p.z, nx, ny, nz);
                CHECK(Near(n.x, nx, 1e-6f) && Near(n.y, ny, 1e-6f) && Near(n.z, nz, 1e-6f));             // the whole terrain's normal
                CHECK(Near(uv.x, gc / 69.0f * 3.0f, 1e-5f) && Near(uv.y, gr / 44.0f * 3.0f, 1e-5f));     // the whole terrain's UV
                CHECK(Near(t.x * t.x + t.y * t.y + t.z * t.z, 1.0f, 1e-4f));                             // a unit tangent ...
                CHECK(Near(t.x * n.x + t.y * n.y + t.z * n.z, 0.0f, 1e-4f));                             // ... square to the normal
                CHECK(t.w == 1.0f || t.w == -1.0f);
            }
    }
}

static void TestNeighboursAgreeOnTheirBorder()
{
    // 3 x 3 chunks with different slopes everywhere: every sample is built once per chunk that holds it (up to 4), and all those
    // copies must be the same vertex in every attribute
    const Heightfield ground = Hills(49, 49, 2.0f);
    const auto meshes = TerrainBuilder::BuildChunkMeshes(ground, 16, 2.0f, nullptr);
    CHECK(meshes.size() == 9);
    std::map<std::pair<uint32_t, uint32_t>, std::vector<Vertex>> copies;
    for (const auto& cm : meshes)
        for (uint32_t r = 0; r < cm.chunk.rows; ++r)
            for (uint32_t col = 0; col < cm.chunk.columns; ++col)
                copies[{ cm.chunk.firstColumn + col, cm.chunk.firstRow + r }].push_back(Read(*cm.mesh->GetResource(), VertexOf(cm.chunk, cm.chunk.firstColumn + col, cm.chunk.firstRow + r)));
    size_t shared = 0, corners = 0;
    for (const auto& [sample, list] : copies)
    {
        for (const Vertex& v : list) CHECK(v == list.front());
        if (list.size() > 1) ++shared;
        if (list.size() == 4) ++corners;
    }
    CHECK(shared == 2 * 49 + 2 * 49 - 4 && corners == 4);                              // the 4 border lines (the 4 crossings are held by 4 chunks)
    CHECK(copies.size() == 49u * 49u);                                                // and every sample of the ground is somewhere
}

// a triangle as a sorted list of its three corner positions, so triangles can be compared as a set
using Corner = std::tuple<float, float, float>;
using Triangle = std::array<Corner, 3>;
static std::vector<Triangle> Triangles(const MeshResource& m)
{
    std::vector<Triangle> out;
    for (size_t i = 0; i + 2 < m.GetIndexData()->GetIndexCount(); i += 3)
    {
        Triangle t;
        for (int k = 0; k < 3; ++k) { const auto p = Pos(m, m.GetIndexData()->GetIndex(i + k)); t[k] = { p.x, p.y, p.z }; }
        // keep the winding: rotate so the smallest corner is first
        const int first = static_cast<int>(std::min_element(t.begin(), t.end()) - t.begin());
        std::rotate(t.begin(), t.begin() + first, t.end());
        out.push_back(t);
    }
    return out;
}

static void TestChunksTogetherAreTheSingleMesh()
{
    const Heightfield ground = Hills(41, 29, 1.0f);
    auto whole = Mesh::CreateTerrain(nullptr, ground, 1.0f);
    std::vector<Triangle> expected = Triangles(*whole->GetResource());
    std::vector<Triangle> got;
    for (const auto& cm : TerrainBuilder::BuildChunkMeshes(ground, 8, 1.0f, nullptr))
    {
        const std::vector<Triangle> part = Triangles(*cm.mesh->GetResource());
        got.insert(got.end(), part.begin(), part.end());
    }
    CHECK(got.size() == expected.size() && got.size() == 2u * 40u * 28u);        // no cell twice, none missing
    std::sort(expected.begin(), expected.end());
    std::sort(got.begin(), got.end());
    CHECK(got == expected);                                                      // the same triangles, wound the same way
}

static void TestFlatAndPlanarGroundLightsLikeTheSingleMesh()
{
    // on a plane every triangle has the same tangent, so the tangent made from the slope must be the one the triangles give
    Heightfield ramp(33, 33, 1.0f);
    for (uint32_t r = 0; r < 33; ++r)
        for (uint32_t c = 0; c < 33; ++c) ramp.At(c, r) = 0.3f * ramp.SampleX(c) - 0.2f * ramp.SampleZ(r);
    auto whole = Mesh::CreateTerrain(nullptr, ramp, 2.0f);
    for (const auto& cm : TerrainBuilder::BuildChunkMeshes(ramp, 8, 2.0f, nullptr))
        for (uint32_t r = 2; r + 2 < cm.chunk.rows; ++r)          // away from the edge of the whole ground, where the single mesh clamps
            for (uint32_t col = 2; col + 2 < cm.chunk.columns; ++col)
            {
                const uint32_t gc = cm.chunk.firstColumn + col, gr = cm.chunk.firstRow + r;
                const auto a = Tan(*cm.mesh->GetResource(), VertexOf(cm.chunk, gc, gr));
                const auto b = Tan(*whole->GetResource(), static_cast<size_t>(gr) * 33 + gc);
                CHECK(Near(a.x, b.x, 1e-3f) && Near(a.y, b.y, 1e-3f) && Near(a.z, b.z, 1e-3f) && a.w == b.w);
            }

    // flat ground is lit face up: every triangle's front side is the up side (the winding of CreateTerrain)
    Heightfield flat(17, 17, 1.0f);
    for (const auto& cm : TerrainBuilder::BuildChunkMeshes(flat, 8, 1.0f, nullptr))
    {
        const MeshResource& m = *cm.mesh->GetResource();
        for (size_t i = 0; i + 2 < m.GetIndexData()->GetIndexCount(); i += 3)
        {
            const auto p0 = Pos(m, m.GetIndexData()->GetIndex(i)), p1 = Pos(m, m.GetIndexData()->GetIndex(i + 1)), p2 = Pos(m, m.GetIndexData()->GetIndex(i + 2));
            // y of (p1 - p0) x (p2 - p0), seen from above with a left-handed view: positive = front faces up
            const float ny = (p1.z - p0.z) * (p2.x - p0.x) - (p1.x - p0.x) * (p2.z - p0.z);
            CHECK(ny > 0.0f);
        }
    }
}

static void TestEachMeshStaysInsideItsChunk()
{
    const Heightfield ground = Hills(60, 60, 1.0f);
    for (const auto& cm : TerrainBuilder::BuildChunkMeshes(ground, 20, 1.0f, nullptr))
    {
        const BoundingBox& box = cm.mesh->GetResource()->GetBoundingBox();
        CHECK(Near(box.min.x, ground.SampleX(cm.chunk.firstColumn)) && Near(box.max.x, ground.SampleX(cm.chunk.firstColumn + cm.chunk.columns - 1)));
        CHECK(Near(box.min.z, ground.SampleZ(cm.chunk.firstRow)) && Near(box.max.z, ground.SampleZ(cm.chunk.firstRow + cm.chunk.rows - 1)));
        CHECK(Near(box.min.y, cm.chunk.minHeight) && Near(box.max.y, cm.chunk.maxHeight));       // the chunk's height range is the mesh's
    }
}

static void TestAGroundBiggerThanOneMeshCanBeBuilt()
{
    // 1100 samples wide is over the 1025 one mesh may hold; in chunks of 128 cells no mesh is bigger than 129 x 129
    const Heightfield ground = Hills(1100, 40, 1.0f);
    const auto meshes = TerrainBuilder::BuildChunkMeshes(ground, 128, 1.0f, nullptr);
    CHECK(meshes.size() == 9);                                   // ceil(1099 / 128) = 9 across, 1 deep
    size_t triangles = 0;
    for (const auto& cm : meshes)
    {
        CHECK(cm.mesh->GetResource()->GetVertexData()->GetVertexCount() <= 129u * 129u);
        triangles += cm.mesh->GetResource()->GetIndexData()->GetIndexCount() / 3;
    }
    CHECK(triangles == 2u * 1099u * 39u);
}

// A coarse level covers the chunk exactly once, wound like the full mesh, and keeps every sample of the border: so it meets any
// neighbour, at any level, without a crack.
static void TestCoarseLevelsCoverTheChunkAndKeepItsBorder()
{
    const struct { uint32_t columns, rows; } sizes[] = { { 65, 65 }, { 17, 17 }, { 22, 13 }, { 6, 65 }, { 129, 8 } };
    for (const auto& size : sizes)
        for (const uint32_t step : { 2u, 4u, 8u })
        {
            const auto triangles = TerrainChunks::LodTriangles(size.columns, size.rows, step);
            if (size.columns < 2 * step + 1 || size.rows < 2 * step + 1) { CHECK(triangles.empty()); continue; }
            CHECK(!triangles.empty() && triangles.size() % 3 == 0);

            long long doubled = 0;                                        // twice the area covered, in cells
            std::map<std::pair<uint32_t, uint32_t>, int> edges;
            bool sameWinding = true;
            for (size_t t = 0; t + 2 < triangles.size(); t += 3)
            {
                long long x[3], z[3];
                for (int i = 0; i < 3; ++i) { x[i] = triangles[t + i] % size.columns; z[i] = triangles[t + i] / size.columns; }
                const long long area = (x[1] - x[0]) * (z[2] - z[0]) - (x[2] - x[0]) * (z[1] - z[0]);
                sameWinding = sameWinding && area < 0;                     // as the full mesh: (x, z), (x, z+1), (x+1, z)
                doubled -= area;
                for (int i = 0; i < 3; ++i) ++edges[{ triangles[t + i], triangles[t + (i + 1) % 3] }];
            }
            CHECK(sameWinding);
            CHECK(doubled == 2ll * (size.columns - 1) * (size.rows - 1));

            // every edge is shared with the triangle on its other side, or is one sample long on the border
            size_t border = 0;
            bool closed = true;
            for (const auto& [edge, count] : edges)
            {
                if (count != 1) closed = false;
                if (edges.count({ edge.second, edge.first })) continue;
                const int ax = edge.first % size.columns, az = edge.first / size.columns, bx = edge.second % size.columns, bz = edge.second / size.columns;
                const bool alongX = az == bz && (az == 0 || az == static_cast<int>(size.rows) - 1) && std::abs(ax - bx) == 1;
                const bool alongZ = ax == bx && (ax == 0 || ax == static_cast<int>(size.columns) - 1) && std::abs(az - bz) == 1;
                if (!alongX && !alongZ) closed = false;
                ++border;
            }
            CHECK(closed);
            CHECK(border == 2u * (size.columns - 1) + 2u * (size.rows - 1));
        }
}

static void TestCoarseLevelsKnowHowFarOffTheyAre()
{
    Heightfield ground(17, 17, 1.0f);
    const auto full = TerrainChunks::Describe(ground, 16, 0);
    const auto triangles = TerrainChunks::LodTriangles(17, 17, 4);
    CHECK(TerrainChunks::LodError(ground, full, triangles) == 0.0f);            // flat: nothing lost

    ground.At(6, 6) = 3.0f;                                                     // a spike the coarse level steps over
    CHECK(Near(TerrainChunks::LodError(ground, full, triangles), 3.0f));
    ground.At(6, 6) = 0.0f;
    ground.At(7, 0) = 3.0f;                                                     // on the border: every level keeps it
    CHECK(TerrainChunks::LodError(ground, full, triangles) < 3.0f - 1e-3f);

    const Heightfield hills = Hills(65, 65);
    const auto meshes = TerrainBuilder::BuildChunkMeshes(hills, 64, 1.0f, nullptr);
    CHECK(meshes.size() == 1);
    const TerrainChunkMesh& chunk = meshes.front();
    const MeshResource& m = *chunk.mesh->GetResource();
    size_t triangleCount = m.GetIndexData()->GetIndexCount() / 3;
    float error = 0.0f;
    for (const TerrainLod& lod : chunk.lods)
    {
        CHECK(lod.mesh);
        if (!lod.mesh) return;
        const MeshResource& coarse = *lod.mesh->GetResource();
        const size_t count = coarse.GetIndexData()->GetIndexCount() / 3;
        CHECK(count < triangleCount);                                           // each level is cheaper ...
        CHECK(lod.error >= error && lod.error > 0.0f);                          // ... and further off
        triangleCount = count;
        error = lod.error;
        bool same = true;                                                       // its vertices are the full mesh's own
        for (size_t v = 0; v < coarse.GetVertexData()->GetVertexCount(); ++v)
        {
            const auto p = Pos(coarse, v);
            const auto column = static_cast<uint32_t>(std::lround(p.x / hills.Spacing() + (hills.Columns() - 1) * 0.5f));
            const auto row = static_cast<uint32_t>(std::lround(p.z / hills.Spacing() + (hills.Rows() - 1) * 0.5f));
            same = same && Read(coarse, v) == Read(m, VertexOf(chunk.chunk, column, row));
        }
        CHECK(same);
    }
}

int main()
{
    TestEveryVertexIsTheSampleItStandsFor();
    TestNeighboursAgreeOnTheirBorder();
    TestChunksTogetherAreTheSingleMesh();
    TestFlatAndPlanarGroundLightsLikeTheSingleMesh();
    TestEachMeshStaysInsideItsChunk();
    TestAGroundBiggerThanOneMeshCanBeBuilt();
    TestCoarseLevelsCoverTheChunkAndKeepItsBorder();
    TestCoarseLevelsKnowHowFarOffTheyAre();
    if (g_failed) { std::printf("terrain_chunk_mesh_tests: %d check(s) FAILED\n", g_failed); return 1; }
    std::printf("terrain_chunk_mesh_tests: all passed\n");
    return 0;
}
