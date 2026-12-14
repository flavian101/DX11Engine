#pragma once
#include "EditorContext.h"

namespace DXEngine
{
    // ==================================================================
    // The "Terrain" window: make a terrain of a chosen size, and the sculpt tools for the selected one.
    //
    //   no terrain selected   a size preset, flat or hilly, and "Create terrain" (it appears in front of the camera, selected)
    //   a terrain selected    the tool switch (also T in the viewport), Raise / Lower / Smooth / Flatten / Roughen / Erode
    //                         (1-4, 8, 9), the brush (radius [ ], strength, hardness), and what
    //                         the ground is (size, sculpted or generated)
    //
    // The brush itself lives in the viewport (ViewportPanel::HandleTerrainBrush): this window only edits EditorContext::terrainTools.
    // ==================================================================
    namespace TerrainToolsPanel
    {
        constexpr const char* kWindowTitle = "Terrain";

        // True when it changed the scene (a terrain was created): the editor then records an undo step.
        bool OnImGui(EditorContext& ctx, bool* open);

        // The sizes "Create terrain" offers, for the tests and the labels.
        struct Preset { const char* name; uint32_t samples; float spacing; };
        const Preset* Presets(int& count);
    }
}
