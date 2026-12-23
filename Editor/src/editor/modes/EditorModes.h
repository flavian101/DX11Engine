#pragma once
#include "editor/modes/EditorMode.h"
#include "scene/terrain/TerrainSculpt.h"
#include <memory>

namespace DXEngine
{
    class LandscapeMode;
    class FoliageMode;
    class WaterMode;
    class RockMode;
    class ScatterMode;

    // ==================================================================
    // The editor's modes and which one is active (EditorContext::Modes()). Switching ends what the old mode had under way.
    //
    //   mode bar        over the top right of the viewport, one button a mode
    //   Shift+1 .. 6    Select, Landscape, Foliage, Water, Rock, Scatter
    //   T               Landscape on / off (a terrain is selected)
    //   the brush       one size, strength and falloff for Landscape and Foliage modes (Brush(); the editor keeps it between runs)
    //   Esc, Q W E R    back to Select (Q W E R also pick the gizmo tool)
    //   "Tools" window  the active mode's tools (it opens, its tab in front, when a mode other than Select is chosen)
    // ==================================================================
    class EditorModes
    {
    public:
        static constexpr const char* kWindowTitle = "Tools";

        EditorModes();
        ~EditorModes();

        EditorModeId Active() const { return m_Active; }
        IEditorMode& Current();
        void Enter(EditorContext& ctx, EditorModeId id);

        LandscapeMode& Landscape();
        FoliageMode& Foliage();
        WaterMode& Water();
        RockMode& Rock();
        ScatterMode& Scatter();

        // The "Tools" window: the mode buttons, then the active mode's tools. True when it changed the scene.
        bool DrawWindow(EditorContext& ctx, bool* open);
        // The mode bar over the viewport's picture (ImGui buttons in the Viewport window).
        void DrawModeBar(EditorContext& ctx, const ViewportInput& in);
        // Whether a point (screen pixels) is on the mode bar: the viewport keeps the gizmo, picking and the mode's brush off it.
        bool OverModeBar(const ViewportInput& in, float x, float y) const;
        // The keys that switch modes, after the active mode's own. True when Delete belongs to the mode.
        bool HandleKeys(EditorContext& ctx);

        bool ShapingGround() const;

        TerrainBrush& Brush() { return m_Brush; }
        // The modes in the order of the mode bar (and of Shift+1 .. 6).
        static constexpr EditorModeId kAll[] = { EditorModeId::Select, EditorModeId::Landscape, EditorModeId::Foliage, EditorModeId::Water, EditorModeId::Rock,
                                                 EditorModeId::Scatter };

    private:
        IEditorMode& Get(EditorModeId id);
        const IEditorMode& Get(EditorModeId id) const { return const_cast<EditorModes*>(this)->Get(id); }
        // Where the mode bar is on the picture (screen pixels): one place, so the drawing and OverModeBar cannot disagree.
        void ModeBarRect(const ViewportInput& in, float& x0, float& y0, float& x1, float& y1) const;

        TerrainBrush m_Brush;               // (before the modes, which hold it)
        std::unique_ptr<IEditorMode> m_Select;
        std::unique_ptr<LandscapeMode> m_Landscape;
        std::unique_ptr<FoliageMode> m_Foliage;
        std::unique_ptr<WaterMode> m_Water;
        std::unique_ptr<RockMode> m_Rock;
        std::unique_ptr<ScatterMode> m_Scatter;
        EditorModeId m_Active = EditorModeId::Select;
        bool m_ShowPanel = false;           // a mode was chosen: the Tools window opens and its tab comes to the front
    };
}
