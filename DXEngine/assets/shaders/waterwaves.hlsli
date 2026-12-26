// waterwaves.hlsli: waves with a height on a lake or a sea (WaterWavesComponent). WaterWaves.vs.hlsl moves the surface's points by them, Water.ps.hlsl tilts
// the light by them, and scene/water/WaveSet.cpp knows the same formula, so what floats and what is seen agree.
//
// A place is always given as it is in still water. Eight trains go over it; each carries it round in a circle, less where the water is shallow.

#ifndef WATERWAVES_HLSLI
#define WATERWAVES_HLSLI

cbuffer WaterWaves : register(b11)          // WaterWavesConstants
{
    float4 waveTrains[8];                   // xy: the way it goes times k (2 pi / its length), z: metres up and down, w: where it is now, radians
    float4 waveShapes[8];                   // x: k, y: metres to and fro, z: its length
    float4 waveSqueeze[8];                  // how much a crest presses the water together, w: in all, xyz: shared out to xx, zz, xz
    float3 waveEye;                         // whom the points are close together for
    float  waveLevel;                       // the still water
    float2 waveCorner;                      // the grid (WaveGrid): its first point,
    float  waveSpacing;                     // how far apart its points are,
    float  waveFirstRange;                  // how far the finest reach,
    float2 waveLast;                        // its last point, counted
    float  waveLevels;
    float  waveHighest;                     // metres, no crest is higher
    float4 waveBed;                         // xy: the first texel of waterBed in the world, z: texels a metre, w: 1 = water all round it too
    float2 waveWind;                        // the ripples are turned by this (cos, sin)
    float  waveRipples;                     // metres: the ripples have their crests no further apart
    float  waveLongUntil;                   // metres: past this the grid is too coarse for the light on the long trains
};
Texture2D<float2> waterBed : register(t65); // SRV_WaterBed: x: metres of still water at a point (below 0: land), y: 1 = there is water in the cell it begins

Texture2D<float2> waveRippleImage : register(t66); // SRV_WaveRipples: one square of small ripples (RippleImage)

struct WaveVertexOutput
{
    float4 position : SV_POSITION;
    float4 worldPos : POSITION;
    float3 viewDir : VIEWDIR;
    float3 rest : REST;                     // xy: where it is in still water (x, z), z: metres of water there
    float4 shown : SHOWN;                   // how much of each of the four short trains there is (WaveShown)
    float4 squeeze : SQUEEZE;               // what the four long ones do (WaveSum)
    float4 sum : SUM;                       // xy: rise, z: height, w: passed
};

// WaterBed::DepthAt
float WaterDepthAt(float2 p)
{
    float width, height;
    waterBed.GetDimensions(width, height);
    const float2 size = float2(width, height), at = (p - waveBed.xy) * waveBed.z, on = clamp(at, 0.0, size - 1.0);
    const float here = waterBed.SampleLevel(linearClampSampler, (on + 0.5) / size, 0).x;
    const float beyond = length(at - on) / waveBed.z;
    return beyond > 0.0 ? max(here, 0.0) + beyond * 0.15 : here;
}

// WaterBed::WetAt, without its border
bool IsWaterAt(float2 p)
{
    float width, height;
    waterBed.GetDimensions(width, height);
    const int2 cell = int2(floor((p - waveBed.xy) * waveBed.z));
    if (any(cell < 0) || cell.x >= (int)width - 1 || cell.y >= (int)height - 1)
        return waveBed.w > 0.5;
    return waterBed.Load(int3(cell, 0)).y > 0.5;
}

// WaveSet::Calmed
float WaveCalmed(float k, float depth)
{
    const float t = max(depth, 0.0) * k;
    return t * t / (t * t + 0.35);
}

// WaveSet::Displace. A wave far away is shorter than the points there are apart: it goes flat before.
float3 WaveDisplace(float2 p, float depth, float distance)
{
    float3 d = float3(0.0, 0.0, 0.0);
    [loop]
    for (uint i = 0; i < 8; ++i)
    {
        const float4 train = waveTrains[i], shape = waveShapes[i];
        const float much = WaveCalmed(shape.x, depth) * saturate(2.0 - distance / (shape.z * 8.0));
        if (much <= 0.0)
            continue;
        float up, along;
        sincos(dot(p, train.xy) + train.w, up, along);
        d += much * float3(-train.x * (shape.y / shape.x) * up, train.z * along, -train.y * (shape.y / shape.x) * up);
    }
    return d;
}

// What a sum of trains does to the surface at a place.
struct WaveSum
{
    float4 squeeze;                         // how much it is pressed together: xx, zz, xz, and all of it
    float2 rise;                            // how steep it is
    float  height;                          // over still water, metres
    float  passed;                          // as squeeze.w, a quarter of a wave later
};

// 'shown': how much there is of each of the four trains from 'first' on (WaveShown).
void WaveAdd(inout WaveSum sum, uint first, float2 p, float4 shown)
{
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        const float4 train = waveTrains[first + i];
        float up, along;
        sincos(dot(p, train.xy) + train.w, up, along);
        up *= shown[i];
        along *= shown[i];
        sum.rise -= train.xy * (train.z * up);
        sum.squeeze += waveSqueeze[first + i] * along;
        sum.passed += waveSqueeze[first + i].w * up;
        sum.height += train.z * along;
    }
}

// How much of four trains there is for the light at a point: calm in the shallows, and what is far smaller than its distance only shimmers.
float4 WaveShown(uint first, float depth, float distance)
{
    float4 shown;
    [unroll]
    for (uint i = 0; i < 4; ++i)
        shown[i] = WaveCalmed(waveShapes[first + i].x, depth) * saturate(1.5 - distance / (waveShapes[first + i].z * 60.0));
    return shown;
}

struct WaveShape
{
    float3 normal;                          // of the raised surface, not of length 1: y is how much of its room a patch of it still has
    float  height;                          // over still water, metres
    float  torn;                            // how much the crest here, or the one that has just passed, is pressed together: it breaks from about 0.5
};
// The four long trains come from the grid's points as long as those are close enough together for them; the four short ones are worked out here.
WaveShape WaveShapeAt(WaveVertexOutput input, float distance)
{
    WaveSum sum;
    sum.squeeze = input.squeeze;
    sum.rise = input.sum.xy;
    sum.height = input.sum.z;
    sum.passed = input.sum.w;
    const float far = saturate(4.0 * distance / waveLongUntil - 3.0);
    [branch]
    if (far > 0.0)
    {
        WaveSum here = (WaveSum)0;
        WaveAdd(here, 0, input.rest.xy, WaveShown(0, input.rest.z, distance));
        sum.squeeze = lerp(sum.squeeze, here.squeeze, far);
        sum.rise = lerp(sum.rise, here.rise, far);
        sum.height = lerp(sum.height, here.height, far);
        sum.passed = lerp(sum.passed, here.passed, far);
    }
    WaveAdd(sum, 4, input.rest.xy, input.shown);
    WaveShape s;
    const float a = 1.0 - sum.squeeze.x, c = 1.0 - sum.squeeze.y, b = sum.squeeze.z;
    s.normal = float3(-b * sum.rise.y - c * sum.rise.x, a * c - b * b, -b * sum.rise.x - a * sum.rise.y);
    s.height = sum.height;
    s.torn = max(1.0 - s.normal.y, 0.5 * sum.squeeze.w - 0.62 * sum.passed);         // the second is cos(at + 0.9): behind the crest, where its foam is left lying
    return s;
}

// The ripples on the waves: how steep towards +x and +z. 'longest': metres from crest to crest. Three sizes of one picture (scene/water/RippleImage),
// each running its own way at the speed of waves that long; far away its smaller levels average to nothing.
float2 WaveRipplesAt(float2 p, float time, float longest, float speed)
{
    static const float4 kLayers[3] = {      // xy: its way (cos, sin), z: its size, w: how much
        float4(1.000, 0.000, 1.000, 0.60), float4(0.914, 0.407, 0.390, 0.50), float4(0.891, -0.454, 2.330, 0.50) };
    float2 slope = float2(0.0, 0.0);
    [unroll]
    for (uint i = 0; i < 3; ++i)
    {
        const float2 way = float2(waveWind.x * kLayers[i].x - waveWind.y * kLayers[i].y, waveWind.x * kLayers[i].y + waveWind.y * kLayers[i].x);
        const float2 aside = float2(-way.y, way.x);
        const float size = longest * 4.0 * kLayers[i].z;                       // (RippleImage::kLongest)
        const float2 at = float2(dot(p, way) - time * speed * 0.42 * sqrt(size), dot(p, aside)) / size + kLayers[i].yx * 3.7;
        const float2 s = waveRippleImage.Sample(standardSampler, at);
        slope += (way * s.x + aside * s.y) * kLayers[i].w;
    }
    return slope;
}

#endif
