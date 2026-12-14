#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class Heightfield;
    class Mesh;

    // ==================================================================
    // A terrain too big for one mesh is cut into CHUNKS: square pieces of the height grid, each of which becomes its own mesh.
    // A chunk is only a window on the Heightfield (which sample it starts at, how many it has) plus the lowest and highest
    // height inside it; the heights themselves stay in the one Heightfield, so gameplay still asks the whole ground and never
    // has to know where a seam is.
    //
    // Neighbouring chunks SHARE the row or column of samples between them. Both draw that border from the same numbers, so
    // there is no crack, and every grid CELL (the quad between four samples) belongs to exactly one chunk.
    //
    // No GPU, no window: this is arithmetic on the grid.
    // ==================================================================
    struct TerrainChunk
    {
        uint32_t indexX = 0, indexZ = 0;        // which chunk, counted from the (-x, -z) corner
        uint32_t firstColumn = 0, firstRow = 0; // the first sample (a sample at the chunk's -x / -z edge)
        uint32_t columns = 0, rows = 0;         // samples across / deep, shared edges included (cells = columns - 1)
        float    minHeight = 0.0f, maxHeight = 0.0f;   // over every sample of the chunk, edges included
    };

    // LEVEL OF DETAIL. A chunk far away, or one on flat ground, is drawn from fewer samples: every 2nd, 4th or 8th inside, but EVERY
    // sample along the chunk's border. Two neighbours therefore always meet in the very same points, whatever level each is drawn at:
    // no cracks, and no chunk has to know about another.
    struct TerrainLod
    {
        std::shared_ptr<Mesh> mesh;     // null = the chunk has no such level (too small), or it was not built (being sculpted)
        float error = 0.0f;             // how far its surface is from the full one at the worst sample, in metres
    };
    static constexpr uint32_t kTerrainCoarseLevels = 3;       // steps of 2, 4 and 8 samples

    // A chunk and the mesh drawn for it: what a terrain entity holds (TerrainComponent::chunks) and the extraction culls one by one.
    struct TerrainChunkMesh
    {
        TerrainChunk chunk;
        std::shared_ptr<Mesh> mesh;                             // every sample
        std::array<TerrainLod, kTerrainCoarseLevels> lods;      // coarser and coarser
    };

    namespace TerrainChunks
    {
        // How many CELLS (not samples) one chunk is wide. 64 cells = 65 x 65 = 4225 vertices: small enough to cull and to rebuild
        // when one is edited, big enough that a 4 km terrain is not a million draws. The limits keep a typo from making either
        // a mesh per cell or a single mesh again.
        static constexpr uint32_t kMinCells     = 4;
        static constexpr uint32_t kMaxCells     = 256;
        static constexpr uint32_t kDefaultCells = 64;

        // 'cells' brought inside [kMinCells, kMaxCells].
        uint32_t ClampCells(uint32_t cells);

        // How many chunks it takes to cover a row (or column) of 'samples' samples: the last one is smaller when the cells do not
        // divide evenly. Always at least 1.
        uint32_t CountAlong(uint32_t samples, uint32_t chunkCells);

        // The indices (into Split's result) of every chunk that has a sample in the rectangle of samples [column0, column1] x [row0, row1]
        // (clipped to the ground). A sample on a shared border is in two chunks and both are listed. To redraw after an edit pass the
        // edited rectangle grown by one sample: a normal looks at its neighbours, so the sample next to an edit changed too.
        std::vector<uint32_t> Touching(const Heightfield& ground, uint32_t chunkCells, uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1);

        // The chunk 'index' of Split(ground, chunkCells), computed alone (not the whole list): used to rebuild one chunk after an edit.
        TerrainChunk Describe(const Heightfield& ground, uint32_t chunkCells, uint32_t index);

        // Every chunk of 'ground', row by row from the (-x, -z) corner: chunk (ix, iz) is at index iz * CountAlong(columns) + ix.
        std::vector<TerrainChunk> Split(const Heightfield& ground, uint32_t chunkCells);

        // The triangles of a chunk of 'columns' x 'rows' samples drawn with every 'step'-th sample inside and every sample on its border.
        // Three numbers per triangle, each a sample of the chunk (row * columns + column), wound like the full mesh. Empty when the chunk
        // is not at least two steps wide and deep (it then has no such level).
        std::vector<uint32_t> LodTriangles(uint32_t columns, uint32_t rows, uint32_t step);

        // How far those triangles are from the ground at the sample where they are furthest off.
        float LodError(const Heightfield& ground, const TerrainChunk& chunk, const std::vector<uint32_t>& triangles);

        // The triangles of a chunk of 'columns' x 'rows' samples drawn with every 'step'-th sample inside and every sample on its border.
        // Three numbers per triangle, each a sample of the chunk (row * columns + column), wound like the full mesh. Empty when the chunk
        // is not at least two steps wide and deep (it then has no such level).
        std::vector<uint32_t> LodTriangles(uint32_t columns, uint32_t rows, uint32_t step);

        // How far those triangles are from the ground at the sample where they are furthest off.
        float LodError(const Heightfield& ground, const TerrainChunk& chunk, const std::vector<uint32_t>& triangles);
    }
}
