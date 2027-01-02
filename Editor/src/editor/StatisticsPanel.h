#pragma once

namespace DXEngine
{
    struct EditorContext;

    // The Statistics window, which changes nothing: what the last frame drew, what is on the graphics card, where the time goes (CPU and GPU), and the
    // shaders, with the compiler's messages for those that do not compile.
    class StatisticsPanel
    {
    public:
        static void OnImGui(EditorContext& ctx, bool* open = nullptr);
    };
}
