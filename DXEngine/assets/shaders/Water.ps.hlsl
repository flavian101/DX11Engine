// Water.ps.hlsl: a sea, a lake or a river. A surface that mirrors what is over it (the sky, and what the picture shows of the banks: mirrored.hlsli), and
// water under it that light goes into: on its way through, it loses its colours one by one and some of it is scattered back out. That light has
// passed the surface and does not know its ripples: lit like a skin, with every ripple shaded, water looks like plastic. What is under it is read
// from the picture so far, bent by the ripples (behind.hlsli); the finished pixel replaces the one that was there.
//
// The material's values, under their water meaning (written from a WaterComponent by scene/TerrainWater.cpp):
//   diffuseColor   the colour of deep water          specularColor  the colour of the shallows: what it lets through longest
//   alpha          how much deep water hides         roughness      how sharp the reflection is
//   normalScale    how strong the ripples are        textureScale   x: metres between wave crests, y: their speed
//   detailScale    x: metres of water that look deep, y: foam at the shore (0..1)
//   textureOffset  x: how white rapids are, and the crests of a strong sea
//   metallic       above 0, running water (a river): the surface travels downstream (the mesh's tangent) at 4 m/s times this,
//                  u across and v along in metres. A river mesh's vertex colour (RiverSurface): r how fast it runs along the river (a quarter of the
//                  factor), g the share of it that is foam, b 0 middle..1 bank, a how fast it runs across (0.5 = not at all, an eighth of the factor).
//
// Its alpha is no opacity: below 0 it tells the temporal anti-aliasing how much of the pixel is foam, which runs with the water and must not be averaged.

#include "common.hlsli"
#include "surface.hlsli"
#include "behind.hlsli"
#include "mirrored.hlsli"
#include "waterdetail.hlsli"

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

// The long waves of an open sea without a height of its own. xy: how steeply the surface rises towards +x and +z, z: how high it is here (0..2.4).
// Three trains with narrow crests and wide troughs; where one is high the next is low, so they do not cross like a net.
float3 LongWaves(float2 p, float time, float wavelength, float speed, float distance)
{
    static const float4 kTrains[3] = {     // the way it goes, share of the wavelength, how steep
        float4(0.921, 0.391, 1.000, 0.145), float4(1.000, -0.017, 0.710, 0.138), float4(0.559, 0.829, 0.490, 0.131) };
    const float2 bends = float2(Patches(p / (wavelength * 2.3)), Patches(p / (wavelength * 2.9) + 7.1));
    p += (bends - 0.5) * (wavelength * 0.9);
    const float share[3] = { 1.15, 0.25 + 1.4 * bends.x, 1.65 - 1.4 * bends.x };
    float3 sum = float3(0.0, 0.0, 0.0);
    [unroll]
    for (uint i = 0; i < 3; ++i)
    {
        const float4 train = kTrains[i];
        const float len = wavelength * train.z, k = TWO_PI / len;
        const float shown = saturate(1.5 - distance / (len * 60.0));            // waves far smaller than their distance only shimmer
        float up, along;
        sincos(dot(p, train.xy) * k - time * speed * sqrt(9.81 * k) + i * 2.4, up, along);         // long waves travel faster than short ones
        const float crest = 0.5 + 0.5 * up;
        const float much = train.w * 1.15 * shown * share[i];
        sum += float3(train.xy * (crest * crest * along * much), crest * crest * crest * train.z * (much / 0.145));
    }
    return sum;
}

float Luminance(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

float4 main(WaterInput input) : SV_Target
{
    const float distance = length(input.viewDir);
    const float3 V = input.viewDir / max(distance, 0.0001);
    const float2 p = input.worldPos.xz;
    const float3 eye = TowardsEye(V);
#if WATER_WAVES
    const float2 place = input.rest.xy;           // ripples and foam ride on the waves
#else
    const float2 place = p;
#endif
    const float2 placeX = ddx(place), placeY = ddy(place);
#if HAS_TEXCOORDS_ATTRIBUTE
    const float2 riverAt = input.texCoord.yx, riverX = ddx(riverAt), riverY = ddy(riverAt);        // along, across
#endif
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
    bool under = eye.y < 0.0;                                 // seen from under the water
    float down = max(abs(eye.y), 0.001);
#endif
    float3 base = float3(0.0, 1.0, 0.0);
#if HAS_NORMAL_ATTRIBUTE && !WATER_WAVES
    if (metallic > 0.0)
    {
        // a river goes downhill: rapids may stand higher than the eye, and it still looks at them from above
        base = normalize(input.normal);
        base *= base.y < 0.0 ? -1.0 : 1.0;
        under = eye.y < 0.0 && dot(base, eye) < 0.0;
        down = max(abs(dot(base, eye)), 0.05);
    }
#endif

    // ---------------- how much water the eye looks through ----------------
    const float surfaceZ = mul(float4(input.worldPos.xyz, 1.0), View).z;
    const float2 size = BehindSize();
    const bool level = abs(Projection[3][3]) > 0.5;                                    // no perspective
    const float metres = level ? 1.0 : distance / max(surfaceZ, 0.01);                 // along the view, for each metre along the camera's axis
    const float straight = max(SolidDepthAt(input.position.xy / max(size, 1.0), size) - surfaceZ, 0.0) * metres;
    float below = straight * down;                // metres of water straight down, more or less: what makes a shore
    const float deepAt = max(detailScale.x, 0.05);

    // ---------------- its surface ----------------
    float2 slope;
    float runs = 0.0;                             // how much the foam moves
    float lost = 0.0;                             // steepness (squared) that is too small to be seen from here
    float foam = 0.0, thick = 0.0;                // foam that covers this point, and the share of the water round it that is foam
    float lace = 0.5;
    float crest = 0.0;                            // light shines through the tops of large waves
    const float soft = 0.10 + 0.004 * distance;
#if HAS_TEXCOORDS_ATTRIBUTE && HAS_TANGENT_ATTRIBUTE && HAS_NORMAL_ATTRIBUTE
    [branch]
    if (metallic > 0.0)
    {
        // a river: its ripples and its foam are carried by the water, then turned from the river's directions into the world's
        float2 v = float2(1.0, 0.0);
#if HAS_VERTEX_COLOR_ATTRIBUTE
        v = float2(input.color.r * 4.0, (input.color.a - 0.5) * 8.0);
        thick = saturate(input.color.g * textureOffset.x);
#endif
        v *= metallic * 4.0;
        // foam gathers along the banks and round what stands in the stream
        thick = max(thick, detailScale.y * 0.95 * (1.0 - smoothstep(0.02, 0.22, below)) * saturate(0.35 + length(v)));
        const float3 along = normalize(input.tangent.xyz);
        const float3 across = normalize(float3(-along.z, 0.0, along.x));
        float2 carried;
        RunningWater(riverAt, riverX, riverY, v, thick, max(textureScale.x, 0.15), distance, carried, foam, lace, lost);
        // smooth, welling patches between ruffled ones travel with it; fast water is rough, and rougher where it is white
        const float ruffled = lerp(0.55, 1.30, smoothstep(0.25, 0.75, Patches((riverAt - float2(metallic * 3.2 * Time, 0.0)) / float2(5.5, 3.2))));
        const float much = 0.11 * normalScale * ruffled * lerp(0.95, 1.5, saturate(length(v) * 0.4)) * (1.0 + 0.8 * thick);
        carried *= much;
        lost *= much * much;
        slope = along.xz * carried.x + across.xz * carried.y;
        runs = saturate(length(v));
        below += (lace - 0.5) * 0.06 * saturate(below * 20.0) * saturate(normalScale * 2.0);      // its edge is not a line
    }
    else
#endif
    {
        const float large = saturate(normalScale * textureScale.x / 7.0 - 0.3);        // a sea and not a pond
        // gusts ruffle one patch and leave the next one smooth
#if WATER_WAVES
        const float2 wind = waveWind;
        const float longest = clamp(textureScale.x, 0.1, waveRipples);
        const bool wide = true;
#else
        const float2 wind = float2(0.921, 0.391);
        const float longest = clamp(textureScale.x * 0.5, 0.1, 2.5);
        const bool wide = large > 0.0;
#endif
        const float2 gusts = place - wind * (Time * textureScale.y * 1.7);
        const float gust = lerp(0.20, 1.30, smoothstep(0.22, 0.78, 0.65 * Patches(gusts / 37.0) + 0.35 * Patches(gusts / 11.0)));
        const float much = 0.13 * normalScale * gust;
        slope = WindRipplesAt(place, placeX, placeY, wind, Time, longest, textureScale.y, wide, lost) * much;
        lost *= much * much;
        // the share of the water that is foam: breaking crests, and the shore
        float broken = 0.0;
#if WATER_WAVES
        crest = smoothstep(0.1, 0.9, raised.height / waveHighest);
        broken = smoothstep(0.35, 1.05, raised.torn) * saturate(textureOffset.x) * 0.9;       // a crest pressed together breaks, and leaves its foam behind it
#else
        [branch]
        if (large > 0.0)
        {
            const float3 waves = LongWaves(p, Time, max(textureScale.x, 0.1), textureScale.y, distance);
            slope += waves.xy * normalScale;
            crest = saturate((waves.z - 0.9) * 0.8) * large;
            broken = smoothstep(1.45, 2.5, waves.z) * saturate((normalScale - 0.7) * 1.4) * textureOffset.x * 0.8;
        }
#endif
        thick = broken;
        [branch]
        if (below < (large > 0.0 ? 1.4 : 0.45) && detailScale.y > 0.0)
        {
            float edge = 0.75 * (1.0 - smoothstep(0.02, 0.40, below)) * (0.4 + 0.6 * Patches(p * 0.45 + Time * 0.07));
            if (large > 0.0)
            {
                // waves that run up the beach, one after the other: a white front, and lace behind it that thins out
                const float run = frac(below / 0.6 + Time * textureScale.y * 0.16 + 0.3 * sin(p.x * 0.23 + 1.7 * sin(p.y * 0.17)) + 0.25 * Patches(p * 0.9));
                runs = 0.4 * large;
                edge = max(edge, large * 1.3 * smoothstep(0.0, 0.07, run) * pow(1.0 - run, 2.0) * (1.0 - smoothstep(0.35, 1.4, below)));
            }
            thick = max(thick, saturate(edge * detailScale.y * 1.6));
        }
        [branch]
        if (thick > 0.0)
        {
            lace = LaceAt(place, placeX, placeY, 3.7);
            foam = lerp(FoamOf(lace, thick, soft), thick, saturate(distance / 90.0));
        }
    }
#if WATER_RIPPLES
    // (as LongWaves': what is far smaller than its distance only shimmers)
    slope += waterRipples.SampleLevel(linearClampSampler, (p - ripplesCorner) * ripplesPerMetre, 0) * saturate(1.5 - distance / 60.0);
#endif
#if WATER_WAVES
    const float3 up = facing;
    float3 N = normalize(raised.normal / max(raised.normal.y, 0.25) + float3(-slope.x, 0.0, -slope.y));
#else
    const float3 up = base;
    float3 N = normalize(base + float3(-slope.x, 0.0, -slope.y));
#endif
    if (under)
        N = -N;
    const float3 calm = under ? -up : up;         // light goes in and comes out through the whole surface, not through one ripple
    const float noise = ShadowNoise(input.position);
    const float4 arriving = DirectionalLightsArriving(calm, calm, false, noise, input.worldPos.xyz);   // first: see there
    const float NdotV = max(dot(N, V), 0.001);

    // The ripples bend the view: what is under them is seen where the ray goes, less where it would go through still water. (All of the bend
    // would lift the whole bed, away from the shore it meets.) Past a few metres it is as good as hidden, and the picture runs out.
    float2 uv = input.position.xy / max(size, 1.0);
    float through = straight;
    if (size.x >= 1.0)
    {
        const float3 bend = refract(-eye, N, 1.0 / 1.33) - refract(-eye, calm, 1.0 / 1.33);
        const float2 bent = BentTo(input.worldPos.xyz - eye * straight + bend * min(straight, 3.0), uv);
        const float there = (SolidDepthBehind(bent, size, surfaceZ) - surfaceZ) * metres;
        if (there > 0.0)                          // (else something that stands out of the water, before it)
        {
            uv = bent;
            through = there;
        }
    }

    // ---------------- the water ----------------
    const float3 F0 = float3(0.02, 0.02, 0.02);
    // the eye's ray goes down steeper in the water than over it: 1.5 times the depth at most, however flat the view
    const float muV = sqrt(1.0 - (1.0 - down * down) / 1.77);
    const float path = under ? through : through * down / muV;
    // what a metre takes of each colour: least of the one the shallows have
    const float3 hue = max(specularColor.rgb / max(max(specularColor.r, specularColor.g), max(specularColor.b, 0.001)), 0.05);
    const float3 takes = (3.0 / deepAt) * (0.6 - 0.9 * log(hue));
    const float most = saturate(alpha / 0.9);     // (what it says hides nearly all is as good as all)
    const float3 left = 1.0 - most * (1.0 - exp(-takes * path));
    float3 paint = lerp(diffuseColor.rgb, specularColor.rgb, 0.30 * max(exp(-3.0 * path / deepAt), crest));
    paint = lerp(paint, float3(0.22, 0.38, 0.36), 0.45 * thick * thick);               // air under the foam

    // ---------------- the mirror ----------------
    // Far water is neither a mirror nor noise: the ripples too small to see make it rough. And at a flat angle one sees the sides of them that
    // face the eye: they mirror the sky further up, which is darker than its rim.
    const float smooth = roughness * roughness;
    const float rough = clamp(sqrt(sqrt(smooth * smooth + lost)), MIN_ROUGHNESS, 0.5);
    const float share = ReflectedShare(F0, EnvBrdf(NdotV, rough)).x;
    const float spread = sqrt(0.5 * lost), lift = min(spread * spread / max(down, 0.02), 1.25 * spread);
    const float3 flat = float3(V.x, 0.0, V.z);
    float3 R = reflect(-V, normalize(N + flat * lift));
    // a ripple that would mirror the bed mirrors the sky instead (waves stand at a slope of their own, and none of them mirrors what is under them)
#if WATER_WAVES
    const float3 lid = float3(0.0, under ? -1.0 : 1.0, 0.0);
#else
    const float3 lid = calm;
#endif
    R = normalize(R + lid * max(0.02 - dot(R, lid), 0.0));
    const EnvironmentLight sky = EvaluateEnvironmentLight(input.worldPos.xyz, calm, R, rough);
    float3 mirrored = sky.specular, met = 0.0;
    float found = 0.0;                            // how much of the mirror is the picture's: that part has its fog already
    [branch]
    if (waterMirrorSteps > 0.5 && share > 0.07 && size.x >= 1.0 && !under && !level)
    {
        // the unseen ripples draw a reflection out towards the eye: each picture looks along another of them, the temporal anti-aliasing averages
        const float still = metallic > 0.0 ? 0.0 : 1.0;                                // (running water has moved on before there is an average)
        // (the camera shifts by even eighths of a pixel from picture to picture: with them each pixel goes through all of the range, and the grain is gone)
        const float turn = frac(PixelNoise(input.position.xy) + Projection._31 * size.x * 0.5);
        const float grain = (abs(Projection._31) + abs(Projection._32) > 0.0 ? 1.3 : 0.4) * saturate(1.0 - 2.5 * thick) * (0.25 + 0.75 * still);
        float3 way = reflect(-V, normalize(N + flat * (lift + spread * (turn * 2.0 - 1.0) * grain)));
        way = normalize(way + lid * max(0.02 - dot(way, lid), 0.0));
        const float4 hit = SceneMirrored(input.worldPos.xyz, way, size, still > 0.0 ? frac(turn * 3.0 + 0.5) : 0.5, (int)waterMirrorSteps);
        found = hit.a * saturate(share * 25.0 - 1.75) * saturate(reflectionIntensity);
        met = min(hit.rgb, 40.0);
        mirrored *= 1.0 - found;
    }

    // ---------------- light ----------------
    LitSurface mirror = MakeLitSurface(N, V, float3(0.0, 0.0, 0.0), rough, F0);
    float3 glint = float3(0.0, 0.0, 0.0), onFoam = sky.diffuse, glow = float3(0.0, 0.0, 0.0), sun = float3(0.0, 0.0, 0.0);
    float3 inside = sky.diffuse * most * (1.0 - exp(-takes * path * (1.0 + 1.2 * muV)));
    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const float3 L = normalize(-directionalLights[i].direction);
        const float3 light = directionalLights[i].color * directionalLights[i].intensity * (arriving[i] / PI);
        const float steep = sqrt(1.0 - (1.0 - L.y * L.y) / 1.77);
        const float3 enters = light * saturate(dot(calm, L)) * (1.0 - FresnelSchlick(saturate(dot(calm, L)), F0));
        inside += enters * most * (1.0 - exp(-takes * path * (1.0 + muV / steep)));
        glow += enters * (0.6 * crest * pow(saturate(dot(-V, L)), 4.0));               // against the sun
        onFoam += light * saturate(0.25 + 0.75 * dot(normalize(calm + (N - calm) * 1.6), L));
        glint += CalculateDirectionalLight(directionalLights[i], mirror, arriving[i]);
        if (i == 0)
            sun = enters;
    }
    LitSurface water = mirror;
    water.albedo = paint * (1.0 - left);
    float3 color = mirrored * share + glint + (paint * inside + specularColor.rgb * glow) * (1.0 - share) + ShadeLocalLights(input.position, input.worldPos.xyz, water);
    float3 clear = left * (1.0 - share);          // how much of what is behind it shows
    float3 open = clear;                          // (without the light on it, which can be more than 1)

    // ---------------- the bed: light has come down to it through the water as well, gathered into a net by the waves ----------------
    // (not worked out where hardly any of the bed shows; it comes in from there on little by little, or a pixel on that line has it in one frame and not
    // in the next)
    const float shows = saturate(max(clear.r, max(clear.g, clear.b)) * 20.0 - 1.0);
    [branch]
    if (!under && shows > 0.0 && straight < 1000.0)
    {
        const float deep = through * down;
        float3 L = float3(0.0, 1.0, 0.0);
        if (directionalLightCount > 0)
            L = normalize(-directionalLights[0].direction);
        const float3 goes = -refract(-L, float3(0.0, 1.0, 0.0), 1.0 / 1.33);
        const float bright = Luminance(sun), sunny = bright / max(bright + Luminance(sky.diffuse), 0.0001);
        const float2 came = (input.worldPos.xyz - eye * through).xz + goes.xz / max(goes.y, 0.1) * deep;     // where that light came in
        const float blurred = saturate(deep / 6.0) * 4.0 + max(log2(distance * 0.12), 0.0);
        const float net = NetOfLight(came, min(blurred, 7.9));
        float3 onBed = lerp(1.0, exp(-takes * deep * (sunny / goes.y + 1.2 * (1.0 - sunny))), 0.6 * most);
        onBed *= 1.0 + (net - 1.0) * 0.8 * sunny * saturate(deep / 0.35) * saturate(normalScale * 1.5);
        onBed *= lerp(1.0, 0.72, saturate(deep / 0.05));                               // wet ground is darker
        clear *= lerp(1.0, onBed, shows);
    }

    // ---------------- the edge, and foam ----------------
    const float shore = saturate(below / 0.10);
    color *= shore;
    clear = lerp(1.0, clear, shore);
    open = lerp(1.0, open, shore);
    foam *= saturate(below / 0.03);
    // foam is a heap of bubbles: thin at its threads' ends, with light and shade of its own
    const float cover = foam * lerp(0.75, 0.94, thick);
    color = lerp(color, onFoam * (0.80 * lerp(0.62, 1.08, smoothstep(0.0, 0.8, (lace - 1.0 + thick) / max(thick, 0.05)))), cover);
    clear *= 1.0 - cover;
    open *= 1.0 - cover;
    found *= share * shore * (1.0 - cover);

    const float hides = 1.0 - min(open.r, min(open.g, open.b));
    clip(hides - 0.002);                          // nothing of it here: nor its depth
    if (size.x < 1.0)
        return float4(ApplyFog(color / max(hides, 0.0001), -input.viewDir), 1.0);
    const float3 fog = FogBefore(-input.viewDir);
    return float4(ApplyFog(color, -input.viewDir) + clear * (BehindAt(uv, size, 0.0) - fog) + found * (met - fog), cover * runs > 0.2 ? -saturate(1.25 * cover - 0.25) * runs : 1.0);
}
