#pragma once
#include "editor/EditorContext.h"
#include "editor/ViewportMath.h"
#include <DirectXMath.h>
#include <cstdint>

struct ImDrawList;

namespace DXEngine
{
    // ==================================================================
    // Editor modes: what the viewport's left button does, which keys mean what, and which tools the "Tools" window shows. One mode is
    // active at a time (EditorModes, in EditorContext): Select (pick, box, gizmo), Landscape (sculpt, paint, holes on the selected
    // terrain), Foliage (rocks and plants on it), Water (rivers, lakes, seas), Rock (a rock's shape, sculpting and colours) and Scatter (a
    // brush for the selected Scatter). The mode bar over the viewport and Shift+1 .. Shift+6 switch them, Esc goes back to Select.
    // ==================================================================
    enum class EditorModeId : uint8_t { Select, Landscape, Foliage, Water, Rock, Scatter };

    // Where the viewport's picture is this frame, and what the mouse is over: what a mode needs to turn the mouse into the world.
    struct ViewportInput
    {
        float imageX = 0, imageY = 0, imageW = 0, imageH = 0;      // the picture, in screen pixels
        ViewportMath::Size target;                                  // the scene texture's size

        // The ray under the mouse, in the world. False when the mouse is outside the picture (or there is no camera).
        bool MouseRay(const EditorContext& ctx, DirectX::XMFLOAT3& origin, DirectX::XMFLOAT3& direction) const;
        // A line of help along the bottom of the picture (the keys of the mode).
        void Hint(ImDrawList* dl, const char* text) const;
    };

    class IEditorMode
    {
    public:
        virtual ~IEditorMode() = default;

        virtual EditorModeId Id() const = 0;
        virtual const char* Name() const = 0;
        virtual const char* Tooltip() const = 0;

        virtual void OnEnter(EditorContext&) {}
        // Leaving: ends what is under way (a stroke is finished, so it is one undo step).
        virtual void OnExit(EditorContext&) {}

        // The mode's tools, inside the "Tools" window. True when it changed the scene.
        virtual bool DrawPanel(EditorContext& ctx) = 0;
        // Draws what the mode shows over the picture and takes the mouse. True when it owns the mouse this frame: the viewport then does
        // no picking and no box. Called every frame the viewport is drawn, flying or not.
        virtual bool OnViewport(EditorContext&, const ViewportInput&) { return false; }
        // The mode's keys (the viewport has focus). True when Delete means something of the mode's (a river's point), not the selection.
        virtual bool HandleKeys(EditorContext&) { return false; }
        // Whether the gizmo is shown on the selection.
        virtual bool ShowsGizmo(const EditorContext&) const { return true; }
        // A brush is reshaping the ground right now (the world systems wait with what follows the ground until it is done).
        virtual bool ShapingGround() const { return false; }
    };
}
