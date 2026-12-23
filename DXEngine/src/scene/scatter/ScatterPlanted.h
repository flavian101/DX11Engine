#pragma once
// ============================================================================
// ScatterPlanted: things of one item that stand on one terrain exactly where they were once put, many of them: what a terrain's foliage was
// before there were Scatters (ScatterFromFoliage). The rules do not place them and do not take them away. A place, a turn and a size each,
// in the terrain's own space; the height, the lean and how deep it sinks come from the ground and the item, so they follow the sculpting.
//
// Each has a number of its own, so one can be changed by hand like anything else that is scattered (its ScatterThing::id is IdOf(number)).
//
// They are kept in square tiles, shared between copies and copied when written: handing them to a worker costs nothing, and comparing two
// versions says which tiles changed. An undo step holds only a version number (Keep, Kept), not the things.
// ============================================================================
#include "scene/Uuid.h"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace DXEngine
{
    struct ScatterPlant
    {
        float x = 0.0f, z = 0.0f;        // in the terrain's own space
        float yaw = 0.0f;                // radians
        float scale = 1.0f;              // 1 = the model's own size
        uint32_t number = 0;             // its own among those of the item on the terrain

        bool operator==(const ScatterPlant&) const = default;
    };

    class ScatterPlanted
    {
    public:
        static constexpr float  kTile = 32.0f;                     // metres of the terrain's own space
        static constexpr size_t kMost = 400000;                    // of one item on one terrain

        using Tile = std::vector<ScatterPlant>;
        using Key = std::pair<int32_t, int32_t>;                   // (row along z, column along x)
        using Tiles = std::map<Key, std::shared_ptr<const Tile>>;

        ScatterPlanted() = default;
        ScatterPlanted(uint32_t item, Uuid surface) : item(item), surface(surface) {}

        uint32_t item = 0;                                         // ScatterItem::id
        Uuid surface;

        const Tiles& GetTiles() const { return m_Tiles; }
        static Key KeyOf(float x, float z);
        size_t Count() const { return m_Count; }
        bool Empty() const { return m_Count == 0; }

        // Its number is given here and returned. 0 when there are as many as there can be, or a value is none a thing can have.
        uint32_t Add(ScatterPlant plant);
        // Every one with its foot in a tile between two corners is given to 'change', which may change its place, turn and size; false takes it
        // away. How many were changed or went.
        size_t Change(float x0, float z0, float x1, float z1, const std::function<bool(ScatterPlant&)>& change);
        size_t Change(const std::function<bool(ScatterPlant&)>& change);       // every one there is
        const ScatterPlant* Find(uint32_t number) const;

        // The ids of things: apart from those of the places the rules use.
        static constexpr uint64_t kIds = 0x504C414E00000000ull;
        static uint64_t IdOf(uint32_t number) { return kIds | number; }
        static bool IsId(uint64_t id) { return (id & 0xFFFFFFFF00000000ull) == kIds; }

        bool operator==(const ScatterPlanted& o) const;            // (the same version, or tiles they share, are not compared)

        // ---- for files: every one, small and exact
        std::vector<uint32_t> Pack() const;
        bool Unpack(const std::vector<uint32_t>& packed);          // false when some of it could not be read; what could be is there

        // ---- for undo steps. Keep remembers this version and gives its number; Kept gives it back (false: it is not known any more, which is
        // so only in another run of the program).
        uint64_t Keep() const;
        static bool Kept(uint64_t version, ScatterPlanted& out);

    private:
        bool Valid(const ScatterPlant& p) const;
        void Touch();

        Tiles m_Tiles;
        size_t m_Count = 0;
        uint32_t m_Next = 1;
        uint64_t m_Version = 0;                                    // changes with every change; never the same for two that differ
    };
}
