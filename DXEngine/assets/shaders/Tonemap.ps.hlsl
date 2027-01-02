// Tonemap.ps.hlsl: the last pass of every picture. Reads the HDR scene target, mixes in the bloom, applies the exposure (in stops),
// the colour grading and the tone mapping curve, encodes for the display and writes the result into the view's output (the window's
// back buffer, or the texture an editor panel shows). See tonemap.hlsli for the curves.
//
// The order, and why:
//   0. sharpening     what the temporal anti-aliasing softened, taken back (0 without it)
//   1. bloom          scene light, before exposure: the glow is light like any other
//   2. exposure       2^EV, the one set by hand and the automatic one (exposure.hlsli)
//   3. white balance and colour filter, contrast, saturation, vignette: on linear HDR light, before the curve, so the curve still
//                     rolls the result off smoothly (grading after a tone curve clips)
//   4. the tone curve, the display encoding
//   5. grain and dither: on what the display gets, where banding and grain live

#include "tonemap.hlsli"
#include "exposure.hlsli"

// Not a material slot (t0..t31 belong to materials and are declared by ShaderCache in every shader): the engine-wide
// post-process input lives with the other engine-wide resources, see SRV_PostSource / SRV_Bloom in ConstantBufferTypes.h.
Texture2D<float4> sceneColor : register(t40);
Texture2D<float4> bloomTexture : register(t50);     // half size or smaller: sampled with filtering
SamplerState      linearClamp : register(s2);

// Mirrors ToneMapConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer ToneMapData : register(b6)
{
    float  exposureScale;      // 2^EV, set by hand
    uint   toneMapper;         // TONEMAP_*
    float  gamma;              // 2.2 = neutral
    float  time;

    float3 colorGain;          // white balance x colour filter
    float  contrast;

    float  saturation;
    float  vignette;
    float  vignetteSmoothness;
    float  grain;

    float3 bloomTint;
    float  bloomIntensity;     // 0 = no bloom

    float  bloomAdditive;
    float  aspect;
    float  dither;
    float  sharpness;          // 0 = none, 1 = the most
};

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);
static const float  kMiddleGrey = 0.18;

static float exposure;           // both together (main)

// A cheap hash: a number in [0, 1) for a pixel and a seed. No texture, no pattern visible at this scale.
//
// 'precise', here and in the seeds: worked out as it is written. A driver may make a second version of this shader with the constants built in
// and go back and forth between the two (NVIDIA's does, from one frame to the next). Left to themselves they round the last bit of the seed
// another way, and a hash makes a whole other number of that: the same scene at the same time was then not the same picture.
float Hash(float2 p, float seed)
{
    precise float2 q = frac(p * float2(0.1031, 0.1030) + seed * 0.0137);
    q += dot(q, q.yx + 33.33);
    precise float n = frac((q.x + q.y) * q.x);
    return n;
}

// Sharpens as AMD's RCAS (FidelityFX Super Resolution 1) does: the four neighbours are taken away from the pixel, as strongly as they can be
// without any channel leaving the range of the five. Worked out in exposed light rolled off to 0..1, or a lamp would get a black rim.
float3 Sharpened(int2 pixel, float3 hdr, int2 last)
{
    float3 around[4] = { sceneColor.Load(int3(clamp(pixel + int2(0, -1), 0, last), 0)).rgb, sceneColor.Load(int3(clamp(pixel + int2(-1, 0), 0, last), 0)).rgb,
                         sceneColor.Load(int3(clamp(pixel + int2(1, 0), 0, last), 0)).rgb,  sceneColor.Load(int3(clamp(pixel + int2(0, 1), 0, last), 0)).rgb };
    float3 e = hdr * exposure;
    e /= 1.0 + max(e.r, max(e.g, e.b));
    float3 low = 1.0, high = 0.0, sum = 0.0;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        float3 c = max(around[i], 0.0) * exposure;
        c /= 1.0 + max(c.r, max(c.g, c.b));
        low = min(low, c);
        high = max(high, c);
        sum += c;
    }
    const float3 toLow = min(low, e) / max(4.0 * high, 1e-5);
    const float3 toHigh = (1.0 - max(high, e)) / min(4.0 * low - 4.0, -1e-5);
    const float3 most = max(-toLow, toHigh);
    const float lobe = max(-0.1875, min(max(most.r, max(most.g, most.b)), 0.0)) * sharpness;
    e = saturate((lobe * sum + e) / (4.0 * lobe + 1.0));
    return e / max(1.0 - max(e.r, max(e.g, e.b)), 1.0 / 60000.0) / exposure;
}

float4 main(float4 position : SV_POSITION) : SV_Target
{
    exposure = exposureScale * AdaptedScale();

    // One texel per pixel: no sampler, no filtering, nothing to get wrong at the edges.
    float3 hdr = sceneColor.Load(int3(int2(position.xy), 0)).rgb;
    uint width, height;
    sceneColor.GetDimensions(width, height);
    const float2 uv = position.xy / float2(width, height);

    // A NaN or an Inf from some shader would smear into a black or white square (and into the bloom): drop it here.
    if (any(isnan(hdr)) || any(isinf(hdr)))
        hdr = float3(0.0, 0.0, 0.0);
    hdr = clamp(hdr, 0.0, 60000.0);                                  // the top of a half float is 65504

    if (sharpness > 0.0)
        hdr = Sharpened(int2(position.xy), hdr, int2(width, height) - 1);

    // 1. bloom. Without a threshold it is a MIX: the part of the light that a lens scatters leaves its pixel and lands around it, so the
    //    picture as a whole is no brighter. With one, the glow of what is brighter than it is added on top.
    if (bloomIntensity > 0.0)
    {
        const float3 glow = bloomTexture.SampleLevel(linearClamp, uv, 0).rgb * bloomTint;
        hdr = bloomAdditive > 0.5 ? hdr + glow * bloomIntensity : lerp(hdr, glow, bloomIntensity);
    }

    // 2. exposure
    float3 c = hdr * exposure;

    // 3. grading
    c *= colorGain;
    if (contrast != 1.0)                                             // in stops around middle grey: grey stays grey, black stays black
        c = kMiddleGrey * pow(max(c / kMiddleGrey, 0.0), contrast);
    if (saturation != 1.0)
    {
        const float luma = dot(c, kLuma);
        c = max(lerp(luma.xxx, c, saturation), 0.0);
    }
    if (vignette > 0.0)
    {
        float2 d = (uv - 0.5) * float2(aspect, 1.0);
        const float r = length(d) / length(float2(aspect, 1.0) * 0.5);   // 0 in the middle, 1 in a corner
        const float inner = lerp(0.9, 0.0, saturate(vignetteSmoothness));
        c *= 1.0 - vignette * smoothstep(inner, 1.0, r);
    }

    // 4. the curve and the display encoding
    const float3 mapped = ToneMap(toneMapper, c);
    float3 display = ApplyGamma(mapped, gamma);

    // 5. grain (mostly in the darks, as film), then a dither of less than one step of the 8-bit output: smooth skies and fog show
    //    bands without it, because a gentle gradient spans only a few of the 256 values.
    if (grain > 0.0)
    {
        precise float seed = floor(time * 24.0);
        const float n = Hash(position.xy, seed) - 0.5;
        const float weight = 1.0 - saturate(dot(display, kLuma));
        display += n * grain * 0.25 * (0.25 + 0.75 * weight);
    }
    if (dither > 0.0)
    {
        precise float seed = 7.0 + frac(time) * 61.0;
        const float n = Hash(position.xy, seed) + Hash(position.yx + 17.0, 3.0) - 1.0;   // triangular, -1..1
        display += n / 255.0;
    }
    return float4(saturate(display), 1.0);
}
