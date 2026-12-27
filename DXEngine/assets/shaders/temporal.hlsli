// temporal.hlsli: what Temporal.ps.hlsl and TemporalUpscale.ps.hlsl have in common: their inputs, light as they mix it, where a surface was.

#include "exposure.hlsli"

Texture2D<float4> sceneColor : register(t40);      // this picture, jittered
Texture2D<float>  sceneDepth : register(t43);
Texture2D<float4> history    : register(t55);      // the smoothed picture before
Texture2D<float2> motion     : register(t56);      // where the things that moved were, minus where they are (uv); kStill = did not move

// Mirrors TemporalConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer TemporalData : register(b6)
{
    float4 reprojection0, reprojection1, reprojection2, reprojection3;     // rows: clip space now -> clip space before
    float2 jitter;             // this picture's, in clip space
    float2 pictureSize;
    float  newWeight;          // how much of the new picture is mixed in, at least; 1 = there is no picture before
    float  exposureScale;      // the one set by hand
    float  objectsMoved;       // 1 = 'motion' is bound
    float  enough;             // TemporalUpscale: from here on a pixel has seen enough, and what is new only replaces what is old
    float4 middleWeights[3];   // how much each of the 3 x 3 pixels counts for the colour at a pixel's middle, row by row (they add up to 1)
    float2 sceneSize;          // of 'sceneColor', 'sceneDepth' and 'motion': pictureSize, or less
    float2 temporalPadding;
};

static const float kStill = 50.0;                  // a motion no thing has (MotionPass clears to more)

static float exposure;                             // both together (main)

// Light -> 0..1 and back
float3 RollOff(float3 c) { c *= exposure; return c / (1.0 + max(c.r, max(c.g, c.b))); }
float3 Unroll(float3 c)
{
    c = saturate(c);
    // (the filter can overshoot at a glaring edge: what the exposure darkens must still fit into a half float, or it turns black)
    return min(c / max(1.0 - max(c.r, max(c.g, c.b)), 1.0 / 60000.0) / exposure, 60000.0);
}
float3 ToYCoCg(float3 c) { return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0.0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25))); }
float3 FromYCoCg(float3 c) { return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }

float3 Light(int2 p)
{
    float3 c = max(sceneColor.Load(int3(p, 0)).rgb, 0.0);
    c = c.r + c.g + c.b < 2e5 ? c : 0.0;                       // no number, or an endless one: it would stay in the picture for good
    return ToYCoCg(RollOff(c));
}

// The old picture between its pixels, sharp (Catmull-Rom, without its four corners, which weigh next to nothing). The
// pixels are rolled off one by one: filtered as light, a dark twig would
// lose a little to the bright sky behind it in every picture, and be gone soon.
float3 Before(float2 uv)
{
    const float2 at = uv * pictureSize - 0.5;
    const float2 f = frac(at);
    const int2 base = int2(floor(at));
    const int4 column = clamp(base.x + int4(-1, 0, 1, 2), 0, int(pictureSize.x) - 1);
    const int4 row = clamp(base.y + int4(-1, 0, 1, 2), 0, int(pictureSize.y) - 1);
    const float2 w[4] = { f * (-0.5 + f * (1.0 - 0.5 * f)), 1.0 + f * f * (-2.5 + 1.5 * f), f * (0.5 + f * (2.0 - 1.5 * f)), f * f * (-0.5 + 0.5 * f) };
    float3 sum = 0.0;
    float weights = 0.0;
    [unroll] for (int y = 0; y < 4; ++y)
        [unroll] for (int x = 0; x < 4; ++x)
        {
            if ((x == 0 || x == 3) && (y == 0 || y == 3)) continue;
            const float weight = w[x].x * w[y].y;
            weights += weight;
            sum += RollOff(history.Load(int3(column[x], row[y], 0)).rgb) * weight;
        }
    return ToYCoCg(max(sum / weights, 0.0));
}

// Where the surface seen in this pixel of the scene was in the picture before, minus where it is (uv; far outside: nowhere). 'depth' is its.
float2 CameFrom(int2 pixel, float depth)
{
    const float2 own = objectsMoved > 0.5 ? motion.Load(int3(pixel, 0)) : float2(1e4, 1e4);
    if (own.x < kStill) return own;
    const float2 ndc = (float2(pixel) + 0.5) / sceneSize * float2(2.0, -2.0) + float2(-1.0, 1.0) - jitter;
    const float4 before = reprojection0 * ndc.x + reprojection1 * ndc.y + reprojection2 * depth + reprojection3;
    if (before.w <= 0.0) return 10.0;                         // it was behind the camera
    return (before.xy / before.w - ndc) * float2(0.5, -0.5);
}

// An old colour, pulled to what the new picture could have here. 'outside': how far it was from that (up to 1 = not at all).
float3 Pulled(float3 old, float3 mean, float3 spread, out float outside)
{
    const float3 out3 = abs((old - mean) / (spread + 1e-5));
    outside = max(out3.x, max(out3.y, out3.z));
    return outside > 1.0 ? mean + (old - mean) / outside : old;
}
