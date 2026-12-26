// impostor.hlsli: a thing drawn as a picture of itself, from far away (ImpostorSystem). What both of its shaders need: how its pictures are laid
// out. The same sums as ImpostorMath.cpp, which says what they mean.
//
// Include after common.hlsli.

#ifndef IMPOSTOR_HLSLI
#define IMPOSTOR_HLSLI

// Mirrors ImpostorConstants in renderer/ConstantBufferTypes.h (b11 = CB_Impostor), per draw.
cbuffer ImpostorData : register(b11)
{
    float3 impostorCentre;      // of the thing, in its own space
    float  impostorRadius;      // it stands in an upright cylinder
    float  impostorHalfHeight;
    float  impostorReach;       // the depth in the pictures goes this far from the middle, to both sides
    float  impostorSide;        // views along a side of a sheet
    float  impostorPixels;      // along a side of a view
    float  impostorMargin;
    float  impostorMips;
    float2 impostorPadding;
    float4 impostorTint;        // a 1: this colour in place of its own (the view that shows the levels of detail)
};

float2 ImpostorSquare(float3 d)
{
    const float y = max(d.y, 0.0);
    const float2 xz = d.xz / max(abs(d.x) + y + abs(d.z), 1e-6);
    return 0.5 + 0.5 * float2(xz.x + xz.y, xz.y - xz.x);
}

float3 ImpostorDirection(float2 view)
{
    const float2 uv = view / (impostorSide - 1.0) * 2.0 - 1.0;
    const float2 xz = 0.5 * float2(uv.x - uv.y, uv.x + uv.y);
    return normalize(float3(xz.x, max(1.0 - abs(xz.x) - abs(xz.y), 0.0), xz.y));
}

float2 ImpostorExtent(float3 d)
{
    const float level = sqrt(saturate(1.0 - d.y * d.y));
    return float2(impostorRadius, impostorHalfHeight * level + impostorRadius * abs(d.y)) * impostorMargin;
}

void ImpostorAxes(float3 d, out float3 right, out float3 up)
{
    const float level = length(d.xz);
    right = level > 1e-4 ? float3(-d.z, 0.0, d.x) / level : float3(-1.0, 0.0, 0.0);
    up = cross(right, d);
}

struct ImpostorVertexOutput
{
    linear noperspective centroid float4 position : SV_POSITION;     // (as writing the depth wants it)
    float3 worldPos : POSITION;
    float3 local    : LOCAL;                         // from the thing's middle, in its own space
    nointerpolation float3 eye    : EYE;             // the same of the camera
    nointerpolation float4 view0  : VIEW0;           // the three pictures nearest to how it is seen: column, row, how much it counts
    nointerpolation float4 view1  : VIEW1;
    nointerpolation float4 view2  : VIEW2;
    nointerpolation float3 normalX : NORMALX;        // its space -> the world, for normals
    nointerpolation float3 normalY : NORMALY;
    nointerpolation float3 normalZ : NORMALZ;
    nointerpolation float  shown  : SHOWN;           // below 1 while it takes over from the mesh
};

#endif
