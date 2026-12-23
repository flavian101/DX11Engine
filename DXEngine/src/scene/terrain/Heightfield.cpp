#include "dxpch.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    namespace
    {
        // A random-looking number in [0, 1) for each integer point; the same input always gives the same output.
        float Lattice(int32_t x, int32_t z, uint32_t seed)
        {
            uint32_t h = seed ^ (static_cast<uint32_t>(x) * 374761393u) ^ (static_cast<uint32_t>(z) * 668265263u);
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
        }
    }

    float Heightfield::ValueNoise(float x, float z, uint32_t seed)
    {
        const float fx = std::floor(x), fz = std::floor(z);
        const int32_t ix = static_cast<int32_t>(fx), iz = static_cast<int32_t>(fz);
        const float tx = x - fx, tz = z - fz;
        const float sx = tx * tx * (3.0f - 2.0f * tx), sz = tz * tz * (3.0f - 2.0f * tz);
        const float a = Lattice(ix, iz, seed),     b = Lattice(ix + 1, iz, seed);
        const float c = Lattice(ix, iz + 1, seed), d = Lattice(ix + 1, iz + 1, seed);
        const float top = a + (b - a) * sx, bottom = c + (d - c) * sx;
        return top + (bottom - top) * sz;
    }

    Heightfield::Heightfield(uint32_t columns, uint32_t rows, float spacing)
        : m_Columns(std::max(columns, 2u)), m_Rows(std::max(rows, 2u)), m_Spacing(spacing > 0.0f ? spacing : 1.0f)
    {
        m_TilesX = (m_Columns + kTile - 1) / kTile;
        m_TilesY = (m_Rows + kTile - 1) / kTile;
        m_Tiles.resize(static_cast<size_t>(m_TilesX) * m_TilesY);
        // A new ground is flat: every tile starts as the one shared zero tile, so a fresh 4097 x 4097 ground costs one tile until it is written.
        const auto zero = std::make_shared<Tile>();
        for (auto& tile : m_Tiles) tile = zero;
    }

    uint32_t Heightfield::PrivateTileCount() const
    {
        uint32_t count = 0;
        for (const auto& tile : m_Tiles) if (tile.use_count() == 1) ++count;
        return count;
    }

    bool Heightfield::SharesTileWith(const Heightfield& other, uint32_t column, uint32_t row) const
    {
        if (column >= m_Columns || row >= m_Rows || column >= other.m_Columns || row >= other.m_Rows) return false;
        const size_t a = (row / kTile) * m_TilesX + column / kTile;
        const size_t b = (row / kTile) * other.m_TilesX + column / kTile;
        return m_Tiles[a] == other.m_Tiles[b];
    }

    // the same heights past the edges, whether or not it is the same object (an undo works the aprons out again)
    static bool SameApron(const std::shared_ptr<const TerrainApron>& a, const std::shared_ptr<const TerrainApron>& b)
    {
        if (a == b) return true;
        if (!a || !b) return false;
        const auto same = [](const std::vector<float>& x, const std::vector<float>& y)      // (as bits: "nothing joined" is a NaN)
        { return x.size() == y.size() && (x.empty() || std::memcmp(x.data(), y.data(), x.size() * sizeof(float)) == 0); };
        return same(a->west, b->west) && same(a->east, b->east) && same(a->south, b->south) && same(a->north, b->north);
    }

    bool Heightfield::SameIn(const Heightfield& other, uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1) const
    {
        if (m_Columns != other.m_Columns || m_Rows != other.m_Rows || m_Spacing != other.m_Spacing) return false;
        column1 = std::min(column1, m_Columns - 1);
        row1 = std::min(row1, m_Rows - 1);
        // at an edge the slope looks over it too
        if ((column0 == 0 || row0 == 0 || column1 == m_Columns - 1 || row1 == m_Rows - 1) && !SameApron(m_Apron, other.m_Apron)) return false;
        for (uint32_t row = row0; row <= row1; ++row)
            for (uint32_t column = column0; column <= column1; ++column)
            {
                if (SharesTileWith(other, column, row)) { column |= kTile - 1; continue; }     // the rest of this tile's row is the same object
                if (At(column, row) != other.At(column, row) || IsHole(column, row) != other.IsHole(column, row)) return false;
            }
        return true;
    }

    bool Heightfield::SetHole(uint32_t column, uint32_t row, bool hole)
    {
        if (column + 1 >= m_Columns || row + 1 >= m_Rows || IsHole(column, row) == hole) return false;
        std::shared_ptr<Tile>& tile = m_Tiles[(row / kTile) * m_TilesX + column / kTile];
        if (tile.use_count() > 1) tile = std::make_shared<Tile>(*tile);
        tile->holes[(row % kTile) * kTile + column % kTile] = hole;
        m_Holes += hole ? 1 : -1;
        ++m_HoleVersion;
        return true;
    }

    bool Heightfield::HasHolesIn(uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1) const
    {
        if (m_Holes == 0) return false;
        column1 = std::min(column1, m_Columns - 2);
        row1 = std::min(row1, m_Rows - 2);
        for (uint32_t row = row0; row <= row1; ++row)
            for (uint32_t column = column0; column <= column1; ++column)
                if (IsHole(column, row)) return true;
        return false;
    }

    bool Heightfield::HoleAt(float x, float z) const
    {
        if (m_Holes == 0) return false;
        const float gx = (x + Width() * 0.5f) / m_Spacing, gz = (z + Depth() * 0.5f) / m_Spacing;
        if (!(gx >= 0.0f && gz >= 0.0f && gx <= static_cast<float>(m_Columns - 1) && gz <= static_cast<float>(m_Rows - 1))) return false;
        return IsHole(std::min(static_cast<uint32_t>(gx), m_Columns - 2), std::min(static_cast<uint32_t>(gz), m_Rows - 2));
    }

    namespace
    {
        // Calls fn(tile, first column in it, first row in it, how many columns, how many rows, column, row) for every part of the
        // window that lies in one tile.
        template<class Fn>
        void ForEachTilePart(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, uint32_t tilesX, Fn&& fn)
        {
            constexpr uint32_t kTile = Heightfield::kTile;
            for (uint32_t row = row0; row < row0 + rows; )
            {
                const uint32_t tall = std::min(kTile - row % kTile, row0 + rows - row);
                for (uint32_t column = column0; column < column0 + columns; )
                {
                    const uint32_t wide = std::min(kTile - column % kTile, column0 + columns - column);
                    fn((row / kTile) * tilesX + column / kTile, column % kTile, row % kTile, wide, tall, column, row);
                    column += wide;
                }
                row += tall;
            }
        }
    }

    void Heightfield::CopyRect(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, float* out) const
    {
        ForEachTilePart(column0, row0, columns, rows, m_TilesX,
            [&](uint32_t tile, uint32_t inColumn, uint32_t inRow, uint32_t wide, uint32_t tall, uint32_t column, uint32_t row)
            {
                const float* from = m_Tiles[tile]->h.data() + static_cast<size_t>(inRow) * kTile + inColumn;
                float* to = out + static_cast<size_t>(row - row0) * columns + (column - column0);
                for (uint32_t r = 0; r < tall; ++r, from += kTile, to += columns)
                    std::memcpy(to, from, wide * sizeof(float));
            });
    }

    void Heightfield::CopyWithRim(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<float>& out) const
    {
        const uint32_t wide = columns + 2, tall = rows + 2;
        out.resize(static_cast<size_t>(wide) * tall);

        // the part of the rimmed window that lies on the grid, copied as it is
        const uint32_t left = column0 > 0 ? column0 - 1 : 0, front = row0 > 0 ? row0 - 1 : 0;
        const uint32_t right = std::min(column0 + columns, m_Columns - 1), back = std::min(row0 + rows, m_Rows - 1);
        const uint32_t offsetX = left + 1 - column0, offsetZ = front + 1 - row0;        // where (left, front) lands in 'out'
        const uint32_t across = right - left + 1, down = back - front + 1;
        std::vector<float> inside(static_cast<size_t>(across) * down);
        CopyRect(left, front, across, down, inside.data());
        for (uint32_t r = 0; r < down; ++r)
            std::memcpy(&out[static_cast<size_t>(r + offsetZ) * wide + offsetX], &inside[static_cast<size_t>(r) * across], across * sizeof(float));

        // past the grid: what a neighbour has there, else the edge carried on
        const auto beyond = [&](const std::vector<float>* edge, uint32_t along, float fallback)
        {
            if (!edge || along >= edge->size() || std::isnan((*edge)[along])) return fallback;
            return (*edge)[along];
        };
        if (offsetX == 1)
            for (uint32_t r = 0; r < down; ++r)
                out[static_cast<size_t>(r + offsetZ) * wide] = beyond(m_Apron ? &m_Apron->west : nullptr, front + r, out[static_cast<size_t>(r + offsetZ) * wide + 1]);
        if (column0 + columns == m_Columns)
            for (uint32_t r = 0; r < down; ++r)
            {
                const size_t at = static_cast<size_t>(r + offsetZ) * wide + wide - 1;
                out[at] = beyond(m_Apron ? &m_Apron->east : nullptr, front + r, out[at - 1]);
            }
        // (the rows past the grid come after the columns, so their ends are filled too)
        if (offsetZ == 1)
            for (uint32_t c = 0; c < wide; ++c)
            {
                const int64_t column = static_cast<int64_t>(column0) - 1 + c;
                const bool onGrid = column >= 0 && column < static_cast<int64_t>(m_Columns);
                out[c] = beyond(m_Apron && onGrid ? &m_Apron->south : nullptr, static_cast<uint32_t>(std::max<int64_t>(column, 0)), out[wide + c]);
            }
        if (row0 + rows == m_Rows)
            for (uint32_t c = 0; c < wide; ++c)
            {
                const int64_t column = static_cast<int64_t>(column0) - 1 + c;
                const bool onGrid = column >= 0 && column < static_cast<int64_t>(m_Columns);
                const size_t at = static_cast<size_t>(tall - 1) * wide + c;
                out[at] = beyond(m_Apron && onGrid ? &m_Apron->north : nullptr, static_cast<uint32_t>(std::max<int64_t>(column, 0)), out[at - wide]);
            }
    }

    void Heightfield::WriteRect(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, const float* in)
    {
        ForEachTilePart(column0, row0, columns, rows, m_TilesX,
            [&](uint32_t index, uint32_t inColumn, uint32_t inRow, uint32_t wide, uint32_t tall, uint32_t column, uint32_t row)
            {
                const size_t first = static_cast<size_t>(inRow) * kTile + inColumn;
                const float* from = in + static_cast<size_t>(row - row0) * columns + (column - column0);
                bool differs = false;
                for (uint32_t r = 0; r < tall && !differs; ++r)
                    differs = std::memcmp(m_Tiles[index]->h.data() + first + static_cast<size_t>(r) * kTile, from + static_cast<size_t>(r) * columns, wide * sizeof(float)) != 0;
                if (!differs) return;
                std::shared_ptr<Tile>& tile = m_Tiles[index];
                if (tile.use_count() > 1) tile = std::make_shared<Tile>(*tile);
                for (uint32_t r = 0; r < tall; ++r)
                    std::memcpy(tile->h.data() + first + static_cast<size_t>(r) * kTile, from + static_cast<size_t>(r) * columns, wide * sizeof(float));
                ++m_Version;
            });
    }

    void Heightfield::CopyOut(std::vector<float>& out) const
    {
        out.resize(static_cast<size_t>(m_Columns) * m_Rows);
        CopyRect(0, 0, m_Columns, m_Rows, out.data());
    }

    void Heightfield::CopyIn(const float* heights)
    {
        if (heights) WriteRect(0, 0, m_Columns, m_Rows, heights);          // an untouched tile stays shared
    }

    void Heightfield::RangeIn(uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1, float& lowest, float& highest) const
    {
        lowest = highest = 0.0f;
        column1 = std::min(column1, m_Columns - 1);
        row1 = std::min(row1, m_Rows - 1);
        if (column0 > column1 || row0 > row1) return;
        lowest = highest = At(column0, row0);
        ForEachTilePart(column0, row0, column1 - column0 + 1, row1 - row0 + 1, m_TilesX,
            [&](uint32_t tile, uint32_t inColumn, uint32_t inRow, uint32_t wide, uint32_t tall, uint32_t, uint32_t)
            {
                const float* from = m_Tiles[tile]->h.data() + static_cast<size_t>(inRow) * kTile + inColumn;
                for (uint32_t r = 0; r < tall; ++r, from += kTile)
                    for (uint32_t c = 0; c < wide; ++c)
                    {
                        lowest = std::min(lowest, from[c]);
                        highest = std::max(highest, from[c]);
                    }
            });
    }

    float Heightfield::HeightAt(float x, float z) const
    {
        // world -> grid units, kept inside the grid
        const float gx = std::clamp((x + Width() * 0.5f) / m_Spacing, 0.0f, static_cast<float>(m_Columns - 1));
        const float gz = std::clamp((z + Depth() * 0.5f) / m_Spacing, 0.0f, static_cast<float>(m_Rows - 1));
        const uint32_t x0 = std::min(static_cast<uint32_t>(gx), m_Columns - 2);
        const uint32_t z0 = std::min(static_cast<uint32_t>(gz), m_Rows - 2);
        const float tx = gx - x0, tz = gz - z0;
        const float top = At(x0, z0) + (At(x0 + 1, z0) - At(x0, z0)) * tx;
        const float bottom = At(x0, z0 + 1) + (At(x0 + 1, z0 + 1) - At(x0, z0 + 1)) * tx;
        return top + (bottom - top) * tz;
    }

    float Heightfield::HeightBeyond(float x, float z) const
    {
        float height = HeightAt(x, z);                        // the edge's, for a point outside
        if (!m_Apron) return height;
        const float gx = (x + Width() * 0.5f) / m_Spacing, gz = (z + Depth() * 0.5f) / m_Spacing;
        // towards the apron's height by how far outside the point is, one spacing = all the way
        const auto carry = [&](const std::vector<float>& edge, float along, float outside)
        {
            if (outside <= 0.0f || edge.empty()) return;
            const float at = std::clamp(along, 0.0f, static_cast<float>(edge.size() - 1));
            const size_t i = static_cast<size_t>(at), j = std::min(i + 1, edge.size() - 1);
            const float a = edge[i], b = edge[j], t = at - static_cast<float>(i);
            const float beyond = t == 0.0f ? a : a + (b - a) * t;
            if (std::isnan(beyond)) return;
            height += (beyond - HeightAt(x, z)) * std::min(outside, 1.0f);
        };
        carry(m_Apron->west, gz, -gx);
        carry(m_Apron->east, gz, gx - static_cast<float>(m_Columns - 1));
        carry(m_Apron->south, gx, -gz);
        carry(m_Apron->north, gx, gz - static_cast<float>(m_Rows - 1));
        return height;
    }

    void Heightfield::SlopeAt(float x, float z, float& dhdx, float& dhdz) const
    {
        const float s = m_Spacing;
        dhdx = (HeightBeyond(x + s, z) - HeightBeyond(x - s, z)) / (2.0f * s);
        dhdz = (HeightBeyond(x, z + s) - HeightBeyond(x, z - s)) / (2.0f * s);
    }

    void Heightfield::NormalAt(float x, float z, float& nx, float& ny, float& nz) const
    {
        float dhdx, dhdz;
        SlopeAt(x, z, dhdx, dhdz);
        // the surface y = h(x, z) has the normal (-dh/dx, 1, -dh/dz)
        const float len = std::sqrt(dhdx * dhdx + 1.0f + dhdz * dhdz);
        nx = -dhdx / len;
        ny = 1.0f / len;
        nz = -dhdz / len;
    }

    void Heightfield::FillFromGrid16(const uint16_t* samples, uint32_t width, uint32_t height, float baseHeight, float heightScale)
    {
        if (!samples || width == 0 || height == 0)
            return;

        const auto value = [&](uint32_t x, uint32_t y) { return static_cast<float>(samples[size_t(y) * width + x]) / 65535.0f; };
        for (uint32_t row = 0; row < m_Rows; ++row)
            for (uint32_t column = 0; column < m_Columns; ++column)
            {
                // where this sample sits in the picture, in picture samples: x runs with the column, y runs AGAINST the row (top = +z)
                const float px = m_Columns > 1 ? static_cast<float>(column) / (m_Columns - 1) * (width - 1) : 0.0f;
                const float py = m_Rows > 1 ? (1.0f - static_cast<float>(row) / (m_Rows - 1)) * (height - 1) : 0.0f;
                const uint32_t x0 = std::min(static_cast<uint32_t>(px), width - 1), y0 = std::min(static_cast<uint32_t>(py), height - 1);
                const uint32_t x1 = std::min(x0 + 1, width - 1),                    y1 = std::min(y0 + 1, height - 1);
                const float tx = px - static_cast<float>(x0), ty = py - static_cast<float>(y0);
                const float top    = value(x0, y0) + (value(x1, y0) - value(x0, y0)) * tx;
                const float bottom = value(x0, y1) + (value(x1, y1) - value(x0, y1)) * tx;
                At(column, row) = baseHeight + heightScale * (top + (bottom - top) * ty);
            }
    }

    void Heightfield::FillNoise(uint32_t seed, float amplitude, float featureSize, uint32_t octaves)
    {
        octaves = std::max(octaves, 1u);
        featureSize = std::max(featureSize, m_Spacing);
        for (uint32_t row = 0; row < m_Rows; ++row)
            for (uint32_t column = 0; column < m_Columns; ++column)
            {
                float sum = 0.0f, weight = 1.0f, total = 0.0f, frequency = 1.0f / featureSize;
                for (uint32_t o = 0; o < octaves; ++o)
                {
                    sum += weight * ValueNoise(SampleX(column) * frequency, SampleZ(row) * frequency, seed + o * 1013u);
                    total += weight;
                    weight *= 0.5f;
                    frequency *= 2.0f;
                }
                At(column, row) = amplitude * (sum / total);
            }
    }
}
