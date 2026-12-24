// ExposureAdapt.ps.hlsl: the second half of the automatic exposure (ExposurePass), drawn into ONE texel.
//   1. the small picture of ExposureMeter.ps.hlsl is sorted into a histogram, the middle of it counting for more when that is asked for
//   2. its darkest and brightest parts are left out (a cave's mouth, the sun); what is left is averaged: the light of this picture
//   3. the exposure that makes that middle grey, as far as it may go, and one step from where the eye was towards it
// Mirrored by renderer/Core/AutoExposure.cpp (auto_exposure_tests compares the two).

#include "exposure.hlsli"                              // the exposure of the picture before
Texture2D<float> cells : register(t40);                // ExposureMeter's

// Mirrors ExposureConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer ExposureData : register(b6)
{
    float ignoreDarkest;       // shares of the picture, 0..1
    float ignoreBrightest;
    float middle;              // 1 = the middle of the picture counts for more
    float strength;            // 0..1: how much of the way to middle grey
    float darken;              // stops, at most
    float brighten;
    float towardBright;        // 0..1: how much of the way is gone in this picture; 1 = there at once
    float towardDark;
};

static const int   kCellsX = 32, kCellsY = 18;            // AutoExposure::kCellsX, kCellsY
static const int   kBins = 64;                            // AutoExposure::kBins
static const float kDarkest = -12.0, kBrightest = 12.0;
static const float kMiddleGrey = -2.473931;               // log2(0.18)

float WeightOf(int x, int y)
{
    const float2 d = (float2(x, y) + 0.5) / float2(kCellsX, kCellsY) * 2.0 - 1.0;
    return lerp(1.0, 0.1 + 0.9 * exp(-3.0 * dot(d, d)), middle);
}

float2 main(float4 position : SV_POSITION) : SV_Target
{
    float2 bins[kBins];                                    // how much of the picture is in it, and that times its light
    [unroll] for (int i = 0; i < kBins; ++i) bins[i] = 0.0;

    float total = 0.0;
    [loop] for (int y = 0; y < kCellsY; ++y)
        [loop] for (int x = 0; x < kCellsX; x += 4)
        {
            float4 light, weight;                          // four at a time: the reads then wait together
            [unroll] for (int k = 0; k < 4; ++k)
            {
                light[k] = cells.Load(int3(x + k, y, 0));
                weight[k] = WeightOf(x + k, y);
            }
            light = clamp(light, kDarkest, kBrightest);
            const int4 bin = min(int4((light - kDarkest) / (kBrightest - kDarkest) * kBins), kBins - 1);
            [unroll] for (int n = 0; n < 4; ++n) bins[bin[n]] += weight[n] * float2(1.0, light[n]);
            total += dot(weight, 1.0);
        }

    float skip = total * ignoreDarkest;
    float take = total * (1.0 - ignoreDarkest - ignoreBrightest);
    float sum = 0.0, taken = 0.0;
    [loop] for (int b = 0; b < kBins; ++b)
    {
        const float skipped = min(skip, bins[b].x);
        skip -= skipped;
        const float amount = min(bins[b].x - skipped, take);
        take -= amount;
        sum += amount * bins[b].y / max(bins[b].x, 1e-6);
        taken += amount;
    }
    const float measured = sum / max(taken, 1e-6);

    const float wanted = clamp(strength * (kMiddleGrey - measured), -darken, brighten);
    const float before = adaptedExposure.Load(int3(0, 0, 0)).x;
    const float share = wanted < before ? towardBright : towardDark;      // brighter outside: the eye closes
    return float2(share >= 1.0 ? wanted : lerp(before, wanted, share), measured);
}
