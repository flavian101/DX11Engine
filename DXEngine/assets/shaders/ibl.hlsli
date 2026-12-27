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

// ---------------- Reflection probes: what a PLACE looks like from inside, instead of the sky ----------------
// ReflectionProbeSystem takes the pictures and lists the probes in view in the order they count (priority, then the smaller box first). Every
// probe covers what the ones before it left; the sky gets what is left at the end. Their light is the scene's as it was drawn, the environment's
// strength included: iblIntensity is not applied to it again.
struct ReflectionProbe           // MIRRORS ReflectionProbeGPU
{
    float4 axisX;                // xyz: the box's own x in the world, w: half its size that way
    float4 axisY;
    float4 axisZ;
    float4 centre;               // w: 1 / the metres outside of the box where it fades out
    float4 takenFrom;            // along the box's axes from its middle; w: 1 = what it saw are the box's walls
    float4 what;                 // x: layer and row (-1: black), y: intensity, z: 1 = it lights the place too
};
StructuredBuffer<ReflectionProbe> reflectionProbes : register(t61);
TextureCubeArray                  probeCubes       : register(t62);
Texture2D<float4>                 probeLight       : register(t63);

float3 EvalProbeDiffuse(int row, float3 n)
{
    const float basis[9] = { 1.0, n.y, n.z, n.x, n.x * n.y, n.y * n.z, 3.0 * n.z * n.z - 1.0, n.x * n.z, n.x * n.x - n.y * n.y };
    float3 e = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int i = 0; i < 9; ++i)
        e += probeLight.Load(int3(i, row, 0)).rgb * basis[i];
    return max(e, 0.0);
}

// Adds what the probes say about 'position' to 'light'. Returns what they leave to the sky: x of the reflection, y of the light from all around.
float2 AddProbes(float3 position, float3 N, float3 R, float roughness, inout EnvironmentLight light)
{
    float2 left = float2(1.0, 1.0);
    [loop]
    for (uint i = 0; i < (uint)probeCount && max(left.x, left.y) > 0.004; ++i)
    {
        const ReflectionProbe p = reflectionProbes[i];
        const float3x3 axes = float3x3(p.axisX.xyz, p.axisY.xyz, p.axisZ.xyz);
        const float3 extent = float3(p.axisX.w, p.axisY.w, p.axisZ.w);
        const float3 local = mul(axes, position - p.centre.xyz);
        const float3 within = clamp(local, -extent, extent);
        const float3 outside = local - within;
        // It fades out over the metres outside of the box; at once on what turns its back to the box: the other side of the room's own walls.
        float weight = saturate(1.0 - length(outside) * p.centre.w);
        weight *= saturate(1.0 - 10.0 * dot(mul(axes, N), outside));
        [branch]
        if (weight <= 0.0)
            continue;

        [branch]
        if (p.what.x >= 0.0)
        {
            float3 dir = R;
            float rough = roughness;
            [branch]
            if (p.takenFrom.w > 0.5)
            {
                // Where the ray meets the box, seen from where the pictures were taken (Lagarde, "Image-based Lighting approaches and
                // parallax-corrected cubemap"): the reflection of a wall stays on the wall when one walks by.
                const float3 ray = mul(axes, R);
                const float3 ahead = float3(ray.x < 0.0 ? -1.0 : 1.0, ray.y < 0.0 ? -1.0 : 1.0, ray.z < 0.0 ? -1.0 : 1.0);
                const float3 runs = (extent - ahead * within) / max(abs(ray), 0.00001);
                const float run = min(runs.x, min(runs.y, runs.z));
                const float3 seen = within + ray * run - p.takenFrom.xyz;
                const float distance = length(seen);
                if (distance > 0.001)
                {
                    // What is near is blurred less than what is far, and the rougher it is the less the box is to be believed: its corners would
                    // show (Lagarde & de Rousiers, Frostbite 2014).
                    const float alpha = roughness * roughness;
                    dir = lerp(mul(seen, axes) / distance, R, alpha);
                    rough = sqrt(lerp(min(alpha * run / distance, alpha), alpha, alpha));
                }
            }
            light.specular += probeCubes.SampleLevel(linearClampSampler, float4(dir, p.what.x), rough * (probeMipCount - 1.0)).rgb * (p.what.y * weight * left.x);
            [branch]
            if (p.what.z > 0.5)
                light.diffuse += EvalProbeDiffuse((int)p.what.x, N) * (p.what.y * weight * left.y);
        }
        left.x *= 1.0 - weight;
        if (p.what.z > 0.5)
            left.y *= 1.0 - weight;
    }
    return left;
}

EnvironmentLight EvaluateEnvironmentLight(float3 position, float3 N, float3 R, float roughness)
{
    EnvironmentLight light;
    light.diffuse = light.specular = float3(0.0, 0.0, 0.0);
    float2 left = float2(1.0, 1.0);
    [branch]
    if (probeCount > 0.5)
        left = AddProbes(position, N, R, roughness, light);

    const float3 ambient = ambientColor * ambientIntensity;
    if (envMipCount > 0.5)
    {
        // the sky's SH for diffuse, with the ambient colour as a floor under it; the mip of the prefiltered cube from the roughness
        light.diffuse  = max(light.diffuse + EvalEnvDiffuse(N) * (iblIntensity * left.y), ambient);
        light.specular = (light.specular + envSpecular.SampleLevel(linearClampSampler, R, roughness * (envMipCount - 1.0)).rgb * (iblIntensity * left.x))
                       * reflectionIntensity;
    }
    else
    {
        // No environment: the ambient colour is a uniform environment, lit diffuse AND reflected (without the reflection a metal is
        // black wherever no light highlight lands, and the ambient slider does nothing for it).
        light.diffuse  = max(light.diffuse + ambient * left.y, ambient);
        light.specular = light.specular * reflectionIntensity + ambient * left.x;
    }
    return light;
}

// Weights the environment's light by the material. 'envAB' is EnvBrdf(NdotV, roughness); 'occlusion' dims the diffuse light and, through
// 'specularOcclusion', the reflection; 'horizon' fades a reflection that points into the surface itself. Returns radiance.
float3 ShadeEnvironment(EnvironmentLight light, float3 albedo, float3 F0, float2 envAB,
                        float occlusion, float specularOcclusion, float horizon)
{
    const float3 E    = ReflectedShare(F0, envAB);              // what one bounce reflects of the sky (split-sum)
    const float3 comp = EnergyCompensation(F0, envAB);
    return light.diffuse * albedo * (1.0 - E) * occlusion
         + light.specular * E * comp * specularOcclusion * horizon;
}

#endif // IBL_HLSLI
