// Fxaa.ps.hlsl: fast approximate anti-aliasing (FxaaPass) over the finished picture. The method of Timothy Lottes' FXAA 3.11 (quality):
//   1. a pixel that hardly differs from its four neighbours is left alone
//   2. does the edge run across or down, and on which side of the pixel is it?
//   3. walk along the edge both ways to where it ends; how near the closer end is says how much of the pixel the other side covers
//   4. single pixels and thin lines, which have no edge to walk along, are softened by how much they stand out from the 3 x 3 around
// The picture is read once more, shifted across the edge by that much.

Texture2D<float4> picture : register(t40);         // display colours, as the tone mapping wrote them
SamplerState linearClamp : register(s2);

static const float kLeast = 0.0312;                // a step the eye does not see, in the dark
static const float kShare = 0.125;                 // ... and elsewhere, of the brightest neighbour
static const float kSoften = 0.75;                 // step 4: 0 = off, 1 = the softest
static const int   kSteps = 12;
static const float kStride[kSteps] = { 1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 };

float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float LumaAt(float2 uv) { return Luma(picture.SampleLevel(linearClamp, uv, 0).rgb); }

float4 main(float4 position : SV_POSITION) : SV_Target
{
    uint width, height;
    picture.GetDimensions(width, height);
    const float2 texel = 1.0 / float2(width, height);
    const float2 uv = position.xy * texel;
    const float4 colour = picture.SampleLevel(linearClamp, uv, 0);

    const float c = Luma(colour.rgb);
    const float n = LumaAt(uv + float2(0, -1) * texel), s = LumaAt(uv + float2(0, 1) * texel);
    const float w = LumaAt(uv + float2(-1, 0) * texel), e = LumaAt(uv + float2(1, 0) * texel);
    const float high = max(c, max(max(n, s), max(w, e))), low = min(c, min(min(n, s), min(w, e)));
    const float range = high - low;
    if (range < max(kLeast, high * kShare)) return colour;

    const float nw = LumaAt(uv + float2(-1, -1) * texel), ne = LumaAt(uv + float2(1, -1) * texel);
    const float sw = LumaAt(uv + float2(-1, 1) * texel), se = LumaAt(uv + float2(1, 1) * texel);

    // 4. how much the pixel stands out
    const float around = (2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0;
    float soften = smoothstep(0.0, 1.0, saturate(abs(around - c) / range));
    soften = soften * soften * kSoften;

    // 2. the edge's direction and side
    const float down = abs(nw - 2.0 * w + sw) + 2.0 * abs(n - 2.0 * c + s) + abs(ne - 2.0 * e + se);      // it changes going down: the edge runs across
    const float across = abs(nw - 2.0 * n + ne) + 2.0 * abs(w - 2.0 * c + e) + abs(sw - 2.0 * s + se);
    const bool runsAcross = down >= across;
    const float before = runsAcross ? n : w, after = runsAcross ? s : e;
    const bool atBefore = abs(before - c) >= abs(after - c);
    const float slope = 0.25 * max(abs(before - c), abs(after - c));
    const float edge = 0.5 * ((atBefore ? before : after) + c);              // the brightness on the edge itself
    const float2 side = (runsAcross ? float2(0.0, texel.y) : float2(texel.x, 0.0)) * (atBefore ? -1.0 : 1.0);
    const float2 along = runsAcross ? float2(texel.x, 0.0) : float2(0.0, texel.y);

    // 3. to its two ends
    float2 back = uv + side * 0.5 - along, forth = uv + side * 0.5 + along;
    float atBack = LumaAt(back) - edge, atForth = LumaAt(forth) - edge;
    bool doneBack = abs(atBack) >= slope, doneForth = abs(atForth) >= slope;
    [loop] for (int i = 1; i < kSteps && !(doneBack && doneForth); ++i)
    {
        if (!doneBack)  { back -= along * kStride[i];  atBack = LumaAt(back) - edge;   doneBack = abs(atBack) >= slope; }
        if (!doneForth) { forth += along * kStride[i]; atForth = LumaAt(forth) - edge; doneForth = abs(atForth) >= slope; }
    }
    const float toBack = dot(uv - back, runsAcross ? float2(1, 0) : float2(0, 1)), toForth = dot(forth - uv, runsAcross ? float2(1, 0) : float2(0, 1));
    const float nearer = min(toBack, toForth);
    const float atEnd = toBack < toForth ? atBack : atForth;
    const bool covered = (c - edge < 0.0) != (atEnd < 0.0);                  // the nearer end turns away from this pixel's side
    const float shift = covered ? 0.5 - nearer / (toBack + toForth) : 0.0;

    return float4(picture.SampleLevel(linearClamp, uv + side * max(shift, soften), 0).rgb, colour.a);
}
