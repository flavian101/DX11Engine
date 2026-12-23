#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace DXEngine
{
    class Material;

    // ==================================================================
    // FOLIAGE as it was kept before Scatters (ScatterComponent.h): the rocks and plants of a terrain, each a place, a turn, a size and the
    // number of its type, in the terrain's .terrain file; the types in the scene, or in .dxfoliage files. Scenes from then are read with
    // these and turned into a Scatter (ScatterFromFoliage). The built-in shapes (FoliageTypes, FoliageModels) are what a Scatter's items
    // draw without a model of their own.
    //
    // No GPU, no window.
    // ==================================================================
    struct FoliageInstance
    {
        float x = 0.0f, z = 0.0f;       // in the terrain's own space
        float yaw = 0.0f;               // radians
        float scale = 1.0f;             // 1 = the model's own size
        uint16_t type = 0;              // index into the terrain's list of types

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
        // One entry per material of the model (FoliageModel::materials, in that order); null = the model's own.
        std::vector<std::shared_ptr<Material>> materials;
        // The foliage asset this type was read from (FoliageAsset, a .dxfoliage file; its stored name), or "" for one written in the scene.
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

    // Everything scattered on one terrain. A copy shares its tiles until one of the two writes to them.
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
        bool SameAs(const FoliageMap& other) const;

    private:
        Tile& Writable(const Key& key);

        Tiles m_Tiles;
        size_t m_Count = 0;
    };
}
