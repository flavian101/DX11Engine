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

// ---- Natural variation (TerrainComponent::variation, the fraction of terrainLayers.w): 0 = every repeat of a texture is the same, as it was made.
//
// A repeat is seen as a repeat because every stone in it comes back at the same distance. So the layers are read at another place of their images
// every few metres (after Inigo Quilez, "texture repetition"). Where two places meet, each pixel takes one of the two by a fine grain: it is the
// same rock on both sides, and mixing them would take two samples in the place of one, and half as long again.
float Variation() { return saturate(frac(terrainLayers.w) * 2.0); }

// How far away in its image every layer is read here, in repeats. 'noise': 0..1, a few of its hills across what is seen.
float2 Elsewhere(float noise, float2 pixel)
{
    const float grain = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    const float i = floor(noise * 8.0 + (grain - 0.5) * 0.16);
    return frac(sin(float2(3.0, 7.0) * i) * 43.71);
}

// Lighter and darker, warmer and cooler country, tens of metres across: what is left of a ground's own look from far away. About 1.
float3 Country(float2 noise, float amount)
{
    const float big = noise.y - 0.5, middle = noise.x - 0.5;
    const float light = 1.0 + amount * (0.6 * big + 0.4 * middle);
    return light * (1.0 + amount * 0.16 * (big - middle) * float3(1.0, 0.1, -1.0));
}

// 'elsewhere', or nothing for layer 'k' of set 'set' that may not be read elsewhere: its height map moves the ground itself, which is worked out from the image as it is.
float2 ForLayer(float2 elsewhere, uint set, uint k)
{
#if TERRAIN_PATCH
    const bool moves = set == 0 ? (k < 4 ? PatchDisplaceA[k & 3] : PatchDisplaceB[k & 3]) > 0.0 : PatchBlend.z >= 0.5;
    if (moves) elsewhere = float2(0.0, 0.0);
#endif
    return elsewhere;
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
    LayerParams l;
    l.tile = i < 4 ? terrainTileA[i & 3] : terrainTileB[i & 3];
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
//
// Loops over the layers, that keep nothing per layer: most ground has one or two of the eight, and eight written out, with room for what each
// of them gives, made every pixel pay for eight. The heights have to be known before anything can be mixed by them, so where layers meet their
// images are read twice (the second time out of the cache).
LayerMix SampleLayers(uint set, float2 p, float2 dx, float2 dy, float4 wA, float4 wB, float2 elsewhere)
{
    const uint4 slices = SlicesOf(set);
    const uint colorMask = slices.x, surfaceMask = slices.y, first = slices.z, count = slices.w;
    const float blend = saturate(terrainLayers.x);
    const float most = max(max(max(wA.x, wA.y), max(wA.z, wA.w)), max(max(wB.x, wB.y), max(wB.z, wB.w)));
    const bool byHeights = blend > 0.0 && most < 0.999;         // one layer alone wins at any height

    float highest = -1.0;
    [branch] if (byHeights)
    {
        [loop] for (uint i = 0; i < 8; ++i)
        {
            const float weight = i < 4 ? wA[i & 3] : wB[i & 3];
            [branch] if (weight > 0.001)
            {
                float height = 0.5;                                  // (what has no image stands in the middle)
#if HAS_TERRAIN_LAYER_ARRAYS
                [branch] if (i < count)
                {
                    const float tile = max(LayerOf(set, i).tile, 0.1);
                    height = terrainLayerColor.SampleGrad(standardSampler, float3(p / tile + ForLayer(elsewhere, set, i), first + i), dx / tile, dy / tile).a;
                }
#endif
                highest = max(highest, weight + height);
            }
        }
    }

    // Two mixes at once: by the painted weights, and by how close a layer's weight + height comes to the highest one here, within a band
    // 'depth' deep. (The second one's weights do not add up to 1: divided by their sum at the end.)
    const float depth = 0.25;
    float3 color = float3(0.0, 0.0, 0.0), normal = float3(0.0, 0.0, 0.0), colorH = float3(0.0, 0.0, 0.0), normalH = float3(0.0, 0.0, 0.0);
    float2 rest = float2(0.0, 0.0), restH = float2(0.0, 0.0);        // roughness, occlusion
    float sum = 0.0;
    [loop] for (uint k = 0; k < 8; ++k)
    {
        const float weight = k < 4 ? wA[k & 3] : wB[k & 3];
        [branch] if (weight > 0.001)
        {
            const LayerParams l = LayerOf(set, k);
            const float tile = max(l.tile, 0.1);
            const float2 uv = p / tile, gx = dx / tile, gy = dy / tile;
            const bool inArrays = k < count;
            const float2 at = uv + ForLayer(elsewhere, set, k);
            float4 colorHeight = float4(0.0, 0.0, 0.0, 0.5);         // rgb the colour, a the height
            float4 surface = float4(0.5, 0.5, 1.0, 1.0);             // rg the normal's x and y (0..1), b roughness, a occlusion
#if HAS_TERRAIN_LAYER_ARRAYS
            [branch] if (inArrays) colorHeight = terrainLayerColor.SampleGrad(standardSampler, float3(at, first + k), gx, gy);
#endif
            [branch] if (!inArrays || ((colorMask >> k) & 1u) == 0u)
                colorHeight.rgb = Mottled(l.color.rgb, uv, gx, gy);          // no image: the flat colour, mottled
#if HAS_TERRAIN_LAYER_SURFACE
            [branch] if (inArrays && ((surfaceMask >> k) & 1u) != 0u) surface = terrainLayerSurface.SampleGrad(standardSampler, float3(at, first + k), gx, gy);
#endif
            float3 n = float3(surface.rg * 2.0 - 1.0, 0.0);
            if (dataChannels.w > 0.5)
                n.y = -n.y;                                   // a DirectX-style map (green down) -> the engine's OpenGL style
            n.z = sqrt(saturate(1.0 - dot(n.xy, n.xy)));
            const float2 both = float2(l.color.a * surface.b, surface.a);

            color += colorHeight.rgb * weight;
            normal += n * weight;
            rest += both * weight;
            const float byHeight = byHeights ? max(weight + colorHeight.a - (highest - depth), 0.0) : weight;
            colorH += colorHeight.rgb * byHeight;
            normalH += n * byHeight;
            restH += both * byHeight;
            sum += byHeight;
        }
    }
    if (sum > 0.0)
    {
        const float share = blend / sum;
        color = color * (1.0 - blend) + colorH * share;
        normal = normal * (1.0 - blend) + normalH * share;
        rest = rest * (1.0 - blend) + restH * share;
    }

    LayerMix mix;
    mix.color = color;
    mix.normal = normalize(float3(normal.xy * normalScale, normal.z));
    mix.roughness = rest.x;
    mix.occlusion = rest.y;
    return mix;
}

// The three planes the layers are laid on: 0 the view from above (world x / z), 1 the upright one facing x, 2 the upright one facing z.
struct Plane
{
    float  weight;
    float2 p, dx, dy;       // the position on it in metres, and its screen derivatives
    float3 T, B;            // which way the image's x and y run in the world, on ground facing N
};

// On an upright plane the image's top is up the wall, and it reads left to right for someone facing the wall.
Plane PlaneOf(uint i, float3 weights, float3 p, float3 dpdx, float3 dpdy, float3 N, float4 tangent)
{
    Plane o;
    o.weight = i == 0 ? weights.y : i == 1 ? weights.x : weights.z;
    o.p = p.xz;
    o.dx = dpdx.xz;
    o.dy = dpdy.xz;
    // the same tangent frame CalculateWorldNormal builds (common.hlsli); a mesh without tangents has none, and no normal map from above
    float3 right = tangent.xyz;
    float3 up = float3(0.0, 0.0, 0.0);
    if (i > 0)
    {
        const float side = i == 1 ? (N.x < 0.0 ? -1.0 : 1.0) : (N.z < 0.0 ? 1.0 : -1.0);
        right = i == 1 ? float3(0.0, 0.0, side) : float3(side, 0.0, 0.0);
        up = float3(0.0, 1.0, 0.0);
        o.p  = float2(dot(p, right), -p.y);
        o.dx = float2(dot(dpdx, right), -dpdx.y);
        o.dy = float2(dot(dpdy, right), -dpdy.y);
    }
    const float3 along = right - N * dot(right, N);
    o.T = along * rcp(max(length(along), 1e-6));
    o.B = cross(N, o.T) * tangent.w;
    if (i > 0) o.B = normalize(up - N * dot(up, N));
    return o;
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


SceneOutput main(StandardVertexOutput input)
{
#if TERRAIN_PATCH && !TERRAIN_CLIFF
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
#if TERRAIN_CLIFF
    // rock, where the ground's own paint does not go on into it; on its ledges what lies there
    const uint rockLayer = (uint)PatchCliffLayers.x, ledgeLayer = (uint)PatchCliffLayers.y;
    const uint4 firstFour = uint4(0, 1, 2, 3), lastFour = uint4(4, 5, 6, 7);
    wA = lerp(wA, float4(firstFour == rockLayer), input.cliff.x);
    wB = lerp(wB, float4(lastFour == rockLayer), input.cliff.x);
    const float ledge = input.cliff.w * input.cliff.x;
    wA = lerp(wA, float4(firstFour == ledgeLayer), ledge);
    wB = lerp(wB, float4(lastFour == ledgeLayer), ledge);
#endif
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
#if HAS_NORMAL_ATTRIBUTE && HAS_TANGENT_ATTRIBUTE
    const float4 tangent = float4(normalize(input.tangent.xyz), input.tangent.w);
#else
    const float4 tangent = float4(0.0, 0.0, 0.0, 0.0);
#endif

    // Every plane that counts here, and on it every biome that has a share ('shares': sets 0..3, adding up to 1), mixed by its share: the
    // layer ROLES (the painted weights) are the same for all of them, only whose ground fills each role changes across a blend.
    // Loops, so that SampleLayers (long: 8 layers written out) is in the program ONCE. Written out for each plane it was in there six times,
    // and compiling that took half a minute. Most ground is one plane and one biome: one turn.
#if TERRAIN_PATCH
    const float2 noise = input.country;                 // (worked out by the corner: it is smooth over metres, and small triangles make a pixel's work dear)
#else
    const float2 noise = CountryAt(p);
#endif
    float2 elsewhere = float2(0.0, 0.0);
    [branch] if (Variation() > 0.0) elsewhere = Elsewhere(noise.x, input.position.xy);
    const uint biomes = shares.x >= 0.999 ? 1 : 4;
    [loop] for (uint i = 0; i < 3; ++i)
    {
        const Plane plane = PlaneOf(i, planes, p, dpdx, dpdy, N, tangent);
        [branch] if (plane.weight > 0.0)
        {
            float3 normal = float3(0.0, 0.0, 0.0);
            [loop] for (uint set = 0; set < biomes; ++set)
            {
                const float share = biomes == 1 ? 1.0 : shares[set];
                [branch] if (share > 0.001)
                {
                    const LayerMix m = SampleLayers(set, plane.p, plane.dx, plane.dy, wA, wB, elsewhere);
                    color += m.color * (share * plane.weight);
                    normal += m.normal * share;
                    roughnessSum += m.roughness * (share * plane.weight);
                    occlusionSum += m.occlusion * (share * plane.weight);
                }
            }
            normal = normalize(normal);
            worldNormal += normalize(plane.T * normal.x + plane.B * normal.y + N * normal.z) * plane.weight;
        }
    }
    N = normalize(worldNormal);
    [branch] if (Variation() > 0.0) color *= Country(noise, Variation());
#if TERRAIN_CLIFF
    color *= (0.45 + 1.1 * input.cliff.z) * lerp(1.0, input.cliff.y, 0.75);
    occlusionSum *= input.cliff.y;
#endif

    Surface surface;
    surface.baseColor = color;
    surface.alpha     = 1.0;
    surface.normal    = N;
    surface.metallic  = saturate(metallic);
    surface.roughness = clamp(roughnessSum, MIN_ROUGHNESS, 1.0);       // each layer's own (its map times its number)
    surface.occlusion = saturate(occlusionSum);
    surface.emissive  = emissiveColor.rgb * emissiveIntensity;
    surface.uv        = gridUV;
    MaterialLayers(surface);

    // Debug view: lights per cluster (Renderer environment: LightCullingMode::ClusterHeatmap)
    if (lightCullingMode == LIGHT_CULLING_HEATMAP)
        return Unshaded(float4(LightHeatmap(input.position), 1.0));

    // linear HDR light: the tone-mapping pass does exposure, the curve and the display encoding
    float3 ambient;
    const float3 colorLit = ShadeSurface(surface, input, V, ambient);
    return Shaded(float4(colorLit, 1.0), ambient);
}
