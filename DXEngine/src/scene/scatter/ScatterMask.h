#pragma once
// ============================================================================
// ScatterMask: what was painted for one item of a Scatter on one of its surfaces: a number from -1 to 1 for every place, 0 where nothing was
// painted. It changes the item's DENSITY there (Density below): below 0 thins it out, down to none at -1; above 0 fills it up, to every place
// the spacing allows at 1. The rules are asked afterwards as always, so painting trees along a shore puts none in the water. An item with
// the density 0 stands only where it is painted.
//
// The numbers are samples 'cell' apart in the surface's OWN space (so they go along when it is moved, turned or resized), read in between
// by blending. A terrain's are a flat grid (x and z), a model's fill the space around it. Only tiles somebody painted are kept. They
// are shared between copies and copied when written, as a Splatmap's are: handing a mask to a worker costs nothing, and comparing two
// versions says which tiles a stroke touched.
// ============================================================================
#include "scene/Uuid.h"
#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace DXEngine
{
    class ScatterMask
    {
    public:
        static constexpr int kFlatTile = 32, kSolidTile = 8;       // samples along a tile's side
        static constexpr int16_t kOne = 32767;                     // 1 as it is kept (fine steps: a slow brush adds little at a time)
        static constexpr size_t kMaxTiles = 100000;
        using Key = std::array<int32_t, 3>;                        // of a tile: its first sample, over the samples along its side
        using Samples = std::vector<int16_t>;                      // x first, then z, then y

        ScatterMask() = default;
        ScatterMask(uint32_t item, Uuid surface, bool flat, const DirectX::XMFLOAT3& cell);

        uint32_t item = 0;                                         // ScatterItem::id
        Uuid surface;

        bool Flat() const { return m_Flat; }
        const DirectX::XMFLOAT3& Cell() const { return m_Cell; }   // in the surface's own space (y of a flat one: not used)
        bool Valid() const;

        // What is painted at a place of the surface's own space.
        float At(const DirectX::XMFLOAT3& own) const;
        // The density an item has there: 'density' is its own.
        static float Density(float density, float painted) { return painted < 0.0f ? density * (1.0f + painted) : density + (1.0f - density) * painted; }

        // Every sample between two corners: 'change' is given where it is and what it holds, and says what it holds from now on. True when
        // any changed. Tiles that end up all 0 go.
        bool Write(const DirectX::XMFLOAT3& low, const DirectX::XMFLOAT3& high, const std::function<float(const DirectX::XMFLOAT3&, float)>& change);

        bool Empty() const { return m_Tiles.empty(); }
        size_t TileCount() const { return m_Tiles.size(); }
        bool operator==(const ScatterMask& o) const;               // (tiles they share are not compared)
        // The parts of the surface's own space (low and high corner) where two masks of the same grid differ.
        using Part = std::pair<DirectX::XMFLOAT3, DirectX::XMFLOAT3>;
        static std::vector<Part> Differences(const ScatterMask& a, const ScatterMask& b);
        bool SameGrid(const ScatterMask& o) const;

        // for files
        const std::map<Key, std::shared_ptr<Samples>>& Tiles() const { return m_Tiles; }
        size_t SamplesPerTile() const { return m_Flat ? size_t(kFlatTile) * kFlatTile : size_t(kSolidTile) * kSolidTile * kSolidTile; }
        bool SetTile(const Key& key, Samples samples);             // false: not as many samples as a tile has, or too many tiles
        // Every tile, small: each sample as how far it is from what the ones before it lead one to expect. What a brush leaves is smooth, so
        // that is a byte or so each and next to nothing where it is all the same. (An undo step holds this.)
        std::vector<uint32_t> Pack() const;
        // The tiles of a Pack. False when some of it could not be read; what came before that is there.
        bool Unpack(const std::vector<uint32_t>& packed);

    private:
        int Side() const { return m_Flat ? kFlatTile : kSolidTile; }
        float Sample(int32_t x, int32_t y, int32_t z) const;

        bool m_Flat = true;
        DirectX::XMFLOAT3 m_Cell{ 1.0f, 1.0f, 1.0f };
        std::map<Key, std::shared_ptr<Samples>> m_Tiles;
    };
}
