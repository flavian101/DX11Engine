// TerrainPatch.vs.hlsl: the GPU terrain (ROADMAP T5). One small grid, the PATCH (33 x 33 vertices at (gx, 0, gz)), is drawn once per quadtree
// node the CPU chose (TerrainQuadtree::Select); this shader puts each vertex on the ground.
//
//   the node    is in the instance's matrix, in the column a world matrix does not use: row0.w = its first column, row1.w = its first row,
//               row2.w = its level (it takes every 2^level-th sample). The rest of the matrix is the terrain's world matrix.
//   the ground  is t45, the heights with a one-sample RIM (texel (c + 1, r + 1) = sample (c, r)), so the slope at an edge is computed exactly
//               as the reference mesh (MeshResource::CreateTerrainChunk) computes it, the neighbour's height included where another terrain carries the ground on.
//   the slide   (geomorphing) of TerrainQuadtree::VertexPosition, which is the tested reference: over the last part of its range a vertex
//               slides onto the grid of the level above, and once there follows that grid's own slide (it CASCADES), so where a vertex ends
//               up depends only on where it is. Both sides of a join between two levels compute the same points: no cracks.
//
// Then the vertex is what the reference mesh's vertex at that sample is: the same position, normal, tangent and texture coordinate (MeshResource
// ChunkVertices), so Terrain.ps.hlsl (or any surface shader) shades it the same.
//
// The quadtree's GRID may be finer than the samples (PatchPerSample grid points per sample, when a layer displaces the ground): the node's
// corner and the vertex 'cr' are in grid points, and the heights are read at cr / PatchPerSample (between samples: bilinear).
//
// DISPLACEMENT (TerrainLayer::displacement): the vertex then moves along the ground's normal by the layers' height maps, blended by the paint
// weights and the height blending exactly as Terrain.ps.hlsl blends their colours, mid-grey = no move. A height map is read at the mip whose
// texels are about as far apart as this vertex is from its neighbours (its level, its slide included): coarser vertices see smoother
// heights, so the ground does not shimmer as they slide, and far away the displacement averages out to nothing. On steep ground (the
// pixel shader's upright planes) it fades out: a map laid from above would be smeared down a cliff. The shading normal stays the
// ground's: the layers' normal maps shade the detail, as in other engines' displacement.
//
// Defines: TERRAIN_PATCH (always), TERRAIN_PATCH_DEPTH_ONLY (the shadow pass: the position alone), TERRAIN_PATCH_HOLES (with it: the
// cell too, for ShadowCaster.ps.hlsl to leave the holes out of the shadow).

#include "common.hlsli"

Texture2D<float> terrainHeights : register(t45);
// the displacement's inputs (MeshDrawer::BindTerrainPatch; read only while a layer displaces)
Texture2D<float4> displaceSplat0 : register(t47);          // the paint weights, layers 0..3 (one texel per sample)
Texture2D<float4> displaceSplat1 : register(t48);          // layers 4..7
Texture2DArray<float4> displaceLayers : register(t49);     // the layer colour array: a = the height map

struct PatchVertexInput
{
    float3 position : POSITION;          // (gx, 0, gz), 0..32
    uint   instanceId : SV_InstanceID;
};

// Sample (c, r); c and r may be one past an edge (the rim)
float HeightTexel(int2 cr)
{
    return terrainHeights.Load(int3(cr + 1, 0));
}

// The height between samples, bilinear (exact on a sample: lerp by 0)
float HeightAt(float2 cr)
{
    const float2 base = floor(cr);
    const float2 f = cr - base;
    const int2 i = int2(base);
    const float h00 = HeightTexel(i), h10 = HeightTexel(i + int2(1, 0));
    const float h01 = HeightTexel(i + int2(0, 1)), h11 = HeightTexel(i + int2(1, 1));
    return lerp(lerp(h00, h10, f.x), lerp(h01, h11, f.x), f.y);
}

// The height of the ground at grid point 'cr'
float GroundAt(float2 cr)
{
    return HeightAt(cr / PatchPerSample);
}

bool Displaces()
{
    return any(PatchDisplaceA > 0.0) || any(PatchDisplaceB > 0.0) || PatchBlend.z > 0.5;
}

// How far one biome's layers ('set': 0 = the terrain's own, 1..3 the other biomes it blends into, TerrainBlend) move the ground at world
// 'worldXZ', with the paint 'weights', for vertices 'vertexSpacing' metres apart: Terrain.ps.hlsl's SampleLayers height blending, with the
// heights read at the mip that spacing calls for.
float DisplacementOf(uint set, float2 worldXZ, float vertexSpacing, float weights[8])
{
    float tiles[8] = { PatchTileA.x, PatchTileA.y, PatchTileA.z, PatchTileA.w, PatchTileB.x, PatchTileB.y, PatchTileB.z, PatchTileB.w };
    float amounts[8] = { PatchDisplaceA.x, PatchDisplaceA.y, PatchDisplaceA.z, PatchDisplaceA.w,
                         PatchDisplaceB.x, PatchDisplaceB.y, PatchDisplaceB.z, PatchDisplaceB.w };
    uint heightMask = (uint)PatchHeightMask, first = 0u, slices = (uint)PatchLayerSlices;
    if (set > 0)
    {
        const float4 tA = PatchSetTile[(set - 1) * 2], tB = PatchSetTile[(set - 1) * 2 + 1];
        const float4 dA = PatchSetDisplace[(set - 1) * 2], dB = PatchSetDisplace[(set - 1) * 2 + 1];
        [unroll] for (uint t = 0; t < 4; ++t) { tiles[t] = tA[t]; tiles[t + 4] = tB[t]; amounts[t] = dA[t]; amounts[t + 4] = dB[t]; }
        heightMask = (uint)PatchSetInfo[set - 1].z;
        first = (uint)PatchSetInfo[set - 1].w;
        slices = (uint)PatchSetLayers[set - 1];
    }

    float heights[8];
    float highest = -1.0;
    [unroll] for (uint i = 0; i < 8; ++i)
    {
        heights[i] = 0.5;
        [branch] if (weights[i] > 0.001)
        {
            [branch] if (i < slices && ((heightMask >> i) & 1u) != 0u)
            {
                const float tile = max(tiles[i], 0.1);
                const float mip = max(log2(vertexSpacing * PatchLayerTexels / tile) + 1.0, 0.0);      // a texel or two per vertex
                heights[i] = displaceLayers.SampleLevel(standardSampler, float3(worldXZ / tile, first + i), mip).a;
            }
            highest = max(highest, weights[i] + heights[i]);
        }
    }

    // height blending: as SampleLayers
    const float depth = 0.25;
    float blended[8];
    float sum = 0.0;
    [unroll] for (uint j = 0; j < 8; ++j)
    {
        blended[j] = weights[j] > 0.001 ? max(weights[j] + heights[j] - (highest - depth), 0.0) : 0.0;
        sum += blended[j];
    }
    const float blend = saturate(PatchHeightBlend);
    float offset = 0.0;
    [unroll] for (uint k = 0; k < 8; ++k)
    {
        const float w = lerp(weights[k], sum > 0.0 ? blended[k] / sum : weights[k], blend);
        offset += w * (heights[k] - 0.5) * amounts[k];
    }
    return offset;
}

// How far the layers move the ground at world 'worldXZ' (sample 'samplePos'), for vertices 'vertexSpacing' metres apart: the paint weights as
// Terrain.ps.hlsl has them (TerrainWeights), each biome's displacement mixed by its share as the pixel shader mixes their colours.
float Displacement(float2 worldXZ, float2 samplePos, float vertexSpacing)
{
    float4 wA = float4(1.0, 0.0, 0.0, 0.0), wB = float4(0.0, 0.0, 0.0, 0.0);
    [branch] if (PatchSplats > 0.5)
    {
        float width, height;
        displaceSplat0.GetDimensions(width, height);
        const float2 uv = (samplePos + 0.5) / float2(width, height);
        wA = displaceSplat0.SampleLevel(linearClampSampler, uv, 0.0);
        wB = PatchSplats > 1.5 ? displaceSplat1.SampleLevel(linearClampSampler, uv, 0.0) : float4(0.0, 0.0, 0.0, 0.0);
        const float sum = dot(wA, 1.0) + dot(wB, 1.0);
        if (sum > 0.0001) { wA /= sum; wB /= sum; }
        else { wA = float4(1.0, 0.0, 0.0, 0.0); wB = float4(0.0, 0.0, 0.0, 0.0); }
    }
    const float weights[8] = { wA.x, wA.y, wA.z, wA.w, wB.x, wB.y, wB.z, wB.w };

    const float4 shares = TerrainShares(samplePos);
    float offset = 0.0;
    [loop] for (uint set = 0; set < 4; ++set)
    {
        const float share = shares[set];
        [branch] if (share > 0.001)
            offset += share * DisplacementOf(set, worldXZ, vertexSpacing, weights);
    }
    return offset;
}

// How much of the ground facing 'n' is seen from above (Terrain.ps.hlsl's PlaneWeights(n).y): where the layers are laid from above
float FromAbove(float3 n)
{
    float3 w = n * n;
    w *= w;
    w /= w.x + w.y + w.z;
    w = saturate(w - 0.1);
    return w.y / max(w.x + w.y + w.z, 1e-5);
}

#if TERRAIN_PATCH_DEPTH_ONLY
struct PatchVertexOutput
{
    float4 position : SV_POSITION;
#if TERRAIN_PATCH_HOLES
    float2 terrainCell : TERRAINCELL;
#endif
};
#else
typedef StandardVertexOutput PatchVertexOutput;
#endif

PatchVertexOutput main(PatchVertexInput input)
{
    PatchVertexOutput output;

    const InstanceData d = Instances[InstanceBase + input.instanceId];
    const float3 node = float3(d.row0.w, d.row1.w, d.row2.w);
    const float4x4 Model = float4x4(float4(d.row0.xyz, 0.0), float4(d.row1.xyz, 0.0), float4(d.row2.xyz, 0.0), float4(d.row3.xyz, 1.0));

    uint width, height;
    terrainHeights.GetDimensions(width, height);
    const float2 last = (float2(width, height) - 3.0) * PatchPerSample;     // the last grid point: (columns - 1, rows - 1) samples
    const float2 halfSize = last * PatchSpacing * 0.5;                 // the ground is centred on the terrain's origin

    // the vertex in grid points; a node may reach past the far edge, and its vertices there fold onto it
    float2 cr = min(node.xy + input.position.xz * exp2(node.z), last);

    // the slide, cascaded through the levels above. 'reached': the level the vertex is on, its slide counted (for the displacement's mip;
    // both sides of a join reach the same, as they reach the same point)
    const uint levels = (uint)PatchLevels;
    float reached = node.z;
    [loop]
    for (uint level = (uint)node.z; level + 1 < levels; ++level)
    {
        const float2 xz = cr * PatchSpacing - halfSize;
        const float distance = length(float3(xz.x, GroundAt(cr), xz.y) - PatchEye);
        const float range = PatchFirstRange * exp2((float)level);
        const float start = range * (1.0 - 0.5 * PatchMorphFraction), end = range * 0.99;     // TerrainQuadtree::MorphStart / MorphEnd
        const float k = saturate((distance - start) / (end - start));
        reached = (float)level + k;
        if (k <= 0.0) break;
        const float big = exp2((float)level + 1.0);                    // the grid of the level above
        cr = min(cr - (cr - big * floor(cr / big)) * k, last);
        if (k < 1.0) break;                                            // still sliding: the levels above do not move it yet
    }

    const float2 samplePos = cr / PatchPerSample;                         // where it is in samples
    const float h = HeightAt(samplePos);
    float3 local = float3(cr.x * PatchSpacing - halfSize.x, h, cr.y * PatchSpacing - halfSize.y);

    // the slope from the samples on either side, as Heightfield::NormalAt and the reference mesh have it
    const float sampleSpacing = PatchSpacing * PatchPerSample;
    const float dhdx = (HeightAt(samplePos + float2(1.0, 0.0)) - HeightAt(samplePos - float2(1.0, 0.0))) / (2.0 * sampleSpacing);
    const float dhdz = (HeightAt(samplePos + float2(0.0, 1.0)) - HeightAt(samplePos - float2(0.0, 1.0))) / (2.0 * sampleSpacing);
    const float3 n = float3(-dhdx, 1.0, -dhdz) / sqrt(dhdx * dhdx + 1.0 + dhdz * dhdz);

    // the layers' displacement, along the normal (the layers are mapped by WORLD x / z, as the pixel shader maps them)
    [branch] if (Displaces())
    {
        const float2 worldXZ = mul(float4(local, 1.0), Model).xz;
        const float offset = Displacement(worldXZ, samplePos, PatchSpacing * exp2(reached)) * FromAbove(n);
        local += n * offset;
    }
    const float4 worldPos = mul(float4(local, 1.0), Model);

#if TERRAIN_PATCH_DEPTH_ONLY
    output.position = mul(worldPos, ViewProjection);
#if TERRAIN_PATCH_HOLES
    output.terrainCell = samplePos;
#endif
#else
    output.worldPos = worldPos;
    output.position = mul(worldPos, ViewProjection);

    const float across = 1.0 / sqrt(1.0 + dhdx * dhdx);
    const float3 t = float3(across, dhdx * across, 0.0);
    const float3 b = float3(0.0, -dhdz, -1.0);
    const float handedness = dot(cross(n, t), b) < 0.0 ? -1.0 : 1.0;

    output.normal = TransformNormalToWorld(n, Model);
    output.tangent = float4(normalize(mul(t, (float3x3)Model)), handedness);
    output.texCoord = cr / last * PatchUvRepeat;
    output.viewDir = CameraPosition - worldPos.xyz;
    output.time = Time;
    output.terrainCell = samplePos;
    output.country = CountryAt(worldPos.xyz);
#endif
    return output;
}
