#pragma once
#include "EnvironmentBake.h"
#include "renderer/Core/RenderTypes.h"
#include "scene/SceneEnvironment.h"
#include <string>

namespace DXEngine
{
    class Scene;
    class Renderer;

    // ==================================================================
    // The scene owns a DESCRIPTION of its sky and lighting (SceneEnvironment: saved in the scene file, restored by undo and
    // play mode). The renderer owns the baked textures. This is the link between them:
    //
    //   - Environment:: the pure part, no GPU: turn the description into a cube image, into the renderer's settings,
    //     into a tone mapper. Tested without a device.
    //   - EnvironmentSync: called once per frame by the application. When the scene's environment is not what was applied last,
    //     it applies it: the lighting settings at once, the sky only when the SKY changed (baking is about a second on the CPU,
    //     so moving the exposure slider never rebakes). Nothing changed: one comparison and out.
    // ==================================================================
    namespace Environment
    {
        // A procedural sky's parameters from the scene's (the sun's direction from elevation and azimuth).
        EnvBake::ProceduralSky ProceduralSkyFor(const SceneEnvironment& environment);

        struct BuiltSky
        {
            EnvBake::CubeImage cube;
            std::string name;        // for the log and the status line
            std::string error;       // why there is no cube ("" with an empty cube = the scene has no sky)
            bool ok() const { return error.empty() && !cube.Empty(); }
        };
        // None: an empty result without an error. Procedural: the sky. Image: the file is decoded and turned into a cube
        // (a missing or unreadable file is an error, never a crash). 'path' is read as given: relative to the working
        // directory, which is the project folder.
        BuiltSky BuildSky(const SceneEnvironment& environment, int cubeSize = 512);

        // "ACES_FILMIC" -> ToneMapper::ACESFilmic. An unknown name gives the default and sets *known to false.
        ToneMapper ParseToneMapper(const std::string& id, bool* known = nullptr);
        std::string ToneMapperId(ToneMapper mapper);

        // Copies the scene's lighting settings into the renderer's; every other renderer setting (gamma, light culling, the
        // pre-pass, shadows) is left alone because the scene does not own them.
        void ApplyLighting(const SceneEnvironment& environment, RenderEnvironment& into);
        // The other way: the scene's settings as the renderer currently shows them (the sky part is copied from 'base').
        SceneEnvironment ReadLighting(const RenderEnvironment& from, const SceneEnvironment& base);

        // 'path' as it should be stored: relative to 'root' with forward slashes when it is inside it, else unchanged.
        std::string StoredPath(const std::string& path, const std::string& root);
    }

    class EnvironmentSync
    {
    public:
        // Makes the renderer show 'scene's environment. Cheap when nothing changed.
        void Update(const Scene& scene, Renderer& renderer);

        // Forget what was applied: the next Update applies everything again (a new device, a renderer that was reset).
        void Invalidate() { m_HasApplied = false; }

        const std::string& Status() const { return m_Status; }       // one line for the UI: what the sky is, or why there is none
        bool StatusIsError() const { return m_StatusIsError; }

    private:
        SceneEnvironment m_Applied;
        bool m_HasApplied = false;
        std::string m_Status = "No environment: the flat ambient colour lights the scene.";
        bool m_StatusIsError = false;
    };
}
