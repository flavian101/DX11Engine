#pragma once
// ============================================================================
// Scatter: many things placed on surfaces by rules. An entity of its own that says WHAT is placed (its items), WHERE (the objects it covers,
// and optionally only inside an area around the entity) and BY WHICH RULES (ScatterRules.h). What stands where is worked out from that
// (ScatterGenerator, on worker threads, by ScatterSystem in WorldSystems) and never saved: change a rule and everything follows.
//
// Every place a thing may stand has an id and random numbers of its own, made from the seed, the surface, the item and where on the
// surface it is. Rules only decide which places are used. So thinning an item takes some away and leaves the others exactly where they
// were, and reshaping one hill changes nothing elsewhere.
//
// The things are not entities: they are drawn instanced, by tile, the way foliage is.
// ============================================================================
#include "scene/Uuid.h"
#include "scene/scatter/ScatterRules.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace DXEngine
{
    struct FoliageModel;
    struct FoliageModels;
    struct ScatterResult;
    struct ScatterPatch;
    struct ScatterJob;

    // One of the models an item is drawn with.
    struct ScatterVariant
    {
        std::string shape = "rock";      // the built-in model (FoliageTypes::kShapes): drawn without a 'model', and the size one in other units is brought to
        std::string model;               // a model file or a rock file (.dxrock), as the project stores paths; empty = the shape
        float weight = 1.0f;             // how often it is chosen, against the item's other variants
        std::shared_ptr<const FoliageModel> loaded;      // never saved: 'model' as it is drawn (null = the shape)
    };

    struct ScatterItem
    {
        enum class On : uint8_t { Anything, Terrain, Models };

        uint32_t id = 0;                 // its number within the Scatter, never given to another item: its places are made from it
        std::string name = "Item";
        bool  enabled = true;
        std::vector<ScatterVariant> variants{ 1 };
        On    on = On::Anything;         // which of the Scatter's surfaces it stands on

        // how many
        float spacing = 4.0f;            // metres: no two closer than this
        float density = 1.0f;            // the share of the places the spacing leaves that is used, before the rules
        // how one stands
        float minScale = 0.8f, maxScale = 1.3f;
        float turn = 1.0f;               // 1 = turned any way round, 0 = all face the same way
        float lean = 0.0f;               // 0 = straight up, 1 = square to the surface
        float sink = 0.0f;               // metres into the surface, at size 1

        float viewDistance = 300.0f;     // metres
        bool  castsShadows = true;
        std::vector<ScatterRule> rules;

        void Sanitize();
        // The model variant 'i' draws: its own, else its built-in shape. Null when 'shapes' is null, or there is no such variant.
        const FoliageModel* ModelOf(size_t i, const FoliageModels* shapes) const;
    };

    struct ScatterComponent
    {
        static constexpr size_t kMaxItems = 64, kMaxVariants = 16, kMaxRules = 16;

        uint32_t seed = 1;
        std::vector<Uuid> surfaces;      // entities; each stands for everything at and below it that has a surface (a terrain, a mesh). One that
                                         // is gone is skipped (undoing its removal brings it back).
        bool  useArea = false;           // only inside a rectangle of the entity's own x and z, centred on it, however high or low
        DirectX::XMFLOAT2 area{ 40.0f, 40.0f };
        std::vector<ScatterItem> items;
        uint32_t nextItem = 1;           // the id the next item gets

        // Adds an item (its id is given here). Null when there are as many as there can be.
        ScatterItem* AddItem(ScatterItem item);
        // An item as a built-in shape usually stands: "rock" lies on the slope, "pine" stands straight and keeps out of water ...
        static ScatterItem ItemOf(std::string_view shape);
        void Sanitize();

        // Worked out, never saved (ScatterSystem).
        struct Runtime
        {
            std::shared_ptr<const ScatterResult> placed;         // what stands where, as last worked out
            std::shared_ptr<ScatterJob> job;                     // the next one, on its way
            std::shared_ptr<const FoliageModels> shapes;         // the built-in models
            // What is drawn this frame: a surface's share of an item, and where that surface is now (so it is moved along at once).
            struct Draw { const ScatterPatch* patch; uint32_t item; uint32_t surface; DirectX::XMFLOAT4X4 world; };    // item: its index; surface: the entity
            std::vector<Draw> draws;

            Runtime() = default;
            Runtime(Runtime&&) = default;
            Runtime& operator=(Runtime&&) = default;
            // a copy (a duplicate, a linked copy) shows the same until its own is worked out
            Runtime(const Runtime& o) : placed(o.placed), shapes(o.shapes) {}
            Runtime& operator=(const Runtime& o) { if (this != &o) { placed = o.placed; shapes = o.shapes; job.reset(); draws.clear(); } return *this; }
        } runtime;

        size_t Count() const;                                    // how many things stand
        size_t Count(uint32_t itemId) const;
        bool Working() const { return runtime.job != nullptr; }
    };
}
