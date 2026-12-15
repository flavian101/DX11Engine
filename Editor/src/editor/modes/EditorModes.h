#pragma once
#include "editor/modes/EditorMode.h"
#include <memory>

namespace DXEngine
{
    class LandscapeMode;
    class WaterMode;

    // ==================================================================
    // The editor's modes and which one is active (EditorContext::Modes()). Switching ends what the old mode had under way.
    //
    //   mode bar        over the top right of the viewport, one button a mode
    //   Shift+1 .. 4    Select, Landscape, (Foliage: to come), Water
    //   T               Landscape on / off (a terrain is selected)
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
        WaterMode& Water();

        // The "Tools" window: the mode buttons, then the active mode's tools. True when it changed the scene.
        bool DrawWindow(EditorContext& ctx, bool* open);
        // The mode bar over the viewport's picture (ImGui buttons in the Viewport window).
        void DrawModeBar(EditorContext& ctx, const ViewportInput& in);
        // The keys that switch modes, after the active mode's own. True when Delete belongs to the mode.
        bool HandleKeys(EditorContext& ctx);

        bool ShapingGround() const;

    private:
        IEditorMode& Get(EditorModeId id);

        std::unique_ptr<IEditorMode> m_Select;
        std::unique_ptr<LandscapeMode> m_Landscape;
        std::unique_ptr<WaterMode> m_Water;
        EditorModeId m_Active = EditorModeId::Select;
        bool m_ShowPanel = false;           // a mode was chosen: the Tools window opens and its tab comes to the front
    };
}
