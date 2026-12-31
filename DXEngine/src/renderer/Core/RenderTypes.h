#pragma once
#include "scene/scatter/ScatterThing.h"
#include "AntiAliasing.h"
#include "ToneMapping.h"
#include "renderer/ConstantBufferTypes.h"
#include "scene/SceneEnvironment.h"   // SceneFog: plain data
#include <DirectXCollision.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_set>

namespace DXEngine
{
    class Mesh;
    class Material;
    struct RippleDraw;
    struct WaveDraw;
    struct ImpostorDraw;
    namespace RHI { class ITexture; }

    // What a draw of the GPU terrain needs besides its mesh (the patch) and material: the ground as images and the numbers that place the
    // patches' vertices (TerrainPatch.vs.hlsl). The extraction makes one per terrain per view; non-owning, valid while the view is drawn.
    struct TerrainPatchDraw
    {
        RHI::ITexture* heights = nullptr;       // bound to the vertex stage (SRV_TerrainHeights)
        RHI::ITexture* holes = nullptr;         // bound to the pixel stage (SRV_TerrainHoles); null = no hole
        // what the vertex stage displaces the ground with (only read when a layer displaces): the paint weights and the layer array
        RHI::ITexture* splat0 = nullptr;        // SRV_DisplaceSplat0
        RHI::ITexture* splat1 = nullptr;        // SRV_DisplaceSplat1
        RHI::ITexture* layers = nullptr;        // SRV_DisplaceLayers
        RHI::ITexture* mix = nullptr;           // SRV_TerrainMix (both stages): the biome mix; null = the terrain's own biome everywhere
        TerrainPatchConstants constants;        // b11
    };

    // ------------------------------------------------------------------
    // Highlighting: an editor marks entities (its selection, what the cursor is over) and the renderer draws an outline around their
    // meshes (SelectionOutlinePass). The stronger style wins where two meet: Primary over Selected over Hover.
    // ------------------------------------------------------------------
    enum class HighlightStyle : uint8_t { None = 0, Hover = 1, Selected = 2, Primary = 3 };

    // Entities a view leaves out: an editor's "hidden in the editor" (the hierarchy's eye), as entt::entity integers. They draw
    // nothing in that view: no mesh, no shadow, no light, no particles. Other views (the game) still see them.
    using HiddenSet = std::unordered_set<uint32_t>;

    struct Highlight
    {
        uint32_t       entity = 0xFFFFFFFFu;        // the entt::entity, as an integer (the renderer reads a scene; it marks nothing in it)
        HighlightStyle style  = HighlightStyle::Selected;
    };

    // One scattered thing to outline: it is no entity of its own.
    struct HighlightedThing
    {
        uint32_t       scatter = 0xFFFFFFFFu;       // the entity that has the ScatterComponent
        ScatterThing   thing;
        HighlightStyle style = HighlightStyle::Selected;
    };

    // Lines in the world that a view draws over its finished picture (LinesPass): an editor's collision shapes. Pairs of points; one set
    // drawn in many places is drawn in one go, so share it. The points must not change once they were handed over.
    struct DrawnLines
    {
        std::shared_ptr<const std::vector<DirectX::XMFLOAT3>> points;
        DirectX::XMFLOAT4X4 world;
        DirectX::XMFLOAT4 colour{ 1.0f, 1.0f, 1.0f, 1.0f };      // display colour (sRGB, 0..1); much fainter where something is in front
    };

    // Something over a view's finished picture: a fade, a loading picture (CoverPass). Colours are display colours (sRGB, 0..1), not exposed or
    // tone mapped.
    struct ScreenCover
    {
        float amount = 0.0f;                            // 0 = none (and it costs nothing), 1 = nothing of the scene is seen
        float colour[3] = { 0.0f, 0.0f, 0.0f };
        std::shared_ptr<RHI::ITexture> picture;         // over the colour, as large as fits without being cut; loaded as data, not as sRGB. Null: none
    };

    // How the outline looks. Colours are display colours (sRGB, 0..1), drawn over the finished picture.
    struct OutlineSettings
    {
        float primary[3]  = { 1.0f, 0.62f, 0.10f };   // the entity the Inspector shows
        float selected[3] = { 1.0f, 0.80f, 0.45f };   // the rest of the selection
        float hover[3]    = { 0.85f, 0.90f, 1.0f };   // under the cursor
        float width       = 2.0f;                      // pixels
        float hiddenAlpha = 0.35f;                     // the outline where the mesh is behind something
                                                       // (nothing is drawn over the mesh itself: its colours stay true)
    };

    // ------------------------------------------------------------------
    // DrawItem: ONE fully-resolved draw call, drawing `instanceCount` copies of the same mesh + material.
    // SceneExtraction builds these; passes only consume them.
    // Rule: a pass never touches a world matrix, never resolves a material override,
    // never decides "is this transparent?". All of that is already decided here.
    //
    // The world matrices are NOT here: they live in BatchQueue::instances, in the order the vertex shader reads them
    // (instances[firstInstance .. firstInstance + instanceCount)). One fact, one place.
    // ------------------------------------------------------------------
    struct DrawItem
    {
        std::shared_ptr<Mesh>     mesh;
        std::shared_ptr<Material> material;      // already resolved: override ?? model's material
        uint32_t                  submeshIndex = 0;
        uint32_t                  lod = 0;       // the mesh's level of detail to draw (MeshResource::GetIndexRange)
        HighlightStyle            highlight = HighlightStyle::None;   // only in BatchQueue::highlighted

        uint32_t firstInstance = 0;              // index into BatchQueue::instances
        uint32_t instanceCount = 1;              // > 1 only for opaque, static (not skinned) draws that are identical in
                                                 // mesh, submesh, material and receivesShadows

        // Where it is, in the world: only in BatchQueue::transparent (SeeThrough). Not known: everywhere.
        DirectX::BoundingBox bounds{ { 0.0f, 0.0f, 0.0f }, { 1.0e6f, 1.0e6f, 1.0e6f } };

        // Non-owning. Points into the scene's Animator component, valid for the frame.
        const std::vector<DirectX::XMFLOAT4X4>* boneMatrices       = nullptr;
        const std::vector<DirectX::XMFLOAT4X4>* previousBones      = nullptr;   // only in BatchQueue::moved: the pose of the picture before

        float distanceToCamera = 0.0f;           // used for sorting only; the NEAREST instance for an instanced draw
        bool  receivesShadows  = true;           // MeshRendererComponent::receivesShadows: skips the shadow lookup when false
        bool  depthPrepassed   = false;          // written by DepthPrepass when it drew this item: the forward pass then only
                                                 // shades the pixels that stayed visible (depth test LessEqual, no depth write)
        bool  noDepthPrepass   = false;          // set by the extraction: the pre-pass leaves it out (scattered plants: many small instances cost
                                                 // their vertices twice and hide little; drawn with the usual depth test instead)
        // The GPU terrain: every instance is one quadtree node of the patch (its matrix carries the node), placed by this. Null for everything else.
        const TerrainPatchDraw* terrainPatch = nullptr;
        // Water with a WaterRipplesComponent: the rings on it (renderer/Systems/RippleGpu.h). Null for everything else, which has its shader without them.
        const RippleDraw* ripples = nullptr;
        // A lake or a sea with a WaterWavesComponent: its waves (renderer/Systems/WavesGpu.h), and every instance is one node of its grid. Null for everything else.
        const WaveDraw* waves = nullptr;
        // Things far away, drawn as pictures of themselves (renderer/Impostors). Null for everything else.
        const ImpostorDraw* impostor = nullptr;
        // Between mesh and picture: how much of the picture there is already is in every instance's matrix (_14), and the mesh leaves those pixels out.
        bool  givesWay = false;

        bool IsSkinned()   const { return boneMatrices && !boneMatrices->empty(); }
    };

    // ------------------------------------------------------------------
    // BatchQueue: three lists, one per forward pass, plus the world matrix of every instance they draw.
    // ------------------------------------------------------------------
    struct BatchQueue
    {
        std::vector<DrawItem> background;   // skyboxes: drawn first, no sorting, one instance each
        std::vector<DrawItem> opaque;       // sorted by state (material, mesh, submesh), near-to-far inside; identical draws merged
        std::vector<DrawItem> transparent;  // blended things, glass and water, far to near (SeeThrough::Before), one instance each (merging would break the order)
        std::vector<DrawItem> highlighted;  // the meshes of highlighted entities, again (SelectionOutlinePass draws them into its mask),
                                            // one instance each, weakest style first so the strongest is written last
        std::vector<DrawItem> moved;        // the opaque meshes of entities that moved since this view's last picture, again (MotionPass): one
                                            // object each, but TWO matrices (where it is, where it was). Empty without temporal anti-aliasing
        std::vector<InstanceGPU> instances; // uploaded as-is to the scene instance buffer (InstanceSystem)

        // clear() keeps vector capacity -> no per-frame heap allocation after warm-up
        void Clear() { background.clear(); opaque.clear(); transparent.clear(); highlighted.clear(); moved.clear(); instances.clear(); }

        // Objects drawn by a list (a DrawItem is a draw, not an object).
        static uint32_t CountInstances(const std::vector<DrawItem>& list)
        {
            uint32_t n = 0;
            for (const DrawItem& d : list) n += d.instanceCount;
            return n;
        }
    };

    // An opaque object that casts shadows. Unlike a DrawItem it is ONE object with its own matrix: which casters share
    // a draw depends on the view (culling), so ShadowPlanner groups them per view (ShadowView::draws).
    // Mesh and material are NON-OWNING (like boneMatrices): the scene keeps them alive for the frame, and a thousand
    // casters then cost no reference-count traffic.
    struct ShadowCaster
    {
        Mesh*                     mesh = nullptr;
        Material*                 material = nullptr;   // its cull mode, and, for a cut-out, its picture (see CutoutMaterial)
        uint32_t                  submeshIndex = 0;
        uint32_t                  lod = 0;              // level of detail (a shadow is drawn coarser than the object)
        float                     lodScale = 0.0f;      // how big it stands in the world (1 = as made): a view may draw it coarser still. 0: never
        DirectX::XMFLOAT4X4       world;         // NOT transposed
        const std::vector<DirectX::XMFLOAT4X4>* boneMatrices = nullptr;   // non-owning, valid for the frame

        // A GROUP of casters (a Scatter: one part of one model over one tile): it stands for these matrices, in the space of
        // 'world' (what they stand on), each drawn at [partLocal *] matrix * world ('partLocal' only when 'partMoved'). Non-owning, valid for
        // the frame. Null: one caster, drawn at 'world'. A group is culled as a whole against each shadow view, by its tile's bounds,
        // so a ground full of plants costs per tile, not per plant.
        const std::vector<DirectX::XMFLOAT4X4>* instances = nullptr;
        DirectX::XMFLOAT4X4       partLocal;
        bool                      partMoved = false;
        float                     instanceRadius = 0.0f;   // a group's: the world radius around each instance's position that holds it
        const TerrainPatchDraw*   terrainPatch = nullptr; // the GPU terrain (one caster per quadtree node): see DrawItem::terrainPatch

        bool IsSkinned() const { return boneMatrices && !boneMatrices->empty(); }
        uint32_t InstanceCount() const { return instances ? static_cast<uint32_t>(instances->size()) : 1u; }
        // The world matrix of instance i (0 for a single caster)
        DirectX::XMFLOAT4X4 InstanceWorld(uint32_t i) const;

        // The material when this caster is a CUT-OUT (RenderState::alphaTest), else null. A cut-out casts the shadow of its
        // picture, so two cut-outs are the same draw only when they share the material (the texture and the alpha are in it).
        const Material* CutoutMaterial() const;
    };

    // ------------------------------------------------------------------
    // RenderEnvironment: scene-wide shading settings that are not lights (what LightManager used to hold
    // next to the lights). Lights themselves are LightComponents in the Scene.
    // ------------------------------------------------------------------
    // How a pixel finds the lights that reach it.
    enum class LightCullingMode : uint32_t
    {
        None             = 0,   // every pixel loops over ALL local lights (the reference; slow with many lights)
        Clustered        = 1,   // every pixel loops over the lights of its cluster only (the default)
        ClusterHeatmap   = 2,   // clustered, and the screen shows lights per cluster: blue = few, red = many (debug view)
    };

    // ------------------------------------------------------------------
    // Shadow tuning. Lives in RenderEnvironment so a game (or the editor) can change it every frame; the planner
    // reads a copy, nothing caches it. Resolutions are rounded DOWN to a power of two (the atlas allocator needs it).
    // ------------------------------------------------------------------
    struct ShadowSettings
    {
        bool     enabled = true;

        // ---- the atlas: ONE depth texture holds every shadow view as a tile ----
        uint32_t atlasSize         = 4096;   // 4096^2 * 4 bytes = 64 MB. 2048 = 16 MB for weak GPUs.
        uint32_t minTileResolution = 128;    // a view is never squeezed below this; it is dropped instead

        // ---- directional light: cascaded shadow maps ----
        uint32_t cascadeCount        = 4;       // 1..4
        uint32_t cascadeResolution   = 1024;    // one tile per cascade
        float    maxDistance         = 100.0f;  // shadows end here (view-space depth); capped by the camera far plane
        float    cascadeLambda       = 0.75f;   // 0 = even splits, 1 = logarithmic splits
        float    fadeFraction        = 0.10f;   // the last 10% of the last cascade fade out instead of popping
        uint32_t maxShadowedDirectional = 1;    // every directional light with shadows costs cascadeCount tiles

        // ---- local lights: the most important ones get shadows, the rest stay unshadowed ----
        uint32_t maxShadowedLocalLights = 8;
        uint32_t spotResolution         = 1024; // the biggest tile a spot light gets (smaller when far away)
        uint32_t pointFaceResolution    = 512;  // ... and a point light's six faces

        // ---- quality / bias (all in TEXELS, so they stay right when the resolution changes) ----
        uint32_t pcfRadius       = 1;      // 0 = hard edge, 1 = 3x3 taps, 2 = 5x5, 3 = 7x7 (each tap is itself a 2x2 PCF)
        bool     softenWithDistance = true; // the sun's shadows: sharp where a thing stands, softer the further it is (LightComponent::sourceAngleDegrees)
        float    normalBias      = 1.5f;   // receiver is pushed this many texels along its normal before the lookup
        float    constantBias    = 2.0f;   // extra depth bias in texels (directional); scaled for perspective views
        int32_t  rasterDepthBias = 100;    // D3D11 DepthBias of the shadow pass (depth-buffer units)
        float    rasterSlopeBias = 2.0f;   // D3D11 SlopeScaledDepthBias of the shadow pass
        float    casterExtent    = 150.0f; // how far TOWARD the light a directional view still sees casters

        bool     snapToTexels = true;      // round cascade positions to whole texels: no shimmering when the camera moves
    };

    // How surfaces are lit, beyond the lights themselves (the Renderer panel's "Shading"). Not saved with a scene: like the shadow
    // settings it is the renderer's quality, not the scene's look.
    enum class DiffuseModel : uint32_t
    {
        Lambert = 0,   // the same everywhere, whatever the angle: cheap and the usual choice
        Burley  = 1,   // Disney's: rough surfaces light up a little at grazing angles, smooth ones darken at the rim
    };

    struct ShadingSettings
    {
        // Geometric specular anti-aliasing (Tokuyoshi & Kaplanyan 2019, as Filament does it): where the normal changes a lot inside one
        // pixel (a bumpy normal map far away, a thin edge) the highlight is widened instead of sparkling from frame to frame.
        bool  specularAntiAliasing = true;
        float specularAAVariance  = 0.15f;  // how strongly; 0.1-0.3
        float specularAAThreshold = 0.2f;   // the most roughness it may add (as alpha^2)
        DiffuseModel diffuse = DiffuseModel::Lambert;
        // Water mirrors what the picture shows of its banks: how many steps it looks for it. More find thin things; 0 = the sky and the reflection probes only
        // (the default: it is a good part of what a lake costs). 8 is a good start.
        int   waterMirrorSteps = 0;
    };

    struct RenderEnvironment
    {
        DirectX::XMFLOAT3 ambientColor{ 0.2f, 0.25f, 0.3f };
        float ambientIntensity = 0.1f;
        float iblIntensity        = 1.0f;    // the environment's light on surfaces (diffuse and reflections); 1 = neutral
        float reflectionIntensity = 1.0f;    // times iblIntensity, reflections only
        float skyIntensity        = 1.0f;    // the sky dome as drawn, independent of the lighting
        // The scene is drawn as linear HDR light; the last pass of every picture turns it into what the screen shows:
        // light * 2^exposureEV, then the tone mapping curve, then the display encoding (gamma 2.2 = the exact sRGB curve).
        ToneMapper toneMapper  = ToneMapper::ACESFilmic;
        float exposureEV       = 0.0f;       // in stops: +1 doubles the light
        SceneAutoExposure autoExposure;      // finds the rest by itself (ExposurePass); off by default
        float gamma            = 2.2f;
        SceneFog fog;                        // distance / height fog; off by default
        DirectX::XMFLOAT2 cloudDrift{ 0.0f, 0.0f };   // the way the procedural sky's clouds go, m/s (world xz)
        int   cloudScale = 2;                // they are drawn this many times smaller than the picture (CloudPass); 1 = as sharp as it
        float cloudShadows = 0.0f;           // 0..1: how dark the shadows of single clouds are on the ground
        SceneAmbientOcclusion ambientOcclusion; // things that touch darken each other (AmbientOcclusionPass)
        SceneBloom bloom;                    // the glow around bright light (BloomPass + TonemapPass)
        SceneColorGrading grading;           // white balance, contrast, saturation, vignette, grain (TonemapPass)
        ShadingSettings shading;             // specular anti-aliasing, the diffuse model
        AntiAliasingSettings antiAliasing;   // the edges (TemporalPass, FxaaPass)
        LightCullingMode lightCulling = LightCullingMode::Clustered;
        // Draw the opaque geometry once, depth only, before shading it: the expensive lit pixel shader then runs once per
        // visible pixel instead of once per covering triangle. Costs a second vertex pass, so it pays off in scenes with
        // overdraw and many lights (the default); a trivial scene may prefer it off.
        bool             depthPrepass = true;
        ShadowSettings   shadows;
    };

    // One statistics struct for the whole renderer (replaces 3 overlapping ones).
    struct RenderStatistics
    {
        uint32_t objectsSubmitted   = 0;
        uint32_t objectsCulled      = 0;
        uint32_t drawCalls          = 0;
        uint32_t instancesDrawn     = 0;   // objects the scene passes drew (drawCalls count draws, an instanced draw is many objects)
        uint32_t instancedDraws     = 0;   // scene draws that drew more than one object
        uint32_t instancesDropped   = 0;   // instances over kMaxInstances that were not uploaded (0 in a healthy scene)
        uint32_t trianglesRendered  = 0;
        uint32_t pipelineChanges    = 0;
        uint32_t materialChanges    = 0;
        uint32_t directionalLights  = 0;   // written by LightSystem
        uint32_t localLights        = 0;   // point + spot lights uploaded this frame
        uint32_t lightsDropped      = 0;   // local lights over the limit (0 in a healthy scene)
        uint32_t clusterAssignments = 0;   // (light, cluster) pairs this frame; 0 when clustering is off
        uint32_t clusterMaxLights   = 0;   // the most lights any cluster holds = the worst a pixel loops over
        uint32_t clusterDropped     = 0;   // pairs lost because the cluster index list was full (0 in a healthy scene)
        uint32_t shadowedDirectional = 0;  // directional lights that got cascades              (written by ShadowSystem)
        uint32_t shadowedLocal       = 0;  // point + spot lights that got shadow tiles
        uint32_t shadowLightsDropped = 0;  // lights that wanted shadows but were over budget / did not fit the atlas
        uint32_t shadowViews         = 0;  // depth renders this frame (cascades + spot views + point faces)
        uint32_t shadowCasterDraws   = 0;  // draw calls of the shadow pass                    (written by ShadowPass)
        uint32_t shadowCasterInstances = 0;// casters those draws drew (one caster is drawn once per view that sees it)
        uint32_t depthPrepassDraws   = 0;  // draw calls of the depth pre-pass                 (written by DepthPrepass)
        uint32_t particleEmitters    = 0;  // emitters that had something to draw               (written by ParticleExtraction)
        uint32_t particlesDrawn      = 0;  // particles sent to the GPU (one quad each)
        uint32_t particlesDropped    = 0;  // particles over kMaxParticleInstances that were not drawn (0 in a healthy scene)
        uint32_t objectsCoarser      = 0;  // objects drawn from a coarser level of detail than their own   (written by SceneExtraction)
        uint32_t objectsTooSmall     = 0;  // objects not drawn because they cover less of the screen than ExtractionConfig::minScreenSize
        uint32_t impostorsDrawn      = 0;  // scattered things drawn as pictures of themselves (renderer/Impostors)  (written by SceneExtraction)
        uint32_t impostorViews       = 0;  // pictures of them taken for this one                                  (written by ImpostorSystem)
        uint32_t shadersAwaited      = 0;  // draws made with a shader that stands in, or left out: the right one is still being made (ShaderCache::Unanswered)
        uint32_t terrainPatches      = 0;  // GPU terrain: quadtree nodes drawn (each a 32 x 32 patch)          (written by SceneExtraction)

        void Reset() { *this = RenderStatistics{}; }

        std::string ToString() const
        {
            std::ostringstream oss;
            oss << "Renderer stats:\n"
                << "  submitted " << objectsSubmitted << ", culled " << objectsCulled << "\n"
                << "  draw calls " << drawCalls << " (" << instancesDrawn << " objects, " << instancedDraws << " instanced)"
                << ", triangles " << trianglesRendered << "\n"
                << "  pipeline changes " << pipelineChanges
                << ", material changes " << materialChanges << "\n";
            if (instancesDropped)
                oss << "  " << instancesDropped << " instances DROPPED: over the instance limit\n";
            if (depthPrepassDraws)
                oss << "  depth pre-pass: " << depthPrepassDraws << " draws\n";
            if (impostorsDrawn)
                oss << "  impostors: " << impostorsDrawn << " things drawn as pictures\n";
            if (terrainPatches)
                oss << "  GPU terrain: " << terrainPatches << " patches\n";
            if (shadersAwaited)
                oss << "  " << shadersAwaited << " draws wait for a shader that is being made\n";
            if (particleEmitters || particlesDropped)
            {
                oss << "  particles: " << particlesDrawn << " in " << particleEmitters << " emitters";
                if (particlesDropped) oss << " (" << particlesDropped << " DROPPED: over the particle limit)";
                oss << "\n";
            }
            oss
                << "  lights: " << directionalLights << " directional, " << localLights << " local";
            if (lightsDropped) oss << " (" << lightsDropped << " DROPPED: over the limit)";
            oss << "\n";
            if (shadowViews || shadowLightsDropped)
            {
                oss << "  shadows: " << shadowedDirectional << " directional, " << shadowedLocal << " local, "
                    << shadowViews << " views, " << shadowCasterDraws << " caster draws (" << shadowCasterInstances << " casters)";
                if (shadowLightsDropped) oss << " (" << shadowLightsDropped << " lights DROPPED: over budget / atlas full)";
                oss << "\n";
            }
            if (clusterAssignments)
            {
                oss << "  clusters: " << clusterAssignments << " light assignments, at most " << clusterMaxLights << " lights per cluster";
                if (clusterDropped) oss << " (" << clusterDropped << " DROPPED: cluster index list full)";
                oss << "\n";
            }
            return oss.str();
        }
    };
}
