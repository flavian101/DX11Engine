#pragma once
// ============================================================================
// LoadingBar: the editor's one loading bar, for work running in the background (BusyWork: the sky being baked, a big model being
// prepared for picking, ...), drawn over everything at the bottom of the window. It says what is going on, so a moment where something
// looks unfinished (the sky not changed yet, a model outlined by its box) is not taken for the editor being stuck. Work that can be stopped has a
// Stop button beside it.
//
// A load that holds the main thread shows the same bar in the same place, drawn by the app (LoadingOverlay): one bar, two painters.
// ============================================================================

namespace DXEngine
{
    namespace LoadingBar
    {
        constexpr const char* kStopWindow = "##loading_stop";

        void Draw();          // once a frame, anywhere in the frame's UI (it goes on the foreground layer)
    }
}
