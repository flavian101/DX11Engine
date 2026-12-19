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
    // (The terrain is drawn by the GPU from its height image: TerrainGpu, TerrainPatch.vs.hlsl. A chunk is still how an ordinary mesh of a
    // window of the ground is described: MeshResource::CreateTerrainChunk, the reference the GPU terrain is tested against.)
    //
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

        // Every chunk of 'ground', row by row from the (-x, -z) corner: chunk (ix, iz) is at index iz * CountAlong(columns) + ix.
        std::vector<TerrainChunk> Split(const Heightfield& ground, uint32_t chunkCells);
    }
}
