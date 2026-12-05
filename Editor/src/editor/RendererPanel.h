#pragma once

namespace DXEngine
{
    class Scene;
    class EnvironmentSync;

    // ==================================================================
    // RendererPanel: the "Renderer" debug window. Frame time, the renderer's statistics, the debug toggles and the
    // environment / shadow settings, all read from and written to the Renderer itself (so keys that change the same
    // things stay in sync). Needs the ImGui layer to be active; call it from a Layer's OnUIRender.
    // ==================================================================
    class RendererPanel
    {
    public:
        // 'scene': the sky and lighting settings (ambient, IBL strength, exposure, tone mapper, the sky itself) belong to the SCENE
        // (saved in its file); the panel edits them there. 'sync' only supplies the status line. Either may be null (then
        // the settings are edited on the renderer alone, as before). 'open' (optional) is the window's close button state.
        static void OnImGui(Scene* scene, const EnvironmentSync* sync, bool* open = nullptr);
    };
}
