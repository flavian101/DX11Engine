#pragma once
#include "editor/modes/EditorMode.h"
#include "scene/path/PathComponent.h"

namespace DXEngine
{
    class PathLine;

    // ==================================================================
    // Path mode: draws a path (PathComponent) and moves its points. Selecting a path in this mode starts it; what a path is used for (a road,
    // a terrace, somebody's way) is in the Inspector, on its other components.
    //
    //   click a handle            selects it; drag moves it along what is under the mouse. One that stands free in the air, or on the edge of a
    //                             terrace, keeps its height; so does any with Shift
    //   Ctrl + drag a handle      moves it up and down
    //   click a small dot         puts a new point there, between two
    //   click the ground          a new point at the end (at the start when the first point is selected)
    //   Del / Backspace           removes the selected point         [ ]     narrower / wider there
    //   C                         a corner there, or a curve again    O       closes the path to a ring, or opens it
    //   Enter / Esc               done (back to Select)
    //
    // Every finished gesture is one undo step; the ground follows when the gesture ends (WorldSystems::Settle).
    // ==================================================================
    class PathMode final : public IEditorMode
    {
    public:
        EditorModeId Id() const override { return EditorModeId::Path; }
        const char* Name() const override { return "Path"; }
        const char* Tooltip() const override { return "Lines through the world: roads, terraces, the way something goes.  (Shift+6)"; }
        void OnExit(EditorContext& ctx) override;
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;

        int Point() const { return m_Point; }           // the chosen point of the path, -1 for none
        void Edit(EditorContext& ctx);                  // the selected path (enters Path mode)
        void Stop(EditorContext& ctx);                  // done: back to Select (nothing when Path mode is not on)

        // A path over the picture: its middle, its edges, and which way it runs.
        static void Draw(EditorContext& ctx, const PathLine& line, float imageX, float imageY, float imageW, float imageH, bool strong);

    private:
        void Shape(EditorContext& ctx, Entity path, const ViewportInput& in, ImDrawList* dl);

        int m_Point = -1;
        Entity m_Path;                                  // the one m_Point is of ...
        uint64_t m_PutBack = 0;                         // ... as it was after this undo (EditorContext::putBack)
        enum class Drag : uint8_t { None, Along, Level, Up } m_Drag = Drag::None;
    };
}
