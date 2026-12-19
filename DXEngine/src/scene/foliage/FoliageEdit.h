#pragma once
// ============================================================================
// FoliageEdit: working on the rocks and plants that stand on a terrain already, one by one or under a brush (Foliage mode's Single,
// Select, Reapply and Replace tools). An instance has no id: it is found by its value (place, turn, size, type), which is what the editor
// keeps as its selection, and FoliageMap::Change changes it where it is. No GPU, no window.
// ============================================================================
#include "scene/foliage/TerrainFoliage.h"
#include <cstddef>
#include <functional>
#include <unordered_set>
#include <vector>

namespace DXEngine
{
    struct FoliageComponent;

    namespace FoliageEdit
    {
        // For sets of instances (a selection).
        struct Hash { size_t operator()(const FoliageInstance& i) const; };
        using Set = std::unordered_set<FoliageInstance, Hash>;

        // How far from its foot each type can be picked, at scale 1: about half its model's width (at least 0.3 m). Empty until the
        // component has its models (FoliageSystem).
        std::vector<float> Reach(const FoliageComponent& foliage);

        // The instance whose foot is nearest (x, z), among those whose reach (reach[type] * scale) holds that point. 'types' empty: any type.
        // False when none does.
        bool Pick(const FoliageMap& map, float x, float z, const std::vector<float>& reach, const std::vector<uint16_t>& types,
                  FoliageInstance& picked);
        // Those with their foot within 'radius' of (x, z), of 'types' (empty: any).
        std::vector<FoliageInstance> Within(const FoliageMap& map, float x, float z, float radius, const std::vector<uint16_t>& types);
        // Every one of 'types' (empty: every one).
        std::vector<FoliageInstance> OfTypes(const FoliageMap& map, const std::vector<uint16_t>& types);
        // Those of 'which' the map still has (an undo step, an erase stroke may have taken some).
        Set StillThere(const FoliageMap& map, const Set& which);

        // [0, 1), the same for the same instance, seed and salt: what Reapply and Replace roll (so the same click gives the same result).
        float Roll(const FoliageInstance& i, uint32_t seed, uint32_t salt);

        // REAPPLY: an instance takes its type's rule again (after the rule was changed): a new size in its range and a new turn, and it goes
        // where the rule no longer lets it stand ('ground': the slope, the height band, the paint layer, a hole; 'avoid' says where else,
        // e.g. under water for a plant).
        struct Reapply
        {
            bool size = true, turn = true, ground = true;
        };
        // False: it goes. 'rule' is the instance's type's; 'paint' and 'avoid' may be null.
        bool ReapplyOne(FoliageInstance& i, const FoliageRule& rule, const Reapply& what, const Heightfield& ground, const Splatmap* paint,
                        const std::function<bool(float, float, float)>& avoid, uint32_t seed);

        // REPLACE: it becomes type 'to' (a size in that type's range, the same turn and place).
        void ReplaceOne(FoliageInstance& i, uint16_t to, const FoliageRule& toRule, uint32_t seed);
    }
}
