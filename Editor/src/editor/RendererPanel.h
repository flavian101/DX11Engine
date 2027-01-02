#pragma once

namespace DXEngine
{
    struct EditorContext;

    // The Renderer window: quality and display settings of this editor session (anti-aliasing, shading, shadows, performance, levels of detail) and the
    // viewport's camera. What the scene itself saves is in EnvironmentPanel, what is only looked at in StatisticsPanel. It shows only the settings that
    // have an effect as the others are.
    class RendererPanel
    {
    public:
        static bool OnImGui(EditorContext& ctx, bool* open = nullptr);          // true when a renderer setting changed
    };
}
