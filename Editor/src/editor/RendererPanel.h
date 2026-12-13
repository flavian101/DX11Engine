#pragma once

namespace DXEngine
{
    class Scene;
    class EnvironmentSync;
    class CameraController;

    // ==================================================================
    // The three settings windows:
    //   Environment  what the scene saves: sky, time of day, ambient light, exposure
    //   Renderer     quality and viewport settings of this editor session: display, shadows, performance, camera
    //   Statistics   read only: frame counters, GPU time, shader errors
    // Each shows only the settings that currently have an effect.
    class RendererPanel
    {
    public:
        // true when the scene changed (the editor records an undo step)
        static bool DrawEnvironment(Scene* scene, const EnvironmentSync* sync, bool* open = nullptr);
        // true when a renderer setting changed
        static bool OnImGui(bool* open = nullptr, CameraController* camera = nullptr);
        static void Statistics(bool* open = nullptr);
    };
}
