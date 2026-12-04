// Tonemap.ps.hlsl: the last pass of every picture. Reads the HDR scene target, applies the exposure (in stops) and the tone
// mapping curve, encodes for the display and writes the result into the view's output (the window's back buffer, or the
// texture an editor panel shows). See tonemap.hlsli for the curves.

#include "tonemap.hlsli"

// Not a material slot (t0..t31 belong to materials and are declared by ShaderCache in every shader): the engine-wide
// post-process input lives with the other engine-wide resources, see SRV_PostSource in ConstantBufferTypes.h.
Texture2D<float4> sceneColor : register(t40);

// Mirrors ToneMapConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer ToneMapData : register(b6)
{
    float exposureScale;      // 2^EV
    uint  toneMapper;         // TONEMAP_*
    float gamma;              // 2.2 = neutral
    float tonePadding;
};

float4 main(float4 position : SV_POSITION) : SV_Target
{
    // One texel per pixel: no sampler, no filtering, nothing to get wrong at the edges.
    float3 hdr = sceneColor.Load(int3(int2(position.xy), 0)).rgb;

    // A NaN or an Inf from some shader would smear into a black or white square (and into bloom, later): drop it here.
    if (any(isnan(hdr)) || any(isinf(hdr)))
        hdr = float3(0.0, 0.0, 0.0);
    hdr = clamp(hdr, 0.0, 60000.0);                                  // the top of a half float is 65504

    const float3 mapped = ToneMap(toneMapper, hdr * exposureScale);
    return float4(ApplyGamma(mapped, gamma), 1.0);
}
