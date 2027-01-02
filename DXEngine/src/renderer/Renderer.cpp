#include "dxpch.h"
#include "core/CpuProfiler.h"
#include "core/LoadProgress.h"
#include "core/Log.h"
#include "Renderer.h"

#include "Core/FrameContext.h"
#include "Core/RenderGraph.h"
#include "Core/RenderView.h"
#include "Core/TemporalState.h"
#include "Core/TexturePool.h"
#include "Core/AutoExposure.h"
#include "Cache/ResourceCache.h"
#include "MaterialSystem.h"
#include "ShaderCache.h"
#include "ShadersAhead.h"
#include "Passes/ClearPass.h"
#include "Passes/CoverPass.h"
#include "Core/GpuProfiler.h"
#include "Passes/DepthPrepass.h"
#include "Passes/ForwardPass.h"
#include "Passes/ParticlePass.h"
#include "Passes/ShadowPass.h"
#include "Passes/BloomPass.h"
#include "Passes/CloudPass.h"
#include "Passes/MotionPass.h"
#include "Passes/AmbientOcclusionPass.h"
#include "Passes/ExposurePass.h"
#include "Passes/TemporalPass.h"
#include "Passes/FxaaPass.h"
#include "Passes/TonemapPass.h"
#include "Passes/LinesPass.h"
#include "Passes/ScreenPass.h"
#include "Passes/PictureDepthPass.h"
#include "Passes/SelectionOutlinePass.h"
#include "Systems/EnvironmentSystem.h"
#include "Systems/InstanceSystem.h"
#include "Impostors/ImpostorSystem.h"
#include "Systems/LightSystem.h"
#include "Systems/ParticleExtraction.h"
#include "Systems/ReflectionProbeSystem.h"
#include "Systems/SceneExtraction.h"
#include "Systems/ShadowSystem.h"
#include "Systems/TextureNeeds.h"
#include "resources/texture/TextureStreaming.h"

#include "RHI/GraphicsDevice.h"
#include "camera/Camera.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/TerrainGpu.h"
#include "renderer/Systems/RippleGpu.h"
#include "renderer/Systems/WavesGpu.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include <cassert>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>
#include <unordered_map>

namespace DXEngine
{
    namespace
    {
        Renderer* s_Primary = nullptr;

        // "ERROR: ..." / "WARNING: ..." / anything else is detail
        void Say(const std::string& msg)
        {
            if (msg.rfind("ERROR: ", 0) == 0)        Log::Error("Renderer", msg.substr(7));
            else if (msg.rfind("WARNING: ", 0) == 0) Log::Warning("Renderer", msg.substr(9));
            else                                     Log::Trace("Renderer", msg);
        }

        // The colour the window is cleared to while the first view of a frame draws into a texture (nothing in the graph
        // touches the back buffer then). The editor covers all of it with its panels; this is what shows between frames
        // of a resize.
        constexpr float kWindowClear[4] = { 0.09f, 0.09f, 0.10f, 1.0f };
    }

    // Everything the renderer owns that is not a view, in ONE place. Created by Init, destroyed by Shutdown.
    struct Renderer::Impl
    {
        RenderServices services;                         // long-lived, shared by every view
        std::shared_ptr<RHI::ICommandBuffer> cmd;

        FrameContext frame;                              // the blackboard: refilled for every view that is drawn
        RenderGraph  graph;                              // GPU passes
        std::shared_ptr<ParticlePass> particles;         // two of them
        std::shared_ptr<ScreenPass> screen;

        SceneExtraction extraction;                      // CPU systems, run by Render
        TextureNeeds textureNeeds;
        std::unordered_map<uint32_t, HighlightStyle> highlightScratch;   // the view's highlights by entity, rebuilt per view
        HiddenSet hiddenScratch;                                         // the view's left-out entities, rebuilt per view
        ImpostorSystem impostors;                        // pictures of the scattered things, for far away; extraction asks for them
        ParticleExtraction particleExtraction;           // the living particles of every visible emitter, packed for ParticlePass
        ShadowSystem    shadows;                         // BEFORE lights: the light buffers point at its views
        InstanceSystem  instances;                       // AFTER extraction + shadows: it uploads their matrices
        LightSystem     lights;
        ReflectionProbeSystem probes;                    // what the places of the scene reflect; BEFORE ibl, which tells the shaders how many
        std::unique_ptr<RenderView> probeView;           // their pictures are drawn through it; made for the first probe
        EnvironmentSystem ibl;                           // the scene's image based lighting (BRDF table + the EnvironmentMap)
        RenderEnvironment environment;                   // ambient / tone mapping / IBL strength

        float time = 0.0f, worldTime = 0.0f;             // seconds: everybody's (the eye, film grain), and what moves in the scene
        float lastFrameTime = 0.0f;
        float frameDelta = 0.0f;
        std::optional<LoadProgress::Scope> recovering;   // while there is no graphics card (KeepDevice): the loading bar says so
        int   viewsThisFrame = 0;                        // reset by Present: the first view of a frame is the timed one
        bool  windowUntouched = false;                   // this frame the scene went into textures: ClearWindow has to clear the window

        // the BeginScene / Submit / EndScene sequence of the main view
        bool inScene = false;
        std::shared_ptr<Camera> pendingCamera;
        Scene* pendingScene = nullptr;

        bool debugInfo = false;
        bool wireframe = false;
        std::vector<std::shared_ptr<Material>> lodColours;   // the "colour by level of detail" view, made when first turned on
    };

    // ------------------------------------------------------------------ lifetime
    Renderer::Renderer()
        : m_Main(new RenderView(this, "Main"))
    {
        m_Views.push_back(m_Main.get());
    }

    Renderer::~Renderer()
    {
        Shutdown();
        for (RenderView* view : m_Views)      // views that outlive us must not call back into a dead renderer
            view->m_Owner = nullptr;
        m_Views.clear();
    }

    bool Renderer::HasInstance() { return s_Primary != nullptr; }
    Renderer& Renderer::Get() { return *s_Primary; }
    std::shared_ptr<RHI::IGraphicsDevice> Renderer::PrimaryDevice()
    {
        return s_Primary ? s_Primary->GetDevice() : std::shared_ptr<RHI::IGraphicsDevice>();
    }

    bool Renderer::IsInitialized() const { return m_Impl != nullptr; }

    void Renderer::UnregisterView(RenderView* view)
    {
        m_Views.erase(std::remove(m_Views.begin(), m_Views.end(), view), m_Views.end());
    }

    bool Renderer::Init(void* windowHandle, int width, int height)
    {
        if (m_Impl) Shutdown();
        m_Impl = std::make_unique<Impl>();
        Impl& g = *m_Impl;
        RenderServices& s = g.services;

        // 1) device
        s.device = std::shared_ptr<RHI::IGraphicsDevice>(
            RHI::GraphicsDeviceFactory::Create(RHI::GraphicsAPI::DirectX11));
        if (!s.device || !s.device->Initialize(windowHandle, width, height))
        {
            Say("ERROR: Renderer::Init - device creation failed\n");
            m_Impl.reset();
            return false;
        }

        // 2) services (order matters: shaders and materials need the device; materials need shaders)
        s.resources = std::make_shared<ResourceCache>(s.device);
        s.shaders   = std::make_shared<ShaderCache>(s.device);
        s.materials = std::make_shared<MaterialSystem>(s.device, s.shaders);
        s.textures  = std::make_shared<TexturePool>(s.device);
        if (!s.resources->Initialize() || !s.shaders->Initialize() || !s.materials->Initialize() ||
            !g.shadows.Initialize(s) || !g.instances.Initialize(s) || !g.impostors.Initialize(s) || !g.lights.Initialize(s) || !g.probes.Initialize(s) || !g.ibl.Initialize(s))
        {
            Say("ERROR: Renderer::Init - service initialisation failed\n");
            m_Impl.reset();
            return false;
        }

        g.cmd = s.device->CreateCommandBuffer();
        g.frame.services = &g.services;

        // GPU timing per pass (the render graph opens a scope for each). Optional: without queries the renderer runs the same.
        s.profiler = std::make_shared<GpuProfiler>();
        if (!s.profiler->Initialize(s.device))
            Say("WARNING: Renderer::Init - GPU timing queries are not available\n");

        // 3) the frame: passes run in the order they are added. What each needs of the others it says itself (RenderPass::Declare); a place where
        //    something it needs is not there yet is an error at the first picture.
        g.graph.AddPass<ShadowPass>("shadow");          // first: every lit draw below samples the atlas it fills
        g.graph.AddPass<ClearPass>("clear");
        g.graph.AddPass<DepthPrepass>("depth prepass"); // after the clear (it needs the cleared depth), before every colour pass
        g.graph.AddPass<CloudPass>("clouds");            // the procedural sky's, smaller than the picture: the dome lays them over the sky
        g.graph.AddPass<ForwardPass>("background",  ForwardPass::Queue::Background);
        g.graph.AddPass<ForwardPass>("opaque",      ForwardPass::Queue::Opaque);
        g.graph.AddPass<AmbientOcclusionPass>("ambient occlusion");   // from the opaque things' depth, on them: before anything seen through
        g.graph.AddPass<MotionPass>("motion");           // what moved, for the temporal anti-aliasing: against the opaque things' depth
        g.graph.AddPass<ForwardPass>("transparent", ForwardPass::Queue::Transparent);
        g.particles = g.graph.AddPass<ParticlePass>("particles");      // after everything blended (depth is read, never written), before the tone mapping: particles are HDR light too
        g.graph.AddPass<ExposurePass>("exposure");       // how bright the scene is: the three passes that follow need to know
        g.graph.AddPass<TemporalPass>("temporal anti-aliasing");   // the scene, smoothed over the pictures: before the bloom, so its glow does not flicker
        g.graph.AddPass<BloomPass>("bloom");             // the glow, from the finished HDR scene (particles included), for the tone mapping to mix in
        g.graph.AddPass<TonemapPass>("tonemap");         // HDR scene -> exposure, tone mapping, display encoding -> the view's output
        g.graph.AddPass<FxaaPass>("fxaa");               // the other anti-aliasing: over the finished picture, before the editor's lines
        g.graph.AddPass<PictureDepthPass>("picture depth");   // only where the scene is drawn smaller than the picture and something is drawn over it
        g.screen = g.graph.AddPass<ScreenPass>("screen");   // a game's text and pictures: sharp, whatever smoothed the scene, and under what an editor draws
        g.graph.AddPass<LinesPass>("lines");             // after the tone mapping: an editor's lines over the finished picture (collision shapes)
        g.graph.AddPass<SelectionOutlinePass>("selection outline");   // after the tone mapping: an editor's outline over the finished picture

        g.graph.AddPass<CoverPass>("cover");             // over everything: a fade, a loading picture

        if (!g.graph.Initialize(g.frame))
        {
            Say("ERROR: Renderer::Init - render graph setup failed\n");
            m_Impl.reset();
            return false;
        }
        s_Primary = this;
        Say("Renderer initialised\n");
        return true;
    }

    void Renderer::Shutdown()
    {
        if (!m_Impl) return;
        Impl& g = *m_Impl;

        for (RenderView* view : m_Views)       // textures are GPU objects: they go before the device does (the views stay usable, empty)
            view->ReleaseTargets();

        g.graph.Shutdown();
        g.probeView.reset();
        g.impostors.Shutdown();
        g.probes.Shutdown();
        g.ibl.Shutdown();                  // the environment's textures are GPU objects
        g.services.profiler.reset();
        g.services.textures.reset();
        g.services.resources->Clear();
        g.cmd.reset();
        g.services.materials.reset();
        g.services.shaders.reset();
        g.services.resources.reset();
        Mesh::FinishDepthBuffers();        // made on other threads, with the device
        TextureStreaming::Shutdown();      // so are these
        g.services.device->Shutdown();     // device last: everything above may hold GPU objects
        g.services.device.reset();
        m_Impl.reset();
        if (s_Primary == this) s_Primary = nullptr;
    }

    std::shared_ptr<RHI::IGraphicsDevice> Renderer::GetDevice() const
    {
        return m_Impl ? m_Impl->services.device : std::shared_ptr<RHI::IGraphicsDevice>();
    }

    void Renderer::NeverWaitForShaders()
    {
        if (!m_Impl) return;
        ShaderCacheConfig config = m_Impl->services.shaders->GetConfig();
        config.compileAside = true;
        m_Impl->services.shaders->SetConfig(config);
    }

    bool Renderer::ShadersReady() const { return !m_Impl || m_Impl->services.shaders->Making() == 0; }

    std::shared_ptr<ShaderCache> Renderer::GetShaderCache() const
    {
        return m_Impl ? m_Impl->services.shaders : std::shared_ptr<ShaderCache>();
    }

    void Renderer::SetEnvironment(const RenderEnvironment& environment)
    {
        if (m_Impl) m_Impl->environment = environment;
    }

    void Renderer::SetEnvironmentMap(std::shared_ptr<EnvironmentMap> map)
    {
        if (m_Impl) m_Impl->ibl.SetMap(std::move(map));
    }

    std::shared_ptr<EnvironmentMap> Renderer::GetEnvironmentMap() const
    {
        return m_Impl ? m_Impl->ibl.GetMap() : nullptr;
    }

    RenderEnvironment Renderer::GetEnvironment() const
    {
        return m_Impl ? m_Impl->environment : RenderEnvironment();
    }

    void Renderer::SetTime(float totalSeconds) { if (m_Impl) m_Impl->time = m_Impl->worldTime = totalSeconds; }
    void Renderer::SetWorldTime(double seconds) { if (m_Impl) m_Impl->worldTime = static_cast<float>(seconds); }

    // ------------------------------------------------------------------ views
    RenderView& Renderer::GetMainView() { return *m_Main; }

    void Renderer::CutViews()
    {
        for (RenderView* view : m_Views) view->Cut();
    }

    void Renderer::ForgetSprites()
    {
        if (m_Impl && m_Impl->particles) m_Impl->particles->ForgetSprites();
        if (m_Impl && m_Impl->screen) m_Impl->screen->ForgetPictures();
    }

    void Renderer::RestartExposure()
    {
        for (RenderView* view : m_Views) view->RestartExposure();
    }

    std::unique_ptr<RenderView> Renderer::CreateView(const std::string& name)
    {
        if (!m_Impl) return nullptr;
        std::unique_ptr<RenderView> view(new RenderView(this, name));
        m_Views.push_back(view.get());
        return view;
    }

    // ------------------------------------------------------------------ one picture
    void Renderer::Render(RenderView& view, Scene* scene, const std::shared_ptr<Camera>& camera)
    {
        if (!m_Impl || !camera) { Say("WARNING: Renderer::Render without renderer or camera\n"); return; }
        if (view.m_Owner != this) { Say("WARNING: Renderer::Render with a view of another renderer\n"); return; }
        if (m_Impl->services.device->IsLost()) return;             // (KeepDevice)

        // The renderer only READS the scene. World matrices are the application's to bring up to date
        // (TransformSystem::Update, after gameplay and animation, before Render); a stale one is drawn where it was.
#ifndef NDEBUG
        if (scene)
            assert(TransformSystem::IsCurrent(*scene) && "call TransformSystem::Update(scene) before drawing it");
#endif
        // ... but the terrains' ground as the GPU draws it is the renderer's own: their height images are brought up to date here (the
        // tiles a stroke wrote; nothing at all when no ground changed), so every way of drawing a scene draws the ground it has now.
        if (scene) { DX_CPU_SCOPE("Terrain height images"); TerrainGpu::Update(*scene, GetDevice()); }
        // ... and so are the rings on its water (WaterRipplesComponent)
        if (scene) { DX_CPU_SCOPE("Water ripples"); RippleGpu::Update(*scene, GetDevice()); }
        if (scene) { DX_CPU_SCOPE("Water waves"); WavesGpu::Update(*scene, GetDevice()); }

        Impl& g = *m_Impl;
        FrameContext& f = g.frame;
        ShaderCache& shaders = *g.services.shaders;
        const bool firstView = (g.viewsThisFrame == 0);
        ++g.viewsThisFrame;
        if (firstView)       // one delta per FRAME, not per view
        {
            g.frameDelta = std::max(0.0f, g.time - g.lastFrameTime);
            g.lastFrameTime = g.time;
            shaders.Update();                             // puts in place what was made meanwhile; with hot reload on, notices changed shader files
            if (shaders.TakeReplaced()) g.services.resources->DropReplacedPrograms();
        }
        // The loading bar is up until this picture is there: it is made whole, however long its shaders take. From then on nobody waits for one.
        const bool holding = LoadProgress::Holding();
        std::optional<ShaderCache::Waiting> whole;
        if (holding) whole.emplace(shaders);
        const bool newScene = scene && view.m_LastScene != scene;

        f.BeginFrame(g.frameDelta, g.time, g.worldTime);
        f.camera = camera;
        f.cmd    = g.cmd.get();
        f.environment = g.environment;
        if (view.IsForLight())
        {
            f.environment.bloom.enabled = false;
            f.environment.ambientOcclusion.enabled = false;
            f.environment.autoExposure.enabled = false;
            f.environment.cloudScale = 1;
            f.environment.cloudShadows = 0.0f;                            // (they drift on, and these pictures stay)
            f.ibl.highlightWidth = 0.5f;
            f.environment.skyIntensity = f.environment.iblIntensity;      // the sky as it lights things: a reflection of it is then as bright as without a probe
            if (f.environment.lightCulling == LightCullingMode::ClusterHeatmap) f.environment.lightCulling = LightCullingMode::Clustered;
        }
        f.scene.world = scene;
        std::copy(view.GetClearColor(), view.GetClearColor() + 4, f.clearColor);
        f.highlights = &view.GetHighlights();
        f.outline = view.GetOutline();
        f.lines = &view.GetLines();
        f.screen = view.GetScreen().get();
        f.cover = &view.GetCover();
        g.hiddenScratch.clear();
        g.hiddenScratch.insert(view.GetHidden().begin(), view.GetHidden().end());
        f.hidden = g.hiddenScratch.empty() ? nullptr : &g.hiddenScratch;

        // Ask EVERY frame: the device recreates the back buffer on resize and a view's textures change with its panel,
        // a cached pointer would dangle.
        // ---- anti-aliasing (a wireframe is lines a pixel wide: jittered, they would come and go), and how big the scene is drawn for it
        AntiAliasing smoothing = view.GetAntiAliasing().value_or(f.environment.antiAliasing.method);
        if (smoothing == AntiAliasing::Temporal && g.wireframe) smoothing = AntiAliasing::Off;
        const bool mayBeSmaller = smoothing == AntiAliasing::Temporal && !(view.m_Temporal && view.m_Temporal->failed);
        view.ApplySize(*g.services.device, mayBeSmaller ? f.environment.antiAliasing.renderScale : 1.0f);
        if (!view.GetHdrTexture())
        {
            Say("WARNING: Renderer::Render skipped: the view has no HDR scene target (no window size, or the texture could not be created)\n");
            f.scene.Clear();
            f.camera.reset();
            return;
        }
        // what the passes find: the scene is drawn into the first two as linear HDR light, the finished picture lands in the last
        RHI::IGraphicsDevice& device = *g.services.device;
        f.pictures.Put(FramePicture::SceneColor, view.GetHdrTexture());
        f.pictures.Put(FramePicture::SceneDepth, view.m_Depth ? view.m_Depth.get() : device.GetDepthBuffer());
        f.pictures.Put(FramePicture::Output, view.DrawsToTexture() ? view.m_Color.get() : device.GetBackBuffer());
        f.sceneSize = view.m_HdrSize;
        f.outputSize = view.m_PictureSize;
        if (f.sceneSize != f.outputSize)
            f.textureBias = std::log2(static_cast<float>(f.sceneSize.width) / static_cast<float>(f.outputSize.width));

        SceneAmbientOcclusion& occlusion = f.environment.ambientOcclusion;
        occlusion.enabled = occlusion.enabled && occlusion.strength > 0.0f && !g.wireframe;

        // ---- does this picture go on from the last one, or is it another place?
        const bool cut = view.m_Cut || view.m_LastScene != scene || view.m_LastCamera != camera.get() || view.m_LastCuts != camera->GetCuts();
        view.m_Cut = false;
        view.m_LastScene = scene;
        view.m_LastCamera = camera.get();
        view.m_LastCuts = camera->GetCuts();

        view.ApplyAntiAliasing(smoothing);
        f.environment.antiAliasing.method = smoothing;
        if (view.m_Temporal)
        {
            TemporalState& t = *view.m_Temporal;
            DirectX::XMFLOAT4X4 now;
            DirectX::XMStoreFloat4x4(&now, camera->GetViewMatrix());
            const bool resized = !t.pictures[0] || t.pictures[0]->GetWidth() != view.m_PictureSize.width || t.pictures[0]->GetHeight() != view.m_PictureSize.height;
            if (resized || cut || Temporal::IsCut(now, t.view)) t.Restart();
            t.objects.BeginFrame();
            f.temporal = &t;
            if (t.count > 0) f.jitter = Temporal::JitterNdc(t.index, view.m_HdrSize.width, view.m_HdrSize.height,
                                                                 Temporal::JitterLength(view.m_HdrSize.width, view.m_PictureSize.width));
        }

        // ---- the exposure: the view's own, or found by itself (a wireframe is mostly nothing: there is no light to measure)
        if (view.m_FixedExposure)
        {
            f.environment.exposureEV = *view.m_FixedExposure;
            f.environment.autoExposure.enabled = false;
        }
        view.ApplyAutoExposure(f.environment.autoExposure.enabled && !g.wireframe);
        if (view.m_Exposure)
        {
            ExposureState& e = *view.m_Exposure;
            DirectX::XMFLOAT4X4 now;
            DirectX::XMStoreFloat4x4(&now, camera->GetViewMatrix());
            const bool sky = g.ibl.GetMap() != nullptr;
            if (cut || sky != e.hadSky || Temporal::IsCut(now, e.view)) e.started = false;
            e.hadSky = sky;
            e.view = now;
            f.exposureState = &e;
        }

        g.cmd->Begin();
        if (firstView) g.windowUntouched = true;
        if (!view.DrawsToTexture()) g.windowUntouched = false;

        // ---- CPU systems: fill the blackboard
        if (f.scene.world)
        {
            ExtractionCamera ec;
            DirectX::XMStoreFloat4x4(&ec.view, f.camera->GetViewMatrix());
            DirectX::XMStoreFloat4x4(&ec.projection, f.camera->GetProjectionMatrix());
            ec.position = f.camera->GetPositionFloat3();
            ec.viewportHeight = static_cast<float>(view.m_PictureSize.height);    // (drawn smaller, the scene is made of the same meshes)
            // the view's highlights by entity, for the extraction to list their meshes again (SelectionOutlinePass)
            g.highlightScratch.clear();
            for (const Highlight& h : view.GetHighlights())
            {
                HighlightStyle& style = g.highlightScratch[h.entity];
                style = std::max(style, h.style);
            }
            g.extraction.SetHighlights(g.highlightScratch.empty() ? nullptr : &g.highlightScratch);
            g.extraction.SetHighlightedThings(view.GetHighlightedThings().empty() ? nullptr : &view.GetHighlightedThings());
            g.extraction.SetHidden(f.hidden);
            g.extraction.SetMotion(f.temporal ? &f.temporal->objects : nullptr);
            g.extraction.SetImpostors(g.wireframe ? nullptr : &g.impostors);
            { DX_CPU_SCOPE("Scene extraction"); g.extraction.Extract(*f.scene.world, ec, f.batches, f.stats); }   // scene -> batches
            if (TextureStreaming::Asking()) { DX_CPU_SCOPE("Texture needs"); g.textureNeeds.Tell(f.batches, ec); }     // which pictures have to be how fine
            g.extraction.SetHighlights(nullptr);
            g.extraction.SetMotion(nullptr);
            g.extraction.SetHighlightedThings(nullptr);
            if (!view.IsForLight())                              // (a flame is somewhere else in a moment; the lamp in it is in the pictures)
            { DX_CPU_SCOPE("Particle extraction"); g.particleExtraction.Extract(*f.scene.world, ec, f.particles, f.stats, f.hidden); }   // emitters -> one array of particle quads
            { DX_CPU_SCOPE("Shadow planning"); g.shadows.Update(f, g.extraction, ec); }                          // which lights cast, where their tiles are, which casters
            g.extraction.SetHidden(nullptr);
        }
        // All the shaders of the scene, also those of what is not in view: side by side, not one after the other by the draws that need them.
        if (shaders.GetConfig().compileAside && (holding || newScene) && !view.IsForLight())
        {
            DX_CPU_SCOPE("Shaders ahead");
            shaders.Ahead([&] { ShadersAhead::AskForView(f, g.graph, g.extraction); });
            if (holding) shaders.Finish();
            shaders.Ahead([&] { ShadersAhead::AskForTheRest(f, g.extraction); }, true);
        }
        if (firstView) { DX_CPU_SCOPE("Impostors"); g.impostors.Update(f); }                                       // pictures of what is far away, a few a frame
        const uint64_t unanswered = shaders.Unanswered();
        { DX_CPU_SCOPE("Instance upload"); g.instances.Upload(f); }                                              // world matrices of every draw -> instance buffers
        { DX_CPU_SCOPE("Lights and clusters"); g.lights.Upload(f); }                                                 // scene lights + environment -> lightBuffer
        g.probes.Upload(f);                                                 // the Reflection probes in view -> f.ibl
        g.ibl.Upload(f);                                                    // the environment map + BRDF table -> f.ibl

        // ---- GPU passes: read the blackboard. Of a view that is light, nobody looks at the finished picture.
        if (f.shadows.HasWork()) f.pictures.Put(FramePicture::ShadowAtlas, f.shadows.atlas);
        GpuProfiler& gpu = *g.services.profiler;
        if (firstView) gpu.BeginFrame(*g.cmd);      // one timed picture per frame; scopes of the other views are no-ops
        { DX_CPU_SCOPE("Record GPU passes"); g.graph.Execute(f, view.IsForLight() ? FramePicture::SceneColor : FramePicture::Output); }
        if (firstView) gpu.EndFrame(*g.cmd);

        g.cmd->End();
        { DX_CPU_SCOPE("Submit"); g.services.device->Submit(g.cmd.get()); }

        f.stats.shadersAwaited = static_cast<uint32_t>(shaders.Unanswered() - unanswered);
        view.m_Stats = f.stats;
        f.scene.Clear();             // drop the scene pointer now, not at the start of the next frame
        f.highlights = nullptr;
        f.hidden = nullptr;
        f.temporal = nullptr;
        f.exposureState = nullptr;
        f.pictures.Drop(~0u);
        f.camera.reset();

        if (g.debugInfo && firstView) Say(GetDebugInfo());
    }

    // ------------------------------------------------------------------ the main view, in the old sequence
    void Renderer::BeginScene(const std::shared_ptr<Camera>& camera)
    {
        if (!m_Impl || !camera) { Say("WARNING: BeginScene without renderer or camera\n"); return; }
        m_Impl->pendingCamera = camera;
        m_Impl->pendingScene  = nullptr;
        m_Impl->inScene = true;
    }

    void Renderer::Submit(Scene& scene)
    {
        if (!m_Impl || !m_Impl->inScene) return;
        m_Impl->pendingScene = &scene;
    }

    void Renderer::EndScene()
    {
        if (!m_Impl || !m_Impl->inScene) return;
        Impl& g = *m_Impl;
        Scene* scene = g.pendingScene;
        std::shared_ptr<Camera> camera = std::move(g.pendingCamera);
        g.pendingScene = nullptr;
        g.pendingCamera.reset();
        g.inScene = false;
        Render(*m_Main, scene, camera);
        // (not behind the loading bar: their pictures come a frame or two later, and nobody waits there for what only they need)
        if (scene && !(LoadProgress::Holding() && g.services.shaders->GetConfig().compileAside)) UpdateReflectionProbes(*scene, camera, false, nullptr);
    }

    // ------------------------------------------------------------------ Reflection probes
    void Renderer::UpdateReflectionProbes(Scene& scene, const std::shared_ptr<Camera>& eye, bool now, bool* complete)
    {
        Impl& g = *m_Impl;
        if (g.wireframe || !g.extraction.GetConfig().lodColours.empty()) return;      // views for looking at the scene's making: not what it looks like
        DX_CPU_SCOPE("Reflection probes");
        ReflectionProbeSystem::Frame frame;
        frame.scene = &scene;
        frame.eye = eye.get();
        frame.time = g.time;
        frame.sky = g.ibl.GetMap().get();
        frame.cmd = g.cmd.get();
        frame.draw = [&](const std::shared_ptr<Camera>& camera, const std::vector<uint32_t>& hidden) -> RHI::ITexture*
        {
            if (!g.probeView)
            {
                g.probeView = CreateView("Reflection probes");
                g.probeView->SetSize(ReflectionProbeSystem::kPictureSize, ReflectionProbeSystem::kPictureSize);
                g.probeView->SetForLight(true);
                g.probeView->SetAntiAliasing(AntiAliasing::Off);
            }
            // Where nothing is drawn: a scene without a sky dome still has the light of its sky, or of the flat ambient colour.
            DirectX::XMFLOAT3 around = g.environment.ambientColor;
            float strength = g.environment.ambientIntensity;
            if (const std::shared_ptr<EnvironmentMap>& map = g.ibl.GetMap())
            {
                const DirectX::XMFLOAT4& mean = map->GetConstants().sh[0];
                around = { mean.x, mean.y, mean.z };
                strength = g.environment.iblIntensity;
            }
            g.probeView->SetClearColor(around.x * strength, around.y * strength, around.z * strength);
            g.probeView->SetHidden(hidden);
            Render(*g.probeView, &scene, camera);
            return g.probeView->GetHdrTexture();
        };
        if (!now) g.probes.Update(frame);
        else
        {
            const bool done = g.probes.CaptureNow(frame);
            if (complete) *complete = done;
        }
    }

    void Renderer::RequestReflectionProbes() { if (m_Impl) m_Impl->probes.Request(); }
    uint32_t Renderer::PendingReflectionProbes() const { return m_Impl ? m_Impl->probes.Pending() : 0; }

    bool Renderer::CaptureReflectionProbes(Scene& scene)
    {
        bool complete = false;
        if (!m_Impl) return false;
        const ShaderCache::Waiting whole(*m_Impl->services.shaders);        // (they are wanted now)
        UpdateReflectionProbes(scene, nullptr, true, &complete);
        return complete;
    }

    ReflectionProbeState Renderer::GetReflectionProbeState(Uuid probe) const
    {
        return m_Impl ? m_Impl->probes.StateOf(probe) : ReflectionProbeState::Unknown;
    }

    void Renderer::SetClearColor(float r, float gr, float b, float a) { m_Main->SetClearColor(r, gr, b, a); }
    void Renderer::SetSceneTargetSize(int width, int height) { if (m_Impl) m_Main->SetSize(width, height); }
    RHI::ITexture* Renderer::GetSceneTexture() const { return m_Main->GetTexture(); }

    // ------------------------------------------------------------------ settings / queries
    void Renderer::OnWindowResize(int width, int height)
    {
        if (!m_Impl || width <= 0 || height <= 0) return;
        m_Impl->services.device->Resize(width, height);
    }

    void Renderer::ClearWindow()
    {
        if (!m_Impl || !m_Impl->windowUntouched) return;
        m_Impl->windowUntouched = false;
        if (RHI::ITexture* window = m_Impl->services.device->GetBackBuffer())
            m_Impl->cmd->ClearRenderTarget(window, kWindowClear[0], kWindowClear[1], kWindowClear[2], kWindowClear[3]);
    }

    void Renderer::Present()
    {
        if (!m_Impl) return;
        ClearWindow();                                  // (nobody drew an interface)
        m_Impl->services.device->Present();
        if (!m_Impl->services.device->IsLost()) TextureStreaming::Update(m_Impl->services.device);        // pictures that arrived, between two frames
        m_Impl->services.textures->EndFrame();
        m_Impl->graph.EndFrame();
        m_Impl->viewsThisFrame = 0;
    }

    bool Renderer::DeviceLost() const { return m_Impl && m_Impl->services.device->IsLost(); }

    bool Renderer::KeepDevice()
    {
        if (!DeviceLost()) return true;
        Impl& g = *m_Impl;
        if (!g.recovering) g.recovering.emplace("the graphics card was reset: starting it again");
        const auto begun = std::chrono::steady_clock::now();
        if (!g.services.device->Renew()) return false;

        // The device put back what it could. Meshes and the ground's layers see for themselves, when they are drawn next, that theirs is gone;
        // what was drawn once and kept is drawn again.
        TextureStreaming::Refill(g.services.device);
        g.impostors.Forget();
        g.probes.Forget();
        for (RenderView* view : m_Views)
        {
            view->Cut();
            view->RestartExposure();
        }
        g.recovering.reset();
        char took[32];
        std::snprintf(took, sizeof took, "%.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count());
        Log::Info("Renderer", "everything is on the graphics card again (" + g.services.device->GetCapabilities().deviceName + ", " + took + ")");
        return true;
    }

    void Renderer::SetVSync(bool enabled)
    {
        if (m_Impl) m_Impl->services.device->SetVSync(enabled);
    }

    bool Renderer::IsVSyncEnabled() const
    {
        return m_Impl && m_Impl->services.device->IsVSync();
    }

    void Renderer::SetGpuProfilingEnabled(bool enabled)
    {
        if (m_Impl && m_Impl->services.profiler) m_Impl->services.profiler->SetEnabled(enabled);
    }

    bool Renderer::IsGpuProfilingEnabled() const
    {
        return m_Impl && m_Impl->services.profiler && m_Impl->services.profiler->IsEnabled();
    }

    bool Renderer::IsGpuProfilingAvailable() const
    {
        return m_Impl && m_Impl->services.profiler && m_Impl->services.profiler->IsAvailable();
    }

    const GpuFrameTimings& Renderer::GetGpuTimings() const
    {
        static const GpuFrameTimings kNone{};
        return (m_Impl && m_Impl->services.profiler) ? m_Impl->services.profiler->GetTimings() : kNone;
    }

    void Renderer::EnableWireframe(bool enable)
    {
        if (!m_Impl) return;
        m_Impl->wireframe = enable;
        m_Impl->services.resources->SetWireframeMode(enable);
    }

    bool Renderer::IsWireframeEnabled() const { return m_Impl && m_Impl->wireframe; }
    bool Renderer::IsFrustumCullingEnabled() const { return m_Impl && m_Impl->extraction.GetConfig().frustumCulling; }

    void Renderer::EnableFrustumCulling(bool enable)
    {
        if (!m_Impl) return;
        ExtractionConfig cfg = m_Impl->extraction.GetConfig();
        cfg.frustumCulling = enable;
        m_Impl->extraction.SetConfig(cfg);
    }

    void Renderer::SetImpostors(bool enabled, float pixels)
    {
        if (!m_Impl) return;
        ExtractionConfig cfg = m_Impl->extraction.GetConfig();
        cfg.impostors = enabled;
        cfg.impostorPixels = std::max(pixels, 0.01f);
        m_Impl->extraction.SetConfig(cfg);
    }
    bool Renderer::GetImpostors() const { return m_Impl && m_Impl->extraction.GetConfig().impostors; }
    uint32_t Renderer::ImpostorsReady() const { return m_Impl ? m_Impl->impostors.Ready() : 0u; }
    uint32_t Renderer::ImpostorsPending() const { return m_Impl ? m_Impl->impostors.Pending() : 0u; }

    bool Renderer::GetFoliageDepthPrepass() const { return m_Impl && m_Impl->extraction.GetConfig().foliageDepthPrepass; }

    float Renderer::GetTerrainDetail() const { return m_Impl ? m_Impl->extraction.GetConfig().terrainDetail : 4.0f; }

    void Renderer::SetTerrainDetail(float patches)
    {
        if (!m_Impl) return;
        ExtractionConfig cfg = m_Impl->extraction.GetConfig();
        cfg.terrainDetail = std::max(patches, 0.0f);
        m_Impl->extraction.SetConfig(cfg);
    }

    void Renderer::SetFoliageDepthPrepass(bool enabled)
    {
        if (!m_Impl) return;
        ExtractionConfig cfg = m_Impl->extraction.GetConfig();
        cfg.foliageDepthPrepass = enabled;
        m_Impl->extraction.SetConfig(cfg);
    }

    void Renderer::SetMeshLodOptions(const MeshLodOptions& options)
    {
        if (!m_Impl) return;
        ExtractionConfig cfg = m_Impl->extraction.GetConfig();
        cfg.meshLodPixels = std::max(options.pixels, 0.0f);
        cfg.lodBias       = options.bias;
        cfg.forcedLod     = options.forced;
        cfg.lodFrozen     = options.frozen;
        cfg.lodFrozenAt   = options.frozenAt;
        cfg.minScreenSize = std::max(options.minScreenSize, 0.0f);
        cfg.lodColours.clear();
        if (options.colourByLevel)
        {
            // one plain lit material per level, made the first time they are asked for and kept
            if (m_Impl->lodColours.empty())
            {
                const DirectX::XMFLOAT4 colours[] = { { 0.9f, 0.9f, 0.9f, 1.0f }, { 0.2f, 0.8f, 0.2f, 1.0f }, { 0.95f, 0.85f, 0.1f, 1.0f },
                                                      { 1.0f, 0.5f, 0.05f, 1.0f }, { 0.9f, 0.1f, 0.1f, 1.0f }, { 0.6f, 0.2f, 0.9f, 1.0f } };
                for (size_t i = 0; i < std::size(colours); ++i)
                {
                    std::shared_ptr<Material> material = MaterialFactory::CreateLitMaterial("LOD " + std::to_string(i));
                    material->SetDiffuseColor(colours[i]);
                    m_Impl->lodColours.push_back(std::move(material));
                }
            }
            cfg.lodColours = m_Impl->lodColours;
        }
        m_Impl->extraction.SetConfig(cfg);
    }

    Renderer::MeshLodOptions Renderer::GetMeshLodOptions() const
    {
        MeshLodOptions options;
        if (!m_Impl) return options;
        const ExtractionConfig& cfg = m_Impl->extraction.GetConfig();
        options.pixels        = cfg.meshLodPixels;
        options.bias          = cfg.lodBias;
        options.forced        = cfg.forcedLod;
        options.frozen        = cfg.lodFrozen;
        options.frozenAt      = cfg.lodFrozenAt;
        options.minScreenSize = cfg.minScreenSize;
        options.colourByLevel = !cfg.lodColours.empty();
        return options;
    }

    void Renderer::EnableDebugInfo(bool enable) { if (m_Impl) m_Impl->debugInfo = enable; }

    const RenderStatistics& Renderer::GetStats() const { return m_Main->GetStats(); }

    std::string Renderer::GetDebugInfo() const
    {
        if (!m_Impl) return "Renderer not initialised\n";
        return m_Main->GetStats().ToString() + m_Impl->graph.GetDebugInfo() + m_Impl->services.resources->GetDebugInfo();
    }
}
