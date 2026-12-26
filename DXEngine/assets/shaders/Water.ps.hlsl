// Water.ps.hlsl: a sea, a lake or a river. Moving waves in world space (scaling the plane does not stretch them), the sky
// mirrored more the flatter the view (Fresnel), the sun glinting off the ripples, and, from the depth of what lies behind, clear
// shallows that turn into the deep colour, a soft shore and patches of foam. What is under it is read from the picture so far, bent by the
// ripples, and red is the first colour the water takes from it (behind.hlsli); the finished pixel replaces the one that was there.
//
// The material's values, under their water meaning (written from a WaterComponent by scene/TerrainWater.cpp):
//   diffuseColor   the colour of deep water          specularColor  the colour of the shallows
//   alpha          how much deep water hides         roughness      how sharp the reflection is
//   normalScale    how strong the ripples are        textureScale   x: metres between wave crests, y: their speed
//   detailScale    x: metres of water that look deep, y: foam at the shore (0..1)
//   textureOffset  x: how white rapids and falls are, and the crests of a strong sea
//   metallic       above 0, running water (a river): the surface travels downstream (the mesh's tangent) at 4 m/s times this,
//                  u across and v along in metres. Where it runs fast waves stand in it, and where it is steep it breaks into white water (a fall).
//                  A river mesh's vertex colour: r how fast it runs here (a quarter of the factor), g foam (rapids, under a fall).

#include "common.hlsli"
#include "surface.hlsli"
#include "behind.hlsli"

#if WATER_WAVES
// A lake or a sea whose surface goes up and down (WaterWavesComponent; WaterWaves.vs.hlsl)
#include "waterwaves.hlsli"
typedef WaveVertexOutput WaterInput;
#else
typedef StandardVertexOutput WaterInput;
#endif

#if WATER_RIPPLES
// Rings where something moves in it (WaterRipplesComponent; written by RippleGpu): a window of the world, level at its border and outside it
cbuffer WaterRipples : register(b13)          // WaterRipplesConstants
{
    float2 ripplesCorner;
    float  ripplesPerMetre;                   // 0 = there are none
    float  ripplesCells;
};
Texture2D<float2> waterRipples : register(t64);    // SRV_WaterRipples: how steeply they rise towards +x and +z
#endif

// A number in 0..1 for a corner of the noise grid (whole numbers, so it stays exact far from the origin).
float CornerValue(int2 c)
{
    uint h = asuint(c.x) * 0x8da6b343u + asuint(c.y) * 0xd8163841u;
    h = (h ^ (h >> 13)) * 0x5bd1e995u;
    return (h ^ (h >> 15)) * (1.0 / 4294967295.0);
}

// Smooth value noise 0..1 (the streaks of falling water).
float Streaks(float2 q)
{
    const int2 i = int2(floor(q));
    float2 t = frac(q);
    t = t * t * (3.0 - 2.0 * t);
    return lerp(lerp(CornerValue(i), CornerValue(i + int2(1, 0)), t.x), lerp(CornerValue(i + int2(0, 1)), CornerValue(i + int2(1, 1)), t.x), t.y);
}

// Smooth value noise at q: x its value 0..1, yz its slope, from the formula (no extra samples).
float3 NoiseAt(float2 q)
{
    const int2 i = int2(floor(q));
    const float2 t = frac(q);
    const float2 u = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
    const float2 du = 30.0 * t * t * (t * (t - 2.0) + 1.0);
    const float a = CornerValue(i), b = CornerValue(i + int2(1, 0)), c = CornerValue(i + int2(0, 1)), d = CornerValue(i + int2(1, 1));
    const float k = a - b - c + d;
    return float3(a + (b - a) * u.x + (c - a) * u.y + k * u.x * u.y, du * (float2(b - a, c - a) + k * u.yx));
}

// Waves the wind drives over a sea or a lake. xy: how steeply the surface rises towards +x and +z, z: how high it is here (0..2.6, 0.9 in
// the middle, over 1.9 on the highest fiftieth). Seven trains, each shorter than the last and further off the wind, with narrow crests
// and wide troughs. Noise bends their lines, so nothing repeats, and lets gusts ruffle one patch and leave the next one smooth.
float3 WindWaves(float2 p, float time, float wavelength, float speed, float distance)
{
    static const float4 kTrains[7] = {     // the way it goes, share of the wavelength, how steep
        float4(0.921, 0.391, 1.000, 0.145), float4(1.000, -0.017, 0.710, 0.138),
        float4(0.559, 0.829, 0.490, 0.131), float4(0.875, -0.485, 0.345, 0.131),
        float4(0.788, 0.616, 0.240, 0.123), float4(0.156, 0.988, 0.168, 0.116),
        float4(0.966, -0.259, 0.118, 0.109)
    };
    const float gust = 0.45 + 1.1 * Streaks(p / 38.0 - time * speed * float2(0.055, 0.023));
    const float3 bends = NoiseAt(p / (wavelength * 2.3));
    p += bends.yz * (wavelength * 0.3);
    // the long trains take turns: where one is high the next is low, so they do not cross like a net
    const float share[3] = { 1.15, 0.25 + 1.4 * bends.x, 1.65 - 1.4 * bends.x };
    float3 sum = float3(0.0, 0.0, 0.0);
    [loop]
    for (uint i = 0; i < 7; ++i)
    {
        const float4 train = kTrains[i];
        const float len = wavelength * train.z;
        // waves far smaller than their distance only shimmer: they fade out (and so do all shorter ones)
        const float shown = saturate(1.5 - distance / (len * 60.0));
        if (shown <= 0.0)
            break;
        if (i == 3)
            p += NoiseAt(p / (wavelength * 0.6)).yz * (wavelength * 0.075);     // the short ones have short crests
        const float k = TWO_PI / len;
        float up, along;
        sincos(dot(p, train.xy) * k - time * speed * sqrt(9.81 * k) + i * 2.4, up, along);         // long waves travel faster than short ones
        const float crest = 0.5 + 0.5 * up;
        const float rise = crest * crest * along;
        const float much = train.w * 1.15 * shown * (i < 3 ? share[i] : gust);
        sum += float3(train.xy * (rise * much), crest * crest * crest * train.z * (much / 0.145));
        p -= train.xy * (rise * len * 0.05);                                    // the short ones gather on the crests of the long ones
    }
    return sum;
}

// The face of running water: creases drawn out along the current (x). xy: its slope along and across.
float2 RunningWater(float2 at, float size, float distance)
{
    static const float2 kSizes[3] = { float2(1.0, 0.12), float2(0.46, 0.13), float2(0.21, 0.12) };
    float2 slope = float2(0.0, 0.0);
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        const float cell = size * 0.5 * kSizes[i].x;
        const float2 stretch = float2(0.38, 1.0) / cell;
        const float3 n = NoiseAt(at * stretch + i * 17.3);
        const float side = n.x * 2.0 - 1.0;                                     // folded at its middle: a crease there
        slope -= n.yz * float2(0.38, 1.0) * (side / sqrt(side * side + 0.03) * kSizes[i].y * saturate(1.5 - distance / (cell * 120.0)));
    }
    return slope;
}

float4 main(WaterInput input) : SV_Target
{
    const float distance = length(input.viewDir);
    const float3 V = input.viewDir / max(distance, 0.0001);
    const float2 p = input.worldPos.xz;
    const float3 eye = TowardsEye(V);
#if WATER_WAVES
    [branch]
    if ((input.rest.z < 2.0 || waveBed.w < 0.5) && !IsWaterAt(input.rest.xy))
        discard;                                  // the grid is of squares, the water is not
    const WaveShape raised = WaveShapeAt(input, distance);
    const float3 facing = normalize(raised.normal);
    // looking up at a crest is not yet looking up from under the water
    const bool under = eye.y < 0.0 && dot(facing, eye) < 0.0;
    const float down = max(abs(dot(facing, eye)), 0.05);      // how straight the eye looks into it
#else
    const bool under = eye.y < 0.0;                           // seen from under the water
    const float down = abs(eye.y);
#endif

    // ---------------- how much water the eye looks through ----------------
    const float surfaceZ = mul(float4(input.worldPos.xyz, 1.0), View).z;
    const float2 size = BehindSize();
    const float metres = abs(Projection[3][3]) > 0.5 ? 1.0 : distance / max(surfaceZ, 0.01);         // along the view, for each metre along the camera's axis
    const float straight = max(SolidDepthAt(input.position.xy / max(size, 1.0), size) - surfaceZ, 0.0) * metres;
    const float below = straight * down;            // metres of water straight down, more or less: what makes a shore
    const float deepAt = max(detailScale.x, 0.05);

    // ---------------- its surface ----------------
    float2 slope;
    float3 base = float3(0.0, 1.0, 0.0);
    float white = 0.0;                            // white water: rapids and falls
    float falls = 0.0;
    float frayed = 0.0;                           // the edge of a fall breaks into strands
    float threads = -1.0;                         // foam a river carries, 0..1
    float crest = 0.0;                            // light shines through the tops of large waves
    const float large = metallic > 0.0 ? 0.0 : saturate(normalScale * textureScale.x / 7.0 - 0.3);        // a sea and not a pond
#if HAS_TEXCOORDS_ATTRIBUTE && HAS_TANGENT_ATTRIBUTE && HAS_NORMAL_ATTRIBUTE
    if (metallic > 0.0)
    {
        // a river: the ripples are carried downstream, then turned from the river's directions into the world's
        float run = 1.0, foamHere = 0.0;
#if HAS_VERTEX_COLOR_ATTRIBUTE
        run = input.color.r * 4.0;
        foamHere = input.color.g;
#endif
        const float speed = metallic * 4.0 * max(run, 0.2);
        const float2 along = normalize(input.tangent.xz + float2(1e-5, 0.0));
        const float2 across = float2(-along.y, along.x);
        const float2 at = float2(input.texCoord.y, input.texCoord.x);

        // Fast water stands in waves: each keeps its place while the water runs through it, as long as fits its speed (2 pi v^2 / g)
        float2 stands = float2(0.0, 0.0);
        const float fast = saturate((run - 1.02) * 4.5);
        if (fast > 0.0)
        {
            const float runs = metallic * 4.0 * 1.6;
            const float wave = clamp(runs * runs * 0.64, 0.7, 6.0);
            const float3 wander = NoiseAt(float2(at.x / (wave * 1.6), at.y / (wave * 0.8) + Time * 0.12));
            float up, rise;
            sincos(at.x * (TWO_PI / wave) + wander.x * 5.0, up, rise);
            const float top = 0.5 + 0.5 * up;
            float much = fast * saturate(1.5 - distance / (wave * 60.0));
#if HAS_VERTEX_COLOR_ATTRIBUTE
            much *= 1.0 - input.color.b * input.color.b;                  // most in the middle
#endif
            stands = much * float2(0.8 * top * top * rise, 0.16 * wander.z * top);
            foamHere = saturate(foamHere + much * top * top * top * 0.45);
        }

        // two copies moved half a period apart and cross-faded: every place runs at its own speed and nothing smears
        const float period = 2.4;
        const float2 phase = frac(Time / period + float2(0.0, 0.5));
        const float first = 1.0 - abs(phase.x * 2.0 - 1.0);
        const bool foams = foamHere > 0.02 || below < 0.25;               // (the noise of foam costs as much as the waves)
        float2 carried = float2(0.0, 0.0);
        float churn = 0.0;
        [unroll]
        for (int k = 0; k < 2; ++k)
        {
            const float weight = k == 0 ? first : 1.0 - first;
            const float2 there = float2(at.x - speed * (phase[k] - 0.5) * period, at.y) + k * float2(7.3, 3.1);
            carried += weight * RunningWater(there + Time * textureScale.y * float2(0.0, 0.3), max(textureScale.x, 0.1), distance);
            [branch]
            if (foams)
                churn += weight * (0.55 * Streaks(there * float2(0.5, 2.0)) + 0.45 * Streaks(there * float2(2.1, 5.3) + Time * 0.6));
        }
        // the two halves of a cross-fade cancel each other a little
        carried = carried * (1.0 + 0.4 * (1.0 - abs(first * 2.0 - 1.0))) + stands;
        threads = churn;
        carried *= normalScale * (1.0 + 1.2 * foamHere);                  // rough where it is white
        slope = along * carried.x + across * carried.y;
        base = normalize(input.normal);
        base *= base.y < 0.0 ? -1.0 : 1.0;

        // threads of foam, more of the surface the rougher it is here
        white = saturate((foamHere * 1.2 - (1.0 - churn)) * 2.6) * saturate(foamHere * 4.0);
        // and long streaks where it falls
        falls = smoothstep(0.08, 0.35, 1.0 - base.y);
        float streak = 0.0;
        [branch]
        if (falls > 0.0)
            streak = 0.6 * Streaks(float2(input.texCoord.x * 1.7, (input.texCoord.y - Time * speed * 3.0) * 0.35))
                   + 0.4 * Streaks(float2(input.texCoord.x * 4.3, (input.texCoord.y - Time * speed * 4.0) * 1.1));
        white = saturate(lerp(white, 0.25 + 1.1 * streak, falls) * textureOffset.x);
#if HAS_VERTEX_COLOR_ATTRIBUTE
        frayed = falls * saturate((input.color.b - 0.45 - 0.5 * streak) * 3.0);
#endif
    }
    else
#endif
    {
#if WATER_WAVES
        // the ripples on the waves: where these end those begin, and they go the same way
        slope = WaveRipplesAt(input.rest.xy, Time, clamp(textureScale.x, 0.1, waveRipples), textureScale.y) * (0.13 * normalScale);
#else
        const float3 waves = WindWaves(p, Time, max(textureScale.x, 0.1), textureScale.y, distance);
        slope = waves.xy * normalScale;
#endif
#if WATER_WAVES
        // a crest that is pressed together breaks, and leaves its foam behind it
        crest = smoothstep(0.1, 0.9, raised.height / waveHighest);
        [branch]
        if (raised.torn > 0.2 && textureOffset.x > 0.0)
        {
            const float2 q = input.rest.xy;
            float lace = 0.6 * Streaks(q * float2(0.9, 1.1) - Time * 0.15) + 0.4;
            [branch]
            if (raised.torn + lace * 0.7 > 0.66)                 // (else there is none, whatever the rest says)
                lace += 0.4 * Streaks(q * float2(4.1, 3.7) + Time * 0.3) - 0.4;
            else
                lace = 0.0;
            white = smoothstep(0.58, 0.95, raised.torn + lace * 0.7 - 0.08) * smoothstep(0.35, 0.6, lace) * saturate(textureOffset.x) * 0.85;
        }
#else
        crest = saturate((waves.z - 0.9) * 0.8) * large;
        // the highest crests of a strong sea break
        const float strong = saturate((normalScale - 0.7) * 1.4) * textureOffset.x;
        if (strong > 0.0 && waves.z > 1.5)       // (torn puts 0.7 to it at most, and hardly ever that)
        {
            const float torn = 0.45 * Streaks(p * float2(2.3, 3.1) - Time * 0.4) + 0.55 * Streaks(p * float2(9.1, 12.3) + Time * 0.7);
            white = smoothstep(2.05, 2.7, waves.z + torn * 1.4 - 0.7) * smoothstep(0.38, 0.62, torn) * strong * 0.8;
        }
#endif
    }
#if WATER_RIPPLES
    // (as WindWaves': what is far smaller than its distance only shimmers. Where water falls no ring holds)
    slope += waterRipples.SampleLevel(linearClampSampler, (p - ripplesCorner) * ripplesPerMetre, 0) * (saturate(1.5 - distance / 60.0) * (1.0 - falls));
#endif
#if WATER_WAVES
    float3 N = normalize(raised.normal / max(raised.normal.y, 0.25) + float3(-slope.x, 0.0, -slope.y));
#else
    float3 N = normalize(base + float3(-slope.x, 0.0, -slope.y));
#endif
    if (under)
        N = -N;
    const float NdotV = max(dot(N, V), 0.001);
    const float4 arriving = DirectionalLightsArriving(N, N, false, ShadowNoise(input.position), input.worldPos.xyz);   // first: see there

    // The ripples bend the view: what is under them is seen where the ray goes, less where it would go through still water. (All of the bend
    // would lift the whole bed, away from the shore it meets.) Past a few metres it is as good as hidden, and the picture runs out.
    float2 uv = input.position.xy / max(size, 1.0);
    float through = straight;
    if (size.x >= 1.0)
    {
        const float3 still = under ? -base : base;
        const float3 bend = refract(-eye, N, 1.0 / 1.33) - refract(-eye, still, 1.0 / 1.33);
        const float2 bent = BentTo(input.worldPos.xyz - eye * straight + bend * min(straight, 3.0), uv);
        const float there = (SolidDepthAt(bent, size) - surfaceZ) * metres;
        if (there > 0.0)                          // (else something that stands out of the water, before it)
        {
            uv = bent;
            through = there;
        }
    }

    const float3 body = lerp(specularColor.rgb, diffuseColor.rgb, (1.0 - exp(-3.0 * through * down / deepAt)) * (1.0 - 0.3 * crest));
    const float hidden = max(alpha * (1.0 - exp(-3.0 * through / deepAt)), 0.12);
    // each colour by itself: red is gone first (their mean is what hides)
    const float3 hides = max(alpha * (1.0 - exp(float3(-4.8, -2.4, -1.8) * through / deepAt)), 0.12);
    const float3 tint = (1.0 - hides) / max(1.0 - hidden, 0.001);

    // ---------------- light ----------------
    const float3 F0 = float3(0.02, 0.02, 0.02);
    const float fresnel = 0.02 + 0.98 * pow(1.0 - NdotV, 5.0);
    // (no SpecularAntiAliasing here: WindWaves already fades the ripples with distance, and roughening them again washed the water out)
    const float rough = clamp(roughness, MIN_ROUGHNESS, 1.0);
    float3 R = reflect(-V, N);
    R.y = abs(R.y);                               // a ripple that would mirror the lake bed mirrors the sky instead
    const EnvironmentLight sky = EvaluateEnvironmentLight(input.worldPos.xyz, N, R, rough);

    LitSurface water = MakeLitSurface(N, V, body, rough, F0), mirror = water;
    mirror.albedo = float3(0.0, 0.0, 0.0);
    float3 glint = float3(0.0, 0.0, 0.0);
    float3 lit = body * sky.diffuse;
    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const float3 shine = CalculateDirectionalLight(directionalLights[i], mirror, arriving[i]);
        glint += shine;
        lit += max(CalculateDirectionalLight(directionalLights[i], water, arriving[i]) - shine, 0.0);
    }
    lit += ShadeLocalLights(input.position, input.worldPos.xyz, water);

    // what the surface mirrors is added in full; the water body covers the bed by as much as the eye does not see through
    float3 color = sky.specular * fresnel + glint + lit * ((1.0 - fresnel) * hidden);
    float cover = fresnel + (1.0 - fresnel) * hidden;
    cover = max(cover, saturate(dot(glint, float3(0.2126, 0.7152, 0.0722))));

    // the edge fades into the shore, with patches of foam that come and go along it
    const float shore = max(saturate(below / 0.12), falls);
    color *= shore;
    cover *= shore;
    // (what a river carries runs along its banks and round its stones)
    float foam = 0.0;
    const float widest = threads >= 0.0 ? 0.25 : large > 0.0 ? 1.4 : 0.45;           // metres of water that can have foam on it
    [branch]
    if (below < widest && detailScale.y > 0.0)
    {
        float patches = threads;
        [branch]
        if (threads < 0.0)
            patches = 0.65 * Streaks(p * 1.3 + float2(Time * 0.21, -Time * 0.17)) + 0.35 * Streaks(p * 4.1 - Time * 0.33);
        foam = (1.0 - smoothstep(0.05, threads >= 0.0 ? 0.25 : 0.45, below)) * smoothstep(0.52, 0.8, patches);
        if (large > 0.0)
        {
            // waves that run up the beach, one after the other: a white front, and lace behind it that thins out
            const float run = frac(below / 0.6 + Time * textureScale.y * 0.16 + 0.3 * sin(p.x * 0.23 + 1.7 * sin(p.y * 0.17)) + 0.12 * patches);
            const float front = smoothstep(0.0, 0.07, run) * pow(1.0 - run, 3.0);
            foam = max(foam, large * 1.6 * front * (1.0 - smoothstep(0.35, 1.4, below)) * smoothstep(0.25, 0.7, patches + 0.45 * front));
        }
        foam = saturate(foam * detailScale.y * 1.3) * saturate(below / 0.03);
    }
    float3 foamLight = sky.diffuse;
    [loop]
    for (uint j = 0; j < directionalLightCount; ++j)
        foamLight += directionalLights[j].color * directionalLights[j].intensity * (saturate(-normalize(directionalLights[j].direction).y) / PI);
    color = color * (1.0 - foam) + foamLight * (0.7 * foam);
    cover = cover * (1.0 - foam) + foam;

    // white water in rapids and falls
    color = color * (1.0 - white) + foamLight * (0.75 * white);
    cover = cover * (1.0 - white) + white;

    cover = saturate(cover * (1.0 - frayed));
    color *= 1.0 - frayed;
    clip(cover - 0.002);                          // nothing of it here: nor its depth
    if (size.x < 1.0)
        return float4(ApplyFog(color / max(cover, 0.0001), -input.viewDir), 1.0);
    const float3 clear = min((1.0 - cover) * tint, 1.0);
    return float4(ApplyFog(color, -input.viewDir) + clear * (BehindAt(uv, size, 0.0) - FogBefore(-input.viewDir)), 1.0);
}
