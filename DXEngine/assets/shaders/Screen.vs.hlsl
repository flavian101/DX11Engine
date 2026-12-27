#include "Screen.hlsli"

// No vertex buffer: the instance number picks a rectangle, the vertex number one of its corners.
ScreenVsOut main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    static const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1) };
    const float2 corner = corners[vertexId];
    const ScreenQuad q = ScreenQuads[firstQuad + instanceId];

    ScreenVsOut output;
    output.at = lerp(q.rect.xy, q.rect.zw, corner);
    output.uv = lerp(q.uv.xy, q.uv.zw, corner);
    output.quad = firstQuad + instanceId;
    output.position = float4(output.at.x / viewSize.x * 2.0f - 1.0f, 1.0f - output.at.y / viewSize.y * 2.0f, 0.0f, 1.0f);
    return output;
}
