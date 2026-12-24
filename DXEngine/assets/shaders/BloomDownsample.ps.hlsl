// BloomDownsample.ps.hlsl: one step down the bloom's chain (BloomPass). Each level is half the size of the one before; the first reads
// the HDR scene. The 13-tap filter of Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare" (SIGGRAPH 2014): five
// overlapping 4-tap boxes, so a bright pixel does not flicker as it moves across the coarser grid.
//
// The FIRST step also
//   - keeps only the light above the threshold (with a soft knee), when there is one;
//   - weights each box by 1 / (1 + its brightness) (Karis' average): one tiny, extremely bright pixel (a sun glint, a firefly from a
//     shader) would otherwise become a big flickering blob.

#include "exposure.hlsli"

Texture2D<float4> bloomSource : register(t50);
SamplerState      linearClamp : register(s2);

// Mirrors BloomConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer BloomData : register(b6)
{
    float2 sourceTexel;
    float2 targetTexel;
    float  threshold;
    float  knee;
    float  scatter;
    float  prefilter;
};

float3 Tap(float2 uv, float2 offset)
{
    return bloomSource.SampleLevel(linearClamp, uv + offset * sourceTexel, 0).rgb;
}

float Brightest(float3 c) { return max(c.r, max(c.g, c.b)); }

float KarisWeight(float3 c) { return 1.0 / (1.0 + Brightest(c)); }

// soft threshold (the usual quadratic knee): nothing below threshold - knee, all of it above threshold + knee
float3 Threshold(float3 c)
{
    if (threshold <= 0.0)
        return c;
    const float eye = AdaptedScale();                                 // what the automatic exposure darkens glows later
    const float from = threshold / eye, soften = knee / eye;
    const float b = Brightest(c);
    float soft = clamp(b - from + soften, 0.0, 2.0 * soften);
    soft = soft * soft / (4.0 * soften + 1e-5);
    return c * (max(soft, b - from) / max(b, 1e-5));
}

float4 main(float4 position : SV_POSITION) : SV_Target
{
    const float2 uv = position.xy * targetTexel;

    const float3 a = Tap(uv, float2(-2.0,  2.0)), b = Tap(uv, float2(0.0,  2.0)), c = Tap(uv, float2(2.0,  2.0));
    const float3 d = Tap(uv, float2(-2.0,  0.0)), e = Tap(uv, float2(0.0,  0.0)), f = Tap(uv, float2(2.0,  0.0));
    const float3 g = Tap(uv, float2(-2.0, -2.0)), h = Tap(uv, float2(0.0, -2.0)), i = Tap(uv, float2(2.0, -2.0));
    const float3 j = Tap(uv, float2(-1.0,  1.0)), k = Tap(uv, float2(1.0,  1.0));
    const float3 l = Tap(uv, float2(-1.0, -1.0)), m = Tap(uv, float2(1.0, -1.0));

    float3 result;
    if (prefilter > 0.5)
    {
        // the five boxes, each weighted by Karis' average, then normalised
        const float3 b0 = (j + k + l + m) * 0.25;
        const float3 b1 = (a + b + d + e) * 0.25;
        const float3 b2 = (b + c + e + f) * 0.25;
        const float3 b3 = (d + e + g + h) * 0.25;
        const float3 b4 = (e + f + h + i) * 0.25;
        const float w0 = 0.5 * KarisWeight(b0);
        const float w1 = 0.125 * KarisWeight(b1), w2 = 0.125 * KarisWeight(b2);
        const float w3 = 0.125 * KarisWeight(b3), w4 = 0.125 * KarisWeight(b4);
        result = (b0 * w0 + b1 * w1 + b2 * w2 + b3 * w3 + b4 * w4) / (w0 + w1 + w2 + w3 + w4);
        result = Threshold(result);
    }
    else
    {
        result = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + (j + k + l + m) * 0.125;
    }
    return float4(max(result, 0.0), 1.0);
}
