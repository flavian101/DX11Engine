// Temporal.ps.hlsl: temporal anti-aliasing (TemporalPass). Every picture is drawn a fraction of a pixel off (the jitter), so over a few
// pictures each pixel sees several places inside itself. This pass finds where a pixel's surface was in the smoothed picture before and
// mixes a little of the new one into it: edges, leaves, grass and highlights come out as the average of what is really there.
//
//   where it was   what stands still follows from its depth and the two cameras; what moved wrote its own motion (MotionPass). The motion of
//                  the NEAREST of the 3 x 3 pixels is used, so an edge moves with the thing in front and takes its smoothness along.
//   what to trust  the old colour must be one the new picture could have here: it is pulled to the spread of the 3 x 3 pixels' colours
//                  (variance clipping, Salvi 2016). Without that, what was uncovered or changed its light would leave ghosts.
//   how it mixes   in exposed light rolled off to 0..1 (Karis 2014): one glaring pixel does not outweigh all the others at an edge.

#include "temporal.hlsli"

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

    const float2 from = CameFrom(nearestPixel, nearest);
    const float2 uv = position.xy / pictureSize + from;
    if (any(uv < 0.0) || any(uv > 1.0))
        return float4(Unroll(FromYCoCg(colour)), 1.0);        // it comes in from outside the picture

    // ---- the old colour, pulled to what the new picture could have here
    const float speed = length(from * pictureSize);            // pixels since the picture before
    const float3 mean = sum / 9.0;
    const float3 spread = sqrt(max(sumSquares / 9.0 - mean * mean, 0.0)) * lerp(1.5, 1.0, saturate(speed));
    float outside;
    const float3 old = Pulled(Before(uv), mean, spread, outside);

    // ---- the mix: a little more of the new picture while things move (an old one that is resampled again and again goes soft)
    // (foam and falling water run over what stands still: averaged there, they would smear into lines. They say so below 0 in alpha: Water.ps, Waterfall.ps)
    const float fresh = saturate(-sceneColor.Load(int3(pixel, 0)).a);
    const float w = lerp(lerp(newWeight, max(newWeight, 0.15), saturate(speed * 0.1)), 0.45, fresh);
    return float4(Unroll(FromYCoCg(lerp(old, colour, w))), 1.0);
}
