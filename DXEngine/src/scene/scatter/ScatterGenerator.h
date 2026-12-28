#pragma once
// ============================================================================
// ScatterGenerator: works out what a Scatter places. Plain data in (ScatterInputs: copies nothing else writes to, so it runs on any thread),
// plain data out (ScatterResult, never changed once made). No scene, no GPU.
//
// Two steps for each item on each surface (a ScatterPatch):
//   1. SPOTS: the places the spacing allows, whatever the rules say. The surface is divided into cells as wide as the spacing, squares on
//      a terrain and cubes on a model, each with at most one spot, never closer than the spacing to another. A spot's id and random
//      numbers come from the seed, the surface, the item and its cell. They depend on the surface's size (a terrain) or shape (a model),
//      not on where it is or which way it is turned.
//   2. PLACED: which spots are used (the density and the rules) and how each thing stands. By tile, and only the tiles whose ground,
//      paint or rules changed since 'before'. An item with a rule about others (ScatterRuleType::readsItems) comes after them, and
//      only its tiles near a thing of theirs that came, went or moved are worked out again.
//
// Everything is kept in the surface's own space brought to metres ("metric": its stretch is in it, its turn and its position are not), so a
// surface that is moved takes its things along without anything being worked out again.
// ============================================================================
#include "resources/mesh/MeshBvh.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterPoints.h"
#include <DirectXCollision.h>
#include <array>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace DXEngine
{
    class CliffSkin;
    class Heightfield;
    class Splatmap;
    class WaterSheets;

    struct ScatterSurface
    {
        Uuid entity;                                     // the entity that has the terrain or the mesh
        DirectX::XMFLOAT4X4 rigid{};                     // metric space -> world: a turn and a place
        DirectX::XMFLOAT3X3 stretch{};                   // its own space -> metric space

        // one of the two
        std::shared_ptr<const Heightfield> ground;
        std::shared_ptr<const Splatmap> paint;           // null: not painted, or no rule asks
        std::shared_ptr<const CliffSkin> cliffs;         // the rock on its steep ground: things stand on its ledges, not inside it (null: none)
        using Triangles = std::vector<MeshBvh::Triangle>;
        std::shared_ptr<const Triangles> triangles;      // in the order of the index buffer
        uint64_t meshVersion = 0;                        // MeshResource::GetDataVersion of what they were read from
    };

    struct ScatterInputs
    {
        uint32_t seed = 1;
        bool useArea = false;
        DirectX::XMFLOAT4X4 toArea{};                    // world -> the Scatter's own space
        DirectX::XMFLOAT2 area{};
        std::vector<ScatterItem> items;                  // the ones that are on
        std::vector<ScatterSurface> surfaces;
        uint64_t waterStamp = 0;                         // WaterSheets::StampOf (0: no water, or no rule asks)
        DirectX::XMFLOAT4 waterArea{};                   // the part of the world 'water' was read for (x0, z0, x1, z1)
        std::shared_ptr<const WaterSheets> water;
        std::shared_ptr<const std::vector<ScatterEdit>> edits;       // null: none
        std::shared_ptr<const std::vector<ScatterMask>> masks;       // null: nothing painted
        std::shared_ptr<const std::vector<ScatterPlanted>> planted;  // null: none
        // what the rules that are on measure from, as it is now
        struct Object { Uuid entity; std::vector<ScatterBox> boxes; std::vector<std::shared_ptr<const PathLine>> lines; };      // (the lines its boxes point to)
        std::vector<Object> objects;
        const ScatterMask* MaskOf(uint32_t item, Uuid surface) const;
        const ScatterPlanted* PlantedOf(uint32_t item, Uuid surface) const;

        bool Asks(bool ScatterRuleType::* what) const;   // whether a rule that is on reads that (readsPaint, readsWater)
    };

    // A square (a terrain's) or cube (a model's) of kTile metres, and the spots in it.
    struct ScatterSpots
    {
        struct Spot { DirectX::XMFLOAT3 at; DirectX::XMFLOAT3 normal; uint64_t id; };        // metric; a terrain's y and normal are read later
        struct Tile { std::array<int32_t, 3> key; std::vector<Spot> spots; };
        std::vector<Tile> tiles;                         // by key
    };

    struct ScatterTile
    {
        DirectX::BoundingBox box;                        // around the things' feet, metric space
        size_t count = 0;
        float largest = 0.0f;                            // the largest size among them: how far a model reaches past 'box'
        std::vector<std::vector<DirectX::XMFLOAT4X4>> matrices;      // [variant]: model -> metric space
        std::vector<std::vector<uint64_t>> ids;                      // [variant]: the spot each stands on (of 'planted': ScatterPlanted::IdOf; of 'byHand': ScatterEdit::number)
    };

    // One item on one surface.
    struct ScatterPatch
    {
        using Tiles = std::vector<std::shared_ptr<const ScatterTile>>;

        Uuid surface;
        uint32_t item = 0;                               // ScatterItem::id
        float spacing = 0.0f;                            // the item's, or wider when that would have been too many (Limited)
        std::array<int32_t, 4> cells{};                  // a terrain: the cells looked at (x0, z0, x1, z1)
        std::shared_ptr<const ScatterSpots> spots;
        Tiles tiles;                                     // one per tile of 'spots' (null: nothing stands there)
        std::vector<std::pair<uint32_t, uint32_t>> held; // the spots kept free because of an edit or a planted thing: (tile, spot), sorted
        Tiles byHand;                                    // what stands where it was put by hand
        // what was planted there (ScatterPlanted): one for each of its tiles (null: nothing of it stands)
        Tiles planted;
        std::vector<std::pair<ScatterPlanted::Key, std::shared_ptr<const ScatterPlanted::Tile>>> plantedOf;    // made from these
        std::vector<uint32_t> plantedTaken;              // the numbers of those an edit took over, sorted
        std::vector<std::vector<uint32_t>> crowded;      // [tile of 'spots']: the spots too close to a planted one. Empty: not asked, no spot can be used
        size_t count = 0;
        bool limited = false;

        // everything that stands
        std::array<const Tiles*, 3> All() const { return { &tiles, &planted, &byHand }; }
    };

    struct ScatterResult
    {
        ScatterInputs inputs;                            // what it was made from
        std::vector<ScatterPatch> patches;
        size_t count = 0;
        size_t tilesMade = 0, tilesKept = 0;             // worked out now / taken over from 'before'
        // where the things of each item stand that another one follows (ScatterRuleType::readsItems), world
        std::vector<std::pair<uint32_t, std::shared_ptr<const ScatterPoints>>> points;
    };

    namespace ScatterGenerator
    {
        constexpr float  kTile = 32.0f;                  // metres
        constexpr double kMaxCells = 400000.0;           // of one item on one surface: past it the spacing is widened

        // 'before' (may be null): an earlier result, whose spots and tiles are taken over where nothing they depend on changed.
        // 'progress' (may be empty) is told how many of how many patches are done. 'unwanted' (may be empty; asked often, from any thread):
        // true once nobody waits for the result any more: it is left unfinished, and null comes back.
        std::shared_ptr<const ScatterResult> Generate(ScatterInputs inputs, const ScatterResult* before = nullptr,
                                                      const std::function<void(size_t, size_t)>& progress = {},
                                                      const std::function<bool()>& unwanted = {});

        // Where a thing put there by hand stands: model -> the metric space of the surface it is on ('ground': of a terrain, else null).
        DirectX::XMFLOAT4X4 PlaceOf(const ScatterEdit& edit, const Heightfield* ground, const DirectX::XMFLOAT3X3& stretch);

        // Where a planted one stands: model -> the metric space of its terrain.
        DirectX::XMFLOAT4X4 PlantOf(const ScatterItem& item, const ScatterPlant& plant, const Heightfield& ground, const DirectX::XMFLOAT3X3& stretch);

        // How a thing of an item stands on a surface that faces 'normal' (world, unit): its size, turn and lean, without a place. 'id' gives it
        // its random numbers. 'sink': what to add to the place it stands at, for how deep it is in the surface.
        DirectX::XMFLOAT4X4 Stand(const ScatterItem& item, uint64_t id, const DirectX::XMFLOAT3& normal, DirectX::XMFLOAT3* sink = nullptr);
        // Which of the item's variants it is.
        size_t VariantOf(const ScatterItem& item, uint64_t id);

        // The rules of an item as a question about any place of a surface: how likely they let something stand there, 0 to 1 (its density, its
        // paint and its spacing do not count). (at, normal): metric; on a terrain only x and z of 'at' matter. Empty when 'result' does not
        // have the item or the surface. It asks what 'result' was made from.
        std::function<float(const DirectX::XMFLOAT3&, const DirectX::XMFLOAT3&)> Judge(const std::shared_ptr<const ScatterResult>& result, uint32_t item, Uuid surface);

        // Whether the two items place alike (their names, models, distances and shadows do not matter).
        bool PlaceAlike(const ScatterItem& a, const ScatterItem& b);

        // A world matrix as metric -> world ('rigid') and own space -> metric ('stretch'): stretch * rigid = world.
        void Split(const DirectX::XMFLOAT4X4& world, DirectX::XMFLOAT4X4& rigid, DirectX::XMFLOAT3X3& stretch);
        // A number in [0, 1) of a spot's own; 'which' tells its uses apart.
        float Unit(uint64_t id, uint32_t which);
        uint64_t MixIds(uint64_t a, uint64_t b);         // a new well spread number from two
    }
}
