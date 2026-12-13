// Terrain.ps.hlsl: the surface shader of the Terrain shading model: up to 8 ground texture layers (a colour and a normal map each) blended by the
// weights painted on the terrain, then lit exactly like Lit (the SAME ShadeSurface: lights, shadows, sky lighting).
//
//   weights : two RGBA8 images (terrainSplat0 = layers 0..3, terrainSplat1 = layers 4..7), one texel per ground sample, written by the editor's
//             paint tool (Splatmap / TerrainSplatGpu). No images bound (nothing painted yet) = layer 0 everywhere.
//   layers  : layer i is a colour (terrainAlbedo<i>) and a tangent-space normal map (terrainNormal<i>), laid on the ground as a map seen from above: the
//             texture coordinate is the WORLD x / z divided by the layer's size in metres (terrainTileA / terrainTileB), so a texture keeps its size
//             whatever the size of the terrain, and neighbouring terrains line up. A layer with no colour texture shows a flat default colour (TerrainLayers.h:
//             grass, dirt, rock ...), so a terrain can be painted before any image exists; one with no normal map is flat.
//   the rest: roughness and metallic are the material's own numbers (one value for the whole ground); the surface is opaque.
//
// Each HAS_TERRAIN_* define is on only when that texture is bound (the slot table makes them), so a terrain with three layers samples three.
//
// Note: the layers are mapped by world position, so a terrain that is ROTATED turns its normal maps' lighting but not the textures themselves.

#include "common.hlsli"
#include "surface.hlsli"

float3 LayerColor0(float2 p)
{
#if HAS_TERRAIN_ALBEDO_0
    return terrainAlbedo0.Sample(standardSampler, p).rgb;
#else
    return float3(0.12, 0.25, 0.07);
#endif
}

float3 LayerNormal0(float2 p)
{
#if HAS_TERRAIN_NORMAL_0
    float3 n = terrainNormal0.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor1(float2 p)
{
#if HAS_TERRAIN_ALBEDO_1
    return terrainAlbedo1.Sample(standardSampler, p).rgb;
#else
    return float3(0.30, 0.20, 0.10);
#endif
}

float3 LayerNormal1(float2 p)
{
#if HAS_TERRAIN_NORMAL_1
    float3 n = terrainNormal1.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor2(float2 p)
{
#if HAS_TERRAIN_ALBEDO_2
    return terrainAlbedo2.Sample(standardSampler, p).rgb;
#else
    return float3(0.30, 0.30, 0.30);
#endif
}

float3 LayerNormal2(float2 p)
{
#if HAS_TERRAIN_NORMAL_2
    float3 n = terrainNormal2.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor3(float2 p)
{
#if HAS_TERRAIN_ALBEDO_3
    return terrainAlbedo3.Sample(standardSampler, p).rgb;
#else
    return float3(0.55, 0.45, 0.28);
#endif
}

float3 LayerNormal3(float2 p)
{
#if HAS_TERRAIN_NORMAL_3
    float3 n = terrainNormal3.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor4(float2 p)
{
#if HAS_TERRAIN_ALBEDO_4
    return terrainAlbedo4.Sample(standardSampler, p).rgb;
#else
    return float3(0.80, 0.82, 0.85);
#endif
}

float3 LayerNormal4(float2 p)
{
#if HAS_TERRAIN_NORMAL_4
    float3 n = terrainNormal4.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor5(float2 p)
{
#if HAS_TERRAIN_ALBEDO_5
    return terrainAlbedo5.Sample(standardSampler, p).rgb;
#else
    return float3(0.10, 0.10, 0.08);
#endif
}

float3 LayerNormal5(float2 p)
{
#if HAS_TERRAIN_NORMAL_5
    float3 n = terrainNormal5.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor6(float2 p)
{
#if HAS_TERRAIN_ALBEDO_6
    return terrainAlbedo6.Sample(standardSampler, p).rgb;
#else
    return float3(0.35, 0.30, 0.12);
#endif
}

float3 LayerNormal6(float2 p)
{
#if HAS_TERRAIN_NORMAL_6
    float3 n = terrainNormal6.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor7(float2 p)
{
#if HAS_TERRAIN_ALBEDO_7
    return terrainAlbedo7.Sample(standardSampler, p).rgb;
#else
    return float3(0.45, 0.15, 0.10);
#endif
}

float3 LayerNormal7(float2 p)
{
#if HAS_TERRAIN_NORMAL_7
    float3 n = terrainNormal7.Sample(standardSampler, p).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

// The weights at a ground position given as 0..1 over the whole terrain. The images have one texel per ground sample, whose CENTRE is that sample
// (the mesh's coordinate 0..1 runs from the first sample to the last), so the coordinate is mapped onto the texel centres first.
void TerrainWeights(float2 gridUV, out float4 weightsA, out float4 weightsB)
{
    weightsA = float4(1.0, 0.0, 0.0, 0.0);
    weightsB = float4(0.0, 0.0, 0.0, 0.0);
#if HAS_TERRAIN_SPLAT_0
    float width, height;
    terrainSplat0.GetDimensions(width, height);
    const float2 size = float2(width, height);
    const float2 uv = (gridUV * (size - 1.0) + 0.5) / size;
    weightsA = terrainSplat0.Sample(linearClampSampler, uv);
#if HAS_TERRAIN_SPLAT_1
    weightsB = terrainSplat1.Sample(linearClampSampler, uv);
#endif
    // filtering keeps the sum at 1 (to within rounding): make it exact so the ground never gets darker between samples
    const float sum = dot(weightsA, float4(1.0, 1.0, 1.0, 1.0)) + dot(weightsB, float4(1.0, 1.0, 1.0, 1.0));
    if (sum > 0.0001)
    {
        weightsA /= sum;
        weightsB /= sum;
    }
    else
    {
        weightsA = float4(1.0, 0.0, 0.0, 0.0);
    }
#endif
}

float4 main(StandardVertexOutput input) : SV_Target
{
    const float3 V = normalize(input.viewDir);

#if HAS_TEXCOORDS_ATTRIBUTE
    const float2 gridUV = input.texCoord;
#else
    const float2 gridUV = float2(0.0, 0.0);
#endif

    float4 wA, wB;
    TerrainWeights(gridUV, wA, wB);

    // the ground seen from above: one texture coordinate per layer (its own size in metres)
    const float4 tileA = max(terrainTileA, float4(0.1, 0.1, 0.1, 0.1));
    const float4 tileB = max(terrainTileB, float4(0.1, 0.1, 0.1, 0.1));
    const float2 ground = input.worldPos.xz;

    float3 color =
          LayerColor0(ground / tileA.x) * wA.x + LayerColor1(ground / tileA.y) * wA.y
        + LayerColor2(ground / tileA.z) * wA.z + LayerColor3(ground / tileA.w) * wA.w
        + LayerColor4(ground / tileB.x) * wB.x + LayerColor5(ground / tileB.y) * wB.y
        + LayerColor6(ground / tileB.z) * wB.z + LayerColor7(ground / tileB.w) * wB.w;

    float3 tangentNormal =
          LayerNormal0(ground / tileA.x) * wA.x + LayerNormal1(ground / tileA.y) * wA.y
        + LayerNormal2(ground / tileA.z) * wA.z + LayerNormal3(ground / tileA.w) * wA.w
        + LayerNormal4(ground / tileB.x) * wB.x + LayerNormal5(ground / tileB.y) * wB.y
        + LayerNormal6(ground / tileB.z) * wB.z + LayerNormal7(ground / tileB.w) * wB.w;
    tangentNormal.xy *= normalScale;
    tangentNormal = normalize(tangentNormal);

#if HAS_NORMAL_ATTRIBUTE
    float3 N = normalize(input.normal);
#else
    float3 N = float3(0.0, 1.0, 0.0);
#endif
#if HAS_NORMAL_ATTRIBUTE && HAS_TANGENT_ATTRIBUTE
    // the same tangent frame CalculateWorldNormal builds (common.hlsli)
    float3 T = normalize(input.tangent.xyz);
    T = normalize(T - dot(T, N) * N);
    const float3 B = normalize(cross(N, T) * input.tangent.w);
    N = normalize(mul(tangentNormal, float3x3(T, B, N)));
#endif

    Surface surface;
    surface.baseColor = color;
    surface.alpha     = 1.0;
    surface.normal    = N;
    surface.metallic  = saturate(metallic);
    surface.roughness = clamp(roughness, MIN_ROUGHNESS, 1.0);
    surface.occlusion = 1.0;
    surface.emissive  = emissiveColor.rgb * emissiveIntensity;
    surface.uv        = gridUV;

    // Debug view: lights per cluster (Renderer environment: LightCullingMode::ClusterHeatmap)
    if (lightCullingMode == LIGHT_CULLING_HEATMAP)
        return float4(LightHeatmap(input.position), 1.0);

    // linear HDR light: the tone-mapping pass does exposure, the curve and the display encoding
    return float4(ShadeSurface(surface, input, V), 1.0);
}
