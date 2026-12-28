#pragma once
// ============================================================================
// Scatter rules: small parts that decide where an item of a Scatter may stand. Each kind of rule answers one question about a place, "how
// likely is something here, 0 to 1?", and an item's rules are multiplied: put a Slope and a Water rule on an item and it stands on flat
// ground above the water.
//
// A kind of rule is a ScatterRuleType: its key in files, its name and tooltip, its settings (ScatterRuleField: each one a number) and the
// question as a plain function. Saving, loading, comparing and the Inspector's controls all come from the list of settings, so a new
// kind of rule is one Register call (Built-in ones: ScatterRules.cpp).
//
// The questions are asked on worker threads: a rule reads the place it is given and nothing else.
// ============================================================================
#include "scene/Uuid.h"
#include <DirectXMath.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace DXEngine
{
    class PathLine;
    class ScatterPoints;
    class Splatmap;
    class WaterSheets;

    // An object a rule measures from: the box round a mesh, turned with it, or a path.
    struct ScatterBox
    {
        DirectX::XMFLOAT4X4 toBox{};                     // world -> the box's space (distances stay as they are)
        DirectX::XMFLOAT3 centre{}, extents{};
        const PathLine* line = nullptr;                  // measured from its edge, seen from above (ScatterInputs::Object holds it)
        // 0 inside it. 'area': so is what a closed path goes round. No further than 'most' is looked.
        float Distance(const DirectX::XMFLOAT3& world, bool area = false, float most = 1.0e9f) const;
    };

    // A place something may stand, as the rules see it.
    struct ScatterPlace
    {
        DirectX::XMFLOAT3 position{};                    // world
        DirectX::XMFLOAT3 normal{ 0.0f, 1.0f, 0.0f };    // of the surface, world, unit length
        float slope = 0.0f;                              // degrees from flat (180: the underside of something)
        bool onTerrain = false;
        const Splatmap* paint = nullptr;                 // the terrain's texture layers (null: never painted, or no terrain) ...
        uint32_t column = 0, row = 0;                    // ... and the sample nearest to the place
        const WaterSheets* water = nullptr;              // null: no water near
        const std::vector<ScatterBox>* objects = nullptr;          // the ones chosen for the rule that is asked (ScatterRule::objects)
        const std::vector<const ScatterPoints*>* others = nullptr; // where the items chosen for it stand (ScatterRule::items)

        // How much of a texture layer lies here, 0 to 1. On a terrain nobody painted, layer 0 is everywhere; away from terrain there are no
        // layers, and every one of them counts as there (a rule about paint has nothing to say about a rock).
        float LayerShare(uint32_t layer) const;
    };

    struct ScatterRuleField
    {
        enum class Kind : uint8_t { Number, Check, Layer };       // Layer: the number of a texture layer
        const char* key;                                 // in files
        const char* label;
        const char* tooltip;
        Kind  kind = Kind::Number;
        float start = 0.0f, lowest = 0.0f, highest = 1.0f;
        float speed = 0.01f;                             // of a drag in the Inspector
        const char* format = "%.2f";
        int   onlyWith = -1;                             // the Check (its place in the list) this one belongs to: greyed out while that is off
    };

    struct ScatterRuleType
    {
        const char* key;                                 // in files ("slope")
        const char* name;                                // for people ("Slope")
        const char* tooltip;
        std::vector<ScatterRuleField> fields;
        // The question: 'v' has one number per field, inside its limits. 0 = never here, 1 = nothing against it.
        float (*likely)(const float* v, const ScatterPlace& place) = nullptr;
        bool readsPaint = false, readsWater = false;     // what has to be handed to it (and worked out again when that changes)
        bool readsObjects = false;                       // it has a list of objects to choose
        bool readsItems = false;                         // it has a list of other items of the Scatter to choose: those are placed first
        // of one that readsItems: how far away a thing of theirs can matter, metres (so that one that moves has only the places near it worked
        // out again). Null: any distance.
        float (*reach)(const float* v) = nullptr;
    };

    namespace ScatterRules
    {
        // Every kind there is, in the order the Inspector offers them.
        std::vector<const ScatterRuleType*> All();
        const ScatterRuleType* Find(std::string_view key);        // null when there is none
        // Adds a kind (before scenes are loaded, on the main thread). The key must be new: false when it is not.
        bool Register(ScatterRuleType type);
    }

    // One rule of one item: a kind and its settings.
    struct ScatterRule
    {
        const ScatterRuleType* type = nullptr;
        std::vector<float> values;                       // one per field of the type
        bool on = true;
        std::vector<Uuid> objects;                       // of a kind that readsObjects: each stands for everything at and below it
        static constexpr size_t kMaxObjects = 256;
        std::vector<uint32_t> items;                     // of a kind that readsItems: ScatterItem::id of others of the same Scatter

        ScatterRule() = default;
        explicit ScatterRule(const ScatterRuleType& t);           // with the kind's starting values
        // A rule of the kind 'key' with some settings given: ScatterRule::Make("slope", { { "most", 30.0f } }).
        struct Setting { const char* key; float value; };
        static ScatterRule Make(std::string_view key, std::initializer_list<Setting> settings = {});

        float Get(std::string_view field, float fallback = 0.0f) const;
        bool Set(std::string_view field, float value);            // false when the kind has no such field
        void Sanitize();
        float Likely(const ScatterPlace& place) const { return type && on ? type->likely(values.data(), place) : 1.0f; }
        bool operator==(const ScatterRule&) const = default;
    };
}
