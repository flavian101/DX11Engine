// ibl.hlsli
//
// IMAGE BASED LIGHTING: how the scene's environment lights a surface. Two steps, kept apart on purpose:
//
//   1. EvaluateEnvironmentLight   WHAT the environment is, seen from this pixel: the light arriving from all around (diffuse) and the
//                                 sky blurred for this roughness in the mirror direction (specular). It owns the environment's
//                                 CONTROLS (IBL strength, reflection multiplier, the flat ambient floor), so nothing else in the
//                                 engine ever multiplies an environment term by an art knob.
//   2. ShadeEnvironment           HOW MUCH of it the material takes: the split-sum weights (E = F0 * A + B), the energy compensation
//                                 and the occlusion terms. Pure material and geometry: no controls.
//
// THE RULES (each one is a bug that was fixed; EnvBake::ShadeEnvironment is the tested CPU copy)
//   - A surface can never return more light than it receives. Diffuse gets what the surface does NOT reflect (1 - E); specular gets E
//     plus what a rough surface loses to multiple scattering. Under a uniform sky of radiance L nothing reads brighter than L.
//   - The flat ambient colour is a FLOOR under the diffuse light (max per channel), never a sum: a sum lifts every lit surface by its
//     value and washes the picture out. It is never reflected while there is a sky (a flat colour in a metal flattens it).
//   - 'reflectionIntensity' is 0..1 and only ever DIMS reflections (it cannot invent light), 'iblIntensity' is the environment's exposure.
//   - The sky dome's brightness (skyIntensity) is not a lighting term: Skybox.ps.hlsl reads it, nothing here does.
//
// Include after common.hlsli (it needs the EnvironmentData and SceneLightData buffers, the cube, and brdf.hlsli).

#ifndef IBL_HLSLI
#define IBL_HLSLI

// The diffuse lighting of a surface facing n, from the scene's environment: the cosine-weighted light from all around divided by
// pi, so Lambert's  albedo * this  is right (a uniform environment of radiance L gives exactly L). The coefficients come
// pre-multiplied by the SH basis constants and the cosine lobe (EnvBake::PackSH9ForShader).
float3 EvalEnvDiffuse(float3 n)
{
    const float x = n.x, y = n.y, z = n.z;
    const float3 e = envSH[0].rgb
                   + envSH[1].rgb * y + envSH[2].rgb * z + envSH[3].rgb * x
                   + envSH[4].rgb * (x * y) + envSH[5].rgb * (y * z) + envSH[6].rgb * (3.0 * z * z - 1.0)
                   + envSH[7].rgb * (x * z) + envSH[8].rgb * (x * x - y * y);
    return max(e, 0.0);                                 // SH can ring below zero next to a very bright sun
}

// Lagarde & de Rousiers (Frostbite 2014): how much an ambient occlusion value dims a REFLECTION. A narrow, smooth lobe seen head on
// is hardly dimmed by occlusion that comes from a wide angle; a rough one is dimmed like diffuse light. Mirrored by EnvBake::SpecularOcclusion.
float SpecularOcclusion(float NdotV, float ao, float roughness)
{
    return saturate(pow(NdotV + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao);
}

// A reflection that points INTO the surface's own geometry (a bumpy normal map turns the mirror direction below the real
// surface) cannot see the sky: fade it out (Filament's horizon occlusion).
float HorizonOcclusion(float3 R, float3 geometricNormal)
{
    const float h = saturate(1.0 + dot(R, geometricNormal));
    return h * h;
}

struct EnvironmentLight
{
    float3 diffuse;      // light that a Lambert surface facing N receives, per unit albedo (see EvalEnvDiffuse)
    float3 specular;     // the sky blurred for this roughness, in the mirror direction R
};

EnvironmentLight EvaluateEnvironmentLight(float3 N, float3 R, float roughness)
{
    EnvironmentLight light;
    const float3 ambient = ambientColor * ambientIntensity;
    if (envMipCount > 0.5)
    {
        // the sky's SH for diffuse, with the ambient colour as a floor under it; the mip of the prefiltered cube from the roughness
        light.diffuse  = max(EvalEnvDiffuse(N) * iblIntensity, ambient);
        light.specular = envSpecular.SampleLevel(standardSampler, R, roughness * (envMipCount - 1.0)).rgb
                       * (iblIntensity * reflectionIntensity);
    }
    else
    {
        // No environment: the ambient colour is a uniform environment, lit diffuse AND reflected (without the reflection a metal is
        // black wherever no light highlight lands, and the ambient slider does nothing for it).
        light.diffuse = light.specular = ambient;
    }
    return light;
}

// Weights the environment's light by the material. 'envAB' is EnvBrdf(NdotV, roughness); 'occlusion' dims the diffuse light and, through
// 'specularOcclusion', the reflection; 'horizon' fades a reflection that points into the surface itself. Returns radiance.
float3 ShadeEnvironment(EnvironmentLight light, float3 albedo, float3 F0, float2 envAB,
                        float occlusion, float specularOcclusion, float horizon)
{
    const float3 E    = F0 * envAB.x + envAB.y;                 // what one bounce reflects of the sky (split-sum)
    const float3 comp = EnergyCompensation(F0, envAB);
    return light.diffuse * albedo * (1.0 - E) * occlusion
         + light.specular * E * comp * specularOcclusion * horizon;
}

#endif // IBL_HLSLI
