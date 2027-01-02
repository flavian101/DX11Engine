#pragma once
#include "FramePictures.h"
#include "ParticleBatch.h"
#include "RenderTypes.h"
#include "SceneTarget.h"
#include "ShadowTypes.h"
#include <DirectXCollision.h>
#include <DirectXMath.h>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Scene;
    class Material;
    class Camera;
    class ResourceCache;
    class ShaderCache;
    class MaterialSystem;
    class GpuProfiler;
    class TexturePool;
    struct TemporalState;
    struct ExposureState;
    struct ScreenDrawList;

    namespace RHI
    {
        class IGraphicsDevice;
        class ICommandBuffer;
        class ITexture;
        class IBuffer;
    }

    // ==================================================================
    // RenderServices: LONG-LIVED things. Owned by Renderer, created once.
    // FrameContext only POINTS at this. (Before, these shared_ptrs lived
    // inside FrameContext, mixing "per-frame data" with "engine services".)
    // ==================================================================
    struct RenderServices
    {
        std::shared_ptr<RHI::IGraphicsDevice> device;
        std::shared_ptr<ResourceCache>        resources;
        std::shared_ptr<ShaderCache>          shaders;
        std::shared_ptr<MaterialSystem>       materials;
        std::shared_ptr<GpuProfiler>          profiler;    // GPU time per pass; null or unavailable = no timing
        std::shared_ptr<TexturePool>          textures;    // what is needed for a part of one picture only
    };

    // ==================================================================
    // FrameContext: the blackboard for ONE frame.
    //
    //  WHO WRITES WHAT (this table is the contract):
    //   Renderer::Render            -> camera, cmd, sizes, clear colour, scene, environment, the pictures the view has (one view at a time)
    //   SceneExtraction             -> batches (culling + material resolution + sorting)
    //   ParticleExtraction          -> particles (every visible emitter's living particles, packed for the GPU)
    //   ShadowSystem                -> shadows (casters, views, atlas + buffers), shadow stats
    //   InstanceSystem              -> instanceBuffer / instanceCount (and shadows.instanceBuffer / instanceCount)
    //   LightSystem                 -> lightBuffer, localLightBuffer, clusterBuffer, clusterRangeBuffer, lightIndexBuffer, stats
    //   ReflectionProbeSystem       -> ibl's probes (what the places in view reflect instead of the sky)
    //   EnvironmentSystem           -> ibl (the scene's image based lighting: constants, reflections, sky, BRDF table)
    //   Passes                      -> stats, and the pictures each says it makes (RenderPass::Declare)
    //
    //  RULES
    //   1. Systems (CPU) fill the blackboard. Passes (GPU) read it.
    //   2. A field is added ONLY when something writes it. No "future" fields.
    //   3. Nothing keeps a pointer to the FrameContext or its raw pointers
    //      past the end of the frame.
    // ==================================================================
    class FrameContext
    {
    public:
        // ---- identity / time ----
        uint32_t frameIndex = 0;
        float    deltaTime  = 0.0f;   // seconds since previous frame
        float    totalTime  = 0.0f;   // seconds since application start
        float    worldTime  = 0.0f;   // seconds the world has gone on (GameClock): stands still while a menu holds the game

        // ---- long-lived services (non-owning) ----
        RenderServices* services = nullptr;

        // ---- inputs (written by Renderer) ----
        std::shared_ptr<Camera> camera;
        RHI::ICommandBuffer*    cmd = nullptr;

        struct SceneInput
        {
            Scene* world = nullptr;                               // the persistent 3D world (not owned)
            void Clear() { world = nullptr; }
        } scene;

        // ambient / tone mapping / IBL strength: the renderer's, as it is for THIS view (its own anti-aliasing and exposure are in it, and what
        // the view does without is off)
        RenderEnvironment environment;

        // ---- the pictures this view is made of, and what the passes hand to each other: see FramePicture ----
        // Put in anew for EVERY view (the device recreates the back buffer on resize, and a view's textures are replaced when its size changes,
        // so caching one of them is a dangling-pointer bug). A pass gets those it declared.
        FramePictures pictures;
        SceneTargetSize sceneSize;             // how big the scene is drawn: the size of the output, or less (AntiAliasingSettings::renderScale)
        SceneTargetSize outputSize;            // ... and the finished picture
        ExposureState* exposureState = nullptr;   // the view's; null = its exposure is the one set by hand
        TemporalState* temporal = nullptr;     // the view's; null = this view is not drawn with temporal anti-aliasing
        DirectX::XMFLOAT2 jitter{ 0.0f, 0.0f };   // what the scene's passes move the picture by, in clip space (MeshDrawer): 0 without it
        float textureBias = 0.0f;              // levels the surfaces' images are read finer by (negative), where the scene is drawn smaller than the picture
        float clearColor[4] = { 0.1f, 0.1f, 0.1f, 1.0f };         // the view's (Renderer::Render copies it in); ClearPass reads it
        const std::vector<Highlight>* highlights = nullptr;      // the view's (Renderer::Render); null or empty = no outline
        OutlineSettings outline;                                  // the view's; SelectionOutlinePass reads it
        const std::vector<DrawnLines>* lines = nullptr;           // the view's (Renderer::Render); LinesPass draws them
        const ScreenDrawList* screen = nullptr;                   // the view's (Renderer::Render); ScreenPass draws it
        const ScreenCover* cover = nullptr;                       // the view's (Renderer::Render); CoverPass draws it
        const HiddenSet* hidden = nullptr;                        // the view's left-out entities (Renderer::Render); null = none

        // ---- produced by SceneExtraction ----
        BatchQueue batches;

        // ---- produced by ShadowSystem (BEFORE LightSystem: the light buffers point at the shadow views) ----
        ShadowFrame shadows;

        // ---- produced by InstanceSystem (AFTER SceneExtraction and ShadowSystem: it uploads what they planned) ----
        RHI::IBuffer* instanceBuffer = nullptr;     // StructuredBuffer<InstanceData>: batches.instances, bound at SRV_Instances
        uint32_t      instanceCount  = 0;           // elements of it that hold valid data; MeshDrawer skips draws that reach past them

        // ---- produced by LightSystem ----
        RHI::IBuffer* lightBuffer      = nullptr;   // constant buffer b3: environment + directional lights + local light count
        RHI::IBuffer* localLightBuffer = nullptr;   // StructuredBuffer<LightGPU> (point + spot lights), bound at SRV_Lights
        RHI::IBuffer* clusterBuffer      = nullptr; // constant buffer b7: the cluster grid (ClusterConstants)
        RHI::IBuffer* clusterRangeBuffer = nullptr; // StructuredBuffer<uint2>: {offset, count} per cluster, SRV_ClusterRanges
        RHI::IBuffer* lightIndexBuffer   = nullptr; // StructuredBuffer<uint>: the light indices of every cluster, SRV_LightIndices
        // Both are valid every frame once LightSystem is initialised (a scene without lights has a count of 0), and
        // both point into buffers that the LightSystem may REPLACE next frame when the scene needs more lights.

        // ---- produced by EnvironmentSystem (the probes by ReflectionProbeSystem, before it) ----
        // The scene's image based lighting, bound by MeshDrawer::BeginPass at SRV_EnvSpecular / SRV_EnvBrdfLut / SRV_EnvSky / CB_Environment.
        // 'constants' and 'brdfLut' are valid every frame; 'specular' and 'sky' are null while the scene has no environment (the
        // constants then say so, and the shaders use the flat ambient colour).
        struct IblResources
        {
            RHI::IBuffer*  constants = nullptr;
            RHI::ITexture* specular  = nullptr;
            RHI::ITexture* sky       = nullptr;
            RHI::ITexture* brdfLut   = nullptr;
            RHI::ITexture* skyNoise  = nullptr;       // where the clouds of a procedural sky are; null without one
            RHI::ITexture* skyBillows = nullptr;      // ... and the puffs they are made of
            bool           clouds = false;            // there are some
            // the Reflection probes this view sees (ReflectionProbeSystem); none, and all null, in a scene without
            uint32_t       probeCount = 0;
            uint32_t       probeMips  = 0;
            RHI::IBuffer*  probes     = nullptr;      // StructuredBuffer<ReflectionProbe>, in the order they count
            RHI::ITexture* probeCubes = nullptr;
            RHI::ITexture* probeLight = nullptr;
            float          highlightWidth = 0.0f;     // EnvironmentConstants::highlightWidth
        } ibl;

        // ---- produced by ParticleExtraction (after SceneExtraction: it needs the same camera) ----
        ParticleBatch particles;                    // the living, visible particles of every emitter, drawn by ParticlePass

        // ---- produced by passes, besides their pictures ----
        bool smoothed = false;                      // TemporalPass mixed this picture with earlier ones (TonemapPass then sharpens)
        RenderStatistics stats;

        void BeginFrame(float dt, float total, float world)
        {
            ++frameIndex;
            deltaTime = dt;
            totalTime = total;
            worldTime = world;
            scene.Clear();
            batches.Clear();
            particles.Clear();
            shadows.Clear();
            instanceBuffer = nullptr;
            instanceCount = 0;
            lightBuffer = nullptr;
            localLightBuffer = nullptr;
            clusterBuffer = nullptr;
            clusterRangeBuffer = nullptr;
            lightIndexBuffer = nullptr;
            ibl = {};
            pictures.Drop(~0u);
            sceneSize = outputSize = {};
            smoothed = false;
            exposureState = nullptr;
            temporal = nullptr;
            jitter = { 0.0f, 0.0f };
            textureBias = 0.0f;
            stats.Reset();
        }
    };
}
