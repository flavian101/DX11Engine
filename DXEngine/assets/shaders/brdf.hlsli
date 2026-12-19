// brdf.hlsli
//
// THE MICROFACET BRDF, as pure functions. No cbuffer, no material, no light: just the maths that every light shares. Direct lights
// (EvaluateDirectLight in common.hlsli) and the environment (ibl.hlsli) both build on exactly these, so there is ONE BRDF in the engine:
//
//   D  DistributionGGX          the shape of the highlight (Trowbridge-Reitz; alpha = perceptual roughness squared)
//      DistributionGGXAlpha     the same from alpha, which a light's size widens
//   DiffuseBurleyFactor         Disney's diffuse, the other choice besides Lambert
//   G  GeometrySmith            shadowing / masking between microfacets (Schlick-GGX, the DIRECT-light remapping of k)
//   F  FresnelSchlick           reflectance rising toward grazing angles, from F0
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
    const float a2 = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    denom = PI * denom * denom;
    return a2 / max(denom, EPSILON);
}

//Improved GGX Distribution (Trowbridge-Reitz)
float DistributionGGX(float3 N, float3 H, float roughness)
{
    return DistributionGGXAlpha(max(dot(N, H), 0.0), roughness * roughness);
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


float GeometrySchlickGGX(float NdotV, float roughness)
{
    // Direct lighting uses different k than IBL
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    
    float num = NdotV;
    float denom = NdotV * (1.0 - k) + k;
    
    return num / max(denom, EPSILON);
}

float GeometrySmith(float3 N, float3 V, float3 L, float roughness)
{
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    float ggx2 = GeometrySchlickGGX(NdotV, roughness);
    float ggx1 = GeometrySchlickGGX(NdotL, roughness);
    
    return ggx1 * ggx2;
}

float3 FresnelSchlick(float cosTheta, float3 F0)
{
    float oneMinusCosTheta = saturate(1.0 - cosTheta);
    float oneMinusCosThetaPow5 = oneMinusCosTheta * oneMinusCosTheta;
    oneMinusCosThetaPow5 *= oneMinusCosThetaPow5;
    oneMinusCosThetaPow5 *= oneMinusCosTheta;
    
    return F0 + (1.0 - F0) * oneMinusCosThetaPow5;
}

// The split-sum scale and bias for F0 (Karis, "Real Shading in Unreal Engine 4"), from the table baked on the CPU
// (EnvBake::IntegrateBrdfLut). A reflection of a PREFILTERED environment colour is  prefiltered * (F0 * x + y).
// Lives here, not in surface.hlsli, because the DIRECT lights use it too (energy compensation below).
float2 EnvBrdf(float NdotV, float roughness)
{
    return envBrdfLut.SampleLevel(linearClampSampler, float2(NdotV, roughness), 0);
}

// Multiple scattering (Fdez-Aguera 2019). A single-bounce GGX surface loses energy that really bounces between microfacets and
// comes out again; the rougher the surface the more is lost (a rough metal rendered too dark). A + B of the table is what one
// bounce keeps for F0 = 1; give back the rest, tinted by F0. Mirrored by EnvBake::ComputeAmbientWeights (tested).
float3 EnergyCompensation(float3 F0, float2 envAB)
{
    return 1.0 + F0 * (1.0 / max(envAB.x + envAB.y, 1e-3) - 1.0);
}

#endif // BRDF_HLSLI
