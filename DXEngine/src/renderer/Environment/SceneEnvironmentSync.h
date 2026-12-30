#pragma once
#include "EnvironmentBake.h"
#include "renderer/Core/RenderTypes.h"
#include "scene/SceneEnvironment.h"
#include <future>
#include <memory>
#include <optional>
#include <string>

namespace DXEngine
{
    class Scene;
    class Renderer;
    struct EnvironmentQuality;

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
        // THE LIGHT UNITS, in one place. A directional light of intensity I lights a white surface facing it with I / pi, so intensity pi is
        // "a sun that reads 1.0" (the roadmap's unit: sun about pi to 2 pi). The sky lights a white surface with its own radiance (a uniform
        // sky of radiance L gives L). A clear day has its skylight at roughly a QUARTER of the sun's direct light on a horizontal surface
        // (sun 100 klux x sin(elevation), sky 15-20 klux), so for a sun of kSunReferenceIntensity at 45 degrees (0.71) the sky should light
        // a white surface facing up with about 0.18.
        constexpr float kSunReferenceIntensity = 3.14159265f;
        // The procedural sky's colours (EnvBake::ProceduralSky) are a gradient picked to LOOK like a day sky; at brightness 1 they light a
        // white surface facing up with 0.48, nearly three times what that sun/sky ratio allows: the sky out-shone the sun, every shadow was
        // filled in and the picture was flat. This brings skyBrightness = 1 to the physical ratio (0.48 * 0.4 = 0.19). The dome shows the
        // same cube, so it stays a believable blue (zenith about 0.06 / 0.14 / 0.34 linear before tone mapping).
        constexpr float kClearSkyCalibration = 0.4f;

        // A procedural sky's parameters from the scene's (the sun's direction from elevation and azimuth).
        EnvBake::ProceduralSky ProceduralSkyFor(const SceneEnvironment& environment);

        // ---- time of day ----
        inline constexpr const char* kSunLightName  = "Sun Light";
        inline constexpr const char* kMoonLightName = "Moon Light";
        // Turns the cycle on and places the sun for this hour (6 = sunrise, 12 = highest, 18 = sunset).
        void SetTimeOfDay(SceneEnvironment& environment, float hours);
        struct CelestialLight { DirectX::XMFLOAT3 towards, color; float intensity; };
        struct Celestial { CelestialLight sun, moon; };
        Celestial CelestialFor(const SceneEnvironment& environment);
        // Makes sure the scene has both lights (reusing its directional lights when it can). Call when the cycle is turned on.
        void EnsureCelestialLights(Scene& scene);
        // Points and colours the two lights for the scene's time. Does nothing unless the cycle is on. Call BEFORE TransformSystem.
        void DriveCelestialLights(Scene& scene);

        struct BuiltSky
        {
            EnvBake::CubeImage cube;
            std::string name;        // for the log and the status line
            std::string error;       // why there is no cube ("" with an empty cube = the scene has no sky)
            // What the sky does to a WHITE surface facing up (luminance of the diffuse light, see kSunReferenceIntensity for the scale). The
            // number to balance a sky against a sun by: any HDR image has its own scale, and this is the only way to see it.
            float skyLightUp = 0.0f;
            std::optional<EnvBake::ProceduralSky> painted;    // procedural: what the cube was made from (EnvironmentMap::Prepare)
            bool ok() const { return error.empty() && !cube.Empty(); }
        };
        // None: an empty result without an error. Procedural: the sky. Image: the file is decoded and turned into a cube
        // (a missing or unreadable file is an error, never a crash). 'path' is read as given: relative to the working
        // directory, which is the project folder.
        // A picture is not made larger than it is: half a size that already holds all of it is taken instead.
        BuiltSky BuildSky(const SceneEnvironment& environment, int cubeSize = 512);
        // How large the scene's sky and its reflections are made (skyResolution, reflectionResolution). 'skySize' is what to ask BuildSky for.
        EnvironmentQuality QualityFor(const SceneEnvironment& environment);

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
        void Invalidate() { m_HasApplied = false; m_Job = {}; }

        // A new sky is being baked on a worker thread; the previous one stays on screen until it is ready.
        bool IsBuilding() const { return m_Job.valid(); }

        const std::string& Status() const { return m_Status; }       // one line for the UI: what the sky is, or why there is none
        float SkyLightUp() const { return m_SkyLightUp; }            // BuiltSky::skyLightUp of the sky shown; 0 = no sky
        bool StatusIsError() const { return m_StatusIsError; }

    private:
        struct Job;                                     // a baked sky, not yet uploaded
        void Show(const Job& job, Renderer& renderer);

        std::future<std::shared_ptr<Job>> m_Job;
        SceneEnvironment m_JobSky;                      // what m_Job is baking
        SceneEnvironment m_Sky;                         // the sky now shown (or that failed)
        SceneEnvironment m_Applied;
        bool m_HasApplied = false;
        std::string m_Status = "No environment: the flat ambient colour lights the scene.";
        bool m_StatusIsError = false;
        // A sky whose file could not be read is tried again when the file is another one: looked at now and then, on another thread.
        uint64_t m_FailedFiles = 0;                     // what its files were like (0 = it needs none)
        std::future<uint64_t> m_Look;
        double m_LookAgain = 0.0;
        float m_SkyLightUp = 0.0f;
    };
}
