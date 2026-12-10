#include "common.hlsli"
#include "particle.hlsli"

// Camera-facing quads for ALL the particles of an emitter in ONE draw call (roadmap P3): Draw(6 vertices, N instances), no vertex buffer, no
// index buffer, no input layout. The vertex number picks one of the six corners of two triangles; the instance number picks the particle from
// a structured buffer. (Shader.cpp sees no real vertex attribute in the signature and builds no layout, like the full-screen triangle.)
StructuredBuffer<ParticleInstance> instances : register(t23);

struct VS_OUT {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;                // 0..1 across the quad, v pointing down like an image
    float4 color : COLOR0;                // the particle's colour and alpha
    nointerpolation float frame : TEXCOORD1;
    float3 worldPos : TEXCOORD2;          // for the fog
    float clip : SV_ClipDistance0;
};

VS_OUT main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    // Two triangles: (0,1,2) and (3,4,5).
    static const float2 kCorner[6] = {
        float2(-1.0f, -1.0f), float2(1.0f, -1.0f), float2(-1.0f, 1.0f),
        float2(-1.0f, 1.0f), float2(1.0f, -1.0f), float2(1.0f, 1.0f)
    };
    const ParticleInstance p = instances[instanceId];
    const float2 corner = kCorner[vertexId];

    // Turn the corner about the view direction by the particle's own angle.
    float s, c;
    sincos(p.rotation, s, c);
    const float2 turned = float2(c * corner.x - s * corner.y, s * corner.x + c * corner.y);

    // The camera's right and up in the world: the view matrix is a row-vector matrix (transposed on the CPU), so they are its first two COLUMNS.
    const float3 right = float3(view._11, view._21, view._31);
    const float3 up = float3(view._12, view._22, view._32);
    const float3 world = p.position + (right * turned.x + up * turned.y) * (0.5f * p.size);

    VS_OUT output;
    output.position = mul(mul(float4(world, 1.0f), view), proj);
    output.uv = float2(corner.x * 0.5f + 0.5f, 0.5f - corner.y * 0.5f);   // the corner as it is, NOT turned: the picture turns with the quad
    output.color = p.color;
    output.frame = p.frame;
    output.worldPos = world;
    output.clip = dot(float4(world, 1.0f), clipPlane);
    return output;
}
