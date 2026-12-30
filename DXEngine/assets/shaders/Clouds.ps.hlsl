// Clouds.ps.hlsl: the procedural sky's clouds, for CloudPass: drawn before the scene and smaller than it. Skybox.ps.hlsl lays them over the sky.
#include "common.hlsli"
#include "sky.hlsli"

// Mirrors CloudConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer CloudData : register(b6)
{
    float4 cloudRight;       // xyz = from the middle of the picture to its right edge, w = 2 / width of the picture in texels of this target
    float4 cloudUp;          // ... to its upper edge, w = 2 / height
    float4 cloudAhead;       // xyz = the middle of the picture, one metre away
    float4 cloudEye;         // xy = the camera's place (world xz)
};

float4 main(float4 position : SV_Position) : SV_Target
{
    const float2 ndc = position.xy * float2(cloudRight.w, -cloudUp.w) + float2(-1.0, 1.0);
    const float3 dir = normalize(cloudAhead.xyz + cloudRight.xyz * ndc.x + cloudUp.xyz * ndc.y);
    const float pixel = clamp(length(fwidth(dir)) * 0.7071, 0.00005, 0.05);
    if (dir.y < -4.0 * pixel)
        return 0.0;
    // the first texels below the horizon get the horizon's: the picture blends between them
    return SkyClouds(normalize(float3(dir.x, max(dir.y, 0.0001), dir.z)), cloudEye.xy + skyClouds2.xy, pixel);
}
