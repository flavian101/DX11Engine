#include "dxpch.h"
#include "scene/terrain/Splatmap.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <execution>
#include <numeric>

namespace DXEngine
{
    namespace
    {
        using Counts = std::array<uint32_t, Splatmap::kLayers>;

        // The proportions of 'exact' (any non-negative numbers, sum > 0) as whole numbers that add up to exactly 'total': every layer gets the floor of
        // its share, and the units left over go one each to the layers with the biggest fractions (the lower layer on a tie).
        Counts Quantize(const std::array<double, Splatmap::kLayers>& exact, double sum, uint32_t total)
        {
            Counts out{};
            std::array<double, Splatmap::kLayers> fraction{};
            uint32_t used = 0;
            for (uint32_t i = 0; i < Splatmap::kLayers; ++i)
            {
                const double share = exact[i] * total / sum;
                const double whole = std::floor(share);
                out[i] = static_cast<uint32_t>(std::min(whole, static_cast<double>(total)));
                fraction[i] = share - whole;
                used += out[i];
            }
            while (used < total)
            {
                uint32_t best = 0;
                for (uint32_t i = 1; i < Splatmap::kLayers; ++i)
                    if (fraction[i] > fraction[best]) best = i;
                ++out[best];
                fraction[best] = -1.0;                  // each layer gets at most one extra unit
                ++used;
            }
            return out;
        }

        // The weights of a mixed sample as bytes that add up to 255.
        std::array<uint8_t, Splatmap::kLayers> Blend(const Splatmap::Weights& w);

        // The weights of any sample as bytes that add up to 255.
        std::array<uint8_t, Splatmap::kLayers> ToBytes(const Splatmap::Weights& w)
        {
            // most samples are one whole layer (never painted, or painted over completely): no arithmetic for those
            for (uint32_t i = 0; i < Splatmap::kLayers; ++i)
                if (w[i] == Splatmap::kOne)
                {
                    std::array<uint8_t, Splatmap::kLayers> whole{};
                    whole[i] = 255;
                    return whole;
                }
            return Blend(w);
        }

        std::array<uint8_t, Splatmap::kLayers> Blend(const Splatmap::Weights& w)
        {
            std::array<double, Splatmap::kLayers> exact{};
            for (uint32_t i = 0; i < Splatmap::kLayers; ++i) exact[i] = w[i];
            const Counts counts = Quantize(exact, static_cast<double>(Splatmap::kOne), 255);
            std::array<uint8_t, Splatmap::kLayers> out{};
            for (uint32_t i = 0; i < Splatmap::kLayers; ++i) out[i] = static_cast<uint8_t>(counts[i]);
            return out;
        }
    }

    Splatmap::Splatmap(uint32_t columns, uint32_t rows, float spacing)
        : m_Columns(std::max(columns, 2u)), m_Rows(std::max(rows, 2u)), m_Spacing(spacing > 0.0f ? spacing : 1.0f)
    {
        m_TilesX = (m_Columns + kTile - 1) / kTile;
        m_TilesY = (m_Rows + kTile - 1) / kTile;
        m_Tiles.resize(static_cast<size_t>(m_TilesX) * m_TilesY);

        // A new splatmap is layer 0 everywhere: every tile starts as the one shared tile, so a fresh 1025 x 1025 map costs one tile until it is painted.
        auto first = std::make_shared<Tile>();
        first->w.fill(0);
        for (uint32_t i = 0; i < kTile * kTile; ++i) first->w[static_cast<size_t>(i) * kLayers] = static_cast<uint16_t>(kOne);
        for (auto& tile : m_Tiles) tile = first;
    }

    Splatmap::Weights Splatmap::Single(uint32_t layer)
    {
        Weights w{};
        w[std::min(layer, kLayers - 1)] = static_cast<uint16_t>(kOne);
        return w;
    }

    Splatmap::Weights Splatmap::Normalize(const Weights& weights)
    {
        uint32_t sum = 0;
        for (const uint16_t v : weights) sum += v;
        if (sum == kOne) return weights;
        if (sum == 0) return Single(0);
        std::array<double, kLayers> exact{};
        for (uint32_t i = 0; i < kLayers; ++i) exact[i] = weights[i];
        const Counts counts = Quantize(exact, static_cast<double>(sum), kOne);
        Weights out{};
        for (uint32_t i = 0; i < kLayers; ++i) out[i] = static_cast<uint16_t>(counts[i]);
        return out;
    }

    Splatmap::Weights Splatmap::FromFloats(const std::array<float, kLayers>& weights)
    {
        std::array<double, kLayers> exact{};
        double sum = 0.0;
        for (uint32_t i = 0; i < kLayers; ++i)
        {
            const float v = weights[i];
            exact[i] = (std::isfinite(v) && v > 0.0f) ? static_cast<double>(v) : 0.0;
            sum += exact[i];
        }
        if (!(sum > 0.0)) return Single(0);
        const Counts counts = Quantize(exact, sum, kOne);
        Weights out{};
        for (uint32_t i = 0; i < kLayers; ++i) out[i] = static_cast<uint16_t>(counts[i]);
        return out;
    }

    Splatmap::Weights Splatmap::At(uint32_t column, uint32_t row) const
    {
        Weights out{};
        if (column >= m_Columns || row >= m_Rows) return Single(0);
        const Tile& tile = Readable(column, row);
        std::memcpy(out.data(), &tile.w[(static_cast<size_t>(row % kTile) * kTile + column % kTile) * kLayers], kLayers * sizeof(uint16_t));
        return out;
    }

    uint16_t Splatmap::Weight(uint32_t column, uint32_t row, uint32_t layer) const
    {
        if (layer >= kLayers) return 0;
        return At(column, row)[layer];
    }

    Splatmap::Tile& Splatmap::Writable(uint32_t column, uint32_t row)
    {
        std::shared_ptr<Tile>& tile = m_Tiles[(row / kTile) * m_TilesX + column / kTile];
        if (tile.use_count() > 1) tile = std::make_shared<Tile>(*tile);
        return *tile;
    }

    void Splatmap::Set(uint32_t column, uint32_t row, Weights weights)
    {
        if (column >= m_Columns || row >= m_Rows) return;
        weights = Normalize(weights);
        if (At(column, row) == weights) return;                  // nothing to write: do not split a shared tile for it
        Tile& tile = Writable(column, row);
        std::memcpy(&tile.w[(static_cast<size_t>(row % kTile) * kTile + column % kTile) * kLayers], weights.data(), kLayers * sizeof(uint16_t));
    }

    void Splatmap::Fill(uint32_t layer)
    {
        const Weights one = Single(layer);
        auto filled = std::make_shared<Tile>();
        for (uint32_t i = 0; i < kTile * kTile; ++i)
            std::memcpy(&filled->w[static_cast<size_t>(i) * kLayers], one.data(), kLayers * sizeof(uint16_t));
        for (auto& tile : m_Tiles) tile = filled;                // one tile shared by the whole map
    }

    void Splatmap::WriteTile(uint32_t tileIndex, const Weights* samples, const Splatmap* like)
    {
        if (tileIndex >= m_Tiles.size() || !samples) return;
        static_assert(sizeof(Tile) == sizeof(Weights) * kTile * kTile, "a tile is its samples' weights, row by row");
        if (like && like->m_Columns == m_Columns && like->m_Rows == m_Rows && std::memcmp(like->m_Tiles[tileIndex]->w.data(), samples, sizeof(Tile)) == 0)
        {
            m_Tiles[tileIndex] = like->m_Tiles[tileIndex];
            return;
        }
        if (std::memcmp(m_Tiles[tileIndex]->w.data(), samples, sizeof(Tile)) == 0) return;
        auto tile = std::make_shared<Tile>();
        std::memcpy(tile->w.data(), samples, sizeof(Tile));
        m_Tiles[tileIndex] = std::move(tile);
    }

    bool Splatmap::IsBlank() const
    {
        const Tile* last = nullptr;                              // a fresh map is one tile many times over: look at it once
        for (const auto& tile : m_Tiles)
        {
            if (tile.get() == last) continue;
            last = tile.get();
            for (size_t i = 0; i < tile->w.size(); i += kLayers)
                if (tile->w[i] != kOne) return false;
        }
        return true;
    }

    uint32_t Splatmap::PrivateTileCount() const
    {
        uint32_t count = 0;
        for (const auto& tile : m_Tiles) if (tile.use_count() == 1) ++count;
        return count;
    }

    bool Splatmap::SharesTileWith(const Splatmap& other, uint32_t column, uint32_t row) const
    {
        if (column >= m_Columns || row >= m_Rows || column >= other.m_Columns || row >= other.m_Rows) return false;
        const size_t a = (row / kTile) * m_TilesX + column / kTile;
        const size_t b = (row / kTile) * other.m_TilesX + column / kTile;
        return m_Tiles[a] == other.m_Tiles[b];
    }

    void Splatmap::CopyOut(std::vector<uint8_t>& out) const
    {
        out.resize(static_cast<size_t>(m_Columns) * m_Rows * kLayers);
        uint8_t* p = out.data();
        for (uint32_t row = 0; row < m_Rows; ++row)
            for (uint32_t column = 0; column < m_Columns; ++column, p += kLayers)
            {
                const auto bytes = ToBytes(At(column, row));
                std::memcpy(p, bytes.data(), kLayers);
            }
    }

    void Splatmap::CopyIn(const uint8_t* bytes)
    {
        if (!bytes) return;
        for (uint32_t row = 0; row < m_Rows; ++row)
            for (uint32_t column = 0; column < m_Columns; ++column, bytes += kLayers)
            {
                Weights w;
                for (uint32_t i = 0; i < kLayers; ++i) w[i] = static_cast<uint16_t>(bytes[i] * 257u);       // 255 * 257 = kOne
                Set(column, row, w);                                                                          // (Set brings it to a sum of kOne)
            }
    }

    void Splatmap::Pack(std::vector<uint8_t>& a, std::vector<uint8_t>& b) const
    {
        Pack(0, 0, m_Columns, m_Rows, a, b);
    }

    void Splatmap::Pack(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<uint8_t>& a, std::vector<uint8_t>& b) const
    {
        columns = column0 < m_Columns ? std::min(columns, m_Columns - column0) : 0;
        rows    = row0 < m_Rows ? std::min(rows, m_Rows - row0) : 0;
        const size_t count = static_cast<size_t>(columns) * rows;
        a.resize(count * 4);
        b.resize(count * 4);
        const auto packRow = [&](uint32_t line)
        {
            size_t i = static_cast<size_t>(line) * columns;
            for (uint32_t column = column0; column < column0 + columns; ++column, ++i)
            {
                const auto bytes = ToBytes(At(column, row0 + line));
                std::memcpy(&a[i * 4], bytes.data(), 4);
                std::memcpy(&b[i * 4], bytes.data() + 4, 4);
            }
        };
        // a brush's rectangle is quicker on one thread; a whole large map is shared out
        std::vector<uint32_t> lines(rows);
        std::iota(lines.begin(), lines.end(), 0u);
        if (count > static_cast<size_t>(kTile) * kTile * 4) std::for_each(std::execution::par, lines.begin(), lines.end(), packRow);
        else                                                std::for_each(lines.begin(), lines.end(), packRow);
    }

    bool Splatmap::SameAs(const Splatmap& other) const
    {
        if (m_Columns != other.m_Columns || m_Rows != other.m_Rows) return false;
        for (size_t i = 0; i < m_Tiles.size(); ++i)
            if (m_Tiles[i] != other.m_Tiles[i] && m_Tiles[i]->w != other.m_Tiles[i]->w) return false;
        return true;
    }
}
