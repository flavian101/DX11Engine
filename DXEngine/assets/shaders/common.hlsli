#ifndef COMMON_HLSLI
#define COMMON_HLSLI

#ifndef HAS_DIFFUSE_TEXTURE
#define HAS_DIFFUSE_TEXTURE 0
#endif

#ifndef HAS_NORMAL_MAP
#define HAS_NORMAL_MAP 0
#endif

#ifndef HAS_SPECULAR_MAP
#define HAS_SPECULAR_MAP 0
#endif

#ifndef HAS_EMISSIVE_MAP
#define HAS_EMISSIVE_MAP 0
#endif

#ifndef HAS_ENVIRONMENT_MAP
#define HAS_ENVIRONMENT_MAP 0
#endif

#ifndef HAS_ROUGHNESS_MAP
#define HAS_ROUGHNESS_MAP 0
#endif

#ifndef HAS_METALLIC_MAP
#define HAS_METALLIC_MAP 0
#endif

#ifndef HAS_AO_MAP
#define HAS_AO_MAP 0
#endif

#ifndef HAS_HEIGHT_MAP
#define HAS_HEIGHT_MAP 0
#endif

#ifndef HAS_OPACITY_MAP
#define HAS_OPACITY_MAP 0
#endif

#ifndef HAS_DETAIL_DIFFUSE_MAP
#define HAS_DETAIL_DIFFUSE_MAP 0
#endif

#ifndef HAS_DETAIL_NORMAL_MAP
#define HAS_DETAIL_NORMAL_MAP 0
#endif

#ifndef HAS_DETAIL_TEXTURES
#define HAS_DETAIL_TEXTURES 0
#endif

// Parallax mapping: switched on by the material having a height map (see ShaderCache)
#ifndef ENABLE_PARALLAX_MAPPING
#define ENABLE_PARALLAX_MAPPING 0
#endif

// Vertex attribute features (set by vertex layout analysis)
#ifndef HAS_NORMAL_ATTRIBUTE
#define HAS_NORMAL_ATTRIBUTE 0 
#endif

#ifndef HAS_TEXCOORDS_ATTRIBUTE
#define HAS_TEXCOORDS_ATTRIBUTE 0 
#endif

#ifndef HAS_TANGENT_ATTRIBUTE
#define HAS_TANGENT_ATTRIBUTE 0
#endif

#ifndef HAS_VERTEX_COLOR_ATTRIBUTE
#define HAS_VERTEX_COLOR_ATTRIBUTE 0
#endif

#ifndef HAS_SECOND_UV_ATTRIBUTE
#define HAS_SECOND_UV_ATTRIBUTE 0
#endif

#ifndef HAS_SKINNING_ATTRIBUTES
#define HAS_SKINNING_ATTRIBUTES 0
#endif

// Rendering features (set by material type and flags)
#ifndef ENABLE_SHADOWS
#define ENABLE_SHADOWS 0
#endif

#ifndef ENABLE_ALPHA_TEST
#define ENABLE_ALPHA_TEST 0
#endif

// Light goes through it (Material::IsGlass)
#ifndef IS_GLASS
#define IS_GLASS 0
#endif

#ifndef IS_BLENDED
#define IS_BLENDED 0
#endif
// a solid, additive or cut-out surface that is fading away (Material::IsFading)
#ifndef FADES_WHOLE
#define FADES_WHOLE 0
#endif
#ifndef FADES_CUTOUT
#define FADES_CUTOUT 0
#endif

// The pass has a second picture bound (SceneOutput::ambient)
#ifndef WRITES_AMBIENT
#define WRITES_AMBIENT 0
#endif

// Pixels with alpha below this are discarded (ENABLE_ALPHA_TEST in the colour pass, always in the shadow caster's pixel shader).
// 0.5 is the cut-out convention (leaves, fences); a BLENDED material only wants to skip pixels that would be invisible anyway:
// ShaderCache then defines this as 0.1 (the Blended feature), and as 0.95 for the draw of its solid pixels alone (SolidPart). One definition, so a cut-out's shadow has the holes of its picture.
#ifndef ALPHA_TEST_THRESHOLD
    #define ALPHA_TEST_THRESHOLD 0.5
#endif


//Common constants
static const float PI = 3.14159265359;
static const float TWO_PI = 6.28318530718;
static const float MIN_ROUGHNESS = 0.04;
static const float EPSILON = 0.0001;

// b0: PER PASS. Uploaded once when a pass begins (the shadow pass: once per view); nothing in it depends on the object
// being drawn. Mirrored by FrameConstants in ConstantBufferTypes.h.
cbuffer TransformBuffer : register(b0)
{
    float4x4 View;
    float4x4 Projection;
    float4x4 ViewProjection;   // View * Projection (the shadow pass: the light's view-projection)
    float3 CameraPosition;
    float Time;
};

// b9: PER DRAW, the only constant data that changes from draw to draw. Mirrored by DrawConstants in ConstantBufferTypes.h.
cbuffer DrawBuffer : register(b9)
{
    uint  InstanceBase;        // index in Instances of this draw's first instance
    float ReceiveShadows;      // 1 = this draw looks the shadow maps up (MeshRendererComponent::receivesShadows), 0 = it does not
    float2 drawPadding;
};

// The world matrix of every object drawn, one element each (InstanceGPU in ConstantBufferTypes.h). A draw of N identical
// objects is ONE draw call of N instances and reads N consecutive elements. Vertex stage only.
//
// The matrix is stored as four float4 ROWS exactly as DirectXMath lays it out (NOT transposed), so nothing here depends
// on HLSL's matrix packing rule; LoadWorldMatrix builds a float4x4 from the rows, and the shaders use it as before:
// mul(rowVector, Model).
struct InstanceData
{
    float4 row0;
    float4 row1;
    float4 row2;
    float4 row3;
};
StructuredBuffer<InstanceData> Instances : register(t41);

// SV_InstanceID counts from 0 in EVERY draw (D3D does not add StartInstanceLocation to it), so the draw's base is added here.
float4x4 LoadWorldMatrix(uint instanceId)
{
    const InstanceData d = Instances[InstanceBase + instanceId];
#if GIVES_WAY
    return float4x4(float4(d.row0.xyz, 0.0), d.row1, d.row2, d.row3);      // (row0.w: how much of its picture has taken over)
#else
    return float4x4(d.row0, d.row1, d.row2, d.row3);
#endif
}

#if TERRAIN_PATCH
// b11: the GPU terrain (TerrainPatch.vs.hlsl), one per terrain draw. Mirrored by TerrainPatchConstants in ConstantBufferTypes.h.
cbuffer TerrainPatchBuffer : register(b11)
{
    float3 PatchEye;           // the camera the level of detail is chosen for, in the terrain's own space
    float  PatchFirstRange;    // metres the finest level reaches; level L reaches 2^L times as far
    float  PatchSpacing;       // metres between the quadtree's GRID points (finer than the samples when the layers displace)
    float  PatchMorphFraction; // the part of a level's range over which its vertices slide onto the coarser grid
    float  PatchLevels;        // the quadtree's levels: the biggest never slides
    float  PatchUvRepeat;      // the texture coordinate is (column, row) / (size - 1) * this
    // the layers' displacement
    float  PatchPerSample;     // grid points per sample (1, 2, 4 or 8)
    float  PatchHeightBlend;   // how much the height maps decide where a layer gives way (as Terrain.ps.hlsl)
    float  PatchHeightMask;    // bit i: layer i has a height map
    float  PatchLayerSlices;   // slices in the layer array (0 = none)
    float4 PatchDisplaceA;     // metres from the height map's black to its white, layers 0..3
    float4 PatchDisplaceB;     // layers 4..7
    float4 PatchTileA;         // metres per repeat of each layer's images, layers 0..3
    float4 PatchTileB;
    float  PatchLayerTexels;   // pixels across a slice
    float  PatchSplats;        // paint weight images bound: 0, 1 or 2
    float2 PatchCliffLayers;   // TerrainCliff: the layer the rock is drawn with, and the one that lies on its ledges
    // biome blending (TerrainBlend): the other biomes' layers, sets 1..3 (set 0 is the terrain's own)
    float4 PatchBlend;         // x blend sets (0..3), y 1 = terrainMix is bound, z 1 = a set displaces
    float4 PatchSetInfo[3];    // per set: x colour images, y surface images, z height maps (bit i = its layer i), w its first slice
    float4 PatchSetLayers;     // xyz: per set, how many of its layers have slices
    float4 PatchSetTile[6];    // set s: [2s] metres per repeat of layers 0..3, [2s + 1] of 4..7
    float4 PatchSetDisplace[6];
    float4 PatchSetColor[24];  // set s, layer i: [8s + i] rgb flat colour, a roughness
};

// The biome mix (TerrainShares, below): RGBA = the shares of sets 0..3, one texel per sample.
Texture2D<float4> terrainMix : register(t52);

// The cut-away cells (one texel per cell, 1 = a hole; nothing bound = no hole): the patch is drawn whole and the holes are cut by the pixel
// shader (Terrain.ps.hlsl, and ShadowCaster.ps.hlsl for the shadow).
Texture2D<float> terrainHoles : register(t46);
bool IsTerrainHole(float2 cell) { return terrainHoles.Load(int3(floor(cell), 0)) > 0.5; }
#endif

cbuffer cb_BoneMatrices : register(b1)
{
    float4x4 BoneMatrices[128];
};

cbuffer MaterialBufferData : register(b2)
{
    // ========== BASE MATERIAL PROPERTIES ==========
    float4 diffuseColor;
    float4 specularColor;
    float4 emissiveColor;
    
    // ========== PBR PROPERTIES ==========
    float shininess;
    float metallic;
    float roughness;
    float alpha;
    
    // ---- extended material properties ----
    float normalScale;       //Normal map intensity
    float heightScale;       //Parallax/height scale
    float occlusionStrength; //AO intensity
    float emissiveIntensity; //Emissive multiplier
    
    // ========== TEXTURE TILING AND OFFSET ==========
    float2 textureScale;
    float2 textureOffset;
    float2 detailScale;      //Detail texture scale
    float2 detailOffset;     //Detail texture offset

    // Which channel of its image carries each data map (0 R, 1 G, 2 B, 3 A): x roughness, y metallic, z occlusion.
    // Separate grey maps use R; a glTF metallicRoughness image has roughness in G and metallic in B.
    // w = 1: the normal map is DirectX style (green channel down) and is flipped when sampled.
    float4 dataChannels;

    // The Terrain shading model: metres of ground per repeat of texture layers 0..3 (A) and 4..7 (B).
    float4 terrainTileA;
    float4 terrainTileB;

    // The Terrain shading model: per layer, rgb the flat colour it shows with no colour image, a its roughness.
    float4 terrainColor[8];

    // The Terrain shading model: x height blending (0..1), y the layers with a colour image, z those with surface images (bit i = layer i),
    // w the slices in the layer arrays, and as its fraction half the natural variation (0..1). Mirrors MaterialProperties::terrainLayers.
    float4 terrainLayers;

    // ========== LAYERS OF THE SURFACE (MaterialProperties::specularLevel...) ==========
    float specularLevel;       // what a non-metal reflects head on: 1 = 4 % (nearly everything), 0 = no reflection at all
    float clearCoat;           // a thin clear varnish over it, 0..1
    float clearCoatRoughness;
    float lightThrough;        // a thin thing (a leaf, cloth, paper): how much comes out on the other side, 1 = as much as it reflects
    float4 throughColor;       // rgb: tints that light, on top of the surface's own colour

    // ========== GLASS (MaterialProperties::transmission...) ==========
    float transmission;        // how much of the light that is not reflected goes through, 0..1
    float refractionIndex;
    float thickness;           // of the glass behind the surface, in the mesh's own units; 0 = a thin pane
    float absorbDistance;      // after this many metres white light has absorbColor; 0 = nothing is absorbed
    float4 absorbColor;

    // The packed data map: which channel has x the occlusion, y the roughness, z the metallic (4: it does not have it).
    // w: which images hold smoothness (1 - roughness): 1 the roughness map, 2 the packed one, 3 both.
    float4 packedChannels;

    // Its pictures are a sheet of frames that play: x columns, y rows, z frames, w frames a second (0: they are not).
    float4 sheetFrames;
#if HAS_MATERIAL_GRAPH
    // The numbers and colours of the material's graph (materialgraph.hlsli): four per node, at a place its id says (MaterialGraph::ValueAt).
    float4 graphValues[GRAPH_VALUES];
#endif
};

float PickChannel(float4 texel, float channel)
{
    return channel < 0.5 ? texel.r : (channel < 1.5 ? texel.g : (channel < 2.5 ? texel.b : texel.a));
}

// Scene lighting: the environment + the DIRECTIONAL lights (few, every pixel needs all of them).
// Mirrors SceneLightData in utils/ConstantBufferTypes.h.
cbuffer SceneLightData : register(b3)
{
    // Light counts
    uint directionalLightCount;
    uint localLightCount;      // valid elements of localLights below
    uint2 lightPadding;
    
    // Global parameters
    float3 ambientColor;
    float ambientIntensity;
    float iblIntensity;
    float reflectionIntensity;
    float skyIntensity;
    float waterMirrorSteps;        // how many steps water looks for its reflection of the picture (mirrored.hlsli); 0 = it mirrors the sky and the probes only

    // Shading quality (ShadingSettings)
    float specularAAVariance;      // 0 = no specular anti-aliasing
    float specularAAThreshold;
    uint  diffuseModel;            // DIFFUSE_LAMBERT / DIFFUSE_BURLEY
    float shadingPadding;
    
    // Directional lights (max 4). 80 bytes each; mirrors DirectionalLightGPU in renderer/ConstantBufferTypes.h.
    // The cascade matrices are NOT here: every shadow view lives in the shadowViews buffer (t36), and a directional
    // light only says where its cascades start.
    struct DirectionalLightGPU
    {
        float3 direction;
        float intensity;
        float3 color;
        int shadowViewIndex;       // index of cascade 0 in shadowViews; the cascades follow it. -1 = no shadow
        float4 cascadeSplits;      // view-space depth at the FAR edge of cascade 0..3
        float4 shadowParams;       // x = cascade count, y = depth where the last cascade starts to fade out, z = shadow strength
        float4 look;               // x = the source's size as added GGX alpha (sin of its angular radius), y = specular scale,
                                   // z = metres a shadow's edge widens (each way) per metre from what throws it; 0 = the same everywhere
    } directionalLights[4];
};

#define DIFFUSE_LAMBERT 0
#define DIFFUSE_BURLEY  1

// LOCAL lights (point + spot): a structured buffer, so a scene is not limited to a few dozen.
// Mirrors LightGPU in renderer/ConstantBufferTypes.h FIELD FOR FIELD (80 bytes; that header static_asserts the
// size and offsets). t32 = SRV_Lights; t0..t31 are the material textures.
#define LIGHT_TYPE_POINT 1
#define LIGHT_TYPE_SPOT  2

#define LIGHT_FALLOFF_SMOOTH         0      // = LightFalloff
#define LIGHT_FALLOFF_INVERSE_SQUARE 1

struct LightGPU
{
    float3 position;
    float  range;          // distance where the light has fully faded

    float3 color;          // linear RGB, already multiplied by the intensity
    uint   type;           // LIGHT_TYPE_*

    float3 direction;      // spot: the way the light points (unit)
    int    shadowIndex;    // -1 = no shadow

    float  spotScale;      // cone = saturate(dot(-L, direction) * spotScale + spotOffset)
    float  spotOffset;
    float  sourceRadius;   // metres: the bulb, widens highlights on smooth surfaces
    float  specularScale;  // 0 = diffuse only

    float  shadowStrength; // 0..1
    uint   falloff;        // LIGHT_FALLOFF_*
    float2 lightPadding2;
};

StructuredBuffer<LightGPU> localLights : register(t32);

// CLUSTERED light culling. The view frustum is cut into clusterGrid.x * clusterGrid.y screen tiles and
// clusterGrid.z exponential depth slices. For every cluster the CPU lists the lights that reach it, so a pixel only
// loops over the lights of its own cluster. Mirrors ClusterConstants in utils/ConstantBufferTypes.h.
#define LIGHT_CULLING_NONE       0    // loop over ALL local lights (reference path)
#define LIGHT_CULLING_CLUSTERED  1
#define LIGHT_CULLING_HEATMAP    2    // clustered, and the pixel shows how many lights its cluster has

cbuffer ClusterData : register(b7)
{
    uint3  clusterGrid;
    uint   lightCullingMode;
    float2 clusterTilesPerPixel;      // clusterGrid.xy / screen size
    float  clusterSliceScale;         // slice = floor(ln(viewZ) * scale + bias)
    float  clusterSliceBias;
};

StructuredBuffer<uint2> clusterRanges       : register(t33);   // {offset, count} per cluster
StructuredBuffer<uint>  clusterLightIndices : register(t34);   // indices into localLights, per cluster

cbuffer UIBuffer : register(b4)
{
    float4x4 uiProjection;
    float screenWidth;
    float screenHeight;
    float uiTime;
    float uiPadding;
};

//vertex shader Input and outputs

struct StandardVertexInput
{
    float3 position : POSITION;
    uint instanceId : SV_InstanceID;     // which of this draw's instances: selects the world matrix (LoadWorldMatrix)
#if HAS_NORMAL_ATTRIBUTE
    float3 normal : NORMAL;
#endif
    
#if HAS_TEXCOORDS_ATTRIBUTE
    float2 texCoord : TEXCOORD0;
#endif
    
#if HAS_TANGENT_ATTRIBUTE
    float4 tangent : TANGENT;
#endif

#if HAS_VERTEX_COLOR_ATTRIBUTE
    float4 color : COLOR0;
#endif

#if HAS_SECOND_UV_ATTRIBUTE
    float2 texCoord1 : TEXCOORD1;
#endif

#if HAS_SKINNING_ATTRIBUTES
    uint4 blendIndices : BLENDINDICES;
    float4 blendWeights : BLENDWEIGHT;
#endif
};

// Smooth noise, 0..1, a hill or a hollow for every whole number. Quick: no whole numbers multiplied (dear on older cards), all four corners at once (after Dave Hoskins, "hash without sine").
float QuickNoise(float2 q)
{
    const float2 i = floor(q);
    float2 t = q - i;
    t = t * t * (3.0 - 2.0 * t);
    float4 a = frac((i.x + float4(0.0, 1.0, 0.0, 1.0)) * 0.1031), b = frac((i.y + float4(0.0, 0.0, 1.0, 1.0)) * 0.1031);
    const float4 d = a * (b + 33.33) + b * (a + 33.33) + a * (a + 33.33);
    a += d;
    b += d;
    const float4 v = frac((a + b) * a);
    return lerp(lerp(v.x, v.y, t.x), lerp(v.z, v.w, t.x), t.y);
}

// The two noises a terrain's natural variation is made of (Terrain.ps.hlsl), at a place in the world: hills 17 m and 71 m across.
float2 CountryAt(float3 worldPos)
{
    const float2 place = float2(worldPos.x + worldPos.y * 0.5, worldPos.z - worldPos.y * 0.8);          // (no wall is a line there, whichever way it faces)
    return float2(QuickNoise(place / 17.0 + 5.0), QuickNoise(place / 71.0 + 31.0));
}

struct StandardVertexOutput
{
    float4 position : SV_POSITION;
    float4 worldPos : POSITION;
#if HAS_NORMAL_ATTRIBUTE
    float3 normal : NORMAL;
#endif
#if HAS_TANGENT_ATTRIBUTE
    float4 tangent : TANGENT;
#endif
#if HAS_TEXCOORDS_ATTRIBUTE
    float2 texCoord : TEXCOORD0;
#endif
#if HAS_SECOND_UV_ATTRIBUTE
    float2 texCoord1 : TEXCOORD1;
#endif
#if HAS_VERTEX_COLOR_ATTRIBUTE
    float4 color : COLOR;
#endif
    float3 viewDir : VIEWDIR;
    float time : TIME;
#if IS_GLASS
    float glassScale : GLASSSCALE;      // metres per unit of the mesh, across the surface (a cube scaled to a window pane is thin there)
#endif
#if GIVES_WAY
    nointerpolation float gone : GONE;  // a mesh that hands over to its picture (DrawItem::givesWay): how much of it the picture shows already
#endif
#if TERRAIN_PATCH
    float2 terrainCell : TERRAINCELL;   // the GPU terrain: where this is on the ground grid, in samples (its cell is floor of it)
    float2 country : TERRAINCOUNTRY;    // CountryAt
#endif
#if TERRAIN_CLIFF
    float4 cliff : TERRAINCLIFF;        // the rock of its cliffs (TerrainCliff.vs.hlsl): how much rock, how open, how light, how much of the ledges' layer
#endif
};

//(Unlit, basic Lit,...)
struct BasicVertexInput
{
    float3 position : POSITION;
#if HAS_NORMAL_ATTRIBUTE
    float3 normal : NORMAL;
#endif
#if HAS_TEXCOORDS_ATTRIBUTE
    float2 texCoord : TEXCOORD;
#endif
};

struct UIVertexInput
{
    float3 position : POSITION;
#if HAS_TEXCOORDS_ATTRIBUTE
    float2 texCoord : TEXCOORD;
#endif
#if HAS_VERTEX_COLOR_ATTRIBUTE
    float4 color : COLOR;
#endif
#if HAS_NORMAL_ATTRIBUTE
    float3 normal : NORMAL;
#endif
};

struct UIVertexOutput
{
    float4 position : SV_POSITION;
#if HAS_TEXCOORDS_ATTRIBUTE
    float2 texCoord : TEXCOORD;
#endif
#if HAS_VERTEX_COLOR_ATTRIBUTE
    float4 color : COLOR;
#endif
};

// === TEXTURE BINDINGS ===
// The material textures (diffuseTexture ... brdfLUTTexture, t0..t13) are NOT declared here. ShaderCache prepends their
// declarations to every shader, generated from the slot table (MaterialSlots.cpp), together with the HAS_*_TEXTURE
// defines. One table decides the name, type and register of each, so this file can no longer disagree with the C++ side.
// To see exactly what is prepended: MaterialSlots::GenerateHlslDeclarations().

// ========== SHADOWS ==========
// ONE depth atlas holds every shadow view (directional cascades, spot views, point-light faces) as a square tile.
// Each view is one element of shadowViews. Mirrors ShadowViewGPU / ShadowConstants in utils/ConstantBufferTypes.h.
// (t14 = TextureSlot::Shadow used to be reserved here; it sat inside the material texture range, so the atlas lives
// at t35 with the other engine-wide resources.)
#if ENABLE_SHADOWS
struct ShadowView
{
    float4 row0;               // world -> light clip matrix, as DirectXMath stores it: clip = row0*x + row1*y + row2*z + row3
    float4 row1;
    float4 row2;
    float4 row3;
    float4 atlasRect;          // this view's tile in the atlas, in UV: xy = offset, zw = size
    float4 params;             // x = normal offset (texels), y = world size of a texel (perspective: at distance 1),
                               // z = constant depth bias (NDC), w = 0 orthographic / 1 perspective
};

Texture2D<float>             shadowAtlas : register(t35);
StructuredBuffer<ShadowView> shadowViews : register(t36);
SamplerComparisonState       shadowSampler : register(s1);   // linear + "reference <= stored": 1 = lit

cbuffer ShadowData : register(b5)
{
    float shadowAtlasSize;     // texels (square)
    float shadowInvAtlasSize;
    uint  shadowPcfRadius;     // 0 = one tap, 1 = 3x3, 2 = 5x5, 3 = 7x7 (every tap is itself a 2x2 hardware PCF)
    uint  shadowsEnabled;
};
#endif

// ========== IMAGE BASED LIGHTING (engine-wide, not material slots: EnvironmentSystem / EnvironmentMap) ==========
// The scene's ONE environment: the light that arrives from all around (9 spherical harmonics), the sky blurred per roughness (the
// mips of a cube), the sky itself, and the BRDF table. The three textures are all null while the scene has no environment, and
// envMipCount is then 0: shaders fall back to the flat ambient colour.
cbuffer EnvironmentData : register(b8)
{
    float4 envSH[9];           // xyz: SH coefficients with the basis constants and the cosine lobe folded in (see EvalEnvDiffuse)
    float  envMipCount;        // mips of envSpecular (mip m = perceptual roughness m / (envMipCount - 1)); 0 = no environment
    float  probeCount;         // Reflection probes in view (ibl.hlsli); 0 = none
    float  probeMipCount;      // mips of probeCubes, as envMipCount
    float  highlightWidth;     // added to every light's sourceWidth: above 0 only in a Reflection probe's own pictures
    float4 fogColor;           // rgb = the fog's own colour, w = density per metre at its base height (0 = no fog)
    float4 fogShape;           // x = height falloff per metre, y = base height (world y), z = start distance, w = sun glow
    float4 fogSky;             // x = 1: the colour comes from the sky's horizon, y = the sky's intensity
    // what sky.hlsli draws on a procedural sky
    float4 skySun;             // xyz = towards the sun, w = 1: there is something to draw (0: envSky is the whole sky)
    float4 skySunLight;        // rgb = its disc's light, w = its radius (radians)
    float4 skyMoon;            // xyz = towards the moon, w = its radius
    float4 skyMoonLight;       // rgb = its light, w = the way the sun shines on it (radians, 0 = full)
    float4 skyStars[3];        // xyz = the rows of the world -> the stars' frame; w = [0] the stars' brightness, [1] the Milky Way's, [2] how dark the clouds' shadows are
    float4 skyClouds;          // x = cover 0..1, y = thickness, z = size, w = the high, thin ones 0..1
    float4 skyClouds2;         // xy = how far they have drifted (metres, world xz), zw = where in the noise they begin, and how steeply
    float4 skyCloudFrom;       // xyz = towards what lights them (the sun or the moon), w = how tall they are
    float4 skyCloudLight;      // rgb = that light on them, w = how much their puffs eat into them
    float4 skyCloudShade;      // rgb = the light on them from all around, w = pixels for one texel of drawnClouds
};
TextureCube       envSpecular : register(t37);
Texture2D<float2> envBrdfLut  : register(t38);      // {scale, bias} for F0: x = N.V, y = perceptual roughness
TextureCube       envSky      : register(t39);

// ========== SAMPLERS ==========
SamplerState standardSampler : register(s0);
SamplerState linearClampSampler : register(s2);     // for lookup tables: the edges must not wrap

// ---- where the procedural sky's clouds are (the rest of them: sky.hlsli; EnvironmentBake.cpp has the same) ----
// EnvBake::SkyNoiseMap, 1024 x 1024 with mips, repeating after SKY_SHAPE_TILE clouds.
Texture2D<float> skyNoise : register(t73);
static const float SKY_NOISE_SIZE = 1024.0;
static const float SKY_SHAPE_TILE = 16.0;
static const float SKY_CLOUD_SIZE = 1700.0;    // metres from one cloud to the next, about
static const float SKY_CLOUD_HEIGHT = 1500.0;  // of their base
static const float SKY_CLOUD_TALL = 1000.0;    // from there to the highest tops

// How high the cloud over 'p' (metres, drift included) reaches, 0 (none) .. 1.
float SkyCloudReach(float2 p, float lod)
{
    const float top = 1.0 - saturate((skyNoise.SampleLevel(standardSampler, p / (SKY_CLOUD_SIZE * skyClouds.z * SKY_SHAPE_TILE), lod).x - skyClouds2.z) * skyClouds2.w);
    return 1.0 - top * top;                    // steep at the sides, round on top
}

// What the clouds leave of the light from 'L' at 'worldPos'.
float SkyCloudShadow(float3 worldPos, float3 L)
{
    if (skyStars[2].w <= 0.0 || L.y <= 0.02)
        return 1.0;
    const float reach = SkyCloudReach(worldPos.xz + skyClouds2.xy + L.xz * ((SKY_CLOUD_HEIGHT - worldPos.y) / max(L.y, 0.12)), 1.0);
    return 1.0 - skyStars[2].w * (1.0 - exp(-3.0 * skyClouds.y * reach * reach));
}

#if TERRAIN_PATCH
// The biome mix: the share of sets 0..3 at sample position 'samplePos' (one texel per sample), adding up to 1. Nothing bound = all set 0;
// a share of a set the terrain does not have goes to set 0.
float4 TerrainShares(float2 samplePos)
{
    float4 shares = float4(1.0, 0.0, 0.0, 0.0);
    [branch] if (PatchBlend.y > 0.5)
    {
        float width, height;
        terrainMix.GetDimensions(width, height);
        shares = terrainMix.SampleLevel(linearClampSampler, (samplePos + 0.5) / float2(width, height), 0.0);
        const uint sets = (uint)PatchBlend.x;
        if (sets < 3) { shares.x += shares.w; shares.w = 0.0; }
        if (sets < 2) { shares.x += shares.z; shares.z = 0.0; }
        if (sets < 1) { shares.x += shares.y; shares.y = 0.0; }
        const float sum = dot(shares, float4(1.0, 1.0, 1.0, 1.0));
        shares = sum > 0.0001 ? shares / sum : float4(1.0, 0.0, 0.0, 0.0);
    }
    return shares;
}
#endif

// Utility Functions 
float3 GetScaledTexCoord(float2 uv)
{
    return float3(uv * textureScale * textureOffset, 0.0);
}

// A sheet of frames that plays (MaterialProperties::flipbook; called otherwise here, the particles have a flipbook of their own): the texture coordinate moved from the frame the surface lies on to the one it shows now.
float2 FlipbookCoord(float2 uv)
{
    if (sheetFrames.w <= 0.0 || textureScale.x == 0.0 || textureScale.y == 0.0)
        return uv;
    const float2 grid = max(sheetFrames.xy, 1.0);
    const float2 own = floor(frac(uv * textureScale + textureOffset) * grid);
    const float count = own.y * grid.x + own.x + floor(Time * sheetFrames.w);
    const float shown = count - sheetFrames.z * floor((count + 0.5) / sheetFrames.z);        // (fmod may take a whole number for the one before)
    const float row = floor((shown + 0.5) / grid.x);
    return uv + (float2(shown - row * grid.x, row) - own) / (grid * textureScale);
}

float4 SampleDiffuseTexture(float2 uv)
{
#if HAS_DIFFUSE_TEXTURE
    float2 scaledUV = uv * textureScale + textureOffset;
    return diffuseTexture.Sample(standardSampler, scaledUV);
#else
    return float4(1.0, 1.0, 1.0, 1.0);
#endif
}

float3 SampleNormalMap(float2 uv)
{
#if HAS_NORMAL_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    float4 normalSample = normalTexture.Sample(standardSampler, scaledUV);
    
    // Convert from [0,1] to [-1,1] range
    float3 normal = normalSample.rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        normal.y = -normal.y;               // a DirectX-style map (green down) -> the engine's OpenGL style
    
    // Apply normal intensity/scale
    normal.xy *= normalScale;
    
    // Renormalize after scaling
    normal = normalize(normal);
    
    // Safety check: if normal is degenerate, return flat normal
    if (any(isnan(normal)) || any(isinf(normal)) || length(normal) < EPSILON)
    {
        return float3(0.0, 0.0, 1.0);
    }
    
    return normal;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

// The packed data map: x occlusion, y roughness, z metallic, whichever channels they are in (packedChannels).
float PickPacked(float4 texel, float channel)
{
    return channel > 3.5 ? 1.0 : PickChannel(texel, channel);
}

float RoughnessFrom(float value, bool isSmoothness)
{
    return isSmoothness ? 1.0 - value : value;
}

float3 SamplePackedMap(float2 uv)
{
#if HAS_SPECULAR_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    const float4 texel = specularTexture.Sample(standardSampler, scaledUV);
    return float3(PickPacked(texel, packedChannels.x),
                  packedChannels.y > 3.5 ? 1.0 : RoughnessFrom(PickChannel(texel, packedChannels.y), packedChannels.w > 1.5),
                  PickPacked(texel, packedChannels.z));
#else
    return float3(1.0, 1.0, 1.0);
#endif
}

float3 SampleEmissiveMap(float2 uv)
{
#if HAS_EMISSIVE_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    return emissiveTexture.Sample(standardSampler, scaledUV).rgb;
#else
    return float3(0.0, 0.0, 0.0);
#endif
}

float SampleRoughnessMap(float2 uv)
{
#if HAS_ROUGHNESS_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    return RoughnessFrom(PickChannel(roughnessTexture.Sample(standardSampler, scaledUV), dataChannels.x), abs(packedChannels.w - 2.0) > 0.5 && packedChannels.w > 0.5);
#else
    return roughness;
#endif
}

float SampleMetallicMap(float2 uv)
{
#if HAS_METALLIC_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    return PickChannel(metallicTexture.Sample(standardSampler, scaledUV), dataChannels.y);
#else
    return metallic;
#endif
}

float SampleAOMap(float2 uv)
{
#if HAS_AO_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    return PickChannel(aoTexture.Sample(standardSampler, scaledUV), dataChannels.z);
#else
    return 1.0; // No occlusion by default
#endif
}

float SampleHeightMap(float2 uv)
{
#if HAS_HEIGHT_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    return heightTexture.Sample(standardSampler, scaledUV).r;
#else
    return 0.0; // Flat surface by default
#endif
}

float SampleOpacityMap(float2 uv)
{
#if HAS_OPACITY_MAP
    float2 scaledUV = uv * textureScale + textureOffset;
    return opacityTexture.Sample(standardSampler, scaledUV).r;
#else
    return 1.0; // Fully opaque by default
#endif
}

// ========== DETAIL TEXTURE SAMPLING ==========

float4 SampleDetailDiffuse(float2 uv)
{
#if HAS_DETAIL_DIFFUSE_MAP
    float2 scaledUV = uv * detailScale + detailOffset;
    return detailDiffuseTexture.Sample(standardSampler, scaledUV);
#else
    return float4(1.0, 1.0, 1.0, 1.0);
#endif
}

float3 SampleDetailNormal(float2 uv)
{
#if HAS_DETAIL_NORMAL_MAP
    float2 scaledUV = uv * detailScale + detailOffset;
    float3 normal = detailNormalTexture.Sample(standardSampler, scaledUV).rgb;
    return normalize(normal * 2.0 - 1.0);
#else
    return float3(0.0, 0.0, 1.0); // Flat normal
#endif
}

//Normal Mappings
float3 BlendNormals(float3 normal1, float3 normal2)
{
    // Reoriented Normal Mapping (RNM) blending
    float3 t = normal1 * float3(2, 2, 2) + float3(-1, -1, 0);
    float3 u = normal2 * float3(-2, -2, 2) + float3(1, 1, -1);
    float3 r = t * dot(t, u) - u * t.z;
    return normalize(r);
}

float3 CalculateWorldNormal(float3 vertexNormal, float4 tangent, float2 texCoord)
{
#if HAS_NORMAL_ATTRIBUTE
    float3 N = normalize(vertexNormal);
#else
    float3 N = float3(0.0, 0.0, 1.0);
#endif
    
#if HAS_NORMAL_MAP && HAS_TANGENT_ATTRIBUTE
    // Sample base normal map (in tangent space)
    float3 tangentNormal = SampleNormalMap(texCoord);
    
    // Blend with detail normal if available
#if HAS_DETAIL_NORMAL_MAP && HAS_DETAIL_TEXTURES
    float3 detailNormal = SampleDetailNormal(texCoord);
    tangentNormal = BlendNormals(tangentNormal, detailNormal);
#endif
    
    // Build TBN matrix - ensure all vectors are normalized
    float3 T = normalize(tangent.xyz);
    float3 N_normalized = normalize(N);
    
    // Gram-Schmidt process to ensure T is perpendicular to N
    T = normalize(T - dot(T, N_normalized) * N_normalized);
    
    // Calculate bitangent with correct handedness
    float3 B = cross(N_normalized, T) * tangent.w;
    B = normalize(B);
    
    // Construct TBN matrix (tangent space to world space)
    float3x3 TBN = float3x3(T, B, N_normalized);
    
    // Transform normal from tangent space to world space
    float3 worldNormal = mul(tangentNormal, TBN);
    
    // Final normalization
    return normalize(worldNormal);
#else
    return N;
#endif
}

// ========== PARALLAX OCCLUSION MAPPING ==========

float2 ParallaxOcclusionMapping(float2 texCoords, float3 viewDir,
                               float3 normal, float4 tangent)
{
#if ENABLE_PARALLAX_MAPPING && HAS_HEIGHT_MAP && HAS_TANGENT_ATTRIBUTE
    // Build TBN matrix (same as normal mapping)
    float3 N = normalize(normal);
    float3 T = normalize(tangent.xyz);
    T = normalize(T - dot(T, N) * N);
    float3 B = normalize(cross(N, T) * tangent.w);
    
    float3x3 TBN = float3x3(T, B, N);
    
    // Transform view direction to tangent space
    // Use transpose to go from world to tangent space
    float3x3 TBN_inv = transpose(TBN);
    float3 viewDirTS = normalize(mul(TBN_inv, viewDir));
    
    // Early exit if viewing from behind surface
    if (viewDirTS.z <= 0.0)
        return texCoords;
    
    // Number of depth layers (adaptive based on view angle)
    const float minLayers = 8.0;
    const float maxLayers = 32.0;
    float numLayers = lerp(maxLayers, minLayers, abs(viewDirTS.z));
    
    // Calculate layer depth
    float layerDepth = 1.0 / numLayers;
    float currentLayerDepth = 0.0;
    
    // Calculate parallax offset direction and amount
    float2 P = viewDirTS.xy * heightScale;
    float2 deltaTexCoords = P / numLayers;
    
    // Initial values
    float2 currentTexCoords = texCoords;
    float currentDepthMapValue = SampleHeightMap(currentTexCoords);
    
    // Steep parallax mapping - ray marching through height field
    [loop]
    while(currentLayerDepth < currentDepthMapValue && currentLayerDepth < 1.0)
    {
        currentTexCoords -= deltaTexCoords;
        currentDepthMapValue = SampleHeightMap(currentTexCoords);
        currentLayerDepth += layerDepth;
    }
    
    // Parallax occlusion mapping - interpolation for smooth result
    float2 prevTexCoords = currentTexCoords + deltaTexCoords;
    
    float afterDepth = currentDepthMapValue - currentLayerDepth;
    float beforeDepth = SampleHeightMap(prevTexCoords) - (currentLayerDepth - layerDepth);
    
    // Weighted interpolation
    float weight = afterDepth / (afterDepth - beforeDepth + EPSILON);
    float2 finalTexCoords = lerp(currentTexCoords, prevTexCoords, weight);
    
    // Clamp to prevent sampling outside valid range
    finalTexCoords = clamp(finalTexCoords, 0.0, 1.0);
    
    return finalTexCoords;
#else
    return texCoords;
#endif
}


#include "brdf.hlsli"

// ========== FOG ==========
// Distance + height fog (SceneFog). Every shader that writes into the HDR picture passes its light through here.
static const float FOG_SKY_DISTANCE = 1000.0;      // how much air the sky is seen through

// How much of what lies 'distance' metres from the camera along 'dir' (unit) the fog hides: 0..1. The density falls off
// exponentially with height, and that is integrated exactly along the ray from where the fog starts.
float FogAmount(float3 dir, float distance)
{
    const float density = fogColor.w;
    const float run = distance - fogShape.z;
    if (density <= 0.0 || run <= 0.0)
        return 0.0;
    const float startHeight = CameraPosition.y + dir.y * fogShape.z - fogShape.y;
    float depth = density * exp(clamp(-fogShape.x * startHeight, -60.0, 30.0)) * run;
    const float rise = fogShape.x * dir.y * run;
    if (abs(rise) > 0.001)
        depth *= (1.0 - exp(min(-rise, 30.0))) / rise;
    return 1.0 - exp(-depth);
}

// The light the fog itself sends towards the camera from 'dir'.
float3 FogLight(float3 dir)
{
    float3 light = fogColor.rgb;
    if (fogSky.x > 0.5 && envMipCount > 0.5)
    {
        // the blurred sky just above the horizon that way
        const float3 toHorizon = float3(dir.x, 0.08, dir.z);
        light = envSpecular.SampleLevel(linearClampSampler, toHorizon, envMipCount * 0.5).rgb * fogSky.y;
    }
    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const float towards = saturate(dot(dir, normalize(-directionalLights[i].direction)));
        light += directionalLights[i].color * directionalLights[i].intensity * (fogShape.w * 0.25 * pow(towards, 8.0));
    }
    return light;
}

// 'color' as seen from the camera, 'fromCamera' being the way from the camera to the surface it left.
float3 ApplyFog(float3 color, float3 fromCamera)
{
    if (fogColor.w <= 0.0)
        return color;
    const float distance = length(fromCamera);
    const float3 dir = fromCamera / max(distance, 0.0001);
    return lerp(color, FogLight(dir), FogAmount(dir, distance));
}

// What the fog leaves of a PART of a surface's light: without the fog's own.
float3 ThroughFog(float3 light, float3 fromCamera)
{
    if (fogColor.w <= 0.0)
        return light;
    const float distance = length(fromCamera);
    return light * (1.0 - FogAmount(fromCamera / max(distance, 0.0001), distance));
}

// What the surface shaders write. The second picture (the light from all around, once more, for AmbientOcclusionPass) only where the pass
// has one bound: WRITES_AMBIENT (ShaderFeature::AmbientTarget). A surface that is not lit from all around writes 0 there (never nothing:
// what it covers may have written something).
struct SceneOutput
{
    float4 color   : SV_Target0;
#if WRITES_AMBIENT
    float3 ambient : SV_Target1;
#endif
};
SceneOutput Shaded(float4 color, float3 ambient)
{
    SceneOutput o;
    o.color = color;
#if WRITES_AMBIENT
    o.ambient = ambient;
#endif
    return o;
}
SceneOutput Unshaded(float4 color)
{
    return Shaded(color, float3(0.0, 0.0, 0.0));
}

// ========== SHADOW LOOKUPS ==========
#define CASCADE_BLEND 0.1        // the share of a cascade over which it gives way to the next: = kCascadeBlend (ShadowPlanner.cpp)
// Every function returns the LIT fraction: 1 = fully lit, 0 = fully in shadow. Without ENABLE_SHADOWS (or for a light /
// object that has no shadow) they cost nothing and return 1.
#if ENABLE_SHADOWS
float4 ShadowProject(ShadowView v, float3 p)
{
    return v.row0 * p.x + v.row1 * p.y + v.row2 * p.z + v.row3;     // (p, 1) through the rows: no matrix-packing rule involved
}

// A shadow's edge is sharp where the thing stands and softens with the distance to it, since the sun is a disc and not a point: with
// 'widening' (DirectionalLightGPU::look.z) the lookup measures how far off the thing is and blurs the edge by that (Fernando 2005,
// percentage-closer soft shadows). Never less than the usual filter, so near things look as they do without it.
#define SHADOW_SEARCH_TAPS 5          // each reads 2 x 2 texels
#define SHADOW_SOFT_TAPS   20
#define SHADOW_SOFT_LIMIT  20.0       // texels: beyond that the taps are too far apart
// How far a lookup reaches beside its own place decides what may be left out of the map: ReadingReach in ShadowPlanner.cpp mirrors it.

// Points spread evenly over a disc of radius 1 (Vogel's spiral), turned by 'angle'.
float2 DiscPoint(uint i, uint count, float angle)
{
    const float r = sqrt((i + 0.5) / count);
    float s, c;
    sincos(i * 2.399963 + angle, s, c);
    return float2(c, s) * r;
}

// How far (texels) this pixel's shadow edge reaches; 0 = nothing between it and the light, or too near to tell.
float ShadowEdgeWidth(ShadowView v, float2 center, float depth, float2 slope, float2 lo, float2 hi, float widening, float angle)
{
    // metres per unit of depth, from the matrix: an orthographic view's depth grows evenly
    const float perMetre = length(float3(v.row0.z, v.row1.z, v.row2.z));
    const float texelsPerDepth = widening / max(perMetre * v.params.y, 1e-6);
    const float search = min(depth * texelsPerDepth, SHADOW_SOFT_LIMIT);           // nothing can be further off than the view's near side
    if (search <= shadowPcfRadius + 0.5)
        return 0.0;

    float sum = 0.0, count = 0.0;
    [loop]
    for (uint i = 0; i < SHADOW_SEARCH_TAPS; ++i)
    {
        const float2 off = DiscPoint(i, SHADOW_SEARCH_TAPS, angle) * search;
        const float2 uv = clamp(center + off * shadowInvAtlasSize, lo, hi);
        const float4 stored = shadowAtlas.Gather(linearClampSampler, uv);
        const float4 nearer = step(stored, (depth + dot(off, slope) - v.params.z).xxxx);
        sum += dot(stored, nearer);
        count += dot(nearer, 1.0);
    }
    return count < 0.5 ? 0.0 : min(max(depth - sum / count, 0.0) * texelsPerDepth, SHADOW_SOFT_LIMIT);
}

// One view: normal offset -> project -> PCF. 'N' must be the surface normal, 'NdotL' how directly the light hits it. 'widening': see above
// (orthographic views only); 'noise' (0..1, another for every pixel) turns its taps.
float SampleShadowView(ShadowView v, float3 worldPos, float3 N, float NdotL, float widening, float noise)
{
    // 1) NORMAL OFFSET: push the receiver a little along its normal, more when the light grazes it. This removes shadow
    //    acne without the peter-panning a big depth bias causes. Measured in shadow TEXELS so it follows the resolution.
    const float w0 = ShadowProject(v, worldPos).w;
    const float texelWorld = v.params.y * (v.params.w > 0.5 ? max(w0, 0.0) : 1.0);   // perspective: a texel grows with distance
    const float3 pos = worldPos + N * (v.params.x * texelWorld * (0.25 + saturate(1.0 - NdotL)));

    const float4 clip = ShadowProject(v, pos);
    if (clip.w <= 0.0)
        return 1.0;
    const float3 ndc = clip.xyz / clip.w;

    // outside the view = nothing there can shadow it
    if (any(abs(ndc.xy) > 1.0) || ndc.z < 0.0 || ndc.z > 1.0)
        return 1.0;

    // 2) NDC -> a position inside this view's tile of the atlas
    const float2 tileUV = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    const float2 center = v.atlasRect.xy + tileUV * v.atlasRect.zw;
    const float  depth  = ndc.z - v.params.z;                         // constant bias

    // every tap stays INSIDE the tile: a tap that left it would read the neighbouring view's depths
    const float2 lo = v.atlasRect.xy + 0.5 * shadowInvAtlasSize;
    const float2 hi = v.atlasRect.xy + v.atlasRect.zw - 0.5 * shadowInvAtlasSize;

    // 3) a wide, soft edge: taps over a disc, each compared with the depth the SURFACE has there (it is a plane, as far as this goes, and
    //    a wide disc on a slanted one would otherwise find itself in its own shadow)
    [branch]
    if (widening > 0.0 && shadowPcfRadius > 0)
    {
        const float3 nd = normalize(float3(v.row0.z, v.row1.z, v.row2.z));        // the way the light goes
        const float3 right = normalize(float3(v.row0.x, v.row1.x, v.row2.x)), up = normalize(float3(v.row0.y, v.row1.y, v.row2.y));
        const float facing = dot(N, nd);
        const float perTexel = length(float3(v.row0.z, v.row1.z, v.row2.z)) * v.params.y;
        const float2 lean = abs(facing) > 0.05 ? -float2(dot(N, right), -dot(N, up)) / facing : float2(0.0, 0.0);
        const float2 slope = clamp(lean, -4.0, 4.0) * perTexel;                   // depth per texel; the atlas counts downward

        const float angle = noise * 2.0 * PI;
        const float width = ShadowEdgeWidth(v, center, ndc.z, slope, lo, hi, widening, angle);
        if (width > shadowPcfRadius + 0.5)
        {
            float lit = 0.0;
            [loop]
            for (uint i = 0; i < SHADOW_SOFT_TAPS; ++i)
            {
                const float2 off = DiscPoint(i, SHADOW_SOFT_TAPS, angle) * width;
                lit += shadowAtlas.SampleCmpLevelZero(shadowSampler, clamp(center + off * shadowInvAtlasSize, lo, hi), depth + dot(off, slope));
            }
            return lit / SHADOW_SOFT_TAPS;
        }
    }

    // 4) PCF: (2r+1)^2 taps, each a hardware 2x2 bilinear comparison
    const int r = (int)shadowPcfRadius;
    float sum = 0.0;
    [loop]
    for (int y = -r; y <= r; ++y)
    {
        [loop]
        for (int x = -r; x <= r; ++x)
        {
            const float2 uv = clamp(center + float2(x, y) * shadowInvAtlasSize, lo, hi);
            sum += shadowAtlas.SampleCmpLevelZero(shadowSampler, uv, depth);
        }
    }
    const float taps = (float)((2 * r + 1) * (2 * r + 1));
    return sum / taps;
}

// Cascaded shadow map of a directional light: the cascade comes from the pixel's view-space depth.
float DirectionalShadow(DirectionalLightGPU light, float3 worldPos, float3 N, float NdotL, float noise)
{
    if (light.shadowViewIndex < 0 || shadowsEnabled == 0 || ReceiveShadows < 0.5)
        return 1.0;

    const uint cascades = max((uint)(light.shadowParams.x + 0.5), 1u);
    const float viewZ = mul(float4(worldPos, 1.0), View).z;
    const float lastSplit = light.cascadeSplits[cascades - 1];
    if (viewZ > lastSplit)
        return 1.0;                                                    // past the last cascade: the shadow has ended

    uint cascade = 0;
    [unroll]
    for (uint i = 0; i < 3; ++i)
        if (i + 1 < cascades && viewZ > light.cascadeSplits[i])
            cascade = i + 1;

    // The next cascade is coarser: over the last stretch of this one it takes over, or a line runs across the ground where they meet. (Every
    // cascade starts that much early: ShadowPlanner, kCascadeBlend.) It takes over pixel by pixel, more and more of them: every pixel reads
    // ONE cascade. Reading both and mixing them needs the whole lookup twice in the program (or in a loop), and that made every sunlit pixel
    // of the picture cost nearly double on the graphics cards it was measured on, not only those of the stretch.
    if (cascade + 1 < cascades)
    {
        const float from = cascade == 0 ? 0.0 : light.cascadeSplits[cascade - 1];
        const float to = light.cascadeSplits[cascade];
        const float mixed = saturate(1.0 - (to - viewZ) / max((to - from) * CASCADE_BLEND, 0.001));
        if (frac(noise * 7.0 + 0.5) < mixed)                           // (another number than the one that turns the taps)
            ++cascade;
    }
    const float shadow = SampleShadowView(shadowViews[light.shadowViewIndex + cascade], worldPos, N, NdotL, light.look.z, noise);

    // the end of the last cascade fades out instead of popping
    const float fade = saturate((lastSplit - viewZ) / max(lastSplit - light.shadowParams.y, 0.001));
    return lerp(1.0, shadow, fade);
}

// Spot light: one view. Point light: six faces, the one the direction (fragment - light) points at.
float LocalShadow(LightGPU light, float3 worldPos, float3 N, float NdotL)
{
    if (light.shadowIndex < 0 || shadowsEnabled == 0 || ReceiveShadows < 0.5)
        return 1.0;

    uint viewIndex = (uint)light.shadowIndex;
    if (light.type == LIGHT_TYPE_POINT)
    {
        // the dominant axis picks the face (+X -X +Y -Y +Z -Z): the same rule as ShadowMath::PointFaceIndex on the CPU
        const float3 d = worldPos - light.position;
        const float3 a = abs(d);
        uint face;
        if (a.x >= a.y && a.x >= a.z)  face = d.x > 0.0 ? 0 : 1;
        else if (a.y >= a.z)           face = d.y > 0.0 ? 2 : 3;
        else                           face = d.z > 0.0 ? 4 : 5;
        viewIndex += face;
    }
    return SampleShadowView(shadowViews[viewIndex], worldPos, N, NdotL, 0.0, 0.0);
}
#endif

//lighting calculation

// Geometric specular anti-aliasing (Tokuyoshi & Kaplanyan 2019; Filament's version). Where the shading normal changes a lot across a
// pixel (normal-mapped ground in the distance, the rim of a curved shape) a narrow highlight lands on some pixels and misses their
// neighbours, and it crawls and sparkles as the camera moves. The normal's change over the pixel is a variance; adding it to the
// roughness widens the highlight just enough to be the AVERAGE of what the pixel covers. Returns the perceptual roughness to shade with.
// Pixel shaders only (it uses screen-space derivatives).
float SpecularAntiAliasing(float perceptualRoughness, float3 N)
{
    if (specularAAVariance <= 0.0)
        return perceptualRoughness;
    const float3 du = ddx(N);
    const float3 dv = ddy(N);
    const float variance = specularAAVariance * (dot(du, du) + dot(dv, dv));
    const float a = perceptualRoughness * perceptualRoughness;
    const float kernel = min(2.0 * variance, specularAAThreshold);
    const float a2 = saturate(a * a + kernel);
    return sqrt(sqrt(a2));
}

// What a light needs to know about the surface it falls on. MakeLitSurface fills in a plain one, ShadeSurface adds the rest.
struct LitSurface
{
    float3 normal;             // the shading normal (with the normal map)
    float3 geometric;          // the geometry's own: what shadow lookups go by
    float3 view;               // toward the eye
    float  NdotV;
    float3 albedo;             // diffuse colour; what is metal has none (taken out ONCE, here, and by nobody else)
    float  roughness;          // perceptual
    float3 F0;
    float3 compensation;       // EnergyCompensation, the same for every light
    float3 through;            // light from the other side that comes out here, as an albedo (a leaf against the sun)
    float  coat;               // clear coat: how much of it, and how rough
    float  coatRoughness;
};

// A different number for every pixel, evenly spread among neighbours (Jimenez 2014).
float PixelNoise(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// ... for the taps of a soft shadow. The scene is drawn a little off every picture (temporal anti-aliasing) and so is this pattern: the
// leftover grain averages out.
float ShadowNoise(float4 svPosition)
{
    return PixelNoise(svPosition.xy + Projection._31_32 * 3000.0);
}

// ... for a mesh far away that hands over to its picture: the picture has the pixels below its share, the mesh the others, so together they
// are always whole.
float HandoverNoise(float4 svPosition)
{
    return PixelNoise(svPosition.xy + 37.0 + Projection._31_32 * 7000.0);
}

LitSurface MakeLitSurface(float3 N, float3 V, float3 albedo, float roughnessValue, float3 F0)
{
    LitSurface s;
    s.normal = s.geometric = N;
    s.view = V;
    // Clamp instead of returning black: interpolated or normal-mapped normals often face slightly away
    // from the viewer near silhouettes, and an early-out there paints dark speckles.
    s.NdotV = max(dot(N, V), 0.001);
    s.albedo = albedo;
    s.roughness = roughnessValue;
    s.F0 = F0;
    s.compensation = EnergyCompensation(F0, EnvBrdf(s.NdotV, roughnessValue));
    s.through = float3(0.0, 0.0, 0.0);
    s.coat = 0.0;
    s.coatRoughness = 0.1;
    return s;
}

// Cook-Torrance (GGX) + Lambert (or Burley) for ONE light direction. 'L' points from the surface TO the light and
// 'radiance' is what arrives at the surface (colour * intensity * attenuation). Every light type ends here,
// so the BRDF exists exactly once.
//   sourceWidth     how big the light looks from here, as GGX alpha added to the surface's (0 = a point): a lamp's highlight on a
//                   mirror-smooth surface is a disc, not a pin prick (Karis 2013, the roughness widening of a sphere light)
//   specularScale   the light's own specular multiplier (LightComponent::specularScale)
float3 EvaluateDirectLight(LitSurface s, float3 L, float3 radiance, float sourceWidth, float specularScale)
{
    const float NL = dot(s.normal, L);
    if (NL <= 0.0)
        return s.through * radiance * (-NL / PI);          // from behind: what a thin thing lets through, spread evenly

    const float3 H = normalize(s.view + L);
    const float NdotH = saturate(dot(s.normal, H)), LdotH = saturate(dot(L, H));
    const float alpha = s.roughness * s.roughness;
    // A glint is where it is for one eye only: a Reflection probe's pictures have its light, spread out, and not the glint itself, which
    // would shine from there on everything around as if it were a lamp.
    sourceWidth += highlightWidth;

    const float3 F = FresnelSchlick(LdotH, s.F0);
    // the same energy compensation as the ambient reflection: ONE BRDF for every light and for the environment
    const float3 specular = F * s.compensation * (DistributionGGXAlpha(NdotH, saturate(alpha + sourceWidth)) * VisibilitySmith(s.NdotV, NL, alpha) * specularScale);

    // Lambert diffuse (divided by PI for energy conservation) with what was not reflected, or Burley's
    float3 diffuse = (1.0 - F) * s.albedo / PI;
    if (diffuseModel == DIFFUSE_BURLEY)
        diffuse *= DiffuseBurleyFactor(NL, s.NdotV, LdotH, s.roughness);

    float3 lit = (diffuse + specular) * NL;

    // a clear coat: a second, smooth reflection on top (4 %, like any varnish, on the geometry without its bumps); the rest goes through it
    [branch]
    if (s.coat > 0.0)
    {
        const float NcL = saturate(dot(s.geometric, L));
        const float Fc = FresnelSchlick(LdotH, float3(0.04, 0.04, 0.04)).x * s.coat;
        const float coatAlpha = s.coatRoughness * s.coatRoughness;
        const float gloss = DistributionGGXAlpha(saturate(dot(s.geometric, H)), saturate(coatAlpha + sourceWidth)) * VisibilityKelemen(LdotH);
        lit = lit * (1.0 - Fc) + Fc * gloss * NcL * specularScale;
    }
    return lit * radiance;
}

#if ENABLE_SHADOWS
// The normal a shadow is looked up with: the geometry's, on the side of the light when that shines through from behind.
float3 ShadowNormal(float3 N, float3 geometric, float3 L)
{
    return dot(N, L) < 0.0 && dot(geometric, L) < 0.0 ? -geometric : geometric;
}
#endif

// How much of each directional light arrives here (0..1, light i in component i): 1, or its shadow. 0 where it cannot: it is behind the
// surface, and that lets nothing 'through'.
// Ask for it FIRST, before the rest of the shading is worked out: a shadow lookup is long, and everything that is already known when it starts
// has to be kept in registers all through it. Asked for last, among the lights, it doubled the time of a sunlit picture.
float4 DirectionalLightsArriving(float3 N, float3 geometric, bool through, float noise, float3 worldPos)
{
    float4 arriving = float4(0.0, 0.0, 0.0, 0.0);                      // (MAX_DIRECTIONAL_LIGHTS)
    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const DirectionalLightGPU light = directionalLights[i];
        const float3 L = normalize(-light.direction);
        float part = 0.0;
        [branch]
        if (light.intensity > 0.0 && (dot(N, L) > 0.0 || through))
        {
            part = 1.0;
#if ENABLE_SHADOWS
            const float3 Ns = ShadowNormal(N, geometric, L);
            part = lerp(1.0, DirectionalShadow(light, worldPos, Ns, dot(Ns, L), noise), light.shadowParams.z);
            if (light.shadowViewIndex >= 0 && ReceiveShadows >= 0.5)
                part *= SkyCloudShadow(worldPos, L);
#endif
        }
        arriving = uint4(0, 1, 2, 3) == i ? part.xxxx : arriving;
    }
    return arriving;
}

// 'arriving': its component of DirectionalLightsArriving.
float3 CalculateDirectionalLight(DirectionalLightGPU light, LitSurface s, float arriving)
{
    if (arriving <= 0.0)
        return float3(0, 0, 0);
    return EvaluateDirectLight(s, normalize(-light.direction), light.color * light.intensity, light.look.x, light.look.y) * arriving;
}

// Distance falloff of a local light, windowed to exactly zero at 'range' (Karis 2013: (1 - (d / range)^4)^2).
//   LIGHT_FALLOFF_SMOOTH          1 / (1 + d^2): the curve the old attenuation vector {1, 0, 1} produced; never above 1 near the light
//   LIGHT_FALLOFF_INVERSE_SQUARE  1 / d^2, how light really fades; clamped at 1 cm so a surface touching the bulb stays finite
// Changing the falloff model is a change to this one function.
float LightDistanceAttenuation(float distance, float range, uint falloff)
{
    float ratio2 = (distance * distance) / (range * range);
    float window = saturate(1.0 - ratio2 * ratio2);      // 1 - (d / range)^4
    const float d2 = distance * distance;
    const float curve = falloff == LIGHT_FALLOFF_INVERSE_SQUARE ? 1.0 / max(d2, 0.0001) : 1.0 / (1.0 + d2);
    return (window * window) * curve;
}

// One point or spot light (an element of localLights).
float3 CalculateLocalLight(LightGPU light, float3 worldPos, LitSurface s)
{
    float3 toLight = light.position - worldPos;
    float distance = max(length(toLight), 0.0001);       // avoid L / 0 when the surface is at the light
    
    if (distance > light.range)
        return float3(0, 0, 0);
    
    float3 L = toLight / distance;
    float attenuation = LightDistanceAttenuation(distance, light.range, light.falloff);
    
    if (light.type == LIGHT_TYPE_SPOT)
        attenuation *= saturate(dot(-L, light.direction) * light.spotScale + light.spotOffset);
    
    if (attenuation <= 0.0)
        return float3(0, 0, 0);
    
    // a bulb of radius r seen from 'distance' away: half its angular size as added alpha (Karis' sphere light widening)
    const float sourceWidth = saturate(light.sourceRadius / (2.0 * distance));
    float3 lit = EvaluateDirectLight(s, L, light.color * attenuation, sourceWidth, light.specularScale);

#if ENABLE_SHADOWS
    // the lookup is the expensive part: only for a light that actually reaches this pixel
    if (light.shadowIndex >= 0 && light.shadowStrength > 0.0 && any(lit > 0.0))
    {
        const float3 Ns = ShadowNormal(s.normal, s.geometric, L);
        lit *= lerp(1.0, LocalShadow(light, worldPos, Ns, dot(Ns, L)), light.shadowStrength);
    }
#endif
    return lit;
}

// The cluster of this pixel. 'svPosition' is the pixel shader's SV_POSITION: xy = pixel coordinates in the render
// target, w = w_clip (as it is: not 1 / w_clip, which is what GLSL gives), and for a perspective projection that IS the view-space depth.
// The slice formula is the one LightClusterer uses on the CPU (the unit tests drive both from the same constants).
uint ClusterIndexOf(float4 svPosition)
{
    float viewZ = svPosition.w;
    int slice = (int)floor(log(max(viewZ, 1e-4)) * clusterSliceScale + clusterSliceBias);
    slice = clamp(slice, 0, (int)clusterGrid.z - 1);
    
    uint2 tile = min((uint2)(svPosition.xy * clusterTilesPerPixel), clusterGrid.xy - 1);
    return tile.x + tile.y * clusterGrid.x + (uint)slice * (clusterGrid.x * clusterGrid.y);
}

// All local lights that reach this pixel. The ONE place that decides which lights a pixel considers: every
// lit shader calls it.
float3 ShadeLocalLights(float4 svPosition, float3 worldPos, LitSurface s)
{
    float3 result = float3(0, 0, 0);
    
    if (lightCullingMode == LIGHT_CULLING_NONE)
    {
        // Reference path: every light, every pixel.
        [loop]
        for (uint i = 0; i < localLightCount; ++i)
        {
            result += CalculateLocalLight(localLights[i], worldPos, s);
        }
    }
    else
    {
        // Only the lights listed for this pixel's cluster.
        uint2 range = clusterRanges[ClusterIndexOf(svPosition)];   // x = offset, y = count
        
        [loop]
        for (uint i = 0; i < range.y; ++i)
        {
            result += CalculateLocalLight(localLights[clusterLightIndices[range.x + i]], worldPos, s);
        }
    }
    return result;
}

// Debug view (LIGHT_CULLING_HEATMAP): how many lights does this pixel's cluster hold?
// dark = none, blue = few, green = some, red = 32 or more.
float3 LightHeatmap(float4 svPosition)
{
    uint count = clusterRanges[ClusterIndexOf(svPosition)].y;
    if (count == 0)
        return float3(0.02, 0.02, 0.04);
    
    float t = saturate((float)count / 32.0);
    float3 cool = float3(0.0, 0.25, 1.0);
    float3 mid = float3(0.0, 1.0, 0.2);
    float3 hot = float3(1.0, 0.1, 0.0);
    return (t < 0.5) ? lerp(cool, mid, t * 2.0) : lerp(mid, hot, t * 2.0 - 1.0);
}

// LINEAR WORKFLOW. Everything the lighting maths touches is LINEAR light:
//   - colour textures (albedo, emissive, the sky) are stored as RGBA8_SRGB, so the GPU converts them to linear when
//     sampling (ImageLoader / the slot table decide which textures are colours); data textures are never converted;
//   - material colours (diffuseColor, emissiveColor, light colours, ambient) are linear values.
// Every pixel shader WRITES that linear HDR light (values above 1.0 are fine) into the floating point scene target. Exposure,
// the tone mapping curve and the display encoding happen once, in the last pass of the picture: see tonemap.hlsli and
// Tonemap.ps.hlsl. (Before, every shader tone mapped and encoded its own output, so blending and anything after it worked on
// clamped, already encoded values.)

// Normals must be transformed by the INVERSE TRANSPOSE of the model matrix, not by the matrix itself: with a non-uniform
// scale (a sphere stretched into an egg in the editor) the plain matrix tilts every normal and the lighting looks wrong.
// For row vectors the cofactor matrix equals det * inverse-transpose, so multiplying by it (and undoing the sign of a
// mirroring matrix) gives the right direction without needing an inverse.
float3 TransformNormalToWorld(float3 n, float4x4 m)
{
    const float3 r0 = m[0].xyz;
    const float3 r1 = m[1].xyz;
    const float3 r2 = m[2].xyz;
    const float3x3 cofactor = float3x3(cross(r1, r2), cross(r2, r0), cross(r0, r1));
    const float det = dot(r0, cross(r1, r2));
    return normalize(mul(n, cofactor) * (det < 0.0 ? -1.0 : 1.0));
}

StandardVertexOutput StandardVertexShader(StandardVertexInput input)
{
    StandardVertexOutput output;

    // this instance's world matrix (for a skinned mesh: its Animator entity's)
    const float4x4 Model = LoadWorldMatrix(input.instanceId);
    
    // Initialize local space data
    float4 localPos = float4(input.position, 1.0);
    float3 localNormal = float3(0.0, 0.0, 1.0);
    float3 localTangent = float3(1.0, 0.0, 0.0);
    
#if HAS_NORMAL_ATTRIBUTE
    localNormal = input.normal;
#endif

#if HAS_TANGENT_ATTRIBUTE
    localTangent = input.tangent.xyz;
#endif

    // ========================================================================
    // SKINNING TRANSFORMATION
    // ========================================================================
#if HAS_SKINNING_ATTRIBUTES
    
    // Accumulate weighted bone transformations
    float4 skinnedPos = float4(0.0, 0.0, 0.0, 0.0);
    float3 skinnedNormal = float3(0.0, 0.0, 0.0);
    float3 skinnedTangent = float3(0.0, 0.0, 0.0);
    
    // Normalize blend weights (safety check)
    float totalWeight = input.blendWeights.x + input.blendWeights.y + 
                       input.blendWeights.z + input.blendWeights.w;
    float4 normalizedWeights = input.blendWeights;
    if (totalWeight > 0.0001)
    {
        normalizedWeights /= totalWeight;
    }
    
    // Apply linear blend skinning (max 4 bones per vertex)
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float weight = normalizedWeights[i];
        
        // Skip bones with zero influence
        if (weight > 0.0001)
        {
            uint boneIndex = input.blendIndices[i];
            
            // Validate bone index
            if (boneIndex < 128)
            {
                float4x4 boneMatrix = BoneMatrices[boneIndex];
                
                // Transform and accumulate position
                // BoneMatrix = OffsetMatrix * AnimatedBoneTransform. It maps the mesh into the skeleton's ROOT space
                // (mesh -> bone -> animated skeleton space); the scene transform is applied below with Model.
                skinnedPos += weight * mul(localPos, boneMatrix);
                
#if HAS_NORMAL_ATTRIBUTE
                // Transform normal (only rotation/scale, no translation)
                skinnedNormal += weight * mul(localNormal, (float3x3)boneMatrix);
#endif
                
#if HAS_TANGENT_ATTRIBUTE
                // Transform tangent
                skinnedTangent += weight * mul(localTangent, (float3x3)boneMatrix);
#endif
            }
        }
    }
    
    // skinnedPos is in the skeleton's root space. Model is the world matrix of the entity that owns the Animator
    // (the C++ side puts it there), so a character moves, turns and scales like any other object.
    // (This used to skip Model: the character was always drawn at the origin and could not be moved.)
    output.worldPos = mul(skinnedPos, Model);
    output.position = mul(output.worldPos, ViewProjection);
    
#if HAS_NORMAL_ATTRIBUTE
    output.normal = TransformNormalToWorld(skinnedNormal, Model);
#if IS_GLASS
    output.glassScale = abs(dot(mul(normalize(skinnedNormal), (float3x3)Model), output.normal));
#endif
#endif
    
#if HAS_TANGENT_ATTRIBUTE
    // preserve handedness (w component)
    output.tangent = float4(normalize(mul(skinnedTangent, (float3x3)Model)), input.tangent.w);
#endif

#else  
    // NON-SKINNED TRANSFORMATION (Standard pipeline)
    output.worldPos = mul(localPos, Model);
    output.position = mul(output.worldPos, ViewProjection);
    
#if HAS_NORMAL_ATTRIBUTE
    output.normal = TransformNormalToWorld(localNormal, Model);
#if IS_GLASS
    output.glassScale = abs(dot(mul(normalize(localNormal), (float3x3)Model), output.normal));
#endif
#endif
    
#if HAS_TANGENT_ATTRIBUTE
    output.tangent = float4(normalize(mul(localTangent, (float3x3)Model)), input.tangent.w);
#endif
    
#endif  // End HAS_SKINNING_ATTRIBUTES

    // ========================================================================
    // PASS-THROUGH ATTRIBUTES (same for skinned and non-skinned)
    // ========================================================================
    
#if HAS_TEXCOORDS_ATTRIBUTE
    output.texCoord = input.texCoord;
#endif
    
#if HAS_SECOND_UV_ATTRIBUTE
    output.texCoord1 = input.texCoord1;
#endif
    
#if HAS_VERTEX_COLOR_ATTRIBUTE
    output.color = input.color;
#endif

    // View vector (vertex -> camera), NOT normalized here: the pixel shaders normalize it per pixel (interpolating unit
    // vectors shortens them between vertices), and keeping its length is what lets distance fog know the real distance.
    output.viewDir = CameraPosition - output.worldPos.xyz;
    
#if IS_GLASS && !HAS_NORMAL_ATTRIBUTE
    output.glassScale = 1.0;
#endif

    // Pass time for animated effects
    output.time = Time;
#if GIVES_WAY
    output.gone = Instances[InstanceBase + input.instanceId].row0.w;
#endif
    
    return output;
}
#endif