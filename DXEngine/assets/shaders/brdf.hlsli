// brdf.hlsli
//
// THE MICROFACET BRDF, as pure functions. No cbuffer, no material, no light: just the maths that every light shares. Direct lights
// (EvaluateDirectLight in common.hlsli) and the environment (ibl.hlsli) both build on exactly these, so there is ONE BRDF in the engine:
//
//   D  DistributionGGXAlpha     the shape of the highlight (Trowbridge-Reitz) from alpha = perceptual roughness squared, which a light's size widens
//   DiffuseBurleyFactor         Disney's diffuse, the other choice besides Lambert
//   V  VisibilitySmith          shadowing / masking between microfacets (height-correlated Smith), the division by 4 N.L N.V already in it
//      VisibilityKelemen        the cheap one, for a smooth clear coat
//   F  FresnelSchlick           reflectance rising toward grazing angles, from F0 to GrazingReflectance(F0)
//   DominantDirection           where a rough surface's reflection really comes from
//   EnvBrdf, EnergyCompensation the split-sum table the environment uses, and the multiple-scattering term shared by both
//
// Conventions: 'roughness' is PERCEPTUAL roughness (what the material stores); the functions square it where the maths wants alpha.
// Directions point AWAY from the surface. CPU mirrors (tested): renderer/Environment/EnvironmentBake.h.
//
// Included by common.hlsli, after the constants and the BRDF table's declaration it relies on.

#ifndef BRDF_HLSLI
#define BRDF_HLSLI

// GGX (Trowbridge-Reitz) from alpha itself (= perceptual roughness squared). Integrates to 1 over the projected hemisphere for any alpha,
// so a WIDER alpha spreads the same energy over a bigger, dimmer highlight: that is how a light's size is shown (EvaluateDirectLight).
float DistributionGGXAlpha(float NdotH, float a)
{
    // Only alpha is kept from 0, never the denominator: at the middle of a highlight that is alpha^4, far below any "small number", and a
    // floor of 0.0001 under it took all but 1/250 of a polished surface's highlight away (everything smoother than 0.28 was dimmed).
    const float a2 = max(a * a, 1e-6);
    const float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

// Burley's diffuse (Disney 2012), as the factor that multiplies Lambert's albedo / pi: 1 for a smooth surface seen and lit head on;
// a rough surface brightens toward grazing angles (retro-reflection), a smooth one darkens there. Perceptual roughness.
float DiffuseBurleyFactor(float NdotL, float NdotV, float LdotH, float roughness)
{
    const float fd90 = 0.5 + 2.0 * LdotH * LdotH * roughness;
    const float l = pow(saturate(1.0 - NdotL), 5.0);
    const float v = pow(saturate(1.0 - NdotV), 5.0);
    return (1.0 + (fd90 - 1.0) * l) * (1.0 + (fd90 - 1.0) * v);
}


// Height-correlated Smith (Heitz 2014): how much of the microfacets that mirror L to V is neither shadowed nor hidden, divided by
// 4 N.L N.V. Exact for GGX. (Karis' remapped Schlick, k = (r + 1)^2 / 8, stood here: it made low light 2 to 6 times too dark, and was
// not what the environment's table uses.) The table is made with the same function: EnvBake::VisibilitySmith.
float VisibilitySmith(float NdotV, float NdotL, float a)
{
    const float a2 = a * a;
    const float v = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
    const float l = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
    return 0.5 / max(v + l, 1e-5);
}

// Kelemen 2001: enough for a clear coat, which is smooth.
float VisibilityKelemen(float LdotH)
{
    return min(0.25 / max(LdotH * LdotH, 1e-5), 1000.0);
}

// What a surface reflects at the flattest glance: everything, unless F0 is lower than any real material's (2 %). Such an F0 is an artist
// taking the reflection away ("Reflectance" 0), and then nothing is left at the rim either.
float GrazingReflectance(float3 F0)
{
    return saturate(dot(F0, float3(16.667, 16.667, 16.667)));
}

float3 FresnelSchlick(float cosTheta, float3 F0)
{
    const float m = saturate(1.0 - cosTheta);
    const float m2 = m * m;
    return F0 + (GrazingReflectance(F0) - F0) * (m2 * m2 * m);
}

// The middle of a rough lobe is not in the mirror direction but leans toward the normal (the facets that would mirror flat light are
// shadowed). Fit by Lagarde & de Rousiers (Frostbite 2014). Without it rough ground mirrors the horizon.
float3 DominantDirection(float3 N, float3 R, float perceptualRoughness)
{
    const float a = perceptualRoughness * perceptualRoughness;
    const float s = 1.0 - a;
    return normalize(lerp(N, R, s * (sqrt(s) + a)));
}

// The split-sum scale and bias for F0 (Karis, "Real Shading in Unreal Engine 4"), from the table baked on the CPU
// (EnvBake::IntegrateBrdfLut). A reflection of a PREFILTERED environment colour is  prefiltered * (F0 * x + y).
// Lives here, not in surface.hlsli, because the DIRECT lights use it too (energy compensation below).
float2 EnvBrdf(float NdotV, float roughness)
{
    return envBrdfLut.SampleLevel(linearClampSampler, float2(NdotV, roughness), 0);
}

// How much of the light from all around one bounce reflects.
float3 ReflectedShare(float3 F0, float2 envAB)
{
    return F0 * envAB.x + GrazingReflectance(F0) * envAB.y;
}

// Multiple scattering (Fdez-Aguera 2019). A single-bounce GGX surface loses energy that really bounces between microfacets and
// comes out again; the rougher the surface the more is lost (a rough metal rendered too dark). A + B of the table is what one
// bounce keeps for F0 = 1; give back the rest, tinted by F0. Mirrored by EnvBake::ComputeAmbientWeights (tested).
float3 EnergyCompensation(float3 F0, float2 envAB)
{
    return 1.0 + F0 * (1.0 / max(envAB.x + envAB.y, 1e-3) - 1.0);
}

#endif // BRDF_HLSLI
