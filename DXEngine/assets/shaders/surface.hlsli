// surface.hlsli
//
// ONE place that turns "a material + its textures + the interpolated vertex data" into a SURFACE, and one place that
// lights a surface. Every shading model that reads a material (Lit, Emissive, Unlit) calls EvaluateSurface(), so the
// rules below hold for all of them. Before this file Lit.ps, PBR.ps and Transparent.ps each had their own copy, and the
// copies disagreed:
//   - the same texture was converted to linear in one and not in the others (fixed with the linear workflow);
//   - alpha was multiplied in twice in some shaders and once in others;
//   - a plain emissiveColor (no emissive map) was ignored by Lit / PBR;
//   - the roughness map REPLACED the material roughness in Lit and MULTIPLIED it in PBR;
//   - the occlusion strength was applied twice in PBR and never in Lit.
//
// THE RULES (glTF conventions: a material value is a FACTOR, a texture multiplies it, nothing is applied twice)
//   baseColor : diffuseColor.rgb x diffuse texture x detail diffuse x vertex colour           (linear)
//   alpha     : diffuseColor.a x alpha x diffuse texture.a x opacity map x vertex colour.a
//   roughness : roughness x roughness map; or x the packed Specular map's G when there is no dedicated map
//   metallic  : metallic x metallic map;    or x the packed Specular map's B when there is no dedicated map
//   occlusion : lerp(1, ao, occlusionStrength), ao = packed Specular R x AO map
//   emissive  : emissiveColor.rgb x emissiveIntensity x emissive map                          (always, map or not)
//   normal    : the vertex normal, bent by the normal map when there is one (needs tangents)
// Colour textures arrive LINEAR (they are sRGB textures); data textures are raw numbers. See the note in common.hlsli.
//
// Include after common.hlsli.

#ifndef SURFACE_HLSLI
#define SURFACE_HLSLI

// Pixels with alpha below this are discarded when ENABLE_ALPHA_TEST is on. 0.5 is the cut-out convention (leaves, fences);
// a BLENDED material only wants to skip pixels that would be invisible anyway: ShaderCache then defines this as 0.1 (the Blended feature).
#ifndef ALPHA_TEST_THRESHOLD
    #define ALPHA_TEST_THRESHOLD 0.5
#endif

struct Surface
{
    float3 baseColor;      // linear
    float  alpha;
    float3 normal;         // world space, normalized
    float  metallic;       // 0..1
    float3 emissive;       // linear radiance
    float  roughness;      // MIN_ROUGHNESS..1
    float  occlusion;      // 0..1, the strength already applied
    float2 uv;             // the texture coordinate AFTER parallax (for any further sampling)
};

Surface EvaluateSurface(StandardVertexOutput input, float3 V)
{
    Surface s;

    // ---------------- texture coordinate (parallax moves it before anything is sampled) ----------------
    float2 uv = float2(0.0, 0.0);
#if HAS_TEXCOORDS_ATTRIBUTE
    uv = input.texCoord;
#if ENABLE_PARALLAX_MAPPING && HAS_HEIGHT_MAP && HAS_TANGENT_ATTRIBUTE
    uv = ParallaxOcclusionMapping(uv, V, input.normal, input.tangent);
#endif
#endif
    s.uv = uv;

    // ---------------- factors from the material buffer ----------------
    float4 baseColor = diffuseColor;
    float  opacity   = alpha;
    float  roughnessValue = roughness;
    float  metallicValue  = metallic;
    float  ao = 1.0;
    float3 emissiveValue = emissiveColor.rgb * emissiveIntensity;

    // ---------------- textures multiply the factors ----------------
#if HAS_TEXCOORDS_ATTRIBUTE
#if HAS_DIFFUSE_TEXTURE
    baseColor *= SampleDiffuseTexture(uv);
#endif

#if HAS_DETAIL_TEXTURES && HAS_DETAIL_DIFFUSE_MAP
    float4 detail = SampleDetailDiffuse(uv);
    baseColor.rgb = lerp(baseColor.rgb, baseColor.rgb * detail.rgb, detail.a * 0.5);
#endif

#if HAS_SPECULAR_MAP && !HAS_METALLIC_MAP && !HAS_ROUGHNESS_MAP
    // packed workflow: R = ambient occlusion, G = roughness, B = metallic
    float3 packed = SampleSpecularMap(uv);
    ao             *= packed.r;
    roughnessValue *= packed.g;
    metallicValue  *= packed.b;
#endif

#if HAS_ROUGHNESS_MAP
    roughnessValue *= SampleRoughnessMap(uv);
#endif
#if HAS_METALLIC_MAP
    metallicValue *= SampleMetallicMap(uv);
#endif
#if HAS_AO_MAP
    ao *= SampleAOMap(uv);
#endif
#if HAS_EMISSIVE_MAP
    emissiveValue *= SampleEmissiveMap(uv);
#endif
#if HAS_OPACITY_MAP
    opacity *= SampleOpacityMap(uv);
#endif
#endif // HAS_TEXCOORDS_ATTRIBUTE

    // ---------------- vertex colour ----------------
#if HAS_VERTEX_COLOR_ATTRIBUTE
    baseColor *= input.color;
#endif

    // ---------------- normal ----------------
#if HAS_NORMAL_ATTRIBUTE
    float3 N = normalize(input.normal);
#else
    float3 N = float3(0.0, 0.0, 1.0);
#endif
#if HAS_NORMAL_MAP && HAS_TANGENT_ATTRIBUTE && HAS_TEXCOORDS_ATTRIBUTE
    N = CalculateWorldNormal(N, input.tangent, uv);
#endif

    // ---------------- result ----------------
    s.baseColor = baseColor.rgb;
    s.alpha     = baseColor.a * opacity;
    s.normal    = N;
    s.metallic  = saturate(metallicValue);
    s.roughness = clamp(roughnessValue, MIN_ROUGHNESS, 1.0);       // a perfectly smooth surface breaks the specular lobe
    s.occlusion = lerp(1.0, saturate(ao), occlusionStrength);
    s.emissive  = emissiveValue;
    return s;
}

// The diffuse lighting of a surface facing N, from the scene's environment: the cosine-weighted light from all around divided by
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

// ==========================================================================================================
// Lighting: ambient + every directional / local light + image-based lighting + emissive.
// Returns LINEAR HDR colour, exactly what the shader writes: tone mapping and the display encoding are the last pass's job (Tonemap.ps.hlsl).
// ==========================================================================================================
float3 ShadeSurface(Surface s, StandardVertexOutput input, float3 V)
{
    const float3 N = s.normal;

    // dielectrics reflect ~4% at normal incidence, metals reflect their colour; metals have no diffuse (energy conservation)
    const float3 F0     = lerp(float3(0.04, 0.04, 0.04), s.baseColor, s.metallic);
    const float3 albedo = s.baseColor * (1.0 - s.metallic);

    const float NdotV = max(dot(N, V), 0.001);

    // ---------------- ambient: the scene's environment, or a flat colour ----------------
    // Energy accounting (EnvBake::ComputeAmbientWeights is the tested CPU copy):
    //   E        what one bounce of the surface reflects of the sky (split-sum: F0 * A + B)
    //   diffuse  gets what the surface did NOT reflect (1 - E)
    //   specular gets E, plus the energy a rough surface loses to multiple scattering (compensation)
    // so under a uniform white sky a white rough metal is white, and a white rough plastic is white, not brighter.
    const float2 envAB = EnvBrdf(NdotV, s.roughness);
    const float3 E = F0 * envAB.x + envAB.y;
    const float3 comp = EnergyCompensation(F0, envAB);

#if HAS_NORMAL_ATTRIBUTE
    const float3 Ng = normalize(input.normal);          // the geometry's normal, before any normal map
#else
    const float3 Ng = N;
#endif
    const float3 R = reflect(-V, N);

    float3 diffuseLight, specularLight;
    if (envMipCount > 0.5)
    {
        // image based lighting: the SH of the sky for diffuse; the sky blurred for this roughness for the mirror direction. The mip is
        // picked from the cube's own mip count.
        // The flat ambient colour is a FLOOR under the sky's diffuse light (a minimum, as engines use it): it lifts only what the sky
        // leaves darker than it (the shadows, the undersides) and leaves a sky-lit surface alone. Added on top instead, it would lift
        // EVERYTHING by its value and wash the picture out. Diffuse only: never reflected, because a flat colour in a metal's
        // reflection is exactly what makes it look flat.
        diffuseLight  = max(EvalEnvDiffuse(N) * iblIntensity, ambientColor * ambientIntensity);
        specularLight = envSpecular.SampleLevel(standardSampler, R, s.roughness * (envMipCount - 1.0)).rgb * (iblIntensity * reflectionIntensity);
    }
    else
    {
        // No environment: the ambient colour is a uniform environment, lit diffuse AND reflected (without the reflection a metal is
        // black wherever no light highlight lands, and the ambient slider does nothing for it).
        diffuseLight = specularLight = ambientColor * ambientIntensity;
    }

    float3 color = diffuseLight * albedo * (1.0 - E) * s.occlusion
                 + specularLight * E * comp * SpecularOcclusion(NdotV, s.occlusion, s.roughness) * HorizonOcclusion(R, Ng);

    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
        color += CalculateDirectionalLight(directionalLights[i], N, V, albedo, s.metallic, s.roughness, F0, input.worldPos);

    color += ShadeLocalLights(input.position, input.worldPos.xyz, N, V, albedo, s.metallic, s.roughness, F0);

    color += s.emissive;

    return color;
}

#endif // SURFACE_HLSLI
