#pragma once
#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace DXEngine
{
    class Material;

    class Heightfield;
    class Splatmap;
    struct TerrainBrush;

    // ==================================================================
    // FOLIAGE: rocks and plants scattered over a terrain. They are not entities (a meadow is tens of thousands of them): each is a place
    // on the ground, a turn, a size and its TYPE, kept in square tiles with the terrain's other data, and drawn instanced. Only x and z
    // are stored; the height comes from the ground when they are drawn, so they stay on it when it is sculpted.
    //
    // A terrain's foliage types are an open list (FoliageComponent::types): an instance names its type by its index in that list.
    //
    // No GPU, no window.
    // ==================================================================
    struct FoliageInstance
    {
        float x = 0.0f, z = 0.0f;       // in the terrain's own space
        float yaw = 0.0f;               // radians
        float scale = 1.0f;             // 1 = the model's own size
        uint16_t type = 0;              // index into the terrain's FoliageComponent::types

        bool operator==(const FoliageInstance&) const = default;
    };

    // Where one type grows, how it stands, and how far away it is still drawn.
    struct FoliageRule
    {
        float spacing = 4.0f;           // metres between two of this type
        float minScale = 0.8f, maxScale = 1.3f;
        float maxSlope = 35.0f;         // degrees: steeper ground gets none
        float lean = 0.0f;              // 0 = stands straight up (a tree), 1 = lies along the slope (a stone)
        bool  underWater = false;       // may stand under a lake or the sea (a stone); plants do not
        bool  useMinHeight = false;     // only at or above 'minHeight' (the terrain's own heights)
        float minHeight = 0.0f;
        bool  useMaxHeight = false;     // only at or below 'maxHeight'
        float maxHeight = 0.0f;
        int32_t layer = -1;             // >= 0: only where that texture layer is at least half of the paint
        float viewDistance = 300.0f;    // metres
        bool  castsShadows = true;

        void Sanitize();
        bool operator==(const FoliageRule&) const = default;
    };

    // One type of rock or plant: what it is called, what is drawn, and its rule.
    struct FoliageType
    {
        std::string name;
        std::string shape = "bush";     // the built-in model (FoliageTypes::kShapes): drawn when there is no 'model', and the size a model in
                                        // other units (centimetres ...) is brought to
        std::string model;              // your own model file (as the project stores paths); empty = the shape
        FoliageRule rule;
        // How THIS type draws its model: one entry per material of the model (FoliageModel::materials, in that order); null = the model's
        // own. The model's materials are shared with everything else made from it, so an edit makes an override here (copy on write, as a
        // mesh renderer does). Changing the model or the shape clears them (they belong to the old model's materials).
        std::vector<std::shared_ptr<Material>> materials;
        // The foliage asset this type is (FoliageAsset, a .dxfoliage file; its stored name), or "" for a type of this terrain's own. A linked
        // type takes everything above from the file, and an edit of it is an edit of the file (and of every terrain that uses it).
        std::string asset;

        bool operator==(const FoliageType&) const = default;
    };

    namespace FoliageTypes
    {
        constexpr uint32_t kMaxTypes = 64;                  // of one terrain
        inline constexpr const char* kShapes[] = { "rock", "pine", "bush", "grass" };

        // The four the engine starts with, in this order: rock, pine, bush, grass. (Scenes from before types were open name these
        // by their number, 0 to 3.)
        const std::vector<FoliageType>& Builtins();
        // The built-in type of that shape (a bush for a shape that is not one).
        FoliageType Builtin(std::string_view shape);
        bool IsShape(std::string_view shape);
        // How tall the built-in model of a shape is, in metres.
        float UsualHeight(std::string_view shape);
        // Brings every value inside its limits (a known shape, the rule's limits, at most kMaxTypes).
        void Sanitize(std::vector<FoliageType>& types);
    }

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
        size_t Count(uint16_t type) const;
        bool Empty() const { return m_Count == 0; }

        bool Add(const FoliageInstance& instance);          // false when the map is full
        bool HasNear(float x, float z, uint16_t type, float distance) const;
        size_t Erase(float x, float z, float radius, uint16_t type);       // how many went
        size_t EraseType(uint16_t type);                    // every one of that type
        // A type was taken out of the list: its instances go, and those of the types after it move down one number.
        void RemoveType(uint16_t type);
        // Changes the instances 'which' (found by value; each matches one instance) by 'edit', which is given the instance's place in
        // 'which' and the instance to change; returning false takes it away. One that moves to another tile is moved there. The new values
        // of those kept, in the order of 'which' ('found': how many of 'which' were there at all). Those not found are left out.
        std::vector<FoliageInstance> Change(const std::vector<FoliageInstance>& which,
                                            const std::function<bool(size_t, FoliageInstance&)>& edit, size_t* found = nullptr);
        bool SameAs(const FoliageMap& other) const;

    private:
        Tile& Writable(const Key& key);

        Tiles m_Tiles;
        size_t m_Count = 0;
    };

    // Whether a type may stand at (x, z) of 'ground' by its rule (inside the ground, not in a hole, the slope, the height band, the paint
    // layer). 'paint' may be null: then a layer rule finds layer 0 everywhere.
    bool FoliageFits(const FoliageRule& rule, const Heightfield& ground, const Splatmap* paint, float x, float z);

    // One drag of the foliage brush for one type. It fills the ground under the brush up to the rule's spacing (more dragging over the
    // same place adds nothing once it is full), or with 'erase' takes that type away.
    class FoliageStroke
    {
    public:
        FoliageStroke(uint16_t type, const FoliageRule& rule, const TerrainBrush& brush, bool erase, uint32_t seed);

        // Places it answers true for (x, height, z in the terrain's space) get nothing: under water, say. Erasing ignores it.
        void Avoid(std::function<bool(float, float, float)> where) { m_Avoid = std::move(where); }
        // The terrain's paint, for a rule that keeps to one texture layer (null: none painted).
        void SetPaint(const Splatmap* paint) { m_Paint = paint; }

        // The brush is at (x, z) and 'dt' seconds passed. True when the map changed.
        bool Move(FoliageMap& map, const Heightfield& ground, float x, float z, float dt);

    private:
        float Unit();                   // [0, 1)

        uint16_t     m_Type;
        FoliageRule  m_Rule;
        float        m_Radius, m_Strength, m_Hardness;
        bool         m_Erase;
        std::mt19937 m_Random;
        float        m_Owed = 1.0f;     // places still to try (the fraction carries over; 1 so that a single click places something)
        std::function<bool(float, float, float)> m_Avoid;
        const Splatmap* m_Paint = nullptr;
    };

    // ------------------------------------------------------------------
    // FILL: one type over a whole terrain (or a rectangle of it) at once, by its rule; the procedural counterpart of the brush.
    // Deterministic: the same ground, rule and seed give the same places. Tries a bounded number of places (never an endless search).
    // ------------------------------------------------------------------
    namespace FoliageFill
    {
        struct Area { float x0, z0, x1, z1; };          // in the terrain's space

        struct Options
        {
            uint32_t seed = 1;
            float density = 1.0f;                       // 1 = as close as the spacing lets them; 0.5 = about half as many
            float edgeMargin = 0.0f;                    // metres kept free along the border of the ground
            const Splatmap* paint = nullptr;            // for a rule that keeps to one texture layer
            std::function<bool(float, float, float)> avoid;     // as FoliageStroke::Avoid
        };

        // How many it added. The whole ground when 'area' is null.
        size_t Fill(FoliageMap& map, const Heightfield& ground, uint16_t type, const FoliageRule& rule, const Options& options,
                    const Area* area = nullptr);
    }

    // ------------------------------------------------------------------
    // What the renderer needs: a matrix per instance (terrain space), per tile and type, rebuilt only for the tiles that changed (and all
    // of them when how a type stands changed).
    // ------------------------------------------------------------------
    struct FoliageCache
    {
        struct Cell
        {
            std::shared_ptr<const FoliageMap::Tile> source;     // holding it makes the next write to the tile copy it: a new pointer
            float minY = 0.0f, maxY = 0.0f;                     // of the ground under its instances
            std::vector<std::vector<DirectX::XMFLOAT4X4>> matrices;     // [type]
        };
        std::map<FoliageMap::Key, Cell> cells;

        void Update(const FoliageMap& map, const Heightfield& ground, const std::vector<FoliageType>& types);
        // The ground changed inside this rectangle: the tiles there are placed again on the next Update.
        void Invalidate(float x0, float z0, float x1, float z1);

    private:
        std::vector<float> m_Lean;      // what the matrices were made with, per type
    };
}
