#ifndef SKY_HLSLI
#define SKY_HLSLI
// ============================================================================
// What is DRAWN on the procedural sky, pixel by pixel, over the smooth colours of the baked cube (envSky): the sun, the moon, the stars and the
// clouds. In a cube they would be as coarse as its texels; here they are as sharp as the picture. What they are like
// comes with the baked sky (EnvironmentData's sky* values, EnvironmentMap::Prepare), so the two always belong to the same hour.
//
// The clouds are also in the cube that lights the scene: EnvBake::SkyClouds (EnvironmentBake.cpp) is the same function on the CPU. Change both.
// Include after common.hlsli.
// ============================================================================

// ---------------------------------------------------------------- noise
uint SkyHash(uint2 p)
{
    uint h = p.x * 0x9E3779B1u ^ p.y * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du;
    h ^= h >> 12; h *= 0x297A2D39u;
    return h ^ (h >> 15);
}
float SkyUnit(uint h) { return float(h & 0xFFFFFFu) / 16777215.0; }

// value noise, 0..1
float SkyNoise(float2 p)
{
    const float2 cell = floor(p);
    float2 f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    const uint2 c = asuint(int2(cell));
    return lerp(lerp(SkyUnit(SkyHash(c)), SkyUnit(SkyHash(c + uint2(1, 0))), f.x),
                lerp(SkyUnit(SkyHash(c + uint2(0, 1))), SkyUnit(SkyHash(c + uint2(1, 1))), f.x), f.y);
}
float SkyNoise3(float3 p)
{
    const float z = floor(p.z);
    float f = p.z - z;
    f = f * f * (3.0 - 2.0 * f);
    return lerp(SkyNoise(p.xy + z * float2(37.0, 17.0)), SkyNoise(p.xy + (z + 1.0) * float2(37.0, 17.0)), f);
}
float SkyFbm3(float3 p)
{
    float sum = 0.0, amount = 0.5;
    [unroll]
    for (int i = 0; i < 4; ++i) { sum += amount * SkyNoise3(p); p = p.yzx * 2.03 + 11.3; amount *= 0.5; }
    return sum / 0.9375;
}

// ---------------------------------------------------------------- clouds (EnvBake::SkyClouds is the same: change both)
static const float SKY_EARTH = 6371000.0;      // metres
static const float SKY_WISP_HEIGHT = 8000.0;
static const float SKY_BILLOW_TILE = 1500.0;   // metres after which skyBillows repeats, for clouds of size 1
static const float SKY_BILLOW_SIZE = 64.0;     // its texels along a side
static const float SKY_CLOUD_STOPS = 0.017;    // how much light a metre of the densest cloud stops

// How far the shell 'height' metres up is, looking along 'dir' (dir.y >= 0). The earth is round: at the horizon it is far, but not endless.
float SkyShell(float3 dir, float height)
{
    const float b = SKY_EARTH * dir.y, c = 2.0 * SKY_EARTH * height + height * height;
    return c / (b + sqrt(b * b + c));
}

// The heaps the clouds are made of (EnvBake::SkyBillowMap, 64 x 64 x 64 with mips, repeating): 0 in the middle of a puff, 1 in the creases between.
Texture3D<float> skyBillows : register(t74);

// How dense the cloud is at 'p' (metres, world xz, drift included), 'h' of the way from its base (0) to the highest tops (1).
// 'wide': how many metres one look at it stands for; 'fine': with its small puffs, too.
float SkyCloudDensity(float2 p, float h, float wide, bool fine)
{
    const float size = SKY_CLOUD_SIZE * skyClouds.z;
    const float reach = SkyCloudReach(p, log2(max(wide / size * (SKY_NOISE_SIZE / SKY_SHAPE_TILE), 1.0)));
    const float body = reach - h;                                             // how deep inside: heaps are high where the cloud is wide
    if (body <= 0.0)
        return 0.0;
    const float firm = 7.0 / (1.0 + wide / (0.05 * size));                    // (softer the coarser the look)
    const float base = saturate(h * 14.0 + 0.15);
    const float most = skyCloudLight.w * (0.85 - 0.45 * body) * (0.45 + 0.55 * saturate(h * 5.0));   // what the creases can take: most at its sides, less at its flat base
    [branch]
    if ((body - most) * firm >= 1.0)
        return base;                                                          // so deep inside that they do not matter
    const float tile = SKY_BILLOW_TILE * skyClouds.z;
    const float3 q = float3(p.x, h * SKY_CLOUD_TALL * skyClouds.z * skyCloudFrom.w, p.y) / tile;
    const float lod = log2(max(wide / tile * SKY_BILLOW_SIZE, 1.0));
    float creases = skyBillows.SampleLevel(standardSampler, q, lod);
    if (fine)
        creases = lerp(creases, skyBillows.SampleLevel(standardSampler, q.zxy * 3.7 + 0.37, lod + 1.89), 0.30);
    return saturate((body - creases * most) * firm) * base;
}

// Where 't' metres along 'dir' are between the base of the layer (0) and its top (1).
float SkyCloudLayer(float3 dir, float t, float tall)
{
    return (dir.y * t + t * t / (2.0 * SKY_EARTH) - SKY_CLOUD_HEIGHT) / tall;
}

// rgb: the light they send here (already times how much they cover), a: how much of what is behind they hide.
float4 SkyClouds(float3 dir, float2 from, float pixel)
{
    if (dir.y <= 0.0 || (skyClouds.x <= 0.0 && skyClouds.w <= 0.0))
        return 0.0;
    const float3 toLight = skyCloudFrom.xyz;
    const float towards = saturate(dot(dir, toLight));
    const float forward = pow(towards, 12.0);                                 // the bright rim around the sun or the moon
    float4 result = 0.0;

    // high, thin, drawn out: ice
    if (skyClouds.w > 0.0)
    {
        const float far = SkyShell(dir, SKY_WISP_HEIGHT);
        const float2 p = (from + dir.xz * far) / 9000.0;
        const float bend = skyNoise.SampleLevel(standardSampler, p * 0.081 + 0.31, 0.0).x;
        const float2 along = float2(0.8 * p.x + 0.6 * p.y, 0.8 * p.y - 0.6 * p.x) + bend * float2(0.5, 0.7);
        const float wide = far * pixel / (max(dir.y, 0.05) * 9000.0) * (SKY_NOISE_SIZE / SKY_SHAPE_TILE);
        const float veil = skyNoise.SampleLevel(standardSampler, along * float2(0.9, 2.2) / SKY_SHAPE_TILE, max(log2(wide * 2.2), 0.0)).x;
        const float hair = skyNoise.SampleLevel(standardSampler, along * float2(1.3, 8.0) / SKY_SHAPE_TILE + 0.43, max(log2(wide * 8.0), 0.0)).x;
        const float a = saturate((veil - 0.42) * 2.2) * (0.35 + 0.9 * hair) * skyClouds.w * 0.6 * exp(-far / 120000.0);
        result = float4((skyCloudLight.rgb * (0.55 + 1.2 * forward) + skyCloudShade.rgb) * a, a);
    }

    if (skyClouds.x > 0.0)
    {
        // looked through from the base of the layer to its top
        const float tall = SKY_CLOUD_TALL * skyClouds.z * skyCloudFrom.w;
        const float begin = SkyShell(dir, SKY_CLOUD_HEIGHT), end = SkyShell(dir, SKY_CLOUD_HEIGHT + tall);
        const int steps = (int)(26.0 + 22.0 * (1.0 - dir.y) * (1.0 - dir.y));
        const float stride = (end - begin) / steps;
        const float stops = SKY_CLOUD_STOPS * skyClouds.y / skyClouds.z;
        const float haze = exp(-begin / 32000.0);

        float3 light = 0.0;
        float through = 1.0;
        const float search = stride * clamp(1.7 / skyCloudFrom.w, 1.0, 1.7);  // through empty air; tall clouds have edges that would be missed
        float t = begin + 0.5 * stride;
        bool inside = false;
        [loop]
        for (int i = 0; i < steps + 4 && t < end; ++i, t += inside ? stride : search)
        {
            float h = SkyCloudLayer(dir, t, tall);
            float density = SkyCloudDensity(from + dir.xz * t, h, max(t * pixel, stride * 0.45), true);
            if (density <= 0.0)
            {
                inside = false;
                continue;
            }
            [branch]
            if (!inside)
            {
                // where it begins, between the last step and this one: the steps count from there, or they would show as terraces
                inside = true;
                float before = t - search, after = t;
                [loop]
                for (int turn = 0; turn < 3; ++turn)
                {
                    const float middle = 0.5 * (before + after);
                    if (SkyCloudDensity(from + dir.xz * middle, SkyCloudLayer(dir, middle, tall), max(middle * pixel, stride * 0.45), true) > 0.0)
                        after = middle;
                    else
                        before = middle;
                }
                t = after + 0.4 * stride;
                h = SkyCloudLayer(dir, t, tall);
                density = SkyCloudDensity(from + dir.xz * t, h, max(t * pixel, stride * 0.45), true);
            }
            const float2 p = from + dir.xz * t;
            // what stands between here and the light: four looks, farther and farther apart
            float before = 0.0, reached = 0.0;
            [loop]
            for (int k = 0; k < 4 && before * stops < 8.0 && h + toLight.y * reached / tall < 1.0; ++k)
            {
                const float length = tall * (k == 0 ? 0.05 : (k == 1 ? 0.10 : (k == 2 ? 0.22 : 0.45)));
                const float s = reached + 0.5 * length;
                before += SkyCloudDensity(p + toLight.xz * s, h + toLight.y * s / tall, max(length * 0.5, t * pixel), false) * length;
                reached += length;
            }
            before *= stops;
            // light that was thrown about inside gets deeper than what comes straight
            const float lit = exp(-before) * (0.62 + 1.7 * forward) + 0.38 * exp(-0.27 * before) + 0.10 * exp(-0.07 * before);
            const float3 here = skyCloudLight.rgb * lit + skyCloudShade.rgb * lerp(0.60, 1.15, saturate(h * 1.4)) * (1.0 - 0.35 * density * saturate(1.0 - h * 1.6));
            const float stopped = 1.0 - exp(-density * stops * stride);
            light += through * stopped * here;
            through *= 1.0 - stopped;
            if (through < 0.03)
                break;
        }
        const float hidden = saturate((1.0 - through) / 0.97);                // (what is left when the loop ends early is nothing: the sun is bright)
        const float a = hidden * haze;
        result = float4(light * haze + result.rgb * (1.0 - a), a + result.a * (1.0 - a));
    }
    return result;
}

// The same, as CloudPass drew them before the scene (smaller than the picture, one texel for skyCloudShade.w x skyCloudShade.w pixels).
Texture2D<float4> drawnClouds : register(t75);

// ---------------------------------------------------------------- stars
// 's': the direction in the stars' own frame (they turn with the hours), 'pixel': the angle a pixel covers.
float3 SkyStars(float3 s, float pixel, float time, float height)
{
    const float3 a = abs(s);
    uint face; float2 across; float along;
    if (a.x >= a.y && a.x >= a.z)  { face = s.x > 0.0 ? 0u : 1u; along = s.x; across = s.yz; }
    else if (a.y >= a.z)           { face = s.y > 0.0 ? 2u : 3u; along = s.y; across = s.zx; }
    else                           { face = s.z > 0.0 ? 4u : 5u; along = s.z; across = s.xy; }
    const float2 at = atan(across / abs(along)) * (2.0 / PI) + 0.5;           // 0..1 over the face, by angle: cells of nearly one size

    // more of them where the Milky Way is (its glow is in the cube: EnvBake::MilkyWay has the same band)
    const float3 pole = float3(0.36, 0.48, 0.80), heart = float3(0.80, -0.60, 0.0);
    const float latitude = dot(s, pole);
    const float core = 0.5 + 0.5 * dot(s, heart);
    const float width = lerp(0.13, 0.24, core * core);
    const float band = exp(-latitude * latitude / (width * width));

    float3 light = 0.0;
    [unroll]
    for (uint layer = 0; layer < 3; ++layer)
    {
        const float cells = layer == 0 ? 14.0 : (layer == 1 ? 38.0 : 96.0);
        const float share = layer == 0 ? 0.35 : (layer == 1 ? 0.35 : 0.22 + 0.50 * band * skyStars[1].w);
        const float bright = layer == 0 ? 1.0 : (layer == 1 ? 0.20 : 0.055);
        const float2 cell = floor(at * cells);
        const uint h = SkyHash(uint2(cell) + uint2(face * 131u + layer * 977u, layer * 61u));
        if (SkyUnit(h) > share)
            continue;
        const uint h2 = SkyHash(uint2(h, 7u)), h3 = SkyHash(uint2(h, 19u)), h4 = SkyHash(uint2(h, 43u));
        const float2 place = tan(((cell + 0.15 + 0.7 * float2(SkyUnit(h2), SkyUnit(h3))) / cells - 0.5) * (PI * 0.5));
        float3 star;
        if (face < 2u)      star = float3(sign(along), place.x, place.y);
        else if (face < 4u) star = float3(place.y, sign(along), place.x);
        else                star = float3(place.x, place.y, sign(along));
        const float away = length(s - normalize(star));

        // never smaller than a pixel (it would come and go as the camera turns), but then dimmer
        const float own = 0.0009, r = max(own, pixel * 0.62);
        const float size = SkyUnit(h4);
        const float twinkle = 1.0 + lerp(0.45, 0.12, saturate(height * 1.6)) * sin(time * (2.0 + 5.0 * SkyUnit(h2)) + 6.2832 * SkyUnit(h3));
        const float power = bright * (0.25 + 2.8 * size * size * size * size) * twinkle * lerp(1.0, own * own / (r * r), 0.6);
        const float warmth = SkyUnit(SkyHash(uint2(h, 71u)));
        const float3 color = warmth < 0.3 ? lerp(float3(1.0, 0.68, 0.42), float3(1.0, 0.95, 0.88), warmth / 0.3)
                                          : lerp(float3(1.0, 0.98, 0.95), float3(0.62, 0.76, 1.0), (warmth - 0.3) / 0.7);
        light += color * (3.0 * power * exp(-away * away / (r * r)));
    }

    // near the horizon their light crosses more air
    return light * (skyStars[0].w * smoothstep(0.0, 0.35, height + 0.02));
}

// ---------------------------------------------------------------- the moon
// How bright its ground is at 'n' (a point of the unit ball): dark seas, craters.
float SkyMoonGround(float3 n)
{
    const float seas = smoothstep(0.44, 0.62, SkyFbm3(n * 1.7 + 2.3) + 0.12 * (SkyFbm3(n * 7.0) - 0.5));
    float ground = lerp(1.0, 0.42, seas) * (0.86 + 0.28 * SkyFbm3(n * 13.0));
    [unroll]
    for (uint layer = 0; layer < 3; ++layer)
    {
        const float cells = layer == 0 ? 2.6 : (layer == 1 ? 5.5 : 11.0);
        const float2 p = n.xy * cells + 20.0 + 5.0 * layer, cell = floor(p);
        const uint h = SkyHash(uint2(cell) + layer * 311u);
        const float2 centre = 0.35 + 0.3 * float2(SkyUnit(SkyHash(uint2(h, 3u))), SkyUnit(SkyHash(uint2(h, 5u))));
        const float radius = 0.10 + 0.20 * SkyUnit(SkyHash(uint2(h, 9u)));
        const float d = length(p - cell - centre) / radius;
        if (SkyUnit(h) < 0.6)
            ground *= 1.0 - 0.16 * (1.0 - smoothstep(0.55, 0.95, d)) + 0.20 * exp(-(d - 1.05) * (d - 1.05) * 30.0);
    }
    return ground;
}

// rgb: its light, a: how much of the pixel it covers.
float4 SkyMoon(float3 dir, float pixel)
{
    const float3 towards = skyMoon.xyz;
    const float radius = skyMoon.w;
    if (dot(dir, towards) < cos(min(radius * 1.2 + pixel, 1.5)))
        return 0.0;
    const float3 right = normalize(cross(abs(towards.y) < 0.99 ? float3(0, 1, 0) : float3(0, 0, 1), towards));
    const float3 up = cross(towards, right);
    const float2 p = float2(dot(dir, right), dot(dir, up)) / sin(radius);
    const float r = length(p);
    const float cover = saturate((1.0 - r) * radius / max(pixel, 0.00001) + 0.5);
    if (cover <= 0.0)
        return 0.0;
    const float3 n = float3(p, sqrt(saturate(1.0 - r * r)));
    float s, c;
    sincos(skyMoonLight.w, s, c);
    // hardly darker towards its edge, unlike a ball of plaster: dust throws light back to where it came from
    const float lit = smoothstep(-0.03, 0.30, dot(n, float3(s, 0.0, c)));
    return float4(skyMoonLight.rgb * (SkyMoonGround(n) * (0.8 + 0.2 * n.z) * lit + 0.012), 1.0) * cover;
}

// ---------------------------------------------------------------- all of it, over the smooth sky
// 'pixel': the angle a pixel covers (length(fwidth(dir)): taken by the caller, outside of any branch), 'at': SV_Position.
float3 PaintSky(float3 dir, float3 sky, float pixel, float2 from, float time, float2 at)
{
    const float above = saturate(dir.y / max(pixel, 0.0005) + 0.5);          // nothing is seen through the ground
    if (above <= 0.0)
        return sky;
    pixel = clamp(pixel * 0.7071, 0.00005, 0.05);

    float4 clouds;
    uint2 drawn;
    drawnClouds.GetDimensions(drawn.x, drawn.y);
    [branch]
    if (drawn.x > 0u)
        clouds = drawnClouds.SampleLevel(linearClampSampler, at / (skyCloudShade.w * drawn), 0.0);
    else
        clouds = SkyClouds(dir, from + skyClouds2.xy, pixel);
    const float4 moon = SkyMoon(dir, pixel);
    float3 light = sky * (1.0 - moon.a) + moon.rgb + sky * moon.a * 0.6;     // the air in front of the moon is still there

    if (skyStars[0].w > 0.0)
    {
        const float3 s = float3(dot(skyStars[0].xyz, dir), dot(skyStars[1].xyz, dir), dot(skyStars[2].xyz, dir));
        const float bright = dot(sky, float3(0.2126, 0.7152, 0.0722));
        light += SkyStars(s, pixel, time, dir.y) * ((1.0 - moon.a) * saturate(1.35 - bright * 9.0) * pow(1.0 - clouds.a, 3.0));      // a bright sky hides them, and clouds sooner than anything else
    }

    const float angle = length(dir - skySun.xyz);                            // (as good as the angle, and exact when it is small)
    const float radius = skySunLight.w;
    if (angle < radius * 1.1)
    {
        const float r = saturate(angle / radius);
        const float edge = saturate((radius - angle) / max(pixel, radius * 0.06));
        light += skySunLight.rgb * (edge * (0.45 + 0.55 * sqrt(1.0 - r * r)) * (1.0 - clouds.a) * (1.0 - clouds.a));
    }
    light = light * (1.0 - clouds.a) + clouds.rgb;
    return lerp(sky, light, above);
}
#endif
