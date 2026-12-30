#define ENABLE_SHADOWS 1
#include "common.hlsli"
#include "ibl.hlsli"
#include "particle.hlsli"

// Camera-facing quads for ALL the particles of an emitter in ONE draw call (roadmap P3): DrawInstanced(6, N), no vertex buffer, no index
// buffer, no input layout. The vertex number picks one of the six corners of two triangles; the instance number picks the particle from a
// structured buffer. The signature has only system values, so the pipeline builds no input layout (like Fullscreen.vs.hlsl).
StructuredBuffer<ParticleInstance> ParticleInstances : register(t42);

struct ParticleVsOut {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;                // 0..1 across the quad, v pointing down like an image
    float4 color : COLOR0;                // the particle's colour and alpha
    nointerpolation float frame : TEXCOORD1;
    float3 fromCamera : TEXCOORD2;        // for the fog
};

// What arrives at a puff, on its side that faces 'n'. It has no surface: light goes into it and comes out all around, so what turns away from
// a light is darker, not black (n may be shorter than 1: the middle of the quad, where it is thick). One place, its middle, asks for the
// shadows and for the lamps that reach it; only 'n' is another one at each corner. Vertices are few where pixels are many: big puffs lie over each other.
float3 LightOn(float3 place, float3 n, float4 clip)
{
    const float3 toEye = normalize(CameraPosition - place);
    float3 light = EvaluateEnvironmentLight(place, normalize(n + toEye * 0.001), toEye, 1.0).diffuse;

    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const DirectionalLightGPU sun = directionalLights[i];
        const float3 L = normalize(-sun.direction);
        const float arriving = lerp(1.0, DirectionalShadow(sun, place, L, 1.0, 0.5), sun.shadowParams.z) * (sun.shadowViewIndex >= 0 ? SkyCloudShadow(place, L) : 1.0);
        light += sun.color * (sun.intensity * arriving * (0.5 + 0.5 * dot(n, L)) / PI);
    }

    const float2 onPicture = saturate(clip.xy / max(clip.w, 0.0001) * float2(0.5, -0.5) + 0.5);
    const uint2 range = lightCullingMode == LIGHT_CULLING_NONE ? uint2(0, localLightCount)
                      : clusterRanges[ClusterIndexOf(float4(onPicture * clusterGrid.xy / clusterTilesPerPixel, 0.0, clip.w))];
    for (uint k = 0; k < range.y; ++k)
    {
        const LightGPU lamp = localLights[lightCullingMode == LIGHT_CULLING_NONE ? k : clusterLightIndices[range.x + k]];
        const float3 toLight = lamp.position - place;
        const float distance = max(length(toLight), 0.0001);
        if (distance > lamp.range)
            continue;
        const float3 L = toLight / distance;
        // (a puff right at a flame does not shine like the sun: it is as far from it as it is thick)
        float strength = LightDistanceAttenuation(max(distance, 0.3), lamp.range, lamp.falloff);
        if (lamp.type == LIGHT_TYPE_SPOT)
            strength *= saturate(dot(-L, lamp.direction) * lamp.spotScale + lamp.spotOffset);
        if (strength <= 0.0)
            continue;
        if (lamp.shadowIndex >= 0 && lamp.shadowStrength > 0.0)
            strength *= lerp(1.0, LocalShadow(lamp, place, L, 1.0), lamp.shadowStrength);
        light += lamp.color * (strength * (0.5 + 0.5 * dot(n, L)) / PI);
    }
    return light;
}

// Its colour, lit as much as the emitter says.
float4 LitColor(float4 color, float3 place, float3 n)
{
    [branch]
    if (particleFlags.w > 0.0)
        color.rgb *= lerp(float3(1.0, 1.0, 1.0), LightOn(place, n, mul(float4(place, 1.0), ViewProjection)), particleFlags.w);
    return color;
}

// A ribbon through the places a particle has been at, as wide there as each of them says, turned to the eye.
ParticleVsOut Ribbon(uint piece, float2 corner, uint instanceId)
{
    const uint first = ParticleBase + instanceId * ParticleTrail;
    const uint at = piece + (corner.y > 0.0f ? 1 : 0);
    const ParticleInstance p = ParticleInstances[first + at];
    const float3 along = ParticleInstances[first + (at > 0 ? at - 1 : 0)].position - ParticleInstances[first + min(at + 1, ParticleTrail - 1)].position;
    const float3 across = cross(along, CameraPosition - p.position);
    const float3 world = p.position + across * (corner.x * 0.5f * p.size / max(length(across), 1e-6f));      // (it has not moved: no width)

    ParticleVsOut output;
    output.position = mul(float4(world, 1.0f), ViewProjection);
    output.uv = float2(corner.x * 0.5f + 0.5f, 0.5f);                     // soft towards its sides
    output.color = LitColor(p.color, p.position, float3(0.0f, 0.0f, 0.0f));
    output.frame = 0.0f;
    output.fromCamera = world - CameraPosition;
    return output;
}

ParticleVsOut main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    // Two triangles: (0,1,2) and (3,4,5).
    static const float2 kCorner[6] = {
        float2(-1.0f, -1.0f), float2(1.0f, -1.0f), float2(-1.0f, 1.0f),
        float2(-1.0f, 1.0f), float2(1.0f, -1.0f), float2(1.0f, 1.0f)
    };
    const float2 corner = kCorner[vertexId % 6];
    [branch]
    if (ParticleTrail > 0)
        return Ribbon(vertexId / 6, corner, instanceId);
    const ParticleInstance p = ParticleInstances[ParticleBase + instanceId];

    // Turn the corner about the view direction by the particle's own angle.
    float s, c;
    sincos(p.rotation, s, c);
    const float2 turned = float2(c * corner.x - s * corner.y, s * corner.x + c * corner.y);

    // The camera's right and up in the world. View is a row-vector matrix (mul(position, View)): the world direction of view-space X is its
    // first COLUMN, of view-space Y its second.
    const float3 right = float3(View._11, View._21, View._31);
    const float3 up = float3(View._12, View._22, View._32);
    const float3 world = p.position + (right * turned.x + up * turned.y) * (0.5f * p.size);

    ParticleVsOut output;
    output.position = mul(float4(world, 1.0f), ViewProjection);
    output.uv = float2(corner.x * 0.5f + 0.5f, 0.5f - corner.y * 0.5f);   // the corner as it is, NOT turned: the picture turns with the quad
    // (it bulges towards the eye: its rim faces sideways)
    output.color = LitColor(p.color, p.position, 0.6f * (right * turned.x + up * turned.y) + 0.5f * normalize(CameraPosition - p.position));
    output.frame = p.frame;
    output.fromCamera = world - CameraPosition;
    return output;
}
