// Temporal.ps.hlsl: temporal anti-aliasing (TemporalPass). Every picture is drawn a fraction of a pixel off (the jitter), so over a few
// pictures each pixel sees several places inside itself. This pass finds where a pixel's surface was in the smoothed picture before and
// mixes a little of the new one into it: edges, leaves, grass and highlights come out as the average of what is really there.
//
//   where it was   what stands still follows from its depth and the two cameras; what moved wrote its own motion (MotionPass). The motion of
//                  the NEAREST of the 3 x 3 pixels is used, so an edge moves with the thing in front and takes its smoothness along.
//   what to trust  the old colour must be one the new picture could have here: it is pulled to the spread of the 3 x 3 pixels' colours
//                  (variance clipping, Salvi 2016). Without that, what was uncovered or changed its light would leave ghosts.
//   how it mixes   in exposed light rolled off to 0..1 (Karis 2014): one glaring pixel does not outweigh all the others at an edge.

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
    float  temporalPadding;
    float4 middleWeights[3];   // how much each of the 3 x 3 pixels counts for the colour at a pixel's middle, row by row (they add up to 1)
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

float4 main(float4 position : SV_POSITION) : SV_Target
{
    exposure = exposureScale * AdaptedScale();
    const int2 pixel = int2(position.xy);
    if (newWeight >= 1.0)                                     // the first picture (not jittered): as it is
    {
        const float3 c = sceneColor.Load(int3(pixel, 0)).rgb;
        return float4(any(isnan(c)) || any(isinf(c)) ? float3(0.0, 0.0, 0.0) : clamp(c, 0.0, 60000.0), 1.0);
    }

    // ---- the 3 x 3 pixels: their colours' spread, the new colour at the pixel's middle, the nearest
    const int3 column = clamp(pixel.x + int3(-1, 0, 1), 0, int(pictureSize.x) - 1);
    const int3 row = clamp(pixel.y + int3(-1, 0, 1), 0, int(pictureSize.y) - 1);
    float3 sum = 0.0, sumSquares = 0.0, colour = 0.0;
    float nearest = 2.0;
    int2 nearestPixel = pixel;
    [unroll] for (int y = 0; y < 3; ++y)
        [unroll] for (int x = 0; x < 3; ++x)
        {
            const int2 at = int2(column[x], row[y]);
            const float3 c = Light(at);
            sum += c;
            sumSquares += c * c;
            colour += c * middleWeights[(y * 3 + x) / 4][(y * 3 + x) % 4];
            const float d = sceneDepth.Load(int3(at, 0));
            if (d < nearest) { nearest = d; nearestPixel = at; }
        }

    // ---- where it was
    float2 from = 0.0;
    float2 own = objectsMoved > 0.5 ? motion.Load(int3(nearestPixel, 0)) : float2(1e4, 1e4);
    if (own.x < kStill)
        from = own;
    else
    {
        const float2 ndc = (float2(nearestPixel) + 0.5) / pictureSize * float2(2.0, -2.0) + float2(-1.0, 1.0) - jitter;
        const float4 before = reprojection0 * ndc.x + reprojection1 * ndc.y + reprojection2 * nearest + reprojection3;
        if (before.w <= 0.0) from = 10.0;                     // it was behind the camera
        else from = (before.xy / before.w - ndc) * float2(0.5, -0.5);
    }
    const float2 uv = position.xy / pictureSize + from;
    if (any(uv < 0.0) || any(uv > 1.0))
        return float4(Unroll(FromYCoCg(colour)), 1.0);        // it comes in from outside the picture

    // ---- the old colour, pulled to what the new picture could have here
    const float speed = length(from * pictureSize);            // pixels since the picture before
    const float3 mean = sum / 9.0;
    const float3 spread = sqrt(max(sumSquares / 9.0 - mean * mean, 0.0)) * lerp(1.5, 1.0, saturate(speed));
    const float3 boxLow = mean - spread, boxHigh = mean + spread;
    const float3 middle = 0.5 * (boxLow + boxHigh), half3 = 0.5 * (boxHigh - boxLow) + 1e-5;
    float3 old = Before(uv);
    const float3 out3 = abs((old - middle) / half3);
    const float outside = max(out3.x, max(out3.y, out3.z));
    if (outside > 1.0) old = middle + (old - middle) / outside;

    // ---- the mix: a little more of the new picture while things move (an old one that is resampled again and again goes soft)
    // (foam and falling water run over what stands still: averaged there, they would smear into lines. They say so below 0 in alpha: Water.ps, Waterfall.ps)
    const float fresh = saturate(-sceneColor.Load(int3(pixel, 0)).a);
    const float w = lerp(lerp(newWeight, max(newWeight, 0.15), saturate(speed * 0.1)), 0.45, fresh);
    return float4(Unroll(FromYCoCg(lerp(old, colour, w))), 1.0);
}
