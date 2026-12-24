// ProbeBlur.ps.hlsl: one side of one mip of what a Reflection probe reflects: its pictures as a surface of this roughness mirrors them, seen
// head on (the split sum's first half; EnvBake::PrefilterGGX does the same to the sky, on the CPU).
//
// Every sample reads the mip whose texels are as large as the part of the sphere it stands for (Krivanek & Colbert, "Real-time Shading with
// Filtered Importance Sampling"): few samples, and a small bright lamp makes no fireflies.
// (Their extra mip of blur is left out: measured against the exact integral it washes the rougher mips out, and with this many samples nothing
// is left for it to hide.)

#include "probefilter.hlsli"

static const uint kSamples = 128;

float4 main(float4 position : SV_POSITION) : SV_Target
{
    const float3 N = normalize(CubeDirection((int)filterFace, position.xy / filterSize));
    if (filterRoughness <= 0.0)
        return float4(Sane(taken.SampleLevel(linearClamp, N, log2(filterSourceSize / filterSize)).rgb), 1.0);

    const float3 up = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    const float3 T = normalize(cross(up, N));
    const float3 B = cross(N, T);
    const float a = filterRoughness * filterRoughness, a2 = a * a;
    const float texel = 4.0 * kPi / (6.0 * filterSourceSize * filterSourceSize);         // of the sphere, on average

    float3 sum = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    [loop]
    for (uint i = 0; i < kSamples; ++i)
    {
        const float2 xi = float2((i + 0.5) / kSamples, reversebits(i) * 2.3283064365386963e-10);
        const float phi = 2.0 * kPi * xi.x;
        const float NdotH = sqrt((1.0 - xi.y) / (1.0 + (a2 - 1.0) * xi.y));
        const float sinH = sqrt(max(1.0 - NdotH * NdotH, 0.0));
        const float3 H = T * (sinH * cos(phi)) + B * (sinH * sin(phi)) + N * NdotH;
        const float3 L = 2.0 * NdotH * H - N;                                            // (V = N)
        const float NdotL = dot(N, L);
        if (NdotL <= 0.0)
            continue;
        const float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
        const float pdf = a2 / (kPi * d * d) * 0.25;                                     // D * NdotH / (4 VdotH), and VdotH = NdotH
        const float part = 1.0 / (kSamples * max(pdf, 1e-6));
        sum += Sane(taken.SampleLevel(linearClamp, L, max(0.5 * log2(part / texel), 0.0)).rgb) * NdotL;
        weights += NdotL;
    }
    return float4(sum / max(weights, 1e-4), 1.0);
}
