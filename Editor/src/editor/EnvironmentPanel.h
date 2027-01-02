#pragma once

namespace DXEngine
{
    class EnvironmentSync;
    struct EditorContext;

    // The Environment window: what the SCENE saves of how it looks. The sky and the time of day, the clouds, the light from all around, fog, wind,
    // exposure and tone. It shows only the settings that have an effect as the others are.
    class EnvironmentPanel
    {
    public:
        // true when the scene changed (the editor records an undo step). 'sync' (may be null): how far the sky is.
        static bool OnImGui(EditorContext& ctx, const EnvironmentSync* sync, bool* open = nullptr);
    };
}
