#pragma once
#include "Core/GpuTimings.h"
#include "Core/RenderTypes.h"
#include "Core/RenderView.h"
#include "core/Uuid.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Camera;
    class EnvironmentMap;
    class Scene;
    class ShaderCache;
    enum class ReflectionProbeState : uint8_t;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // Renderer: owns the device and every renderer service, and draws scenes through RenderViews. It contains no drawing
    // code of its own (that is the passes' and the systems'):
    //
    //   Render(view, scene, camera)   one complete picture: extract (cull, route, sort) -> shadows -> lights -> the render
    //                                 graph: the scene is drawn as linear HDR light into the view's floating point target,
    //                                 the last pass tone maps it into the view's output (back buffer or texture)
    //   Present()                     show the frame (Application calls it once per frame, after everything that draws on top)
    //
    // It is an INSTANCE, created and owned by the Application (and by anything else that needs a renderer: a tool, a
    // test with a device). Renderer::Get() is the PRIMARY one, the one most recently initialised, for the code that has no
    // way to be handed one (loaders that need the device); prefer passing the Renderer or the device.
    //
    // Views: the main view draws into the window's back buffer unless it was given a size. CreateView makes more (a second
    // viewport, a material preview); any number of views can draw the same scene, each with its own camera, one after the
    // other within a frame.
    //
    // The old BeginScene(camera) / Submit(scene) / EndScene() sequence is kept as the way to draw the MAIN view:
    // EndScene() is Render(GetMainView(), scene, camera).
    // ==================================================================
    class Renderer
    {
    public:
        Renderer();
        ~Renderer();                                        // Shutdown()
        Renderer(const Renderer&) = delete;
        Renderer& operator=(const Renderer&) = delete;

        // The primary renderer: the last one whose Init succeeded and whose Shutdown has not run.
        static bool HasInstance();
        static Renderer& Get();
        // The primary renderer's device, or null when there is none: for code that cannot be handed a device or a
        // renderer (loaders created without one). Safe to call at any time.
        static std::shared_ptr<RHI::IGraphicsDevice> PrimaryDevice();

        // Creates the device and every renderer service. False (with the reason sent to the debugger output) when that
        // failed; the renderer is then not initialised and every other call is a no-op.
        bool Init(void* windowHandle, int width, int height);
        void Shutdown();
        bool IsInitialized() const;

        // The GPU device, for code that creates GPU resources (meshes, textures) outside the renderer.
        // Null before Init / after Shutdown.
        std::shared_ptr<RHI::IGraphicsDevice> GetDevice() const;

        // The shader cache: the editor turns hot reload on and reads the compile errors from it. Null before Init / after Shutdown.
        // The renderer calls its Update() once per frame (the first view of a frame), so hot reload needs nothing else.
        std::shared_ptr<ShaderCache> GetShaderCache() const;
        // For who shows the frames as they come (Application): shaders are made by workers (ShaderCacheConfig::compileAside), those of a new scene all
        // together before it is shown, and no draw waits for one. Without this a picture is always whole, and takes as long as it takes.
        void NeverWaitForShaders();
        bool ShadersReady() const;                        // none is being made

        // Shading settings that are not lights (ambient, tone mapper, exposure, gamma, IBL strength): shared by every view.
        void SetEnvironment(const RenderEnvironment& environment);
        RenderEnvironment GetEnvironment() const;

        // The scene's image based lighting: ONE environment (diffuse SH + prefiltered reflections + the sky), built with
        // EnvironmentMap::Bake. nullptr = no environment: the flat ambient colour lights the scene, as before. Shared by every view.
        void SetEnvironmentMap(std::shared_ptr<EnvironmentMap> map);
        std::shared_ptr<EnvironmentMap> GetEnvironmentMap() const;

        // ---- Reflection probes (scene/ReflectionProbeComponent.h, Systems/ReflectionProbeSystem.h). Their pictures are taken by themselves,
        // a few small ones after the main view of a frame (EndScene); a scene without probes costs nothing.
        // Something in the scene changed that they show: they are taken again once nothing more has changed for a moment. (That one was moved
        // or added, another sky, and something that finished loading are noticed without it.)
        void RequestReflectionProbes();
        // All that are wanted, now: before the first picture is shown, or in a tool. The world matrices must be current, as for Render.
        bool CaptureReflectionProbes(Scene& scene);
        ReflectionProbeState GetReflectionProbeState(Uuid probe) const;
        uint32_t PendingReflectionProbes() const;

        void SetTime(float totalSeconds);                   // Application passes time since start, every frame
        // How late it is in the world (GameClock::Now): what the shaders move goes by it: water, clouds, stars, material graphs. After SetTime, which sets
        // it to the same: who draws a scene without a game's clock need not think of it.
        void SetWorldTime(double seconds);

        // ---- views ----
        RenderView& GetMainView();
        // A new view. Destroy it whenever you like (before or after the Renderer). Null before Init.
        // RenderView::Cut for all of them: the scene everybody looks at is another one now.
        void CutViews();
        void ForgetSprites();                               // files were renamed or deleted: the particles' and the screen's pictures are read again
        void RestartExposure();                             // RenderView::RestartExposure for all of them
        std::unique_ptr<RenderView> CreateView(const std::string& name);

        // Draws 'scene' (may be null: only the clear) as seen by 'camera' into the view's target. The caller has run
        // TransformSystem::Update(scene) first (debug builds assert it). Views are drawn one after the other.
        // A view that draws into the back buffer clears ALL of it: at most one per frame, and no other view after it
        // may rely on the back buffer (views with a size draw into their own texture and do not touch it).
        void Render(RenderView& view, Scene* scene, const std::shared_ptr<Camera>& camera);

        // ---- the main view, in the old sequence ----
        void BeginScene(const std::shared_ptr<Camera>& camera);
        void Submit(Scene& scene);                          // read only: see Render
        void EndScene();                                    // = Render(GetMainView(), scene, camera)

        void SetClearColor(float r, float g, float b, float a = 1.0f);     // of the main view
        // Default: the main view draws straight into the window's back buffer. An editor wants the scene in a TEXTURE it
        // can show inside a panel: SetSceneTargetSize(w, h) with w, h > 0 turns that on, (0, 0) turns it off again.
        // (See RenderView::SetSize for when it is applied.) While the main view draws into a texture the renderer clears
        // the back buffer itself; whoever shows the texture draws over it before Present().
        void SetSceneTargetSize(int width, int height);
        RHI::ITexture* GetSceneTexture() const;             // the main view's texture, or null

        void OnWindowResize(int width, int height);

        // Clears the window for an interface that is about to be drawn on it, when the scene went into textures of its own (an editor).
        // As late as that on purpose: with V-Sync the first thing that touches the window may have to wait for the screen to let go of it,
        // and the scene should not wait with it.
        void ClearWindow();
        // End of the frame: shows what was drawn.
        void Present();
        // Between two frames, before anything is drawn: is there a graphics card to draw with? It may be gone at any moment (its driver was
        // updated, or hung and was started again). Then this starts again on the one that is there, with everything as it was; false as long
        // as there is none: draw nothing, and ask again in a moment.
        bool KeepDevice();
        bool DeviceLost() const;

        // Presentation interval: on waits for the display's vertical blank (no tearing, capped to the refresh rate), off
        // presents at once. Applied at the next Present().
        void SetVSync(bool enabled);
        bool IsVSyncEnabled() const;

        // GPU time per pass (timestamp queries, read back a few frames late so nothing ever waits). Available when the
        // device can create the queries; switching it off clears the numbers. Only the FIRST view drawn in a frame is
        // timed (the numbers are those of one picture, not a sum over views).
        void SetGpuProfilingEnabled(bool enabled);
        bool IsGpuProfilingEnabled() const;
        bool IsGpuProfilingAvailable() const;
        const GpuFrameTimings& GetGpuTimings() const;

        void EnableWireframe(bool enable);
        void EnableFrustumCulling(bool enable);
        // Scattered things in the depth pre-pass (ExtractionConfig::foliageDepthPrepass; off by default)
        void SetFoliageDepthPrepass(bool enabled);
        bool GetFoliageDepthPrepass() const;
        // Scattered things far away as pictures of themselves (ExtractionConfig::impostors), from where one pixel of the picture is 'pixels' large
        // on the screen; on by default, at 1. And how many things' pictures are still being taken (they are drawn as meshes until then).
        void SetImpostors(bool enabled, float pixels = 1.0f);
        bool GetImpostors() const;
        uint32_t ImpostorsPending() const;
        uint32_t ImpostorsReady() const;             // ... and how many have theirs (ImpostorSystem::kMegabytes each)
        // Terrain detail (ExtractionConfig::terrainDetail): how far the finest level of a terrain reaches, in patches of 32 samples.
        void SetTerrainDetail(float patches);
        float GetTerrainDetail() const;
        // Mesh levels of detail (see ExtractionConfig: meshLodPixels, lodBias, forcedLod, lodFrozen, minScreenSize). colourByLevel draws every
        // object in the colour of the level it is drawn at: white, green, yellow, orange, red, purple from level 0 on.
        struct MeshLodOptions
        {
            float pixels = 1.0f;
            int   bias = 0;
            int   forced = -1;
            bool  frozen = false;
            DirectX::XMFLOAT3 frozenAt = { 0.0f, 0.0f, 0.0f };
            float minScreenSize = 0.0f;
            bool  colourByLevel = false;
        };
        void SetMeshLodOptions(const MeshLodOptions& options);
        MeshLodOptions GetMeshLodOptions() const;
        bool IsWireframeEnabled() const;          // so a UI shows the real state, whoever changed it last
        bool IsFrustumCullingEnabled() const;
        void EnableDebugInfo(bool enable);

        const RenderStatistics& GetStats() const;           // of the main view's last Render
        std::string GetDebugInfo() const;

    private:
        friend class RenderView;
        void UnregisterView(RenderView* view);
        void UpdateReflectionProbes(Scene& scene, const std::shared_ptr<Camera>& eye, bool now, bool* complete);

        struct Impl;
        std::unique_ptr<Impl> m_Impl;
        std::vector<RenderView*> m_Views;                   // every live view, the main one included (non-owning)
        std::unique_ptr<RenderView> m_Main;
    };
}
