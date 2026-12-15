#pragma once
#include "editor/modes/EditorMode.h"

namespace DXEngine
{
    // ==================================================================
    // Water mode: rivers, lakes and seas, shaped with the mouse. It needs no terrain to be selected.
    //
    //   editing a river's course   the selected river shows a handle on each of its points (selecting a river in this mode starts it)
    //       click a handle             selects it; drag moves it along the ground
    //       click a small dot          puts a new point there, between two
    //       click the ground           a new point at the end (at the start when the first point is selected)
    //       Del / Backspace            removes the selected point        [ ]     narrower / wider there
    //       Enter / Esc                done (back to Select)
    //   placing a lake             a click in a hollow fills it          [ ]     shallower / deeper
    //   placing a sea              a click on the ground: the water stands at that height (where the shore will be)
    //   no tool                    the gizmo moves the selection; the hint says how to start
    //
    // Every finished gesture is one undo step; the river's bed is dug when the gesture ends (Editor::CommitEdits).
    // ==================================================================
    class WaterMode final : public IEditorMode
    {
    public:
        enum class Tool : uint8_t { None, EditRiver, PlaceLake, PlaceSea };

        EditorModeId Id() const override { return EditorModeId::Water; }
        const char* Name() const override { return "Water"; }
        const char* Tooltip() const override { return "Rivers, lakes and seas: make them and shape a river's course.  (Shift+4)"; }
        void OnExit(EditorContext& ctx) override;
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext&) const override { return m_Tool == Tool::None; }

        Tool CurrentTool() const { return m_Tool; }
        int Point() const { return m_Point; }           // the chosen point of the river's course, -1 for none
        float LakeDepth() const { return m_LakeDepth; }

        void EditCourse(EditorContext& ctx);            // the selected river (enters Water mode)
        void PlaceLake(EditorContext& ctx);             // the next click in a hollow (enters Water mode)
        void PlaceSea(EditorContext& ctx);              // the next click on the ground sets the level of a new sea (enters Water mode)
        void Stop(EditorContext& ctx);                  // done: back to Select (nothing when Water mode is not on)

    private:
        void Lake(EditorContext& ctx, const ViewportInput& in, ImDrawList* dl);
        void Sea(EditorContext& ctx, const ViewportInput& in, ImDrawList* dl);
        void River(EditorContext& ctx, Entity river, const ViewportInput& in, ImDrawList* dl);

        Tool m_Tool = Tool::None;
        int m_Point = -1;
        bool m_Dragging = false;
        float m_LakeDepth = 3.0f;                       // metres of water over the clicked place
        bool m_NoHollow = false;                        // the last lake click was on a slope: no hollow to hold the water
    };
}
