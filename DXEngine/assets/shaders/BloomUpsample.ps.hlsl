// BloomUpsample.ps.hlsl: one step back up the bloom's chain (BloomPass). The wider glow (the coarser level, already upsampled) is
// spread with a 3x3 tent filter and mixed with this level's own light:
//
//     result = lerp(this level, tent(wider glow), scatter)
//
// A MIX, not a sum: the weights of all levels add up to one, so the finished glow holds as much light as the picture it came from,
// and the tone-mapping pass can mix it in without brightening the picture (Unity's "scatter" does the same).

Texture2D<float4> bloomSource : register(t50);      // the wider glow (half this size)
Texture2D<float4> bloomDetail : register(t51);      // this level's own light (this size)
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

float4 main(float4 position : SV_POSITION) : SV_Target
{
    const float2 uv = position.xy * targetTexel;

    // 3x3 tent: 1 2 1 / 2 4 2 / 1 2 1, over 16
    float3 wide = Tap(uv, float2(0.0, 0.0)) * 4.0;
    wide += (Tap(uv, float2(-1.0, 0.0)) + Tap(uv, float2(1.0, 0.0)) + Tap(uv, float2(0.0, -1.0)) + Tap(uv, float2(0.0, 1.0))) * 2.0;
    wide += Tap(uv, float2(-1.0, -1.0)) + Tap(uv, float2(1.0, -1.0)) + Tap(uv, float2(-1.0, 1.0)) + Tap(uv, float2(1.0, 1.0));
    wide *= 1.0 / 16.0;

    const float3 own = bloomDetail.SampleLevel(linearClamp, uv, 0).rgb;
    return float4(lerp(own, wide, scatter), 1.0);
}
