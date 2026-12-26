// waterdetail.hlsli: the small ripples and the foam of every water, read from squares of pattern worked out once (scene/water/RippleImage and WaterImages;
// MeshDrawer binds them for a Water material). Include after common.hlsli.
//
// The slopes come back as numbers for the light, and what the squares' smaller levels have averaged away comes back too, as 'lost' (the mean
// square of the slope a pixel cannot show): it makes far water rough. Without it a lake is a mirror from fifty metres on.

#ifndef WATERDETAIL_HLSLI
#define WATERDETAIL_HLSLI

Texture2D<float2> windRipples : register(t66);     // SRV_WindRipples: ripples the wind drives towards +x (RippleImage)
Texture2D<float4> waterDetail : register(t67);     // SRV_WaterDetail: rg ripples that go every way, b foam lace, a light on the bed (WaterImages::Detail)
SamplerState      waterSampler : register(s3);     // wraps, looks along flat views (4 x anisotropic)

static const float kTexels = 256.0;
// MIRRORS WaterImages::kRippleLost, kDetailLost, kLeastLight (tested)
static const float kLeastLight[9] = { 0.420, 0.443, 0.487, 0.580, 0.733, 0.862, 0.930, 0.980, 1.0 };
static const float kRippleLost[9] = { 0.0, 0.050, 0.192, 0.430, 0.703, 0.935, 0.998, 1.0, 1.0 };
static const float kDetailLost[9] = { 0.0, 0.024, 0.100, 0.280, 0.538, 0.841, 0.982, 1.0, 1.0 };

// A number in 0..1 for a corner of the noise grid (whole numbers, so it stays exact far from the origin).
float CornerValue(int2 c)
{
    uint h = asuint(c.x) * 0x8da6b343u + asuint(c.y) * 0xd8163841u;
    h = (h ^ (h >> 13)) * 0x5bd1e995u;
    return (h ^ (h >> 15)) * (1.0 / 4294967295.0);
}

// Smooth value noise 0..1: the slow, wide things (gusts, patches).
float Patches(float2 q)
{
    const int2 i = int2(floor(q));
    float2 t = frac(q);
    t = t * t * (3.0 - 2.0 * t);
    return lerp(lerp(CornerValue(i), CornerValue(i + int2(1, 0)), t.x), lerp(CornerValue(i + int2(0, 1)), CornerValue(i + int2(1, 1)), t.x), t.y);
}

// Which level of a square 'size' metres wide the sampler reads, when a pixel covers dx and dy metres.
float LevelRead(float2 dx, float2 dy, float size)
{
    const float a = length(dx), b = length(dy);
    return clamp(log2(max(max(min(a, b), 0.25 * max(a, b)) * kTexels / size, 1.0)), 0.0, 7.99);
}
float RippleLost(float level) { const uint i = (uint)level; return lerp(kRippleLost[i], kRippleLost[i + 1], frac(level)); }
// Light the ripples gather on the bed, a net of it that shifts all the time, 1 on average. 'came': where it went into the water (metres).
float NetOfLight(float2 came, float level)
{
    const float a = waterDetail.SampleLevel(waterSampler, came / 2.9 + Time * float2(0.031, 0.022), level).a;
    const float b = waterDetail.SampleLevel(waterSampler, float2(came.y, -came.x) / 3.7 - Time * float2(0.024, 0.029), level).a;
    const uint i = (uint)level;
    return min(a, b) * 5.0 / lerp(kLeastLight[i], kLeastLight[i + 1], frac(level));                  // (WaterImages::kMostLight)
}
float DetailLost(float level) { const uint i = (uint)level; return lerp(kDetailLost[i], kDetailLost[i + 1], frac(level)); }

// The ripples of a lake or a sea at p: how steep towards +x and +z. 'wind': the way it blows (cos, sin); 'longest': metres from crest to crest of the
// longest; 'wide': longer ones under them (an open sea). Sizes that are no multiples of each other, each running at the speed of waves that long.
float2 WindRipplesAt(float2 p, float2 dx, float2 dy, float2 wind, float time, float longest, float speed, bool wide, out float lost)
{
    static const float4 kLayers[4] = {      // xy: its way (cos, sin), z: its size, w: how much
        float4(1.000, 0.000, 1.000, 0.56), float4(0.914, 0.407, 0.390, 0.50), float4(0.891, -0.454, 0.113, 0.52), float4(0.978, -0.208, 2.330, 0.50) };
    float2 slope = float2(0.0, 0.0);
    lost = 0.0;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        [branch]
        if (i < 3 || wide)
        {
            const float2 way = float2(wind.x * kLayers[i].x - wind.y * kLayers[i].y, wind.x * kLayers[i].y + wind.y * kLayers[i].x);
            const float2 aside = float2(-way.y, way.x);
            const float size = longest * 4.0 * kLayers[i].z;                       // (RippleImage::kLongest)
            const float2 at = float2(dot(p, way) - time * speed * 0.42 * sqrt(size), dot(p, aside)) / size + kLayers[i].yx * 3.7;
            const float2 s = windRipples.SampleGrad(waterSampler, at, float2(dot(dx, way), dot(dx, aside)) / size, float2(dot(dy, way), dot(dy, aside)) / size);
            slope += (way * s.x + aside * s.y) * kLayers[i].w;
            lost += kLayers[i].w * kLayers[i].w * RippleLost(LevelRead(dx, dy, size));
        }
    }
    return slope;
}

// 0.75 a + 0.25 b of two numbers spread evenly over 0..1, spread evenly again.
float Evenly(float x)
{
    return x < 0.25 ? x * x / 0.375 : x > 0.75 ? 1.0 - (1.0 - x) * (1.0 - x) / 0.375 : (x - 0.125) / 0.75;
}

// How much foam lies at a point where the share c of the water is covered. 'lace': evenly spread; 'soft': how wide its edges are.
float FoamOf(float lace, float c, float soft)
{
    return smoothstep(1.0 - c - soft, 1.0 - c + soft, lace) * saturate(c * 12.0);
}

// The lace on standing water at p (metres), two sizes of it that drift over each other.
float LaceAt(float2 p, float2 dx, float2 dy, float size)
{
    const float a = waterDetail.SampleGrad(waterSampler, p / size + Time * float2(0.011, -0.008), dx / size, dy / size).b;
    const float2 q = float2(p.y, -p.x) / (0.37 * size) - Time * float2(0.017, 0.013);
    const float b = waterDetail.SampleGrad(waterSampler, q, float2(dx.y, -dx.x) / (0.37 * size), float2(dy.y, -dy.x) / (0.37 * size)).b;
    return Evenly(0.75 * a + 0.25 * b);
}

// The face of running water. 'at': metres along the river and across it; v: how fast it runs there, along and across (m/s); c: the share of it that is foam;
// size: metres from crest to crest. Two copies are carried off by the water, half a period apart, and cross-faded: every place runs its own
// way and nothing smears. They do not change over everywhere at once, so nothing pulses.
void RunningWater(float2 at, float2 dx, float2 dy, float2 v, float c, float size, float distance, out float2 slope, out float foam, out float lace, out float lost)
{
    const float period = 1.2, big = 3.1 * size, fine = 0.93 * size;
    const float turn = Time / period + 0.25 * sin(at.x * 0.10 + 1.2 * sin(at.y * 0.15));      // (slowly: a phase that changes along the way is a speed)
    const float soft = 0.10 + 0.004 * distance;
    float squares = 0.0;
    slope = float2(0.0, 0.0);
    foam = lace = 0.0;
    [unroll]
    for (int k = 0; k < 2; ++k)
    {
        const float t = turn + 0.5 * k, p = frac(t), share = 1.0 - abs(2.0 * p - 1.0);
        const float2 a = at - v * ((p - 0.5) * period) + fmod(floor(t), 64.0) * float2(0.96, 0.83) + k * float2(1.7, 2.3);
        const float4 m = waterDetail.SampleGrad(waterSampler, a / big, dx / big, dy / big);
        const float2 q = float2(a.y, -a.x);                                                   // a quarter turn: no repeat shows
        const float4 f = waterDetail.SampleGrad(waterSampler, q / fine, float2(dx.y, -dx.x) / fine, float2(dy.y, -dy.x) / fine);
        const float2 s = m.rg * 8.0 - 4.0, r = f.rg * 8.0 - 4.0;                              // (WaterImages::kMostSlope)
        slope += share * (0.75 * s + 0.66 * float2(-r.y, r.x));
        const float threads = Evenly(0.75 * m.b + 0.25 * f.b);
        foam += share * FoamOf(threads, c, soft);                                             // each cut first, then mixed
        lace += share * threads;
        squares += share * share;
    }
    slope /= sqrt(squares);                                                                   // (two halves of a cross-fade cancel each other a little)
    foam = lerp(foam, c, saturate(distance / 90.0));                                          // far away the lace is one grey
    lost = 0.56 * DetailLost(LevelRead(dx, dy, big)) + 0.44 * DetailLost(LevelRead(dx, dy, fine));
}

#endif // WATERDETAIL_HLSLI
