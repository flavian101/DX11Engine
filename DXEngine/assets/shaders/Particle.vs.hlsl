#include "common.hlsli"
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

ParticleVsOut main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    // Two triangles: (0,1,2) and (3,4,5).
    static const float2 kCorner[6] = {
        float2(-1.0f, -1.0f), float2(1.0f, -1.0f), float2(-1.0f, 1.0f),
        float2(-1.0f, 1.0f), float2(1.0f, -1.0f), float2(1.0f, 1.0f)
    };
    const ParticleInstance p = ParticleInstances[ParticleBase + instanceId];
    const float2 corner = kCorner[vertexId];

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
    output.color = p.color;
    output.frame = p.frame;
    output.fromCamera = world - CameraPosition;
    return output;
}
