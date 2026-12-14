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

    std::vector<uint32_t> LodTriangles(uint32_t columns, uint32_t rows, uint32_t step)
    {
        std::vector<uint32_t> out;
        if (step < 2 || columns < 2 * step + 1 || rows < 2 * step + 1) return out;

        const auto lines = [step](uint32_t samples)
        {
            std::vector<uint32_t> at;
            for (uint32_t i = 0; i + 1 < samples; i += step) at.push_back(i);
            at.push_back(samples - 1);                  // the last cell is narrower when the steps do not come out even
            return at;
        };
        const std::vector<uint32_t> xs = lines(columns), zs = lines(rows);
        const auto sample = [columns](uint32_t x, uint32_t z) { return z * columns + x; };

        std::vector<uint32_t> loop;
        for (size_t j = 0; j + 1 < zs.size(); ++j)
            for (size_t i = 0; i + 1 < xs.size(); ++i)
            {
                const uint32_t x0 = xs[i], x1 = xs[i + 1], z0 = zs[j], z1 = zs[j + 1];
                const bool west = x0 == 0, east = x1 == columns - 1, south = z0 == 0, north = z1 == rows - 1;
                if (!west && !east && !south && !north)
                {
                    out.insert(out.end(), { sample(x0, z0), sample(x0, z1), sample(x1, z0), sample(x1, z0), sample(x0, z1), sample(x1, z1) });
                    continue;
                }

                // the cell's outline, with every sample on a side that is the chunk's border
                loop.clear();
                for (uint32_t z = z0; z < z1; z += west ? 1 : z1 - z0) loop.push_back(sample(x0, z));
                for (uint32_t x = x0; x < x1; x += north ? 1 : x1 - x0) loop.push_back(sample(x, z1));
                for (uint32_t z = z1; z > z0; z -= east ? 1 : z1 - z0) loop.push_back(sample(x1, z));
                for (uint32_t x = x1; x > x0; x -= south ? 1 : x1 - x0) loop.push_back(sample(x, z0));

                // a fan from a corner that touches no border side (there is one: a cell is never on two opposite sides)
                const uint32_t apex = !west && !south ? sample(x0, z0) : !west && !north ? sample(x0, z1)
                                    : !east && !north ? sample(x1, z1) : sample(x1, z0);
                for (size_t k = 0; k < loop.size(); ++k)
                {
                    const uint32_t a = loop[k], b = loop[(k + 1) % loop.size()];
                    if (a == apex || b == apex) continue;
                    // three samples in one straight line are no triangle
                    const int64_t ax = a % columns, az = a / columns, bx = b % columns, bz = b / columns;
                    const int64_t px = apex % columns, pz = apex / columns;
                    if ((ax - px) * (bz - pz) != (bx - px) * (az - pz)) out.insert(out.end(), { apex, a, b });
                }
            }
        return out;
    }

    float LodError(const Heightfield& ground, const TerrainChunk& chunk, const std::vector<uint32_t>& triangles)
    {
        std::vector<float> heights(static_cast<size_t>(chunk.columns) * chunk.rows);    // read once: every level looks at every sample
        ground.CopyRect(chunk.firstColumn, chunk.firstRow, chunk.columns, chunk.rows, heights.data());
        const auto height = [&](int x, int z) { return heights[static_cast<size_t>(z) * chunk.columns + x]; };
        float worst = 0.0f;
        for (size_t t = 0; t + 2 < triangles.size(); t += 3)
        {
            int x[3], z[3];
            for (int i = 0; i < 3; ++i)
            {
                x[i] = static_cast<int>(triangles[t + i] % chunk.columns);
                z[i] = static_cast<int>(triangles[t + i] / chunk.columns);
            }
            const int area = (x[1] - x[0]) * (z[2] - z[0]) - (x[2] - x[0]) * (z[1] - z[0]);
            if (area == 0) continue;
            const float h0 = height(x[0], z[0]), h1 = height(x[1], z[1]), h2 = height(x[2], z[2]);
            // every sample under the triangle, against the height the triangle has there (whole numbers: exact)
            for (int pz = std::min({ z[0], z[1], z[2] }); pz <= std::max({ z[0], z[1], z[2] }); ++pz)
                for (int px = std::min({ x[0], x[1], x[2] }); px <= std::max({ x[0], x[1], x[2] }); ++px)
                {
                    const int w1 = (px - x[0]) * (z[2] - z[0]) - (x[2] - x[0]) * (pz - z[0]);
                    const int w2 = (x[1] - x[0]) * (pz - z[0]) - (px - x[0]) * (z[1] - z[0]);
                    const int w0 = area - w1 - w2;
                    if (area > 0 ? (w0 < 0 || w1 < 0 || w2 < 0) : (w0 > 0 || w1 > 0 || w2 > 0)) continue;
                    const float drawn = (w0 * h0 + w1 * h1 + w2 * h2) / area;
                    worst = std::max(worst, std::fabs(drawn - height(px, pz)));
                }
        }
        return worst;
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
