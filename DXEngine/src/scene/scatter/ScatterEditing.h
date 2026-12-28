#pragma once
// ============================================================================
// ScatterEditing: working on ONE scattered thing. Which one a ray meets (its triangles, not a circle on the ground), where it stands, and
// changing it by hand: put somewhere else, turned, resized, another variant, taken away, one more like it, back to what the rules say. A
// change is a ScatterEdit in the component, so it is saved, copied and undone with it; ScatterSystem shows it with its next result (a
// frame or two later). No GPU, no window.
//
// World matrices must be current.
// ============================================================================
#include "scene/Scene.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterThing.h"
#include <cfloat>
#include <functional>

namespace DXEngine
{
    struct Ray;
    struct ScatterTile;

    namespace ScatterEditing
    {
        // ---- which, and where
        struct Hit
        {
            Entity scatter;                                  // invalid: none
            ScatterThing thing;
            float distance = FLT_MAX;
            DirectX::XMFLOAT3 normal{};                      // world, unit, facing back along the ray
            explicit operator bool() const { return scatter.IsValid(); }
        };
        // The nearest thing the ray meets, nearer than 'within'. 'skip' (may be empty): the Scatters, and the surfaces, to leave out (hidden
        // ones ...). What is too far from the ray's origin to be drawn is not met. A big model whose triangles are still being sorted is
        // passed through, unless 'wait'. 'stones': the stones at a river, a lake or a sea too ('scatter' is then the water, and there is no 'thing').
        Hit Raycast(Scene& scene, const Ray& ray, float within = FLT_MAX, const std::function<bool(entt::entity)>& skip = {}, bool wait = false, bool stones = false);

        struct Standing
        {
            DirectX::XMFLOAT4X4 world{};                     // of its model
            uint32_t variant = 0;
            Uuid on;                                         // the surface it goes along with
            bool byHand = false;                             // not as the rules put it
        };
        // Where it stands, its latest edit included. False when it does not (a rule took it away, it was removed, its surface is gone).
        bool Find(Scene& scene, const ScatterComponent& scatter, const ScatterThing& thing, Standing& out);

        // Which of the matrices that are drawn now is its (the result shown may be a frame older than the last edit). Null tile: none.
        struct Drawn { const ScatterTile* tile = nullptr; uint32_t variant = 0, index = 0; };
        Drawn DrawnAs(const ScatterComponent& scatter, const ScatterThing& thing);

        // Its edit, or null.
        const ScatterEdit* EditOf(const ScatterComponent& scatter, const ScatterThing& thing);

        // A world matrix written into an edit: how it stands on the surface 'on'. False when it is no place for a thing (flattened).
        bool Write(Scene& scene, ScatterEdit& edit, const DirectX::XMFLOAT4X4& world, Uuid on);

        // ---- changing it. False (and nothing changed) when it does not stand; 'thing' goes on naming it.
        // (One that was planted and is removed is gone for good: no edit remembers it.)
        // Puts it at 'world'. 'on' (may be null: the one it is on): the surface it goes along with from now on, one that is the Scatter's.
        bool Place(Scene& scene, ScatterComponent& scatter, ScatterThing& thing, const DirectX::XMFLOAT4X4& world, Uuid on = {});
        bool SetVariant(Scene& scene, ScatterComponent& scatter, ScatterThing& thing, uint32_t variant);
        bool Remove(Scene& scene, ScatterComponent& scatter, ScatterThing& thing);
        // One more, standing where it does; 'thing' names the new one.
        bool Duplicate(Scene& scene, ScatterComponent& scatter, ScatterThing& thing);

        // One where the rules did not put it, on a surface of the Scatter, standing as the item's things do. 'point', 'normal': of the surface,
        // world. 'thing' names it.
        bool Add(Scene& scene, ScatterComponent& scatter, uint32_t item, Uuid surface, const DirectX::XMFLOAT3& point, const DirectX::XMFLOAT3& normal, ScatterThing& thing);

        // ---- back to the rules, one that was planted (ScatterPlanted) to where that was (what was added goes)
        bool Reset(ScatterComponent& scatter, const ScatterThing& thing);
        enum class What : uint8_t { All, Removed };
        size_t ResetAll(ScatterComponent& scatter, uint32_t item, What what = What::All);        // item 0: every item. How many edits went.

        struct Counts { size_t changed = 0, added = 0, removed = 0; size_t All() const { return changed + added + removed; } };
        Counts Count(const ScatterComponent& scatter, uint32_t item = 0);
    }
}
