#pragma once
#include "EditorContext.h"
#include "ViewportMath.h"

namespace DXEngine
{
    // ==================================================================
    // What the mouse does to water in the viewport (EditorContext::waterTools). It needs no terrain to be selected.
    //
    //   editing a river's course   the selected river shows a handle on each of its points
    //       click a handle             selects it; drag moves it along the ground
    //       click a small dot          puts a new point there, between two
    //       click the ground           a new point at the end (at the start when the first point is selected)
    //       Del / Backspace            removes the selected point        [ ]     narrower / wider there
    //       Enter / Esc                done
    //   placing a lake             a click in a hollow fills it          [ ]     shallower / deeper
    //
    // Every finished gesture is one undo step; the river's bed is dug when the gesture ends (Editor::CommitEdits).
    // ==================================================================
    namespace WaterViewportTool
    {
        struct View
        {
            float imageX = 0, imageY = 0, imageW = 0, imageH = 0;      // the picture, in screen pixels
            ViewportMath::Size target;                                  // the scene texture's size
        };

        // Draws the handles and takes the mouse. True when a water tool is on: the viewport then does no picking.
        bool Update(EditorContext& ctx, const View& view);
        // The tool's keys. True when a course is being edited: Delete then means a point, not the river.
        bool HandleKeys(EditorContext& ctx);

        void EditCourse(EditorContext& ctx);        // the selected river
        void PlaceLake(EditorContext& ctx);         // the next click in a hollow
        void Stop(EditorContext& ctx);
    }
}
