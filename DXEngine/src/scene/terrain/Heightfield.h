#pragma once
#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Heightfield: a grid of heights (metres), the data behind a terrain. Plain numbers, no GPU: the terrain MESH is
    // built from it, and gameplay (placing trees, keeping the player on the ground) asks it for heights directly,
    // so the picture and the rules can never disagree.
    //
    // Layout: 'columns' x 'rows' samples, 'spacing' metres apart, centred on the origin: x in [-Width/2, Width/2],
    // z in [-Depth/2, Depth/2]. Sample (column, row) sits at x = -Width/2 + column * spacing (same for z).
    //
    // The heights live in TILES of kTile x kTile samples, each shared (shared_ptr) between copies of the Heightfield and copied only
    // when one of its samples is WRITTEN (copy on write). So a copy of a whole 4097 x 4097 ground is a few thousand pointers, and
    // a sculpt stroke that touches six tiles costs six tiles of memory: that is what lets every stroke keep its own undoable
    // version of the ground (TerrainDataStore). Reading never copies anything. Not thread safe: one thread writes at a time.
    // ==================================================================
    // The heights one sample BEYOND each edge, where another terrain carries the ground on (see TerrainSeams): 'west' and 'east' one
    // per row, 'south' and 'north' one per column, NaN where nothing is joined. Only the slope reads them (the lighting, and the layer
    // rules: TerrainRules::SlopeDegrees).
    struct TerrainApron
    {
        std::vector<float> west, east, south, north;
    };

    class Heightfield
    {
    public:
        Heightfield(uint32_t columns, uint32_t rows, float spacing);

        uint32_t Columns() const { return m_Columns; }
        uint32_t Rows() const { return m_Rows; }
        float Spacing() const { return m_Spacing; }
        float Width() const { return (m_Columns - 1) * m_Spacing; }
        float Depth() const { return (m_Rows - 1) * m_Spacing; }

        static constexpr uint32_t kTile = 64;

        // Writing a sample first gives this Heightfield a private copy of the tile when another one still shares it. Do not keep the
        // reference across a copy of the Heightfield or a write elsewhere that could re-share the tile.
        float& At(uint32_t column, uint32_t row)
        {
            ++m_Version;
            std::shared_ptr<Tile>& tile = m_Tiles[(row / kTile) * m_TilesX + column / kTile];
            if (tile.use_count() > 1) tile = std::make_shared<Tile>(*tile);
            return tile->h[(row % kTile) * kTile + column % kTile];
        }
        float At(uint32_t column, uint32_t row) const
        {
            return m_Tiles[(row / kTile) * m_TilesX + column / kTile]->h[(row % kTile) * kTile + column % kTile];
        }

        // A WINDOW of the grid at once, row by row, a tile at a time: what meshing and the brushes use, since At() sample by sample
        // is slow. The window must lie inside the grid.
        void CopyRect(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, float* out) const;
        // The same with one sample more on every side ('out' becomes (columns + 2) x (rows + 2)): past an edge of the grid it is the
        // apron's height where a neighbour carries the ground on (see below), otherwise the edge's own.
        void CopyWithRim(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<float>& out) const;
        // Writes a window back. A tile with no sample that differs stays shared.
        void WriteRect(uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, const float* in);

        // HOLES. A grid CELL (the square between samples (column, row) and (column + 1, row + 1)) can be cut out of the ground, to lead
        // into a cave. The heights stay as they were; the cell is not drawn, clicks pass through it and nothing grows there. Holes live in
        // the same tiles as the heights, so copies, versions and undo carry them alike. A cell outside the grid is never a hole.
        bool IsHole(uint32_t column, uint32_t row) const
        {
            if (column + 1 >= m_Columns || row + 1 >= m_Rows) return false;
            return m_Tiles[(row / kTile) * m_TilesX + column / kTile]->holes[(row % kTile) * kTile + column % kTile];
        }
        bool SetHole(uint32_t column, uint32_t row, bool hole);         // true when it changed
        uint32_t HoleCount() const { return m_Holes; }
        // Any hole among the cells from (column0, row0) to (column1, row1), inclusive.
        bool HasHolesIn(uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1) const;
        // Is the ground cut away at world (x, z)? False outside the grid.
        bool HoleAt(float x, float z) const;

        // Changes whenever a height may have been written (and differs between grounds made apart): for caches built from the heights.
        uint64_t Version() const { return m_Version; }
        // The same for its holes: changes with every cell cut or filled.
        uint64_t HoleVersion() const { return m_HoleVersion; }

        // Not part of the ground: nothing saves it and a kept version does not have it.
        void SetApron(std::shared_ptr<const TerrainApron> apron) { m_Apron = std::move(apron); }
        const std::shared_ptr<const TerrainApron>& Apron() const { return m_Apron; }

        // Tiles this ground has that no other Heightfield shares (what an edit really costs), and in total. For tests and the stats.
        uint32_t TileCount() const { return static_cast<uint32_t>(m_Tiles.size()); }
        uint32_t PrivateTileCount() const;
        // True when both grids have the same tile object at the tile holding (column, row): nothing was written there since the copy.
        bool SharesTileWith(const Heightfield& other, uint32_t column, uint32_t row) const;

        // True when both grids have the same size and the same heights and holes in the rectangle (inclusive, clipped to the grid).
        bool SameIn(const Heightfield& other, uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1) const;

        // World x / z of a sample.
        float SampleX(uint32_t column) const { return -Width() * 0.5f + column * m_Spacing; }
        float SampleZ(uint32_t row) const { return -Depth() * 0.5f + row * m_Spacing; }

        // Height at any world (x, z): bilinear between the four samples around it. Outside the grid it is the nearest edge.
        float HeightAt(float x, float z) const;

        // The slope at world (x, z): how fast the ground rises per metre towards +x (dhdx) and towards +z (dhdz), from the height
        // difference one sample to each side.
        void SlopeAt(float x, float z, float& dhdx, float& dhdz) const;

        // Unit surface normal at world (x, z), from that slope.
        void NormalAt(float x, float z, float& nx, float& ny, float& nz) const;

        // Smooth noise in [0, 1] at (x, z), one lattice cell per unit: the same input gives the same output on every machine.
        // What FillNoise is made of.
        static float ValueNoise(float x, float z, uint32_t seed);

        // Rolling hills: several layers ("octaves") of smooth value noise. The same seed always gives the same hills, on
        // every machine (integer hashing, no std distributions). Heights end up in [0, amplitude].
        //   featureSize: width in metres of the biggest hill; each octave is half as wide and half as tall.
        void FillNoise(uint32_t seed, float amplitude, float featureSize, uint32_t octaves);

        // The ground from a PICTURE: 'samples' is width x height 16-bit grey values, row 0 = the TOP of the picture (a heightmap).
        // The picture is laid on the grid as a map seen from above: its top is the far side (+z), its left is -x, so a picture
        // that gets brighter to the right gives ground that rises towards +x. Every sample of this grid takes the value under it
        // (bilinear, so the picture and the grid may have different sizes), black = baseHeight, white = baseHeight + heightScale.
        // Nothing is done for an empty picture.
        void FillFromGrid16(const uint16_t* samples, uint32_t width, uint32_t height, float baseHeight, float heightScale);

        // Every height, row by row (columns x rows floats), and back. The tiles are an implementation detail the files never see.
        void CopyOut(std::vector<float>& out) const;
        void CopyIn(const float* heights);                 // columns x rows floats

        // Lowest and highest sample in the rectangle (inclusive, clipped to the grid). Both 0 when the rectangle is empty.
        void RangeIn(uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1, float& lowest, float& highest) const;

    private:
        struct Tile { std::array<float, kTile * kTile> h{}; std::bitset<kTile * kTile> holes; };     // holes: by the cell's first sample

        uint32_t m_Columns, m_Rows;
        float m_Spacing;
        uint32_t m_Holes = 0;
        uint64_t m_Version = NextStamp();
        uint64_t m_HoleVersion = 0;
        std::shared_ptr<const TerrainApron> m_Apron;

        static uint64_t NextStamp()
        {
            static std::atomic<uint64_t> made{ 0 };
            return ++made << 32;
        }
        float HeightBeyond(float x, float z) const;          // HeightAt, carried on over a joined edge
        uint32_t m_TilesX = 0, m_TilesY = 0;
        std::vector<std::shared_ptr<Tile>> m_Tiles;
    };
}
