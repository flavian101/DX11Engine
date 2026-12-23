#pragma once
// ============================================================================
// ScatterHand: the ONE scattered thing that is chosen (a stone of a Scatter, a pine), and what is done to it by hand. A click in the
// viewport chooses it: its Scatter becomes the selection, the thing itself is outlined, and the gizmo and the keys are the thing's:
// W E R move, turn and resize it, Shift (or the Surface switch) moves it over surfaces, End drops it, Delete takes it away, Ctrl+D adds one
// like it, Esc lets go of it. The Scatter's section in the Inspector has the rest (its variant, exact numbers, back to the rules, make
// it an object of its own). What is changed is kept by the Scatter (scene/scatter/ScatterEditing.h) and undone like anything else.
//
// It belongs to the selection, not to a mode. Selecting something else lets go of it.
// ============================================================================
#include "GizmoTypes.h"
#include "scene/scatter/ScatterEditing.h"
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    struct ViewportInput;
    struct HighlightedThing;
    struct PickResult;

    class ScatterHand
    {
    public:
        // Chooses a thing; its Scatter becomes the only selection.
        void Choose(EditorContext& ctx, Entity scatter, const ScatterThing& thing);
        void Clear() { m_Scatter = {}; m_Thing = {}; }
        // Lets go when something else was selected (the viewport calls it every frame).
        void Follow(const EditorContext& ctx);

        // Its Scatter; invalid when none is chosen, or the chosen one does not stand now (a rule took it away, its edit was undone).
        // 'standing' (may be null): where it is.
        Entity Scatter(const EditorContext& ctx, ScatterEditing::Standing* standing = nullptr) const;
        bool Has(const EditorContext& ctx) const { return Scatter(ctx).IsValid(); }
        const ScatterThing& Thing() const { return m_Thing; }
        // The ball it is in: what F frames and the camera orbits.
        bool Bounds(const EditorContext& ctx, DirectX::XMFLOAT3& centre, float& radius) const;

        // ---- done to the chosen one. False when there is none.
        bool Place(EditorContext& ctx, const DirectX::XMFLOAT4X4& world, Uuid on = {});
        bool SetVariant(EditorContext& ctx, uint32_t variant);
        bool Duplicate(EditorContext& ctx);              // the new one is chosen
        bool Reset(EditorContext& ctx);                  // as the rules put it
        bool Drop(EditorContext& ctx);                   // straight down onto what is under it
        bool Delete(EditorContext& ctx);                 // nothing is selected afterwards (so that another Delete takes nothing with it)
        // An ordinary object in its place, selected: a model's entities, a rock, the built-in shape. Invalid, and nothing changed, when it
        // could not be made (the Console says why).
        Entity MakeObject(EditorContext& ctx);

        // ---- the viewport
        // The gizmo on it. True while the gizmo has the mouse.
        bool OnGizmo(EditorContext& ctx, const ViewportInput& input, const GizmoView& view);
        // Delete, Ctrl+D, End, Esc: true when the key was the thing's.
        bool HandleKeys(EditorContext& ctx);
        // What the renderer outlines: the chosen one, and the one under the cursor.
        std::vector<HighlightedThing> Highlights(const EditorContext& ctx, const PickResult& hovered) const;

    private:
        bool OnSurface(EditorContext& ctx, const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, bool align);

        Uuid m_Scatter;                  // (an id: an undo makes the entities anew)
        ScatterThing m_Thing;
        bool m_Placing = false;          // this drag put it on surfaces
    };
}
