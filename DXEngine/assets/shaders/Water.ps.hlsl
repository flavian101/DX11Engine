// Water.ps.hlsl: a sea, a lake or a river. Moving ripples in world space (scaling the plane does not stretch them), the sky
// mirrored more the flatter the view (Fresnel), the sun glinting off the ripples, and, from the depth of what lies behind, clear
// shallows that turn into the deep colour, a soft shore and patches of foam. Blended over what is already drawn.
//
// The material's values, under their water meaning (written from a WaterComponent by scene/TerrainWater.cpp):
//   diffuseColor   the colour of deep water          specularColor  the colour of the shallows
//   alpha          how much deep water hides         roughness      how sharp the reflection is
//   normalScale    how strong the ripples are        textureScale   x: metres between wave crests, y: their speed
//   detailScale    x: metres of water that look deep, y: foam at the shore (0..1)
//   textureOffset  x: how white rapids and falls are
//   metallic       above 0, running water (a river): the ripples travel downstream (the mesh's tangent) at 4 m/s times this,
//                  u across and v along in metres, and where the surface is steep it breaks into white water (a fall).
//                  A river mesh's vertex colour: r how fast it runs here (a quarter of the factor), g foam (rapids, under a fall).

#include "common.hlsli"
#include "surface.hlsli"

Texture2D<float> sceneDepth : register(t43);      // the depth of everything drawn before the transparent things (SRV_SceneDepth)

// Distance along the camera's forward axis of a value of the depth buffer.
float ViewDepthOf(float stored)
{
    if (abs(Projection[3][3]) > 0.5)      // no perspective
        return (stored - Projection[3][2]) / Projection[2][2];
    return Projection[3][2] / (stored - Projection[2][2]);
}

// A number in 0..1 for a corner of the noise grid (whole numbers, so it stays exact far from the origin).
float CornerValue(int2 c)
{
    uint h = asuint(c.x) * 0x8da6b343u + asuint(c.y) * 0xd8163841u;
    h = (h ^ (h >> 13)) * 0x5bd1e995u;
    return (h ^ (h >> 15)) * (1.0 / 4294967295.0);
}

// The slope of smooth value noise at q, from its formula (no extra samples).
float2 NoiseSlopeAt(float2 q)
{
    const int2 i = int2(floor(q));
    const float2 t = frac(q);
    const float2 u = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
    const float2 du = 30.0 * t * t * (t * (t - 2.0) + 1.0);
    const float a = CornerValue(i), b = CornerValue(i + int2(1, 0)), c = CornerValue(i + int2(0, 1)), d = CornerValue(i + int2(1, 1));
    return du * (float2(b - a, c - a) + (a - b - c + d) * u.yx);
}

// How steeply the rippled surface rises towards +x and +z: four layers of noise, each smaller than the last and drifting its own way.
float2 WaveSlope(float2 p, float time, float wavelength, float speed, float distance)
{
    static const float3 kLayers[4] = {     // the way it drifts, share of the wavelength
        float3(0.92, 0.39, 1.0), float3(-0.55, 0.84, 0.53), float3(-0.80, -0.60, 0.29), float3(0.20, -0.98, 0.15)
    };
    float2 slope = float2(0.0, 0.0);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const float len = wavelength * kLayers[i].z;
        const float cell = len * 0.5;
        const float2 along = kLayers[i].xy, across = float2(-along.y, along.x);
        const float drift = time * speed * sqrt(9.81 * len / TWO_PI);     // long waves travel faster than short ones
        // stretched across the way it travels, so the bumps read as crests
        const float2 q = float2((dot(p, along) - drift) / cell, dot(p, across) / (cell * 1.8)) + i * 17.3;
        const float2 n = NoiseSlopeAt(q);
        // ripples far smaller than their distance only shimmer: they fade out
        slope += (along * n.x + across * (n.y / 1.8)) * (0.1 * saturate(1.5 - distance / (len * 60.0)));
    }
    return slope;
}

// Smooth value noise 0..1 (the streaks of falling water).
float Streaks(float2 q)
{
    const int2 i = int2(floor(q));
    float2 t = frac(q);
    t = t * t * (3.0 - 2.0 * t);
    return lerp(lerp(CornerValue(i), CornerValue(i + int2(1, 0)), t.x), lerp(CornerValue(i + int2(0, 1)), CornerValue(i + int2(1, 1)), t.x), t.y);
}

float4 main(StandardVertexOutput input) : SV_Target
{
    const float distance = length(input.viewDir);
    const float3 V = input.viewDir / max(distance, 0.0001);
    const float2 p = input.worldPos.xz;

    float2 slope;
    float3 base = float3(0.0, 1.0, 0.0);
    float white = 0.0;                            // white water: rapids and falls
    float falls = 0.0;
    float frayed = 0.0;                           // the edge of a fall breaks into strands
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
        // two copies moved half a period apart and cross-faded: every place runs at its own speed and nothing smears
        const float period = 2.4;
        const float2 phase = frac(Time / period + float2(0.0, 0.5));
        const float first = 1.0 - abs(phase.x * 2.0 - 1.0);
        float2 carried = float2(0.0, 0.0);
        float churn = 0.0;
        [unroll]
        for (int k = 0; k < 2; ++k)
        {
            const float weight = k == 0 ? first : 1.0 - first;
            const float2 at = float2(input.texCoord.y - speed * (phase[k] - 0.5) * period, input.texCoord.x) + k * float2(7.3, 3.1);
            carried += weight * WaveSlope(at * float2(0.6, 1.0), Time, max(textureScale.x, 0.1), textureScale.y, distance) * float2(0.6, 1.0);
            churn += weight * (0.6 * Streaks(at * float2(0.9, 1.6)) + 0.4 * Streaks(at * float2(2.7, 4.1) + Time * 0.6));
        }
        carried *= normalScale * (1.0 + 1.8 * foamHere);                  // rough where it is white
        slope = along * carried.x + across * carried.y;
        base = normalize(input.normal);
        base *= base.y < 0.0 ? -1.0 : 1.0;

        // patches of foam, more of the surface the rougher it is here
        white = saturate((foamHere * 1.25 - (1.0 - churn)) * 2.2) * saturate(foamHere * 4.0);
        // and long streaks where it falls
        falls = smoothstep(0.08, 0.35, 1.0 - base.y);
        const float streak = 0.6 * Streaks(float2(input.texCoord.x * 1.7, (input.texCoord.y - Time * speed * 3.0) * 0.35))
                           + 0.4 * Streaks(float2(input.texCoord.x * 4.3, (input.texCoord.y - Time * speed * 4.0) * 1.1));
        white = saturate(lerp(white, 0.25 + 1.1 * streak, falls) * textureOffset.x);
#if HAS_VERTEX_COLOR_ATTRIBUTE
        frayed = falls * saturate((input.color.b - 0.45 - 0.5 * streak) * 3.0);
#endif
    }
    else
#endif
        slope = WaveSlope(p, Time, max(textureScale.x, 0.1), textureScale.y, distance) * normalScale;
    float3 N = normalize(base + float3(-slope.x, 0.0, -slope.y));
    if (V.y < 0.0)
        N = -N;                                   // seen from under the water
    const float NdotV = max(dot(N, V), 0.001);

    // ---------------- how much water the eye looks through ----------------
    const float surfaceZ = mul(float4(input.worldPos.xyz, 1.0), View).z;
    const float stored = sceneDepth.Load(int3(input.position.xy, 0));
    float through = 10000.0;                      // no depth to read: deep
    if (stored > 0.0)
        through = max(ViewDepthOf(stored) - surfaceZ, 0.0) * distance / max(surfaceZ, 0.01);
    const float below = through * abs(V.y);       // metres of water straight down, more or less: what makes a shore
    const float deepAt = max(detailScale.x, 0.05);

    const float3 body = lerp(specularColor.rgb, diffuseColor.rgb, 1.0 - exp(-3.0 * below / deepAt));
    const float hidden = max(alpha * (1.0 - exp(-3.0 * through / deepAt)), 0.12);

    // ---------------- light ----------------
    const float3 F0 = float3(0.02, 0.02, 0.02);
    const float fresnel = 0.02 + 0.98 * pow(1.0 - NdotV, 5.0);
    // (no SpecularAntiAliasing here: WaveSlope already fades the ripples with distance, and roughening them again washed the water out)
    const float rough = clamp(roughness, MIN_ROUGHNESS, 1.0);
    float3 R = reflect(-V, N);
    R.y = abs(R.y);                               // a ripple that would mirror the lake bed mirrors the sky instead
    const EnvironmentLight sky = EvaluateEnvironmentLight(N, R, rough);

    LitSurface water = MakeLitSurface(N, V, body, rough, F0, input.position), mirror = water;
    mirror.albedo = float3(0.0, 0.0, 0.0);
    float3 glint = float3(0.0, 0.0, 0.0);
    float3 lit = body * sky.diffuse;
    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const float3 shine = CalculateDirectionalLight(directionalLights[i], mirror, input.worldPos.xyz);
        glint += shine;
        lit += max(CalculateDirectionalLight(directionalLights[i], water, input.worldPos.xyz) - shine, 0.0);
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
    const float patches = 0.65 * Streaks(p * 1.3 + float2(Time * 0.21, -Time * 0.17)) + 0.35 * Streaks(p * 4.1 - Time * 0.33);
    const float foam = saturate(detailScale.y) * (1.0 - smoothstep(0.05, 0.45, below)) * saturate(below / 0.03) * smoothstep(0.52, 0.8, patches);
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
    return float4(ApplyFog(color / max(cover, 0.0001), -input.viewDir), cover);
}
