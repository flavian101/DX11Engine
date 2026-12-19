#include "dxpch.h"
#include "scene/terrain/TerrainChunks.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cmath>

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
}
