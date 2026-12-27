// TemporalUpscale.ps.hlsl: temporal anti-aliasing where the scene is drawn smaller than the picture (AntiAliasingSettings::renderScale). As in
// Temporal.ps.hlsl every scene is drawn a fraction of a pixel off, in more places (Temporal::JitterLength). One pixel of the scene covers several
// of the picture's, but its colour is that of ONE point: over the round of the jitter each pixel of the picture gets points of its own.
//
//   how it mixes   a picture's pixel keeps how much it has seen (alpha of the picture before): the points so far, each weighed by how near the
//                  pixel's middle it lay. A new point counts as much as it is near, against all of those, up to 'enough': from there on the
//                  old fades. So a point that lies in the pixel is taken over, one from beside it hardly changes a picture that is sharp already.
//   the first one  has nothing before it: the scene's pixels, blended smoothly, counted as next to nothing seen.
//   thin things    a wire or a twig half a pixel wide is missed by most of the scenes. Where nothing moves it is kept meanwhile (main).
//   the rest       (where it was, what to trust, light rolled off) is Temporal.ps.hlsl's.

#include "temporal.hlsli"

static const float kSharp = 4.5;          // how fast a point counts for less, by its distance from the pixel's middle in the picture's pixels: exp(-kSharp d^2)
static const float kSmooth = 2.3;         // the same between the scene's pixels, for the smooth blend
static const float kNothingYet = 0.02;    // how much a pixel has seen that starts over
static const float kKeep = 0.95;
static const float2 kAround[8] = { float2(-1.5, 0.0), float2(1.5, 0.0), float2(0.0, -1.5), float2(0.0, 1.5), float2(-1.1, -1.1), float2(1.1, -1.1), float2(-1.1, 1.1), float2(1.1, 1.1) };

float4 main(float4 position : SV_POSITION) : SV_Target
{
    exposure = exposureScale * AdaptedScale();
    const float2 larger = pictureSize / sceneSize;
    const float2 at = position.xy / larger;                                  // this pixel's middle, in the scene's pixels
    const float2 moved = jitter * float2(0.5, -0.5) * sceneSize;             // the scene was drawn this far off: a pixel shows what lies that much before its middle
    const int2 centre = int2(floor(at + moved));                             // the one whose point is the nearest
    const float2 off = float2(centre) + 0.5 - moved - at;

    // ---- the 3 x 3 points around: their colours' spread, the new colour here, the nearest surface
    const int3 column = clamp(centre.x + int3(-1, 0, 1), 0, int(sceneSize.x) - 1);
    const int3 row = clamp(centre.y + int3(-1, 0, 1), 0, int(sceneSize.y) - 1);
    const float3 dx = off.x + float3(-1.0, 0.0, 1.0), dy = off.y + float3(-1.0, 0.0, 1.0);
    const float3 sharpX = exp(-kSharp * dx * dx * larger.x * larger.x), sharpY = exp(-kSharp * dy * dy * larger.y * larger.y);
    const float3 smoothX = exp(-kSmooth * dx * dx), smoothY = exp(-kSmooth * dy * dy);
    float3 sum = 0.0, sumSquares = 0.0, sharp = 0.0, blend = 0.0;
    float nearest = 2.0;
    float passing = 0.0;                                                     // sparks and smoke, all around: above 1 in alpha
    int2 nearestPixel = clamp(centre, 0, int2(sceneSize) - 1);
    const float fresh = saturate(-sceneColor.Load(int3(nearestPixel, 0)).a); // foam and falling water (Temporal.ps.hlsl)
    [unroll] for (int y = 0; y < 3; ++y)
        [unroll] for (int x = 0; x < 3; ++x)
        {
            const int2 p = int2(column[x], row[y]);
            const float3 c = Light(p);
            passing = max(passing, sceneColor.Load(int3(p, 0)).a - 1.0);
            sum += c;
            sumSquares += c * c;
            sharp += c * (sharpX[x] * sharpY[y]);
            blend += c * (smoothX[x] * smoothY[y]);
            const float d = sceneDepth.Load(int3(p, 0));
            if (d < nearest) { nearest = d; nearestPixel = p; }
        }
    const float seen = max(dot(sharpX, 1.0) * dot(sharpY, 1.0), 1e-6);       // how much of this pixel the new scene shows
    sharp /= seen;
    blend /= dot(smoothX, 1.0) * dot(smoothY, 1.0);

    const float2 from = CameFrom(nearestPixel, nearest);
    const float2 uv = position.xy / pictureSize + from;
    if (newWeight >= 1.0 || any(uv < 0.0) || any(uv > 1.0))                  // there is no picture before, or it comes in from outside it
        return float4(Unroll(FromYCoCg(blend)), kNothingYet);

    // ---- the old colour, pulled to what the new scene could have here
    const float speed = length(from * pictureSize);
    const float3 mean = sum / 9.0;
    const float3 spread = sqrt(max(sumSquares / 9.0 - mean * mean, 0.0)) * lerp(1.5, 1.0, saturate(speed));
    float outside;
    const float3 raw = Before(uv);
    float3 old = Pulled(raw, mean, spread, outside);
    float before = max(history.Load(int3(min(int2(uv * pictureSize), int2(pictureSize) - 1), 0)).a, 0.0);

    // What is thinner than a pixel of the scene is missed by most scenes: its old colour looks impossible though it is right. Where nothing moves
    // and the pixel has seen enough (what moved a moment ago has not: see 'most'), a thin thing is let go only slowly: kKeep of it stays
    // each time. Thin: the old picture is another one all around it. A shadow, a lamp or a spark changes the surroundings with it.
    const float still = 1.0 - saturate(speed * 2.0);
    const float keep = kKeep * still * smoothstep(0.65, 0.9, before / enough);
    [branch] if (outside > 1.0 && keep > 0.0)
    {
        float3 around = 0.0;
        [unroll] for (int k = 0; k < 8; ++k)
        {
            const int2 p = int2(uv * pictureSize + kAround[k] * larger);
            around += RollOff(history.Load(int3(clamp(p, 0, int2(pictureSize) - 1), 0)).rgb) / 8.0;
        }
        const float thin = length(raw - ToYCoCg(around)) / max(length(raw - mean), 1e-4);
        old = lerp(old, raw, keep * smoothstep(0.4, 0.7, thin));
    }

    // ---- the mix. What moves has seen less (an old picture that is resampled again and again goes soft), and so has what was pulled far
    const float most = enough * lerp(0.6, 1.0, still) * lerp(1.0, 0.7, saturate(speed * 0.1));
    before = min(before, most) / lerp(max(outside, 1.0), 1.0, still);
    before = min(before, enough * lerp(1.0, 0.25, saturate(passing * 4.0))); // it is gone from here in a moment: that is no thin thing to keep
    const float w = seen / (before + seen);
    // (where the old is hardly trusted one point would be the whole pixel, and a glint a dot: there it is the smooth blend)
    float3 colour = lerp(old, lerp(blend, sharp, saturate(before / (0.3 * enough))), w);
    colour = lerp(colour, blend, max(0.45 * fresh, 0.6 * saturate(passing)));   // (single points of a spark would be a handful of dots)
    return float4(Unroll(FromYCoCg(colour)), before + seen);
}
