#pragma once
#include "scene/terrain/TerrainRules.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Splatmap: which ground TEXTURE shows where on a terrain. Every sample of the terrain grid (the same grid as its Heightfield: sample
    // (column, row) of one is sample (column, row) of the other) has up to kLayers weights, one per texture layer, that add up to kOne (65535).
    //
    // 16 bits per weight, not 8: a paint stroke adds a little at a time (a slow brush, a fast flick: a few thousandths per stamp), and with
    // 8 bits every step smaller than 1/255 would round away and the brush would do nothing. The GPU images and the .terrain file have 8 bits.
    // Layer 0 everywhere is the fresh state: a terrain nobody painted is all grass (or whatever layer 0 is).
    //
    // Like the Heightfield, the weights live in TILES (kTile x kTile samples, 16 bytes each) shared between copies and copied only when
    // one of their samples is written, so keeping one version per paint stroke (TerrainDataStore) costs the tiles each stroke touched.
    // Reading never copies. Not thread safe: one thread writes at a time.
    //
    // Plain numbers, no GPU: the editor uploads them as two RGBA8 textures (Pack), the terrain shader blends the layers with them.
    // ==================================================================
    class Splatmap
    {
    public:
        static constexpr uint32_t kLayers = 8;
        static constexpr uint32_t kTile = 64;
        using Weights = std::array<uint16_t, kLayers>;
        static constexpr uint32_t kOne = 65535;          // what the weights of one sample add up to

        Splatmap(uint32_t columns, uint32_t rows, float spacing);

        uint32_t Columns() const { return m_Columns; }
        uint32_t Rows() const { return m_Rows; }
        float Spacing() const { return m_Spacing; }
        float Width() const { return (m_Columns - 1) * m_Spacing; }
        float Depth() const { return (m_Rows - 1) * m_Spacing; }
        float SampleX(uint32_t column) const { return -Width() * 0.5f + column * m_Spacing; }
        float SampleZ(uint32_t row) const { return -Depth() * 0.5f + row * m_Spacing; }

        Weights At(uint32_t column, uint32_t row) const;
        uint16_t Weight(uint32_t column, uint32_t row, uint32_t layer) const;

        // Writes one sample. The weights are brought to a sum of kOne first (Normalize), so no write can break the rule. A write that changes
        // nothing copies nothing.
        void Set(uint32_t column, uint32_t row, Weights weights);

        // Every sample becomes 100 % 'layer' (clamped to a valid layer).
        void Fill(uint32_t layer);

        // A sample that is 100 % one layer (a layer past the last is the last).
        static Weights Single(uint32_t layer);

        // Brings weights to a sum of exactly kOne, keeping their proportions (largest remainder: no layer gains or loses more than one step
        // to rounding, and the same input always gives the same output). All zero -> layer 0.
        static Weights Normalize(const Weights& weights);
        // The same from real numbers (negative and NaN count as 0).
        static Weights FromFloats(const std::array<float, kLayers>& weights);

        // Writes a whole tile at once: 'samples' is its kTile x kTile weights row by row, already adding up to kOne each (layer 0 for the
        // part that lies outside the grid). Where 'like' (a map of the same grid) has the same tile, that tile is shared, not stored again.
        // Different tiles may be written from different threads.
        void WriteTile(uint32_t tileIndex, const Weights* samples, const Splatmap* like = nullptr);
        uint32_t TilesAcross() const { return m_TilesX; }
        // True when every sample is layer 0: nobody painted, or all of it was taken off again.
        bool IsBlank() const;

        uint32_t TileCount() const { return static_cast<uint32_t>(m_Tiles.size()); }
        uint32_t PrivateTileCount() const;
        bool SharesTileWith(const Splatmap& other, uint32_t column, uint32_t row) const;

        // Every sample, row by row, as 'kLayers' BYTES each adding up to 255 (columns x rows x 8 bytes): what the .terrain file stores (8 bits
        // are plenty for what is shown; the finer steps only matter while painting). CopyIn takes bytes in whatever proportions, brings each
        // sample to a valid one and widens it to 16 bits.
        void CopyOut(std::vector<uint8_t>& out) const;
        void CopyIn(const uint8_t* bytes);

        // The two images the shader reads: layers 0..3 as RGBA of 'a', layers 4..7 as RGBA of 'b' (columns x rows x 4 bytes each, row 0 first).
        // The bytes of one sample add up to 255 as well (the shader divides by their sum anyway).
        void Pack(std::vector<uint8_t>& a, std::vector<uint8_t>& b) const;
        // The same for one rectangle of samples (clipped to the grid): what a brush stroke uploads.
        void Pack(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<uint8_t>& a, std::vector<uint8_t>& b) const;

        // True when both maps have the same grid and the same weights everywhere (tiles they still share are not compared).
        bool SameAs(const Splatmap& other) const;

        // Where the ground lay (RulePlace) when the layer rules last filled this paint. A fill of only part of it again needs the same place,
        // or the ragged edges would jump at that part's border. A copy keeps it; a file does not (a loaded map has none: the next fill is
        // a whole one).
        const std::optional<RulePlace>& RulesPlace() const { return m_RulesPlace; }
        void SetRulesPlace(const RulePlace& place) { m_RulesPlace = place; }

    private:
        struct Tile { std::array<uint16_t, kTile * kTile * kLayers> w; };

        Tile& Writable(uint32_t column, uint32_t row);
        const Tile& Readable(uint32_t column, uint32_t row) const { return *m_Tiles[(row / kTile) * m_TilesX + column / kTile]; }

        uint32_t m_Columns, m_Rows;
        float m_Spacing;
        uint32_t m_TilesX = 0, m_TilesY = 0;
        std::vector<std::shared_ptr<Tile>> m_Tiles;
        std::optional<RulePlace> m_RulesPlace;
    };
}
