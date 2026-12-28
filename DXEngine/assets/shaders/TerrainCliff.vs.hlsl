// TerrainCliff.vs.hlsl: the rock of a terrain's cliffs (CliffMesher, VertexLayout::CreateTerrainCliff), an ordinary mesh in the terrain's space.
// It gives Terrain.ps.hlsl what TerrainPatch.vs.hlsl gives it for the ground: the place on the ground's grid (for the paint and the biomes), a
// texture coordinate, a tangent. Where the rock comes out of the ground it has the ground's own normal there, so that the light goes on across the
// line where they meet, as the paint does.

#include "common.hlsli"

Texture2D<float> terrainHeights : register(t45);          // with a one-sample rim (TerrainPatch.vs.hlsl)

struct CliffVertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 rock : TERRAINCLIFF;          // how much rock, how open, how light (0.5 = as it is), how much of what lies on ledges
    uint   instanceId : SV_InstanceID;
};

StandardVertexOutput main(CliffVertexInput input)
{
    StandardVertexOutput output;
    const float4x4 Model = LoadWorldMatrix(input.instanceId);

    uint width, height;
    terrainHeights.GetDimensions(width, height);
    const float2 last = float2(width, height) - 3.0;                       // the last sample
    const float spacing = PatchSpacing * PatchPerSample;
    const float2 cell = clamp(input.position.xz / spacing + last * 0.5, 0.0, last);

    float3 n = input.normal;
    [branch] if (input.rock.x < 0.999)
    {
        const int3 at = int3(int2(cell + 0.5) + 1, 0);
        const float2 slope = float2(terrainHeights.Load(at + int3(1, 0, 0)) - terrainHeights.Load(at - int3(1, 0, 0)),
                                    terrainHeights.Load(at + int3(0, 1, 0)) - terrainHeights.Load(at - int3(0, 1, 0))) / (2.0 * spacing);
        n = normalize(lerp(normalize(float3(-slope.x, 1.0, -slope.y)), n, input.rock.x));
    }
    const float3 along = abs(n.x) < 0.99 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
    const float3 t = normalize(along - n * dot(along, n));

    output.worldPos = mul(float4(input.position, 1.0), Model);
    output.position = mul(output.worldPos, ViewProjection);
    output.normal = TransformNormalToWorld(n, Model);
    output.tangent = float4(normalize(mul(t, (float3x3)Model)), dot(cross(n, t), float3(0.0, 0.0, -1.0)) < 0.0 ? -1.0 : 1.0);
    output.texCoord = cell / last * PatchUvRepeat;
    output.viewDir = CameraPosition - output.worldPos.xyz;
    output.time = Time;
    output.terrainCell = cell;
    output.country = CountryAt(output.worldPos.xyz);
    output.cliff = input.rock;
    return output;
}
