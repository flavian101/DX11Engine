// Water.ps.hlsl: a lake or a sea on a flat plane. Moving ripples in world space (scaling the plane does not stretch them), the sky
// mirrored more the flatter the view (Fresnel), the sun glinting off the ripples, and, from the depth of what lies behind, clear
// shallows that turn into the deep colour, a soft shore and a little foam. Blended over what is already drawn.
//
// The material's values, under their water meaning:
//   diffuseColor   the colour of deep water          specularColor  the colour of the shallows
//   alpha          how much deep water hides         roughness      how sharp the reflection is
//   normalScale    how strong the ripples are        textureScale   x: metres between wave crests, y: their speed
//   detailScale    x: metres of water that look deep, y: foam at the shore (0..1)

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

float4 main(StandardVertexOutput input) : SV_Target
{
    const float distance = length(input.viewDir);
    const float3 V = input.viewDir / max(distance, 0.0001);
    const float2 p = input.worldPos.xz;

    const float2 slope = WaveSlope(p, Time, max(textureScale.x, 0.1), textureScale.y, distance) * normalScale;
    float3 N = normalize(float3(-slope.x, 1.0, -slope.y));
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
    const float rough = clamp(roughness, MIN_ROUGHNESS, 1.0);
    float3 R = reflect(-V, N);
    R.y = abs(R.y);                               // a ripple that would mirror the lake bed mirrors the sky instead
    const EnvironmentLight sky = EvaluateEnvironmentLight(N, R, rough);

    float3 glint = float3(0.0, 0.0, 0.0);
    float3 lit = body * sky.diffuse;
    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const float3 shine = CalculateDirectionalLight(directionalLights[i], N, V, float3(0, 0, 0), 0.0, rough, F0, input.worldPos);
        glint += shine;
        lit += max(CalculateDirectionalLight(directionalLights[i], N, V, body, 0.0, rough, F0, input.worldPos) - shine, 0.0);
    }
    lit += ShadeLocalLights(input.position, input.worldPos.xyz, N, V, body, 0.0, rough, F0);

    // what the surface mirrors is added in full; the water body covers the bed by as much as the eye does not see through
    float3 color = sky.specular * fresnel + glint + lit * ((1.0 - fresnel) * hidden);
    float cover = fresnel + (1.0 - fresnel) * hidden;
    cover = max(cover, saturate(dot(glint, float3(0.2126, 0.7152, 0.0722))));

    // the edge fades into the shore, with a broken line of foam just off it
    const float shore = saturate(below / 0.12);
    color *= shore;
    cover *= shore;
    const float ripple = 0.5 + 0.5 * sin(p.x * 3.1 + sin(p.y * 2.3 + Time * 1.1) * 2.0) * sin(p.y * 2.7 - Time * 0.7);
    const float foam = saturate(detailScale.y) * (1.0 - saturate(below / 0.35)) * saturate(below / 0.02) * smoothstep(0.25, 0.75, ripple);
    float3 foamLight = sky.diffuse;
    [loop]
    for (uint j = 0; j < directionalLightCount; ++j)
        foamLight += directionalLights[j].color * directionalLights[j].intensity * (saturate(-normalize(directionalLights[j].direction).y) / PI);
    color = color * (1.0 - foam) + foamLight * (0.7 * foam);
    cover = cover * (1.0 - foam) + foam;

    cover = saturate(cover);
    return float4(ApplyFog(color / max(cover, 0.0001), -input.viewDir), cover);
}
