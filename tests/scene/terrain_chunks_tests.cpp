// Terrain chunks: how a height grid is cut into pieces. Pure arithmetic: no GPU, no window.
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainChunks.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// Every cell of the grid is in exactly one chunk, and no chunk reaches outside the grid.
static void CheckCoverage(uint32_t columns, uint32_t rows, uint32_t cells)
{
    Heightfield ground(columns, rows, 1.0f);
    const std::vector<TerrainChunk> chunks = TerrainChunks::Split(ground, cells);
    std::vector<int> seen(static_cast<size_t>(columns - 1) * (rows - 1), 0);
    for (const TerrainChunk& c : chunks)
    {
        CHECK(c.columns >= 2 && c.rows >= 2);
        CHECK(c.firstColumn + c.columns <= columns && c.firstRow + c.rows <= rows);
        for (uint32_t r = 0; r + 1 < c.rows; ++r)
            for (uint32_t col = 0; col + 1 < c.columns; ++col)
                ++seen[static_cast<size_t>(c.firstRow + r) * (columns - 1) + (c.firstColumn + col)];
    }
    bool once = true;
    for (int n : seen) once = once && n == 1;
    CHECK(once);
}

static void TestEveryCellBelongsToOneChunk()
{
    CheckCoverage(129, 129, 64);        // exactly 2 x 2
    CheckCoverage(101, 71, 64);         // 100 x 70 cells: the last chunk of each side is smaller
    CheckCoverage(5, 5, 64);            // smaller than one chunk
    CheckCoverage(2, 2, 64);            // one cell
    CheckCoverage(257, 33, 32);
    CheckCoverage(1025, 1025, 64);      // the old single-mesh limit: 16 x 16 chunks
    CheckCoverage(300, 20, 7);          // a size that divides nothing
}

static void TestLayoutAndOrder()
{
    Heightfield ground(101, 71, 1.0f);   // 100 x 70 cells, 64 per chunk -> 2 x 2 chunks
    CHECK(TerrainChunks::CountAlong(101, 64) == 2 && TerrainChunks::CountAlong(71, 64) == 2);
    const std::vector<TerrainChunk> chunks = TerrainChunks::Split(ground, 64);
    CHECK(chunks.size() == 4);

    // row by row from the (-x, -z) corner
    CHECK(chunks[0].indexX == 0 && chunks[0].indexZ == 0 && chunks[1].indexX == 1 && chunks[1].indexZ == 0);
    CHECK(chunks[2].indexX == 0 && chunks[2].indexZ == 1 && chunks[3].indexX == 1 && chunks[3].indexZ == 1);

    // 64 cells = 65 samples; the rest is 36 cells = 37 samples (columns) and 6 cells = 7 samples (rows)
    CHECK(chunks[0].columns == 65 && chunks[0].rows == 65);
    CHECK(chunks[1].columns == 37 && chunks[1].rows == 65);
    CHECK(chunks[2].columns == 65 && chunks[2].rows == 7);
    CHECK(chunks[3].columns == 37 && chunks[3].rows == 7);
}

static void TestNeighboursShareTheirBorder()
{
    Heightfield ground(260, 200, 1.0f);
    const std::vector<TerrainChunk> chunks = TerrainChunks::Split(ground, 32);
    const uint32_t countX = TerrainChunks::CountAlong(260, 32), countZ = TerrainChunks::CountAlong(200, 32);
    CHECK(chunks.size() == static_cast<size_t>(countX) * countZ);
    for (uint32_t iz = 0; iz < countZ; ++iz)
        for (uint32_t ix = 0; ix < countX; ++ix)
        {
            const TerrainChunk& c = chunks[iz * countX + ix];
            CHECK(c.indexX == ix && c.indexZ == iz);
            if (ix + 1 < countX)    // the next chunk starts on this one's last column
                CHECK(chunks[iz * countX + ix + 1].firstColumn == c.firstColumn + c.columns - 1);
            if (iz + 1 < countZ)
                CHECK(chunks[(iz + 1) * countX + ix].firstRow == c.firstRow + c.rows - 1);
        }
    // the last chunk ends exactly on the last sample
    const TerrainChunk& last = chunks.back();
    CHECK(last.firstColumn + last.columns == 260 && last.firstRow + last.rows == 200);
}

static void TestHeightRangeIsTight()
{
    Heightfield ground(129, 129, 1.0f);
    ground.FillNoise(5, 20.0f, 40.0f, 4);
    const std::vector<TerrainChunk> chunks = TerrainChunks::Split(ground, 32);
    for (const TerrainChunk& c : chunks)
    {
        float lo = 1e30f, hi = -1e30f;
        for (uint32_t r = 0; r < c.rows; ++r)
            for (uint32_t col = 0; col < c.columns; ++col)
            {
                const float h = ground.At(c.firstColumn + col, c.firstRow + r);
                lo = h < lo ? h : lo;
                hi = h > hi ? h : hi;
            }
        CHECK(c.minHeight == lo && c.maxHeight == hi);       // exact: it is a min / max, not an estimate
    }

    // a spike on the border between two chunks is in BOTH ranges (they share that sample); a spike inside one is in that one only
    Heightfield flat(65, 65, 1.0f);
    flat.At(32, 10) = 7.0f;             // column 32 = the border of 2 chunks of 32 cells
    flat.At(5, 50) = -3.0f;
    const std::vector<TerrainChunk> c2 = TerrainChunks::Split(flat, 32);
    CHECK(c2.size() == 4);
    CHECK(c2[0].maxHeight == 7.0f && c2[1].maxHeight == 7.0f && c2[2].maxHeight == 0.0f && c2[3].maxHeight == 0.0f);
    CHECK(c2[2].minHeight == -3.0f && c2[0].minHeight == 0.0f && c2[1].minHeight == 0.0f && c2[3].minHeight == 0.0f);
}

static void TestChunkSizeIsKeptInsideTheLimits()
{
    CHECK(TerrainChunks::ClampCells(0) == TerrainChunks::kMinCells);
    CHECK(TerrainChunks::ClampCells(1) == TerrainChunks::kMinCells);
    CHECK(TerrainChunks::ClampCells(64) == 64);
    CHECK(TerrainChunks::ClampCells(100000) == TerrainChunks::kMaxCells);

    // a request of 0 cells must not divide by zero or make a mesh per cell
    Heightfield ground(65, 65, 1.0f);
    CHECK(TerrainChunks::Split(ground, 0).size() == (64u / TerrainChunks::kMinCells) * (64u / TerrainChunks::kMinCells));
    // the biggest chunk still fits a mesh: (256 + 1)^2 = 66049 vertices
    Heightfield big(1025, 1025, 1.0f);
    for (const TerrainChunk& c : TerrainChunks::Split(big, 100000))
        CHECK(static_cast<uint64_t>(c.columns) * c.rows <= 257u * 257u);
    CHECK(TerrainChunks::Split(big, 100000).size() == 16);       // 1024 cells / 256
}

int main()
{
    TestEveryCellBelongsToOneChunk();
    TestLayoutAndOrder();
    TestNeighboursShareTheirBorder();
    TestHeightRangeIsTight();
    TestChunkSizeIsKeptInsideTheLimits();
    if (g_failed) { std::printf("terrain_chunks_tests: %d check(s) FAILED\n", g_failed); return 1; }
    std::printf("terrain_chunks_tests: all passed\n");
    return 0;
}
