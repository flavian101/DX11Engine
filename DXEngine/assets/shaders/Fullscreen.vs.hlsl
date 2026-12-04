// Fullscreen.vs.hlsl: one triangle that covers the whole target, made from the vertex index alone (no vertex buffer, no
// input layout). Draw(3) with this vertex shader runs a pixel shader once for every pixel of the target.
//
//   id 0 -> (-1,  1)     id 1 -> (3,  1)     id 2 -> (-1, -3)       (the part outside [-1, 1] is clipped)

float4 main(uint id : SV_VertexID) : SV_Position
{
    const float2 uv = float2((id << 1) & 2, id & 2);                 // (0,0) (2,0) (0,2)
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
