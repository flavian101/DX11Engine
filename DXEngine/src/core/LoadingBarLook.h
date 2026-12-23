#pragma once
// ============================================================================
// LoadingBarLook: the one loading bar's size, place and colours. It is drawn in two ways, which must look like one thing:
//   - by the editor's UI, over its frame, for work running in the background (BusyWork);
//   - by the app's own little window (LoadingOverlay), painted by a thread of its own, while a load holds the main thread
//     (LoadProgress) and no frame can be drawn.
// Sizes are in pixels at 96 dpi, scaled like the rest of the window.
// ============================================================================
#include <cstdint>

namespace DXEngine
{
    namespace LoadingBarLook
    {
        constexpr float kWidth = 420.0f;
        constexpr float kPadding = 10.0f;            // round the text and the bar
        constexpr float kBarHeight = 5.0f;
        constexpr float kGap = 7.0f;                 // between the text and the bar
        constexpr float kFromBottom = 44.0f;         // its bottom edge above the window's bottom (clear of the status bar)
        constexpr float kRounding = 6.0f;
        constexpr float kSlider = 0.3f;              // the moving part of a bar that does not know how far it is, as a share of it
        constexpr double kShowAfter = 0.25;          // seconds: quicker work is never shown (no flicker on every undo)

        struct Rgba { uint8_t r, g, b, a; };
        constexpr Rgba kBackground { 18, 20, 27, 240 };
        constexpr Rgba kText       { 225, 228, 235, 255 };
        constexpr Rgba kTextDim    { 140, 146, 160, 255 };
        constexpr Rgba kTrack      { 44, 48, 60, 255 };
        constexpr Rgba kFill       { 71, 143, 245, 255 };     // the editor's accent

        // Where the moving part of an unknown-length bar starts, as a share of the bar, at a time in seconds (there and back).
        inline float SliderAt(double seconds)
        {
            const double period = 1.6;
            double phase = seconds / period;
            phase -= static_cast<long long>(phase);
            const double there = phase < 0.5 ? phase * 2.0 : 2.0 - phase * 2.0;
            return static_cast<float>(there * (1.0 - kSlider));
        }
    }
}
