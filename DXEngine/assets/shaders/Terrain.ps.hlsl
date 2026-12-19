// Terrain.ps.hlsl: the surface shader of the Terrain shading model: up to 8 ground layers blended by the weights painted on the terrain, each a
// whole surface (colour, normal, roughness, occlusion, height), then lit exactly like Lit (the SAME ShadeSurface: lights, shadows, sky lighting).
//
//   biomes  : the GPU terrain may blend up to 3 other biomes' layers in (TerrainBlend): the biome mix (terrainMix) says how much of each set
//             of layers fills the painted layer roles here, and each set with a share is drawn and mixed by it. All its own biome = as before.
//
//   weights : two RGBA8 images (terrainSplat0 = layers 0..3, terrainSplat1 = layers 4..7), one texel per ground sample, written by the editor's
//             paint tool (Splatmap / TerrainSplatGpu). No images bound (nothing painted yet) = layer 0 everywhere.
//   layers  : two texture ARRAYS, one slice per layer (TerrainLayerArrays): terrainLayerColor (rgb colour, a height) and terrainLayerSurface
//             (rg normal x / y, b roughness, a occlusion). A layer is laid on the ground as a map seen from above: the texture coordinate is the
//             WORLD x / z divided by the layer's size in metres (terrainTileA / terrainTileB), so a texture keeps its size whatever the size of
//             the terrain, and neighbouring terrains line up. A layer with no colour image shows its flat colour (terrainColor.rgb), mottled, so
//             a terrain can be painted before any image exists; its roughness is terrainColor.a (times its roughness map).
//   heights : with height blending (terrainLayers.x) the layers' height maps decide where one gives way to another, over a soft band.
//   the rest: metallic is the material's own number; the surface is opaque.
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

// What one plane's layers give: the colour, the tangent-space normal, the roughness and the occlusion, each blended by the layers' weights.
struct LayerMix
{
    float3 color;
    float3 normal;
    float  roughness;
    float  occlusion;
};

// What layer 'i' of biome 'set' is: set 0 is the terrain's own layers (the material's numbers), sets 1..3 the other biomes it blends into
// (TerrainBlend: the terrain's draw carries their numbers, TerrainPatchBuffer).
struct LayerParams
{
    float  tile;            // metres per repeat
    float4 color;           // rgb the flat colour, a the roughness
};

LayerParams LayerOf(uint set, uint i)
{
    const float tiles[8] = { terrainTileA.x, terrainTileA.y, terrainTileA.z, terrainTileA.w, terrainTileB.x, terrainTileB.y, terrainTileB.z, terrainTileB.w };
    LayerParams l;
    l.tile = tiles[i];
    l.color = terrainColor[i];
#if TERRAIN_PATCH
    if (set > 0)
    {
        l.tile = PatchSetTile[(set - 1) * 2 + i / 4][i % 4];
        l.color = PatchSetColor[(set - 1) * 8 + i];
    }
#endif
    return l;
}

// Biome 'set's place in the layer arrays: x its colour images, y its surface images (bit i = its layer i), z its first slice, w how many of
// its layers have slices.
uint4 SlicesOf(uint set)
{
    uint4 info = uint4((uint)terrainLayers.y, (uint)terrainLayers.z, 0u, (uint)terrainLayers.w);
#if TERRAIN_PATCH
    if (set > 0)
        info = uint4((uint)PatchSetInfo[set - 1].x, (uint)PatchSetInfo[set - 1].y, (uint)PatchSetInfo[set - 1].w, (uint)PatchSetLayers[set - 1]);
#endif
    return info;
}

// One biome's layers, laid on one plane. 'p' is the position on the plane in metres ('dx', 'dy' its screen derivatives): each layer divides by
// its own size. The painted weights say how much of each layer is here; with height blending (terrainLayers.x) the layers' height maps then
// decide WHICH shows where the weights are mixed: the one that stands higher wins (stones out of sand), over a soft band so edges stay smooth.
// A layer with no weight here is not sampled at all.
LayerMix SampleLayers(uint set, float2 p, float2 dx, float2 dy, float4 wA, float4 wB)
{
    const float weights[8] = { wA.x, wA.y, wA.z, wA.w, wB.x, wB.y, wB.z, wB.w };
    const uint4 slices = SlicesOf(set);
    const uint colorMask = slices.x, surfaceMask = slices.y, first = slices.z, count = slices.w;

    float4 colorHeight[8];          // rgb the colour, a the height
    float4 surface[8];              // rg the normal's x and y (0..1), b roughness, a occlusion
    float  roughness[8];
    float  blended[8];
    float  highest = -1.0;
    [unroll] for (uint i = 0; i < 8; ++i)
    {
        colorHeight[i] = float4(0.0, 0.0, 0.0, 0.5);
        surface[i] = float4(0.5, 0.5, 1.0, 1.0);
        roughness[i] = 1.0;
        blended[i] = 0.0;
        [branch] if (weights[i] > 0.001)
        {
            const LayerParams l = LayerOf(set, i);
            roughness[i] = l.color.a;
            const float tile = max(l.tile, 0.1);
            const float2 uv = p / tile, gx = dx / tile, gy = dy / tile;
            const bool inArrays = i < count;
#if HAS_TERRAIN_LAYER_ARRAYS
            if (inArrays) colorHeight[i] = terrainLayerColor.SampleGrad(standardSampler, float3(uv, first + i), gx, gy);
#endif
            if (!inArrays || ((colorMask >> i) & 1u) == 0u)
                colorHeight[i].rgb = Mottled(l.color.rgb, uv, gx, gy);          // no image: the flat colour, mottled
#if HAS_TERRAIN_LAYER_SURFACE
            if (inArrays && ((surfaceMask >> i) & 1u) != 0u) surface[i] = terrainLayerSurface.SampleGrad(standardSampler, float3(uv, first + i), gx, gy);
#endif
            highest = max(highest, weights[i] + colorHeight[i].a);
        }
    }

    // Height blending: a layer counts by how close its weight + height comes to the highest one here, within a band 'depth' deep.
    const float blend = saturate(terrainLayers.x);
    const float depth = 0.25;
    float sum = 0.0;
    [unroll] for (uint j = 0; j < 8; ++j)
    {
        const float byHeight = weights[j] > 0.001 ? max(weights[j] + colorHeight[j].a - (highest - depth), 0.0) : 0.0;
        blended[j] = byHeight;
        sum += byHeight;
    }

    LayerMix mix;
    mix.color = float3(0.0, 0.0, 0.0);
    mix.normal = float3(0.0, 0.0, 0.0);
    mix.roughness = 0.0;
    mix.occlusion = 0.0;
    [unroll] for (uint k = 0; k < 8; ++k)
    {
        const float w = lerp(weights[k], sum > 0.0 ? blended[k] / sum : weights[k], blend);
        if (w <= 0.0) continue;
        float3 n = float3(surface[k].rg * 2.0 - 1.0, 0.0);
        if (dataChannels.w > 0.5)
            n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
        n.z = sqrt(saturate(1.0 - dot(n.xy, n.xy)));
        mix.color += colorHeight[k].rgb * w;
        mix.normal += n * w;
        mix.roughness += roughness[k] * surface[k].b * w;
        mix.occlusion += surface[k].a * w;
    }
    mix.normal.xy *= normalScale;
    mix.normal = normalize(mix.normal);
    return mix;
}

// Every biome that has a share here ('shares': sets 0..3, adding up to 1), each laid as above and mixed by its share: the layer ROLES (the
// painted weights) are the same for all of them, only whose ground fills each role changes across a blend.
LayerMix SampleBiomes(float2 p, float2 dx, float2 dy, float4 wA, float4 wB, float4 shares)
{
#if TERRAIN_PATCH
    LayerMix total;
    total.color = float3(0.0, 0.0, 0.0);
    total.normal = float3(0.0, 0.0, 1.0);
    total.roughness = 0.0;
    total.occlusion = 0.0;
    [branch] if (shares.x >= 0.999)
    {
        total = SampleLayers(0, p, dx, dy, wA, wB);         // one biome here (most of any terrain): no loop
    }
    else
    {
        float3 normal = float3(0.0, 0.0, 0.0);
        [loop] for (uint set = 0; set < 4; ++set)
        {
            const float share = shares[set];
            [branch] if (share > 0.001)
            {
                const LayerMix m = SampleLayers(set, p, dx, dy, wA, wB);
                total.color += m.color * share;
                normal += m.normal * share;
                total.roughness += m.roughness * share;
                total.occlusion += m.occlusion * share;
            }
        }
        total.normal = normalize(normal);
    }
    return total;
#else
    return SampleLayers(0, p, dx, dy, wA, wB);
#endif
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
#if TERRAIN_PATCH
    if (IsTerrainHole(input.terrainCell))
        discard;
#endif
    const float3 V = normalize(input.viewDir);

#if HAS_TEXCOORDS_ATTRIBUTE
    const float2 gridUV = input.texCoord;
#else
    const float2 gridUV = float2(0.0, 0.0);
#endif

    float4 wA, wB;
    TerrainWeights(gridUV, wA, wB);
#if TERRAIN_PATCH
    const float4 shares = TerrainShares(input.terrainCell);         // the biomes (TerrainBlend)
#else
    const float4 shares = float4(1.0, 0.0, 0.0, 0.0);
#endif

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
    float  roughnessSum = 0.0, occlusionSum = 0.0;

    // the view from above: world x / z
    [branch] if (planes.y > 0.0)
    {
        const LayerMix mix = SampleBiomes(p.xz, dpdx.xz, dpdy.xz, wA, wB, shares);
        float3 n = N;
#if HAS_NORMAL_ATTRIBUTE && HAS_TANGENT_ATTRIBUTE
        // the same tangent frame CalculateWorldNormal builds (common.hlsli)
        float3 T = normalize(input.tangent.xyz);
        T = normalize(T - dot(T, N) * N);
        const float3 B = normalize(cross(N, T) * input.tangent.w);
        n = normalize(mul(mix.normal, float3x3(T, B, N)));
#endif
        color += mix.color * planes.y;
        worldNormal += n * planes.y;
        roughnessSum += mix.roughness * planes.y;
        occlusionSum += mix.occlusion * planes.y;
    }

    // the upright planes. An image's top is up the wall, and it reads left to right for someone facing the wall.
    [branch] if (planes.x > 0.0)
    {
        const float side = N.x < 0.0 ? -1.0 : 1.0;
        const LayerMix mix = SampleBiomes(float2(p.z * side, -p.y), float2(dpdx.z * side, -dpdx.y), float2(dpdy.z * side, -dpdy.y), wA, wB, shares);
        color += mix.color * planes.x;
        worldNormal += UprightNormal(N, float3(0.0, 0.0, side), mix.normal) * planes.x;
        roughnessSum += mix.roughness * planes.x;
        occlusionSum += mix.occlusion * planes.x;
    }
    [branch] if (planes.z > 0.0)
    {
        const float side = N.z < 0.0 ? 1.0 : -1.0;
        const LayerMix mix = SampleBiomes(float2(p.x * side, -p.y), float2(dpdx.x * side, -dpdx.y), float2(dpdy.x * side, -dpdy.y), wA, wB, shares);
        color += mix.color * planes.z;
        worldNormal += UprightNormal(N, float3(side, 0.0, 0.0), mix.normal) * planes.z;
        roughnessSum += mix.roughness * planes.z;
        occlusionSum += mix.occlusion * planes.z;
    }
    N = normalize(worldNormal);

    Surface surface;
    surface.baseColor = color;
    surface.alpha     = 1.0;
    surface.normal    = N;
    surface.metallic  = saturate(metallic);
    surface.roughness = clamp(roughnessSum, MIN_ROUGHNESS, 1.0);       // each layer's own (its map times its number)
    surface.occlusion = saturate(occlusionSum);
    surface.emissive  = emissiveColor.rgb * emissiveIntensity;
    surface.uv        = gridUV;

    // Debug view: lights per cluster (Renderer environment: LightCullingMode::ClusterHeatmap)
    if (lightCullingMode == LIGHT_CULLING_HEATMAP)
        return float4(LightHeatmap(input.position), 1.0);

    // linear HDR light: the tone-mapping pass does exposure, the curve and the display encoding
    return float4(ShadeSurface(surface, input, V), 1.0);
}
