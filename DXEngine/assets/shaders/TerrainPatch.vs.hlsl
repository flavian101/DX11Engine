// TerrainPatch.vs.hlsl: the GPU terrain (ROADMAP T5). One small grid, the PATCH (33 x 33 vertices at (gx, 0, gz)), is drawn once per quadtree
// node the CPU chose (TerrainQuadtree::Select); this shader puts each vertex on the ground.
//
//   the node    is in the instance's matrix, in the column a world matrix does not use: row0.w = its first column, row1.w = its first row,
//               row2.w = its level (it takes every 2^level-th sample). The rest of the matrix is the terrain's world matrix.
//   the ground  is t45, the heights with a one-sample RIM (texel (c + 1, r + 1) = sample (c, r)), so the slope at an edge is computed exactly
//               as the chunk meshes computed it, the neighbour's height included where another terrain carries the ground on.
//   the slide   (geomorphing) of TerrainQuadtree::VertexPosition, which is the tested reference: over the last part of its range a vertex
//               slides onto the grid of the level above, and once there follows that grid's own slide (it CASCADES), so where a vertex ends
//               up depends only on where it is. Both sides of a join between two levels compute the same points: no cracks.
//
// Then the vertex is what a chunk mesh's vertex at that sample was: the same position, normal, tangent and texture coordinate (MeshResource
// ChunkVertices), so Terrain.ps.hlsl (or any surface shader) shades it the same.
//
// Defines: TERRAIN_PATCH (always), TERRAIN_PATCH_DEPTH_ONLY (the shadow pass: the position alone), TERRAIN_PATCH_HOLES (with it: the
// cell too, for ShadowCaster.ps.hlsl to leave the holes out of the shadow).

#include "common.hlsli"

Texture2D<float> terrainHeights : register(t45);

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
    const float2 last = float2(width, height) - 3.0;                  // the last sample: (columns - 1, rows - 1)
    const float2 halfSize = last * PatchSpacing * 0.5;                 // the ground is centred on the terrain's origin

    // the vertex in samples; a node may reach past the far edge, and its vertices there fold onto it
    float2 cr = min(node.xy + input.position.xz * exp2(node.z), last);

    // the slide, cascaded through the levels above
    const uint levels = (uint)PatchLevels;
    [loop]
    for (uint level = (uint)node.z; level + 1 < levels; ++level)
    {
        const float2 xz = cr * PatchSpacing - halfSize;
        const float distance = length(float3(xz.x, HeightAt(cr), xz.y) - PatchEye);
        const float range = PatchFirstRange * exp2((float)level);
        const float start = range * (1.0 - 0.5 * PatchMorphFraction), end = range * 0.99;     // TerrainQuadtree::MorphStart / MorphEnd
        const float k = saturate((distance - start) / (end - start));
        if (k <= 0.0) break;
        const float big = exp2((float)level + 1.0);                    // the grid of the level above
        cr = min(cr - (cr - big * floor(cr / big)) * k, last);
        if (k < 1.0) break;                                            // still sliding: the levels above do not move it yet
    }

    const float h = HeightAt(cr);
    const float3 local = float3(cr.x * PatchSpacing - halfSize.x, h, cr.y * PatchSpacing - halfSize.y);
    const float4 worldPos = mul(float4(local, 1.0), Model);

#if TERRAIN_PATCH_DEPTH_ONLY
    output.position = mul(worldPos, ViewProjection);
#if TERRAIN_PATCH_HOLES
    output.terrainCell = cr;
#endif
#else
    output.worldPos = worldPos;
    output.position = mul(worldPos, ViewProjection);

    // the slope from the samples on either side, as Heightfield::NormalAt and the chunk meshes have it
    const float dhdx = (HeightAt(cr + float2(1.0, 0.0)) - HeightAt(cr - float2(1.0, 0.0))) / (2.0 * PatchSpacing);
    const float dhdz = (HeightAt(cr + float2(0.0, 1.0)) - HeightAt(cr - float2(0.0, 1.0))) / (2.0 * PatchSpacing);
    const float3 n = float3(-dhdx, 1.0, -dhdz) / sqrt(dhdx * dhdx + 1.0 + dhdz * dhdz);
    const float across = 1.0 / sqrt(1.0 + dhdx * dhdx);
    const float3 t = float3(across, dhdx * across, 0.0);
    const float3 b = float3(0.0, -dhdz, -1.0);
    const float handedness = dot(cross(n, t), b) < 0.0 ? -1.0 : 1.0;

    output.normal = TransformNormalToWorld(n, Model);
    output.tangent = float4(normalize(mul(t, (float3x3)Model)), handedness);
    output.texCoord = cr / last * PatchUvRepeat;
    output.viewDir = CameraPosition - worldPos.xyz;
    output.time = Time;
    output.terrainCell = cr;
#endif
    return output;
}
