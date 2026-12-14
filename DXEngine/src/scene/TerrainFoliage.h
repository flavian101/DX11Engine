#pragma once
#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace DXEngine
{
    class Heightfield;
    struct TerrainBrush;

    // ==================================================================
    // FOLIAGE: rocks and plants scattered over a terrain with a brush. They are not entities (a meadow is tens of thousands of them):
    // each is a place on the ground, a turn and a size, kept in square tiles with the terrain's other data, and drawn instanced.
    // Only x and z are stored; the height comes from the ground when they are drawn, so they stay on it when it is sculpted.
    //
    // No GPU, no window.
    // ==================================================================
    enum class FoliageKind : uint8_t { Rock = 0, Pine, Bush, Grass };
    constexpr uint32_t kFoliageKinds = 4;
    const char* FoliageName(FoliageKind kind);

    struct FoliageInstance
    {
        float x = 0.0f, z = 0.0f;       // in the terrain's own space
        float yaw = 0.0f;               // radians
        float scale = 1.0f;             // 1 = the model's own size
        FoliageKind kind = FoliageKind::Rock;

        bool operator==(const FoliageInstance&) const = default;
    };

    // How the brush places one kind, and how far away it is still drawn.
    struct FoliageRule
    {
        float spacing = 4.0f;           // metres between two of this kind
        float minScale = 0.8f, maxScale = 1.3f;
        float maxSlope = 35.0f;         // degrees: steeper ground gets none
        float viewDistance = 300.0f;    // metres
        bool  castsShadows = true;
        std::string model;              // your own model file (as the project stores paths); empty = the built-in one

        void Sanitize();
        bool operator==(const FoliageRule&) const = default;
    };
    using FoliageRules = std::array<FoliageRule, kFoliageKinds>;
    FoliageRules DefaultFoliageRules();

    // Everything scattered on one terrain. A copy shares its tiles until one of the two writes to them, so keeping a version per
    // brush stroke (undo) costs the tiles that stroke touched.
    class FoliageMap
    {
    public:
        static constexpr float  kTileSize = 32.0f;          // metres
        static constexpr size_t kMaxInstances = 200000;     // of one terrain: a brush left running cannot fill the memory

        using Tile = std::vector<FoliageInstance>;
        using Key = std::pair<int32_t, int32_t>;            // (row along z, column along x)
        using Tiles = std::map<Key, std::shared_ptr<Tile>>; // ordered, so two equal maps are written to a file alike

        const Tiles& GetTiles() const { return m_Tiles; }
        static Key KeyOf(float x, float z);

        size_t Count() const { return m_Count; }
        size_t Count(FoliageKind kind) const;
        bool Empty() const { return m_Count == 0; }

        bool Add(const FoliageInstance& instance);          // false when the map is full
        bool HasNear(float x, float z, FoliageKind kind, float distance) const;
        size_t Erase(float x, float z, float radius, FoliageKind kind);     // how many went
        bool SameAs(const FoliageMap& other) const;

    private:
        Tile& Writable(const Key& key);

        Tiles m_Tiles;
        size_t m_Count = 0;
    };

    // One drag of the scatter brush. It fills the ground under the brush up to the rule's spacing (more dragging over the same
    // place adds nothing once it is full), or with 'erase' takes that kind away.
    class FoliageStroke
    {
    public:
        FoliageStroke(FoliageKind kind, const FoliageRule& rule, const TerrainBrush& brush, bool erase, uint32_t seed);

        // Places it answers true for (x, height, z in the terrain's space) get nothing: under water, say. Erasing ignores it.
        void Avoid(std::function<bool(float, float, float)> where) { m_Avoid = std::move(where); }

        // The brush is at (x, z) and 'dt' seconds passed. True when the map changed.
        bool Move(FoliageMap& map, const Heightfield& ground, float x, float z, float dt);

    private:
        float Unit();                   // [0, 1)

        FoliageKind  m_Kind;
        FoliageRule  m_Rule;
        float        m_Radius, m_Strength, m_Hardness;
        bool         m_Erase;
        std::mt19937 m_Random;
        float        m_Owed = 1.0f;     // places still to try (the fraction carries over; 1 so that a single click places something)
        std::function<bool(float, float, float)> m_Avoid;
    };

    // ------------------------------------------------------------------
    // What the renderer needs: a matrix per instance (terrain space), per tile, rebuilt only for the tiles that changed.
    // ------------------------------------------------------------------
    struct FoliageCache
    {
        struct Cell
        {
            std::shared_ptr<const FoliageMap::Tile> source;     // holding it makes the next write to the tile copy it: a new pointer
            float minY = 0.0f, maxY = 0.0f;                     // of the ground under its instances
            std::array<std::vector<DirectX::XMFLOAT4X4>, kFoliageKinds> matrices;
        };
        std::map<FoliageMap::Key, Cell> cells;

        void Update(const FoliageMap& map, const Heightfield& ground);
        // The ground changed inside this rectangle: the tiles there are placed again on the next Update.
        void Invalidate(float x0, float z0, float x1, float z1);
    };
}
