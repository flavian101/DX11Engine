#pragma once
#include <DirectXMath.h>
#include <memory>
#include <vector>
#include <memory>
#include <array>
#include <cstddef>
#include <cstdint>

namespace DXEngine {

    // cbuffer TransformBuffer (b0) in common.hlsli. Everything in it is the same for every object of a PASS: MeshDrawer
    // uploads it once when a pass begins (the shadow pass: once per view), never per draw. The object's own matrix
    // comes from the instance buffer (InstanceGPU, SRV_Instances) and the per-draw values from DrawConstants (b9).
    // Matrices are uploaded TRANSPOSED (HLSL's default column-major cbuffer packing).
    struct FrameConstants
    {
        DirectX::XMMATRIX View;
        DirectX::XMMATRIX Projection;
        DirectX::XMMATRIX ViewProjection;   // View * Projection, computed once here instead of once per vertex shader invocation
        DirectX::XMFLOAT3 cameraPosition;
        float time;
    };
    static_assert(sizeof(FrameConstants) == 3 * 64 + 16, "FrameConstants must match cbuffer TransformBuffer in common.hlsli");

    // cbuffer DrawBuffer (b9) in common.hlsli: the only thing uploaded per draw call. 16 bytes.
    struct DrawConstants
    {
        uint32_t instanceBase;     // index in the instance buffer of this draw's first instance. SV_InstanceID starts at 0
                                   // for every draw (StartInstanceLocation is NOT added to it), so the shader adds this itself.
        float receiveShadows;      // 1 = this draw looks the shadow maps up, 0 = it does not (MeshRendererComponent::receivesShadows)
        float padding[2];
    };
    static_assert(sizeof(DrawConstants) == 16, "DrawConstants must match cbuffer DrawBuffer in common.hlsli");

    // b11, per terrain draw of the GPU terrain (TerrainPatch.vs.hlsl): what places the patches' vertices besides the node itself (which is
    // in the instance's matrix). Mirrored by cbuffer TerrainPatchBuffer in common.hlsli.
    struct TerrainPatchConstants
    {
        DirectX::XMFLOAT3 eye{ 0.0f, 0.0f, 0.0f };   // the camera the level of detail is chosen for, in the terrain's own space (metres)
        float firstRange = 64.0f;                    // TerrainQuadtree::Settings, sanitized
        float spacing = 1.0f;                        // metres between the quadtree's GRID points (TerrainQuadtree::Spacing)
        float morphFraction = 0.3f;
        float levels = 1.0f;                         // TerrainQuadtree::Levels(): the biggest level never slides
        float uvRepeat = 1.0f;                       // TerrainSettings::uvRepeat: the texture coordinate is (column, row) / (size - 1) * this

        // the layers' displacement (TerrainLayer::displacement): the vertex shader reads the paint weights and the layers' height maps
        float perSample = 1.0f;                      // grid points per sample: 2^TerrainQuadtree::Fine()
        float heightBlend = 0.0f;                    // TerrainComponent::heightBlend
        float heightMask = 0.0f;                     // bit i: layer i's slice of the layer array has a height map
        float layerSlices = 0.0f;                    // slices in the layer array (0 = none bound)
        DirectX::XMFLOAT4 displaceA{ 0, 0, 0, 0 };   // metres black to white, layers 0..3 (all 0 = no displacement)
        DirectX::XMFLOAT4 displaceB{ 0, 0, 0, 0 };   // layers 4..7
        DirectX::XMFLOAT4 tileA{ 4, 4, 4, 4 };       // metres per repeat, layers 0..3
        DirectX::XMFLOAT4 tileB{ 4, 4, 4, 4 };
        float layerTexels = 0.0f;                    // pixels across a slice of the layer array
        float splats = 0.0f;                         // paint weight images bound (0, 1 or 2)
        float cliffRock = 0.0f, cliffLedge = 0.0f;   // CliffSettings: the layer of the rock and of what lies on its ledges (TerrainCliff.vs.hlsl)

        // biome blending (TerrainBlend): the other biomes' layers, sets 1..3 (set 0 is the terrain's own: the numbers above and the
        // material's). Read by both stages: the pixel shader draws them, the vertex shader displaces by them.
        DirectX::XMFLOAT4 blend{ 0, 0, 0, 0 };       // x blend sets (0..3), y 1 = the mix image is bound (SRV_TerrainMix), z 1 = a set displaces
        DirectX::XMFLOAT4 setInfo[3]{};              // per set: x colour images, y surface images, z height maps (bit i = its layer i), w its first slice
        DirectX::XMFLOAT4 setLayers{ 0, 0, 0, 0 };   // xyz: per set, how many of its layers have slices in the layer arrays (0 = flat colours)
        DirectX::XMFLOAT4 setTile[6]{};              // set s (0..2): [2s] metres per repeat of its layers 0..3, [2s + 1] of 4..7
        DirectX::XMFLOAT4 setDisplace[6]{};          // the same for the displacement, metres black to white
        DirectX::XMFLOAT4 setColor[24]{};            // set s, layer i: [8s + i] rgb its flat colour (LINEAR), a its roughness
    };
    static_assert(sizeof(TerrainPatchConstants) == 784, "TerrainPatchConstants must match cbuffer TerrainPatchBuffer in common.hlsli");
    static_assert(offsetof(TerrainPatchConstants, blend) == 128 && offsetof(TerrainPatchConstants, setColor) == 400,
                  "TerrainPatchConstants layout changed: cbuffer TerrainPatchBuffer in common.hlsli must change with it");

    // b11, per draw of things far away that are drawn as pictures of themselves (ImpostorSystem): where the thing is in its pictures. MIRRORED by
    // cbuffer ImpostorData in impostor.hlsli.
    struct ImpostorConstants
    {
        DirectX::XMFLOAT3 centre{ 0, 0, 0 };         // of the upright cylinder it stands in, in its own space
        float radius = 0.0f;
        float halfHeight = 0.0f;
        float reach = 1.0f;                          // the depth in the pictures: this far from the middle, to both sides
        float side = 1.0f;                           // views along a side of a sheet
        float pixels = 1.0f;                         // along a side of a view
        float margin = 1.0f;
        float mips = 1.0f;
        float padding[2]{};
        DirectX::XMFLOAT4 tint{ 0, 0, 0, 0 };        // a 1: this colour in place of its own
    };
    static_assert(sizeof(ImpostorConstants) == 64, "ImpostorConstants must match cbuffer ImpostorData in impostor.hlsli");

    // Constant buffer b6 (CB_Post_Process) while ImpostorSystem averages a view into its place. MIRRORED by cbuffer ImpostorPackData in impostorpack.hlsli.
    struct ImpostorPackConstants
    {
        DirectX::XMFLOAT2 origin{ 0, 0 };
        float padding[2]{};
        DirectX::XMFLOAT4 surface{ 0, 0, 0, 0 };
    };
    static_assert(sizeof(ImpostorPackConstants) == 32, "ImpostorPackConstants must match the HLSL cbuffer");

    // b13, per draw of water with a WaterRipplesComponent (RippleGpu): where the window of rings lies in the world, metres. MIRRORED by cbuffer
    // WaterRipples in Water.ps.hlsl.
    struct WaterRipplesConstants
    {
        float left = 0.0f, front = 0.0f;             // its corner
        float perMetre = 0.0f;                       // 1 / its width; 0 = there are no rings
        float cells = 1.0f;                          // along a side: texels of SRV_WaterRipples
    };
    static_assert(sizeof(WaterRipplesConstants) == 16, "WaterRipplesConstants must match cbuffer WaterRipples in Water.ps.hlsl");

    // b11, per draw of a lake or a sea with a WaterWavesComponent (WavesGpu): its waves as they are now, and the grid that shows them. MIRRORED by
    // cbuffer WaterWaves in waterwaves.hlsli, which says what each is.
    struct WaterWavesConstants
    {
        DirectX::XMFLOAT4 trains[8]{};
        DirectX::XMFLOAT4 shapes[8]{};
        DirectX::XMFLOAT4 squeeze[8]{};
        DirectX::XMFLOAT3 eye{ 0.0f, 0.0f, 0.0f };
        float level = 0.0f;
        DirectX::XMFLOAT2 corner{ 0.0f, 0.0f };
        float spacing = 1.0f;
        float firstRange = 128.0f;
        DirectX::XMFLOAT2 last{ 0.0f, 0.0f };
        float levels = 1.0f;
        float highest = 1.0f;
        DirectX::XMFLOAT4 bed{ 0.0f, 0.0f, 1.0f, 0.0f };
        DirectX::XMFLOAT2 wind{ 1.0f, 0.0f };
        float ripples = 1.0f;
        float longUntil = 1.0f;
    };
    static_assert(sizeof(WaterWavesConstants) == 464, "WaterWavesConstants must match cbuffer WaterWaves in waterwaves.hlsli");

    // One element of the instance buffer (SRV_Instances): the world matrix of one drawn object. 64 bytes.
    // MIRRORED by InstanceData in common.hlsli, which reads it as four float4 ROWS, exactly like ShadowViewGPU: the matrix
    // is NOT transposed, so nothing depends on HLSL's matrix packing rule. A draw of N instances reads N consecutive elements.
    struct InstanceGPU
    {
        DirectX::XMFLOAT4X4 world;
    };
    static_assert(sizeof(InstanceGPU) == 64, "InstanceGPU must match InstanceData in common.hlsli");

    // The instance buffers (one for the scene passes, one for the shadow views) grow in powers of two and never
    // shrink, like the light buffers. kMaxInstances (64 MB) is a safety net, not a design limit: instances past it are
    // not uploaded and MeshDrawer skips the draws that would read them.
    inline constexpr uint32_t kMinInstanceCapacity = 1024;
    inline constexpr uint32_t kMaxInstances = 1u << 20;
    inline uint32_t InstanceBufferCapacityFor(uint32_t count)
    {
        uint32_t capacity = kMinInstanceCapacity;
        while (capacity < count && capacity < kMaxInstances)
            capacity *= 2;
        return capacity;
    }

    // Clamps a draw's instance range [first, first + count) to the `valid` elements that were uploaded; 0 = draw nothing.
    inline uint32_t ClipInstanceCount(uint32_t first, uint32_t count, uint32_t valid)
    {
        if (first >= valid) return 0;
        const uint32_t room = valid - first;
        return count < room ? count : room;
    }

    struct BoneMatrixBuffer
    {
        DirectX::XMFLOAT4X4 boneMatrices[128];
    };

    /// <summary>
    /// /Light Buffers
    /// </summary>
    // 64 bytes (four 16-byte rows). MIRRORED by DirectionalLight in common.hlsli.
    //
    // The cascade matrices used to live here (4 x 64 bytes per light, never filled). They now live in ONE structured
    // buffer with every other shadow view (ShadowViewGPU), so a directional light only says WHERE its cascades start.
    //   shadowViewIndex  index of cascade 0 in that buffer; the cascades follow each other. -1 = no shadow.
    //   cascadeSplits    view-space depth at the FAR edge of cascade 0..3 (unused entries repeat the last one)
    //   shadowParams     x = cascade count, y = depth where the fade-out of the last cascade starts,
    //                    z = shadow strength (0..1: how much of the light a shadow blocks)
    //   look             x = the source's size as the GGX roughness it adds (sin of its angular radius), y = specular scale,
    //                    z = metres a shadow's edge widens per metre from what throws it (tan of that angle; 0 = it does not)
    struct DirectionalLightGPU
    {
        DirectX::XMFLOAT3 direction;
        float intensity;
        DirectX::XMFLOAT3 color;
        int32_t shadowViewIndex;
        DirectX::XMFLOAT4 cascadeSplits;
        DirectX::XMFLOAT4 shadowParams;
        DirectX::XMFLOAT4 look;
    };
    static_assert(sizeof(DirectionalLightGPU) == 80, "DirectionalLightGPU must stay 80 bytes to match the HLSL struct");
    static_assert(offsetof(DirectionalLightGPU, shadowViewIndex) == 28 && offsetof(DirectionalLightGPU, cascadeSplits) == 32 &&
                  offsetof(DirectionalLightGPU, shadowParams) == 48 && offsetof(DirectionalLightGPU, look) == 64,
                  "DirectionalLightGPU offsets no longer match the HLSL struct");

    // ------------------------------------------------------------------
    // SHADOWS. Every shadow view (a directional cascade, a spot light's view, one face of a point light) is ONE element
    // of the structured buffer `shadowViews` (SRV_ShadowViews). 96 bytes, six rows. MIRRORED by ShadowView in common.hlsli.
    //
    //   row0..row3   the world -> light clip matrix, exactly as DirectXMath stores it (row vectors: clip = v * M).
    //                NOT transposed: the shader multiplies by the ROWS itself (r0*v.x + r1*v.y + r2*v.z + r3*v.w), so
    //                nothing depends on HLSL's matrix packing rule.
    //   atlasRect    this view's tile in the atlas, in UV units: xy = offset, zw = size
    //   params       x = normal offset in TEXELS, y = world size of one texel (perspective: at distance 1),
    //                z = constant depth bias in NDC depth, w = 0 orthographic (cascade) / 1 perspective (spot, point face)
    // ------------------------------------------------------------------
    struct ShadowViewGPU
    {
        DirectX::XMFLOAT4X4 viewProj;
        DirectX::XMFLOAT4   atlasRect;
        DirectX::XMFLOAT4   params;
    };
    static_assert(sizeof(ShadowViewGPU) == 96, "ShadowViewGPU must stay 96 bytes to match the HLSL struct");
    static_assert(offsetof(ShadowViewGPU, atlasRect) == 64 && offsetof(ShadowViewGPU, params) == 80, "ShadowViewGPU offsets changed");

    // Constant buffer b5. MIRRORED by cbuffer ShadowData in common.hlsli.
    struct ShadowConstants
    {
        float    atlasSize;        // in texels (square)
        float    invAtlasSize;
        uint32_t pcfRadius;
        uint32_t enabled;          // 0 = every lookup returns "lit" (shadows off)
    };
    static_assert(sizeof(ShadowConstants) == 16, "ShadowConstants must stay 16 bytes to match the HLSL cbuffer");

    // ------------------------------------------------------------------
    // LOCAL lights (point + spot): one element of the structured buffer `localLights` (SRV_Lights).
    //
    // 80 bytes, laid out in five 16-byte rows. THE HLSL STRUCT IN DXEngine/assets/shaders/common.hlsli MUST MATCH
    // FIELD FOR FIELD (structured buffers use plain C packing, so a float3 + float pair fills one row).
    // The size and every offset are checked below: change a field here and the build tells you.
    //
    //   color        linear RGB already multiplied by the intensity (the shader never needs them apart)
    //   direction    spot: the way the light points (unit); point: unused
    //   spotScale / spotOffset
    //                the spot cone as  saturate(cos(angle) * spotScale + spotOffset):  0 at the outer cone,
    //                1 at the inner cone, no division in the shader and no NaN when inner == outer
    //   shadowIndex  -1 = casts no shadow.  Spot: index of its one view in the shadow view buffer.  Point: index of its
    //                FIRST of six faces (+X -X +Y -Y +Z -Z, in this order: the shader picks the face from the direction).
    //   sourceRadius metres: the bulb's radius, widens the highlight on smooth surfaces (LightComponent::sourceRadius)
    //   specularScale / shadowStrength / falloff   LightComponent's, falloff = LightFalloff's value
    // ------------------------------------------------------------------
    enum GpuLightType : uint32_t
    {
        GpuLight_Directional = 0,   // lives in SceneLightData, not in the structured buffer
        GpuLight_Point       = 1,
        GpuLight_Spot        = 2,
    };

    struct LightGPU
    {
        DirectX::XMFLOAT3 position;
        float             range;          // distance where the light has fully faded

        DirectX::XMFLOAT3 color;
        uint32_t          type;           // GpuLightType

        DirectX::XMFLOAT3 direction;
        int32_t           shadowIndex;

        float             spotScale;
        float             spotOffset;
        float             sourceRadius;
        float             specularScale;

        float             shadowStrength;
        uint32_t          falloff;
        float             padding0;       // explicit: keeps the element at 80 bytes
        float             padding1;
    };
    static_assert(sizeof(LightGPU) == 80, "LightGPU must stay 80 bytes (5 x float4) to match the HLSL struct");
    static_assert(offsetof(LightGPU, position)    == 0  && offsetof(LightGPU, range)       == 12 &&
                  offsetof(LightGPU, color)       == 16 && offsetof(LightGPU, type)        == 28 &&
                  offsetof(LightGPU, direction)   == 32 && offsetof(LightGPU, shadowIndex) == 44 &&
                  offsetof(LightGPU, spotScale)   == 48 && offsetof(LightGPU, spotOffset)  == 52 &&
                  offsetof(LightGPU, sourceRadius) == 56 && offsetof(LightGPU, specularScale) == 60 &&
                  offsetof(LightGPU, shadowStrength) == 64 && offsetof(LightGPU, falloff) == 68,
                  "LightGPU field offsets no longer match the HLSL struct");

    // Constant buffer b3: the environment, the DIRECTIONAL lights, and how many local lights the structured buffer holds.
    // Directional lights stay here: there are only a few, every pixel needs all of them (nothing to cull), and the
    // shadow milestone attaches cascade matrices to them.
    struct SceneLightData
    {
        static constexpr uint32_t MAX_DIRECTIONAL_LIGHTS = 4;

        // Light counts
        uint32_t directionalLightCount;
        uint32_t localLightCount;     // valid elements of the local light buffer
        uint32_t padding[2];

        // Global lighting parameters
        DirectX::XMFLOAT3 ambientColor;
        float ambientIntensity;

        // IBL parameters. (Exposure and gamma are not here any more: the tone-mapping pass owns them, see ToneMapConstants.)
        float iblIntensity;
        float reflectionIntensity;    // times iblIntensity, for the reflections only
        float skyIntensity;           // the sky dome's brightness (not a lighting term)
        float waterMirrorSteps = 0.0f;   // how many steps water looks for its reflection of the picture (mirrored.hlsli); 0 = not at all

        // Shading quality (ShadingSettings, the Renderer panel)
        float    specularAAVariance;  // geometric specular anti-aliasing: how much the normal's change across a pixel widens the highlight (0 = off)
        float    specularAAThreshold; // the most roughness (squared, alpha^2) it may add
        uint32_t diffuseModel;        // DiffuseModel: 0 Lambert, 1 Burley
        float    padding3;

        // Light arrays
        std::array<DirectionalLightGPU, MAX_DIRECTIONAL_LIGHTS> directionalLights;
    };

    static_assert(sizeof(SceneLightData) == 4 * 16 + SceneLightData::MAX_DIRECTIONAL_LIGHTS * 80, "SceneLightData must match cbuffer SceneLightData in common.hlsli");

    // Constant buffer b6 (CB_Post_Process): what the tone-mapping pass needs. MIRRORED by cbuffer ToneMapData in Tonemap.ps.hlsl.
    // Every default (white balance 1, contrast 1, saturation 1, no vignette, no grain, no bloom) leaves the picture as it was.
    struct ToneMapConstants
    {
        float    exposureScale = 1.0f;      // 2^EV
        uint32_t toneMapper = 0;            // ToneMapper
        float    gamma = 2.2f;              // 2.2 = neutral
        float    time = 0.0f;               // seconds, moves the grain and the dither

        DirectX::XMFLOAT3 colorGain{ 1.0f, 1.0f, 1.0f };   // white balance x colour filter, per channel
        float    contrast = 1.0f;           // around middle grey, in log space

        float    saturation = 1.0f;
        float    vignette = 0.0f;           // 0..1
        float    vignetteSmoothness = 0.5f;
        float    grain = 0.0f;              // 0..1

        DirectX::XMFLOAT3 bloomTint{ 1.0f, 1.0f, 1.0f };
        float    bloomIntensity = 0.0f;     // 0 = no bloom (nothing is bound then)

        float    bloomAdditive = 0.0f;      // 1: the glow is added (a threshold is set); 0: mixed in, energy conserving
        float    aspect = 1.0f;             // output width / height (a round vignette)
        float    dither = 1.0f;             // 1: break up banding in the 8-bit output
        float    sharpness = 0.0f;          // 0..1: takes back what the temporal anti-aliasing softened; 0 = nothing
    };
    static_assert(sizeof(ToneMapConstants) == 80, "ToneMapConstants must stay 80 bytes to match the HLSL cbuffer");

    // Constant buffer b6 (CB_Post_Process) while BloomPass runs. MIRRORED by cbuffer BloomData in BloomDownsample.ps.hlsl / BloomUpsample.ps.hlsl.
    struct BloomConstants
    {
        DirectX::XMFLOAT2 sourceTexel;      // 1 / the size of the texture read
        DirectX::XMFLOAT2 targetTexel;      // 1 / the size of the texture written
        float threshold;                    // scene light (before exposure) below which nothing glows; 0 = none
        float knee;                         // the soft part of the threshold
        float scatter;                      // upsampling: how much the wider level counts against this one
        float prefilter;                    // 1 = the first downsample: threshold + firefly suppression
    };
    static_assert(sizeof(BloomConstants) == 32, "BloomConstants must stay 32 bytes to match the HLSL cbuffer");

    // Constant buffer b6 (CB_Post_Process) while ExposurePass draws. MIRRORED by cbuffer ExposureData in ExposureAdapt.ps.hlsl, which says what they are.
    struct ExposureConstants
    {
        float ignoreDarkest;
        float ignoreBrightest;
        float middle;
        float strength;
        float darken;
        float brighten;
        float towardBright;
        float towardDark;
    };
    static_assert(sizeof(ExposureConstants) == 32, "ExposureConstants must match cbuffer ExposureData");

    // Constant buffer b6 (CB_Post_Process) while MotionPass draws. MIRRORED by cbuffer MotionData in ShadowCaster.vs.hlsl. Transposed, not jittered.
    struct MotionConstants
    {
        DirectX::XMMATRIX currentViewProjection;
        DirectX::XMMATRIX previousViewProjection;
    };
    static_assert(sizeof(MotionConstants) == 128, "MotionConstants must match cbuffer MotionData");

    // Constant buffer b6 (CB_Post_Process) while TemporalPass draws. MIRRORED by cbuffer TemporalData in Temporal.ps.hlsl.
    struct TemporalConstants
    {
        DirectX::XMFLOAT4X4 reprojection;    // as rows, NOT transposed
        DirectX::XMFLOAT2 jitter;            // clip space
        DirectX::XMFLOAT2 pictureSize;
        float newWeight;
        float exposureScale;
        float objectsMoved;                  // 1 = SRV_Motion is bound
        float enough;                        // TemporalPass::Enough, only where the scene is drawn smaller
        float middleWeights[12];             // the first nine: 3 x 3 pixels, row by row (TemporalPass::MiddleWeights)
        DirectX::XMFLOAT2 sceneSize;
        DirectX::XMFLOAT2 padding;
    };
    static_assert(sizeof(TemporalConstants) == 160, "TemporalConstants must match cbuffer TemporalData");

    // Constant buffer b6 (CB_Post_Process) while PictureDepthPass runs. MIRRORED by cbuffer PictureDepthData in PictureDepth.ps.hlsl.
    struct PictureDepthConstants
    {
        DirectX::XMFLOAT2 toScene;           // the scene's size / the picture's
        DirectX::XMFLOAT2 moved;             // the jitter in the scene's pixels
    };
    static_assert(sizeof(PictureDepthConstants) == 16, "PictureDepthConstants must match cbuffer PictureDepthData");

    // Constant buffer b6 (CB_Post_Process) while AmbientOcclusionPass runs. MIRRORED by cbuffer AmbientOcclusionData in ambientocclusion.hlsli.
    struct AmbientOcclusionConstants
    {
        DirectX::XMFLOAT4 projection;        // the camera's _33, _34, _43, _44
        DirectX::XMFLOAT2 toView;            // 1 / _11, 1 / _22
        DirectX::XMFLOAT2 jitter;            // clip space
        DirectX::XMFLOAT2 fullSize;
        DirectX::XMFLOAT2 halfSize;
        DirectX::XMFLOAT2 pick;              // which of 2 x 2 pixels is looked at
        float radius;                        // metres
        float strength;
        float pixelsPerMetre;                // of the half size picture, one metre away
        float turn, shift;                   // of the pattern of directions
        float padding;
    };
    static_assert(sizeof(AmbientOcclusionConstants) == 80, "AmbientOcclusionConstants must match cbuffer AmbientOcclusionData");

    // Constant buffer b6 (CB_Post_Process) while SelectionOutlinePass draws its mask. MIRRORED by cbuffer MaskData in SelectionMask.ps.hlsl.
    // The mask is RGBA8: r = this pixel of a highlighted mesh is in front (depth tested), g = it is covered at all, b = the style / 3.
    struct HighlightMaskConstants
    {
        float visible;             // 1 for the depth tested draw, 0 for the one that sees through everything
        float style;               // HighlightStyle / 3
        float padding[2];
    };
    static_assert(sizeof(HighlightMaskConstants) == 16, "HighlightMaskConstants must match cbuffer MaskData");

    // Constant buffer b6 (CB_Post_Process) while LinesPass draws. MIRRORED by cbuffer LinesData in Lines.vs.hlsl.
    struct LinesConstants
    {
        uint32_t firstInstance;
        float alpha;               // times the colour's own
        float padding[2];
    };
    static_assert(sizeof(LinesConstants) == 16, "LinesConstants must match cbuffer LinesData");

    // Constant buffer b6 (CB_Post_Process) while CoverPass draws. MIRRORED by cbuffer CoverData in Cover.ps.hlsl.
    struct CoverConstants
    {
        float colour[3];
        float amount;
        float size[2];             // of the view, in pixels
        float picture[2];          // the picture's size; 0 = none
    };
    static_assert(sizeof(CoverConstants) == 32, "CoverConstants must match cbuffer CoverData");

    // Constant buffer b6 (CB_Post_Process) while ScreenPass draws. MIRRORED by cbuffer ScreenData in Screen.hlsli.
    struct ScreenConstants
    {
        float view[2];                       // pixels
        float atlas[2];                      // of the letters drawn, pixels
        uint32_t first;                      // rectangle
        float padding[3];
    };
    static_assert(sizeof(ScreenConstants) == 32, "ScreenConstants must match cbuffer ScreenData");

    // One element of SRV_LineInstances. MIRRORED by struct LineInstance in Lines.vs.hlsl (the world matrix as rows, like InstanceData).
    struct LineInstance
    {
        DirectX::XMFLOAT4X4 world;
        DirectX::XMFLOAT4 colour;
    };
    static_assert(sizeof(LineInstance) == 80, "LineInstance must match the HLSL struct");

    // Constant buffer b6 (CB_Post_Process) while SelectionOutlinePass draws the outline. MIRRORED by cbuffer OutlineData in
    // SelectionOutline.ps.hlsl. Colours are display colours, alpha = how strongly they are laid over the picture.
    struct OutlineConstants
    {
        DirectX::XMFLOAT4 colours[4];   // by style: [0] unused, Hover, Selected, Primary
        float width;                    // pixels
        float hiddenAlpha;              // the outline of what is behind something
        float padding[2];
    };
    static_assert(sizeof(OutlineConstants) == 80, "OutlineConstants must match cbuffer OutlineData");

    // Constant buffer b8 (CB_Environment): the scene's image based lighting. MIRRORED by cbuffer EnvironmentData in common.hlsli.
    struct EnvironmentConstants
    {
        DirectX::XMFLOAT4 sh[9];       // diffuse lighting as spherical harmonics, folded for the shader (EnvBake::PackSH9ForShader); xyz used
        float prefilterMipCount;       // mips of envSpecular; 0 = NO scene environment: the shader uses the flat ambient colour
        float probeCount;              // elements of SRV_Probes this view uses; 0 = no Reflection probe
        float probeMipCount;           // mips of SRV_ProbeCubes, as prefilterMipCount
        float highlightWidth;          // GGX alpha added to every light's highlight; above 0 only in a Reflection probe's own pictures
        // the fog (SceneFog); all zero = none
        DirectX::XMFLOAT4 fogColor;    // rgb = its own colour, w = density per metre at the base height (0 = no fog)
        DirectX::XMFLOAT4 fogShape;    // x = height falloff, y = base height, z = start distance, w = sun glow
        DirectX::XMFLOAT4 fogSky;      // x = 1: the colour comes from the sky's horizon, y = the sky's intensity
        // what sky.hlsli draws on a procedural sky (EnvironmentMap::Prepare fills them in with the bake); all zero = nothing
        DirectX::XMFLOAT4 skySun;      // xyz = towards the sun, w = 1: there is something to draw
        DirectX::XMFLOAT4 skySunLight; // rgb = its disc's light, w = its radius (radians)
        DirectX::XMFLOAT4 skyMoon;     // xyz = towards the moon, w = its radius
        DirectX::XMFLOAT4 skyMoonLight;   // rgb = its light, w = the way the sun shines on it (radians, 0 = full)
        DirectX::XMFLOAT4 skyStars[3];    // xyz = the rows of the world -> the stars' frame; w = [0] the stars' brightness, [1] the Milky Way's, [2] the clouds' shadows, 0..1 (EnvironmentSystem)
        DirectX::XMFLOAT4 skyClouds;      // x = cover, y = thickness, z = size, w = the high, thin ones
        DirectX::XMFLOAT4 skyClouds2;     // xy = how far they have drifted, metres (EnvironmentSystem, every frame), zw = EnvBake::CloudEdge
        DirectX::XMFLOAT4 skyCloudFrom;   // xyz = towards what lights them, w = how tall they are
        DirectX::XMFLOAT4 skyCloudLight;  // rgb = that light on them, w = how much their puffs eat into them
        DirectX::XMFLOAT4 skyCloudShade;  // rgb = the light on them from all around, w = pixels for one texel of FramePicture::Clouds (EnvironmentSystem)
    };
    static_assert(sizeof(EnvironmentConstants) == 9 * 16 + 16 + 3 * 16 + 12 * 16, "EnvironmentConstants must match the HLSL cbuffer");

    // Constant buffer b6 (CB_Post_Process) while CloudPass draws. MIRRORED by cbuffer CloudData in Clouds.ps.hlsl, which says what they are.
    struct CloudConstants { DirectX::XMFLOAT4 right, up, ahead, eye; };

    // One element of SRV_Probes: a Reflection probe (ReflectionProbeSystem::Pack). MIRRORED by struct ReflectionProbe in ibl.hlsli.
    struct ReflectionProbeGPU
    {
        DirectX::XMFLOAT4 axisX;       // xyz: the box's own x in the world, one metre long; w: half its size that way
        DirectX::XMFLOAT4 axisY;
        DirectX::XMFLOAT4 axisZ;
        DirectX::XMFLOAT4 centre;      // xyz: the box's middle in the world; w: 1 / the metres outside of it where it fades out
        DirectX::XMFLOAT4 takenFrom;   // xyz: where its pictures were taken, along the box's axes from its middle; w: 1 = they are the box's walls
        DirectX::XMFLOAT4 what;        // x: its layer in SRV_ProbeCubes and row in SRV_ProbeLight (-1 = black), y: intensity, z: 1 = the light from all around too
    };
    static_assert(sizeof(ReflectionProbeGPU) == 96, "ReflectionProbeGPU must match the HLSL struct");

    // Constant buffer b6 (CB_Post_Process) while ReflectionProbeSystem blurs. MIRRORED by cbuffer ProbeFilterData in probefilter.hlsli.
    struct ProbeFilterConstants
    {
        float face;                    // the side of the cube that is drawn, 0..5: +X -X +Y -Y +Z -Z
        float roughness;               // it is blurred for
        float size;                    // of the picture drawn, texels
        float sourceSize;              // of the largest mip of what is read
    };
    static_assert(sizeof(ProbeFilterConstants) == 16, "ProbeFilterConstants must match the HLSL cbuffer");

    // Constant buffer b7: how a pixel finds its light cluster. The cluster grid divides the view frustum into
    // gridX x gridY screen tiles and gridZ depth slices; slices grow exponentially with distance.
    //   tile   = pixel * tilesPerPixel
    //   slice  = floor(ln(viewZ) * sliceScale + sliceBias)
    // MIRRORED by cbuffer ClusterData in common.hlsli; the size is checked here.
    struct ClusterConstants
    {
        uint32_t gridX;
        uint32_t gridY;
        uint32_t gridZ;
        uint32_t mode;             // LightCullingMode: 0 = every pixel loops over all lights, 1 = clustered, 2 = heat map

        float tilesPerPixelX;      // gridX / screen width
        float tilesPerPixelY;      // gridY / screen height
        float sliceScale;          // gridZ / ln(far / near)
        float sliceBias;           // -ln(near) * sliceScale
    };
    static_assert(sizeof(ClusterConstants) == 32, "ClusterConstants must stay 32 bytes (2 x float4) to match the HLSL cbuffer");

    struct UIConstantBuffer
    {
        DirectX::XMMATRIX projection;
        float screenWidth;
        float screenHeight;
        float time;
        float padding;
    };


    enum BindSlot : uint32_t
    {
        CB_Transform = 0,          // FrameConstants (per pass)
        CB_Bones = 1,
        CB_Material = 2,
        CB_Scene_Lights = 3,
        CB_UI = 4,
        CB_Shadow_Data = 5,        // ShadowConstants
        CB_Post_Process = 6,       // For post-processing effects
        CB_Cluster_Data = 7,       // Light cluster grid (ClusterConstants)
        CB_Environment = 8,        // Image based lighting (EnvironmentConstants)
        CB_Draw = 9,               // DrawConstants: instance base + receiveShadows, the only per-draw upload
        CB_Particle = 10,          // ParticleDrawConstants (particles/ParticleRenderPack.h): how one emitter's quads are drawn
        CB_PreviousBones = 12,     // BoneMatrixBuffer: the pose of the picture before (MotionPass)
        CB_TerrainPatch = 11,      // TerrainPatchConstants: the GPU terrain's camera and ranges, per terrain draw
        CB_WaterWaves = 11,        // WaterWavesConstants: the same register, for a draw of water with waves (which is no terrain)
        CB_Impostor = 11,          // ImpostorConstants: the same register once more, for things drawn as pictures of themselves
        CB_WaterRipples = 13       // WaterRipplesConstants: where the rings on a body of water are, per draw of it
    };

    // Shader-resource (t#) slots of ENGINE-WIDE buffers. t0..t31 belong to the material textures
    // (TextureSlot::MaxTextureSlots), so anything the renderer binds for every draw starts above that.
    enum SrvSlot : uint32_t
    {
        SRV_Lights         = 32,    // StructuredBuffer<LightGPU> localLights
        SRV_ClusterRanges  = 33,    // StructuredBuffer<uint2>    clusterRanges        {offset, count} per cluster
        SRV_LightIndices   = 34,    // StructuredBuffer<uint>     clusterLightIndices  the lights of every cluster
        SRV_ShadowAtlas    = 35,    // Texture2D<float>           shadowAtlas          every shadow view, depth
        SRV_ShadowViews    = 36,    // StructuredBuffer<ShadowView> shadowViews        matrix + atlas tile per view
        SRV_EnvSpecular    = 37,    // TextureCube envSpecular      the prefiltered sky: mip m = roughness m / (envMipCount - 1)
        SRV_EnvBrdfLut     = 38,    // Texture2D<float2> envBrdfLut the split-sum table, RG16F: x = N.V, y = roughness
        SRV_EnvSky         = 39,    // TextureCube envSky           the sky itself at full resolution (the sky dome draws it)
        SRV_SkyNoise       = 73,    // Texture2D<float> skyNoise    where the procedural sky's clouds are (sky.hlsli; their shadows: common.hlsli)
        SRV_SkyBillows     = 74,    // Texture3D<float> skyBillows  ... and the puffs they are made of
        SRV_DrawnClouds    = 75,    // Texture2D<float4> drawnClouds  CloudPass: the finished clouds, for the sky dome
        SRV_PostSource     = 40,    // Texture2D<float4>          sceneColor           the HDR scene, read by the tone-mapping pass
        SRV_Instances      = 41,    // StructuredBuffer<InstanceData> Instances        world matrix per drawn object (vertex stage)
        SRV_ParticleInstances = 42, // StructuredBuffer<ParticleInstance> ParticleInstances  every particle of the frame, 48 bytes each (vertex stage)
        SRV_SceneDepth      = 43,   // Texture2D<float>           sceneDepth           a copy of the depth before the transparent pass (behind.hlsli)
        SRV_HighlightMask   = 44,   // Texture2D<float4>          highlightMask        SelectionOutlinePass's mask (r visible, g covered, b style)
        SRV_TerrainHeights  = 45,   // Texture2D<float>           terrainHeights       the GPU terrain's heights with their rim (vertex stage)
        SRV_TerrainHoles    = 46,   // Texture2D<float>           terrainHoles         its cut-away cells, 1 = hole (pixel stage; unbound = none)
        SRV_DisplaceSplat0  = 47,   // Texture2D<float4>          displaceSplat0       the terrain's paint weights, layers 0..3 (vertex stage: displacement)
        SRV_DisplaceSplat1  = 48,   // Texture2D<float4>          displaceSplat1       layers 4..7
        SRV_DisplaceLayers  = 49,   // Texture2DArray<float4>     displaceLayers       the layer colour array, a = height (vertex stage)
        SRV_Bloom           = 50,   // Texture2D<float4>          bloom                BloomPass: the level read (and the finished glow, for TonemapPass)
        SRV_BloomDetail     = 51,   // Texture2D<float4>          bloomDetail          BloomPass, upsampling: the finer level the wider glow is mixed into
        SRV_LinePoints      = 53,   // StructuredBuffer<float3>   LinePoints           LinesPass: the points of one set of lines, two by two (vertex stage)
        SRV_LineInstances   = 54,   // StructuredBuffer<LineInstance> LineInstances    LinesPass: where each set stands, and its colour (vertex stage)
        SRV_TemporalHistory = 55,   // Texture2D<float4>          history              TemporalPass: the smoothed picture before
        SRV_Motion          = 56,   // Texture2D<float2>          motion               MotionPass: where moving things were, minus where they are (uv)
        SRV_AmbientOcclusion = 57,  // Texture2D<float> / <float2> AmbientOcclusionPass: the half size depth, then the occlusion found with it
        SRV_AmbientLight    = 58,   // Texture2D<float4>          ambientLight         the part of the scene's light that came from all around (ForwardPass)
        SRV_Exposure        = 59,   // Texture2D<float2>          adaptedExposure      ExposurePass: one texel, the stops the automatic exposure adds (exposure.hlsli; unbound = none)
        SRV_SceneBehind     = 60,   // Texture2D<float4>          sceneBehind          ForwardPass: the picture so far, for glass and water (behind.hlsli)
        SRV_Probes          = 61,   // StructuredBuffer<ReflectionProbe> reflectionProbes  the Reflection probes in view, in the order they count (ibl.hlsli)
        SRV_ProbeCubes      = 62,   // TextureCubeArray           probeCubes           what they reflect: mip m = roughness m / (probeMipCount - 1)
        SRV_ProbeLight      = 63,   // Texture2D<float4>          probeLight           the light from all around at each: a row of 9 SH coefficients, as envSH
        SRV_WaterRipples    = 64,   // Texture2D<float2>          waterRipples         how steep the rings on a body of water are, towards +x and +z (RippleGpu)
        SRV_WaterBed        = 65,   // Texture2D<float2>          waterBed             how deep a lake or a sea with waves is, and where it lies (WavesGpu; both stages)
        SRV_ScreenQuads     = 69,   // StructuredBuffer<ScreenQuad> ScreenQuads        ScreenPass: text and pictures over the finished picture (both stages)
        SRV_ImpostorColour  = 70,   // Texture2D<float4>          impostorColour       a thing far away: its pictures from all sides (ImpostorSystem). Colour and coverage
        SRV_ImpostorShape   = 71,   // Texture2D<float4>          impostorShape        ... normal and depth
        SRV_ImpostorSurface = 72,   // Texture2D<float4>          impostorSurface      ... roughness, metallic, occlusion, light let through
        SRV_WindRipples     = 66,   // Texture2D<float2>          windRipples          a square of small ripples, for every water (RippleImage; ResourceCache::GetWaterImage)
        SRV_WaterDetail     = 67,   // Texture2D<float4>          waterDetail          ripples of running water, foam, light on the bed (WaterImages::Detail)
        SRV_FallImage       = 68,   // Texture2D<float4>          fallImage            falling water (WaterImages::Fall; both stages)
        SRV_TerrainMix      = 52,   // Texture2D<float4>          terrainMix           the GPU terrain's biome mix, shares of sets 0..3 (both stages; unbound = all its own)
    };
}