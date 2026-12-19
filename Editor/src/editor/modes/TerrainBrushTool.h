#pragma once
#include "editor/modes/EditorMode.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainSculpt.h"
#include "imgui.h"
#include <functional>
#include <memory>

namespace DXEngine
{
    // ==================================================================
    // A brush over a terrain in the viewport, as a part any mode can hold (Landscape: sculpt, paint, holes; Foliage: scatter):
    //   * where the mouse ray meets the selected terrain (or, for a stroke that reaches across joins, one joined to it),
    //   * the ring on the ground at the brush's size and where its full strength ends,
    //   * the stroke under the left button: begun by a click on the ground, moved while held, finished (one undo step) on release,
    //   * Ctrl + mouse wheel over the picture changes the brush size.
    // What the stroke does is the mode's business (the BrushAction it passes); the brush settings are shared (EditorModes::Brush).
    // ==================================================================
    class TerrainBrushTool
    {
    public:
        struct Look
        {
            ImU32 color = IM_COL32(255, 255, 255, 230);     // the ring (a stroke under way is drawn orange)
            bool acrossJoins = false;                       // the stroke reaches over the terrains joined to this one (sculpting)
        };

        // Once a frame while the mode is active. True when the brush owns the mouse (over the picture or mid-stroke): the viewport then
        // neither picks nor draws a box. A stroke ends by itself when the button is let go, the terrain is no longer there or the camera
        // takes the mouse.
        bool Update(EditorContext& ctx, const ViewportInput& in, Entity terrain, TerrainBrush& brush,
                    const TerrainEditing::BrushAction& action, const Look& look);
        // The same with a stroke of the mode's own making: 'make' is asked when the button goes down on the ground, with the point (the
        // terrain's space) and the brush in the terrain's units. It may do something at once and give no stroke (a click that places one).
        using MakeStroke = std::function<std::unique_ptr<TerrainEditing::ITerrainStroke>(float x, float z, const TerrainBrush& local)>;
        bool Update(EditorContext& ctx, const ViewportInput& in, Entity terrain, TerrainBrush& brush, const MakeStroke& make, const Look& look);
        // Where the mouse met the ground in the last Update (the terrain's space). False when it did not.
        bool Hit(float& x, float& z) const { x = m_HitX; z = m_HitZ; return m_Hit; }
        // Finishes a stroke under way (leaving the mode, switching tools): it becomes one undo step.
        void End(EditorContext& ctx);

        bool Stroking() const { return m_Stroke != nullptr; }
        bool Shaping() const { return m_Shaping; }              // the stroke is reshaping the ground right now

        // Size, Strength and Hardness, with a picture of how the strength falls off from the middle to the edge. 'detail' adds Roughen's
        // feature size. True when something changed (the values are clamped).
        static bool DrawSettings(TerrainBrush& brush, bool detail = false);

    private:
        std::unique_ptr<TerrainEditing::ITerrainStroke> m_Stroke;
        bool m_Shaping = false;
        bool m_Hit = false;
        float m_HitX = 0.0f, m_HitZ = 0.0f;
    };
}
