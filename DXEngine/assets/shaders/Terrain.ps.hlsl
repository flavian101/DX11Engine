// Terrain.ps.hlsl: the surface shader of the Terrain shading model: up to 8 ground texture layers (a colour and a normal map each) blended by the
// weights painted on the terrain, then lit exactly like Lit (the SAME ShadeSurface: lights, shadows, sky lighting).
//
//   weights : two RGBA8 images (terrainSplat0 = layers 0..3, terrainSplat1 = layers 4..7), one texel per ground sample, written by the editor's
//             paint tool (Splatmap / TerrainSplatGpu). No images bound (nothing painted yet) = layer 0 everywhere.
//   layers  : layer i is a colour (terrainAlbedo<i>) and a tangent-space normal map (terrainNormal<i>), laid on the ground as a map seen from above: the
//             texture coordinate is the WORLD x / z divided by the layer's size in metres (terrainTileA / terrainTileB), so a texture keeps its size
//             whatever the size of the terrain, and neighbouring terrains line up. A layer with no colour texture shows the material's flat colour for it (terrainColor; by default TerrainLayers.h:
//             grass, dirt, rock ...), so a terrain can be painted before any image exists; one with no normal map is flat.
//   the rest: roughness and metallic are the material's own numbers (one value for the whole ground); the surface is opaque.
//
// Each HAS_TERRAIN_* define is on only when that texture is bound (the slot table makes them), so a terrain with three layers samples three.
//
//
// Cliffs (triplanar): seen only from above, a texture is smeared down a steep face. So a layer is also laid on the two upright planes (facing x
// and facing z) and the three are blended by which way the ground faces. Ground up to about 30 degrees takes the view from above alone (and costs
// what it did); only steeper ground samples the upright ones.
//
// Note: the layers are mapped by world position, so a terrain that is ROTATED turns the lighting of its normal maps on flat ground (not on the
// upright planes, and not the textures themselves).

#include "common.hlsli"
#include "surface.hlsli"

// A layer with a flat colour is not one flat sheet of it: patches a repeat ('tile') across and finer ones, a little lighter and
// darker (hardly at all on bright ones: snow stays smooth). 'p' is in repeats; detail smaller than a pixel fades out.
float MottleValue(float2 q)
{
    const int2 i = int2(floor(q));
    float2 t = frac(q);
    t = t * t * (3.0 - 2.0 * t);
    float4 v;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        const int2 c = i + int2(k & 1, k >> 1);
        uint h = asuint(c.x) * 0x8da6b343u + asuint(c.y) * 0xd8163841u;
        h = (h ^ (h >> 13)) * 0x5bd1e995u;
        v[k] = (h ^ (h >> 15)) * (1.0 / 4294967295.0);
    }
    return lerp(lerp(v.x, v.y, t.x), lerp(v.z, v.w, t.x), t.y);
}

float3 Mottled(float3 color, float2 p, float2 dx, float2 dy)
{
    const float pixel = max(length(dx), length(dy));
    float m = (MottleValue(p * 0.23) - 0.5) * saturate(2.0 - pixel)
            + (MottleValue(p * 1.3 + 17.0) - 0.5) * 0.7 * saturate(1.5 - pixel * 3.0)
            + (MottleValue(p * 6.1 + 41.0) - 0.5) * 0.45 * saturate(1.5 - pixel * 14.0);
    const float brightness = dot(color, float3(0.2126, 0.7152, 0.0722));
    return color * (1.0 + lerp(0.4, 0.06, saturate(brightness * 1.8)) * m);
}

float3 LayerColor0(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_0
    return terrainAlbedo0.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[0].rgb, p, dx, dy);
#endif
}

float3 LayerNormal0(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_0
    float3 n = terrainNormal0.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor1(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_1
    return terrainAlbedo1.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[1].rgb, p, dx, dy);
#endif
}

float3 LayerNormal1(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_1
    float3 n = terrainNormal1.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor2(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_2
    return terrainAlbedo2.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[2].rgb, p, dx, dy);
#endif
}

float3 LayerNormal2(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_2
    float3 n = terrainNormal2.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor3(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_3
    return terrainAlbedo3.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[3].rgb, p, dx, dy);
#endif
}

float3 LayerNormal3(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_3
    float3 n = terrainNormal3.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor4(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_4
    return terrainAlbedo4.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[4].rgb, p, dx, dy);
#endif
}

float3 LayerNormal4(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_4
    float3 n = terrainNormal4.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor5(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_5
    return terrainAlbedo5.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[5].rgb, p, dx, dy);
#endif
}

float3 LayerNormal5(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_5
    float3 n = terrainNormal5.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor6(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_6
    return terrainAlbedo6.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[6].rgb, p, dx, dy);
#endif
}

float3 LayerNormal6(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_6
    float3 n = terrainNormal6.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

float3 LayerColor7(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_ALBEDO_7
    return terrainAlbedo7.SampleGrad(standardSampler, p, dx, dy).rgb;
#else
    return Mottled(terrainColor[7].rgb, p, dx, dy);
#endif
}

float3 LayerNormal7(float2 p, float2 dx, float2 dy)
{
#if HAS_TERRAIN_NORMAL_7
    float3 n = terrainNormal7.SampleGrad(standardSampler, p, dx, dy).rgb * 2.0 - 1.0;
    if (dataChannels.w > 0.5)
        n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
    return n;
#else
    return float3(0.0, 0.0, 1.0);
#endif
}

// All layers, laid on one plane and blended by their painted weights. 'p' is the position on the plane in metres ('dx', 'dy' its screen
// derivatives): each layer divides by its own size.
void SampleLayers(float2 p, float2 dx, float2 dy, float4 wA, float4 wB, out float3 color, out float3 normal)
{
    const float4 tileA = max(terrainTileA, float4(0.1, 0.1, 0.1, 0.1));
    const float4 tileB = max(terrainTileB, float4(0.1, 0.1, 0.1, 0.1));
    color =
          LayerColor0(p / tileA.x, dx / tileA.x, dy / tileA.x) * wA.x + LayerColor1(p / tileA.y, dx / tileA.y, dy / tileA.y) * wA.y
        + LayerColor2(p / tileA.z, dx / tileA.z, dy / tileA.z) * wA.z + LayerColor3(p / tileA.w, dx / tileA.w, dy / tileA.w) * wA.w
        + LayerColor4(p / tileB.x, dx / tileB.x, dy / tileB.x) * wB.x + LayerColor5(p / tileB.y, dx / tileB.y, dy / tileB.y) * wB.y
        + LayerColor6(p / tileB.z, dx / tileB.z, dy / tileB.z) * wB.z + LayerColor7(p / tileB.w, dx / tileB.w, dy / tileB.w) * wB.w;
    normal =
          LayerNormal0(p / tileA.x, dx / tileA.x, dy / tileA.x) * wA.x + LayerNormal1(p / tileA.y, dx / tileA.y, dy / tileA.y) * wA.y
        + LayerNormal2(p / tileA.z, dx / tileA.z, dy / tileA.z) * wA.z + LayerNormal3(p / tileA.w, dx / tileA.w, dy / tileA.w) * wA.w
        + LayerNormal4(p / tileB.x, dx / tileB.x, dy / tileB.x) * wB.x + LayerNormal5(p / tileB.y, dx / tileB.y, dy / tileB.y) * wB.y
        + LayerNormal6(p / tileB.z, dx / tileB.z, dy / tileB.z) * wB.z + LayerNormal7(p / tileB.w, dx / tileB.w, dy / tileB.w) * wB.w;
    normal.xy *= normalScale;
    normal = normalize(normal);
}

// How much each plane counts for ground facing 'n': x = the plane facing x, y = the view from above, z = the plane facing z.
float3 PlaneWeights(float3 n)
{
    float3 w = n * n;
    w *= w;
    w /= w.x + w.y + w.z;
    w = saturate(w - 0.1);                      // a little of a plane is none of it: gentle ground is seen from above only
    return w / (w.x + w.y + w.z);
}

// A normal map's normal from an upright plane, on ground facing 'n': the map's x runs along 'right' and its y up the wall.
float3 UprightNormal(float3 n, float3 right, float3 map)
{
    const float3 up = float3(0.0, 1.0, 0.0);
    const float3 T = normalize(right - n * dot(right, n));
    const float3 B = normalize(up - n * dot(up, n));
    return normalize(T * map.x + B * map.y + n * map.z);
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

#if HAS_NORMAL_ATTRIBUTE
    float3 N = normalize(input.normal);
#else
    float3 N = float3(0.0, 1.0, 0.0);
#endif

    const float3 p = input.worldPos.xyz;
    const float3 dpdx = ddx(p), dpdy = ddy(p);
    const float3 planes = PlaneWeights(N);

    float3 color = float3(0.0, 0.0, 0.0);
    float3 worldNormal = float3(0.0, 0.0, 0.0);

    // the view from above: world x / z
    [branch] if (planes.y > 0.0)
    {
        float3 planeColor, tangentNormal;
        SampleLayers(p.xz, dpdx.xz, dpdy.xz, wA, wB, planeColor, tangentNormal);
        float3 n = N;
#if HAS_NORMAL_ATTRIBUTE && HAS_TANGENT_ATTRIBUTE
        // the same tangent frame CalculateWorldNormal builds (common.hlsli)
        float3 T = normalize(input.tangent.xyz);
        T = normalize(T - dot(T, N) * N);
        const float3 B = normalize(cross(N, T) * input.tangent.w);
        n = normalize(mul(tangentNormal, float3x3(T, B, N)));
#endif
        color += planeColor * planes.y;
        worldNormal += n * planes.y;
    }

    // the upright planes. An image's top is up the wall, and it reads left to right for someone facing the wall.
    [branch] if (planes.x > 0.0)
    {
        const float side = N.x < 0.0 ? -1.0 : 1.0;
        float3 planeColor, tangentNormal;
        SampleLayers(float2(p.z * side, -p.y), float2(dpdx.z * side, -dpdx.y), float2(dpdy.z * side, -dpdy.y), wA, wB, planeColor, tangentNormal);
        color += planeColor * planes.x;
        worldNormal += UprightNormal(N, float3(0.0, 0.0, side), tangentNormal) * planes.x;
    }
    [branch] if (planes.z > 0.0)
    {
        const float side = N.z < 0.0 ? 1.0 : -1.0;
        float3 planeColor, tangentNormal;
        SampleLayers(float2(p.x * side, -p.y), float2(dpdx.x * side, -dpdx.y), float2(dpdy.x * side, -dpdy.y), wA, wB, planeColor, tangentNormal);
        color += planeColor * planes.z;
        worldNormal += UprightNormal(N, float3(side, 0.0, 0.0), tangentNormal) * planes.z;
    }
    N = normalize(worldNormal);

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
