#include "dxpch.h"
#include "TerrainChunks.h"
#include "Heightfield.h"
#include <algorithm>

namespace DXEngine::TerrainChunks
{
    uint32_t ClampCells(uint32_t cells)
    {
        return std::clamp(cells, kMinCells, kMaxCells);
    }

    uint32_t CountAlong(uint32_t samples, uint32_t chunkCells)
    {
        const uint32_t cells = ClampCells(chunkCells);
        const uint32_t total = samples > 1 ? samples - 1 : 1;         // cells along this side
        return (total + cells - 1) / cells;
    }

    std::vector<TerrainChunk> Split(const Heightfield& ground, uint32_t chunkCells)
    {
        const uint32_t cells  = ClampCells(chunkCells);
        const uint32_t countX = CountAlong(ground.Columns(), cells);
        const uint32_t countZ = CountAlong(ground.Rows(), cells);

        std::vector<TerrainChunk> chunks;
        chunks.reserve(static_cast<size_t>(countX) * countZ);
        for (uint32_t iz = 0; iz < countZ; ++iz)
        {
            for (uint32_t ix = 0; ix < countX; ++ix)
            {
                TerrainChunk chunk;
                chunk.indexX = ix;
                chunk.indexZ = iz;
                chunk.firstColumn = ix * cells;
                chunk.firstRow = iz * cells;
                // up to 'cells' cells wide, fewer at the far edge; the last sample of this chunk is the first of the next one
                chunk.columns = std::min(chunk.firstColumn + cells, ground.Columns() - 1) - chunk.firstColumn + 1;
                chunk.rows    = std::min(chunk.firstRow + cells, ground.Rows() - 1) - chunk.firstRow + 1;

                float lowest = ground.At(chunk.firstColumn, chunk.firstRow), highest = lowest;
                for (uint32_t row = 0; row < chunk.rows; ++row)
                    for (uint32_t column = 0; column < chunk.columns; ++column)
                    {
                        const float h = ground.At(chunk.firstColumn + column, chunk.firstRow + row);
                        lowest = std::min(lowest, h);
                        highest = std::max(highest, h);
                    }
                chunk.minHeight = lowest;
                chunk.maxHeight = highest;
                chunks.push_back(chunk);
            }
        }
        return chunks;
    }

    std::vector<uint32_t> Touching(const Heightfield& ground, uint32_t chunkCells, uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1)
    {
        std::vector<uint32_t> found;
        if (column0 > column1 || row0 > row1 || column0 >= ground.Columns() || row0 >= ground.Rows()) return found;
        const uint32_t cells = ClampCells(chunkCells);
        const uint32_t countX = CountAlong(ground.Columns(), cells), countZ = CountAlong(ground.Rows(), cells);
        column1 = std::min(column1, ground.Columns() - 1);
        row1 = std::min(row1, ground.Rows() - 1);

        // chunk k holds samples [k * cells, (k + 1) * cells]: the sample at a multiple of 'cells' is in the chunk before as well
        const uint32_t firstX = column0 == 0 ? 0 : (column0 - 1) / cells, lastX = std::min(column1 / cells, countX - 1);
        const uint32_t firstZ = row0 == 0 ? 0 : (row0 - 1) / cells,       lastZ = std::min(row1 / cells, countZ - 1);
        for (uint32_t iz = firstZ; iz <= lastZ; ++iz)
            for (uint32_t ix = firstX; ix <= lastX; ++ix)
                found.push_back(iz * countX + ix);
        return found;
    }

    TerrainChunk Describe(const Heightfield& ground, uint32_t chunkCells, uint32_t index)
    {
        const uint32_t cells = ClampCells(chunkCells);
        const uint32_t countX = CountAlong(ground.Columns(), cells);
        TerrainChunk chunk;
        chunk.indexX = index % countX;
        chunk.indexZ = index / countX;
        chunk.firstColumn = chunk.indexX * cells;
        chunk.firstRow = chunk.indexZ * cells;
        chunk.columns = std::min(chunk.firstColumn + cells, ground.Columns() - 1) - chunk.firstColumn + 1;
        chunk.rows    = std::min(chunk.firstRow + cells, ground.Rows() - 1) - chunk.firstRow + 1;
        ground.RangeIn(chunk.firstColumn, chunk.firstRow, chunk.firstColumn + chunk.columns - 1, chunk.firstRow + chunk.rows - 1,
                       chunk.minHeight, chunk.maxHeight);
        return chunk;
    }
}
