#pragma once
#include "scene/foliage/TerrainFoliage.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    struct FoliageModel;
    struct FoliageModels;
    struct FoliagePart;

    // ------------------------------------------------------------------
    // Foliage: the rocks and plants of a terrain, on the terrain's own entity. 'types' is the open list of what grows there (name, built-in
    // shape or your own model, the rule of where and how); the instances are the terrain's data (TerrainComponent::foliage, versioned with
    // the ground in its .terrain revisions, so a brush stroke is one undo step) and name their type by its index in this list.
    // ------------------------------------------------------------------
    struct FoliageComponent
    {
        std::vector<FoliageType> types;

        // The material a part of type 'i' is drawn with: the type's own for the part's slot (FoliageType::materials), else the model's.
        const std::shared_ptr<Material>& MaterialOf(size_t i, const FoliagePart& part) const;

        // Worked out, never saved: what each type draws, and the instance matrices (FoliageSystem, in WorldSystems).
        struct Runtime
        {
            std::vector<std::shared_ptr<const FoliageModel>> models;     // [type]: its own model, loaded (null = its built-in shape)
            std::shared_ptr<const FoliageModels> shapes;                // the built-in ones
            std::shared_ptr<FoliageCache> cache;
        } runtime;

        // What type 'i' draws: its own model, else its built-in shape. Null when the shapes are not made yet (or 'i' is no type).
        const FoliageModel* ModelOf(size_t i) const;
    };
}
