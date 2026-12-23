#include "common.hlsli"

// Lines in the world (LinesPass): no vertex buffer. The vertex number picks a point, two by two; the instance number picks where the whole
// set of lines stands and its colour. The signature has only system values, so the pipeline builds no input layout.
StructuredBuffer<float3> LinePoints : register(t53);

struct LineInstance {                     // mirrors LineInstance in renderer/ConstantBufferTypes.h
    float4 row0, row1, row2, row3;        // the world matrix
    float4 colour;
};
StructuredBuffer<LineInstance> LineInstances : register(t54);

// Mirrors LinesConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer LinesData : register(b6)
{
    uint firstInstance;
    float linesAlpha;
    float2 linesPadding;
};

struct LineVsOut {
    float4 position : SV_POSITION;
    float4 colour : COLOR0;
};

LineVsOut main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    const LineInstance instance = LineInstances[firstInstance + instanceId];
    const float4x4 world = float4x4(instance.row0, instance.row1, instance.row2, instance.row3);
    float4 view = mul(mul(float4(LinePoints[vertexId], 1.0f), world), View);
    // A little nearer to the camera, along the line of sight, so that a line on a surface is not half lost in it. (An orthographic
    // camera's lines of sight run side by side: only the depth moves.)
    const float nearer = 0.997f;
    if (Projection._44 == 0.0f) view.xyz *= nearer;
    else view.z *= nearer;

    LineVsOut output;
    output.position = mul(view, Projection);
    output.colour = float4(instance.colour.rgb, instance.colour.a * linesAlpha);
    return output;
}
