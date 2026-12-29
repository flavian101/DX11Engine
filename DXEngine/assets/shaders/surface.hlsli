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
//   roughness : roughness x roughness map; or x the packed map's when there is no dedicated map (SamplePackedMap)
//   metallic  : metallic x metallic map;    or x the packed map's when there is no dedicated map
//   occlusion : lerp(1, ao, occlusionStrength), ao = the packed map's x AO map
//   emissive  : emissiveColor.rgb x emissiveIntensity x emissive map                          (always, map or not)
//   normal    : the vertex normal, bent by the normal map when there is one (needs tangents)
// A material with a graph (materialgraph.hlsli) hands all of these to it, and it writes over what its output has a wire for.
// Colour textures arrive LINEAR (they are sRGB textures); data textures are raw numbers. See the note in common.hlsli.
//
// Include after common.hlsli.

#ifndef SURFACE_HLSLI
#define SURFACE_HLSLI

#include "ibl.hlsli"

// ALPHA_TEST_THRESHOLD (what is discarded when ENABLE_ALPHA_TEST is on) is defined in common.hlsli, shared with ShadowCaster.ps.hlsl.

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
    // layers (common.hlsli, MaterialBufferData): the material's numbers, no maps
    float  specular;       // what a non-metal reflects, 1 = 4 %
    float  coat;           // clear coat 0..1
    float  coatRoughness;
    float3 through;        // the light that comes out on the other side, as a share of the base colour, tinted
    float  transmission;   // glass: how much of what is not reflected goes through (0 for a metal)
    float  blur;           // ... and how blurred what is behind it looks, 0..1
};

// The numbers no map changes, from the material buffer.
void MaterialLayers(inout Surface s)
{
    s.specular      = specularLevel;
    s.coat          = saturate(clearCoat);
    s.coatRoughness = clamp(clearCoatRoughness, MIN_ROUGHNESS, 1.0);
    s.through       = saturate(lightThrough) * saturate(throughColor.rgb);
    s.transmission  = 0.0;
    s.blur          = 0.0;
}

// The back of a two-sided surface (a leaf card, cloth) is lit as a surface that faces the viewer: its normal is turned round, and the tangent
// frame's hand with it, so a normal map keeps its bumps. Left as it was, the normal points away from the viewer, the Fresnel term takes that
// for the flattest glance there is, and the back came out black or as a grey glare. 'front' is SV_IsFrontFace; a mirrored object (a negative
// scale) shows its outside as "back" faces whose normals are right already, so the normal is asked too.
void FaceTheViewer(inout StandardVertexOutput input, bool front, float3 V)
{
#if HAS_NORMAL_ATTRIBUTE
    if (!front && dot(input.normal, V) < 0.0)
    {
        input.normal = -input.normal;
#if HAS_TANGENT_ATTRIBUTE
        input.tangent.w = -input.tangent.w;
#endif
    }
#endif
}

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
    uv = FlipbookCoord(uv);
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
    const float3 packed = SamplePackedMap(uv);          // occlusion, roughness, metallic
    ao             *= packed.x;
    roughnessValue *= packed.y;
    metallicValue  *= packed.z;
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

    // ---------------- the material's graph has the last word ----------------
#if HAS_MATERIAL_GRAPH
    {
        GraphInput g;
        g.uv = uv;
        g.time = Time;
        g.worldPos = input.worldPos.xyz;
        g.normal = N;
        g.view = V;
#if HAS_VERTEX_COLOR_ATTRIBUTE
        g.vertexColor = input.color;
#else
        g.vertexColor = float4(1.0, 1.0, 1.0, 1.0);
#endif
        g.baseColor = baseColor.rgb;
        g.glow = emissiveValue;
        g.opacity = baseColor.a * opacity;
        g.roughness = roughnessValue;
        g.metallic = metallicValue;
        GraphOutput o;
        o.baseColor = g.baseColor;
        o.glow = g.glow;
        o.opacity = g.opacity;
        o.roughness = g.roughness;
        o.metallic = g.metallic;
        o.normal = g.normal;
        MaterialGraph(g, o);
        baseColor = float4(max(o.baseColor, 0.0), 1.0);
        opacity = saturate(o.opacity);
        emissiveValue = max(o.glow, 0.0);
        roughnessValue = o.roughness;
        metallicValue = o.metallic;
        N = dot(o.normal, o.normal) > 0.000001 ? normalize(o.normal) : N;
    }
#endif

    // ---------------- result ----------------
    s.baseColor = baseColor.rgb;
    s.alpha     = baseColor.a * opacity;
#if FADES_WHOLE
    s.alpha = alpha;                                    // (what its pictures say about alpha meant nothing while it was solid, and does not now)
#elif FADES_CUTOUT
    s.alpha = s.alpha >= 0.5 * alpha ? alpha : 0.0;     // the holes it had, and the rest as one
#endif
    s.normal    = N;
    s.metallic  = saturate(metallicValue);
    s.roughness = clamp(roughnessValue, MIN_ROUGHNESS, 1.0);       // a perfectly smooth surface breaks the specular lobe
    s.occlusion = lerp(1.0, saturate(ao), occlusionStrength);
    s.emissive  = emissiveValue;
    MaterialLayers(s);
#if IS_GLASS
    s.transmission = saturate(transmission) * (1.0 - s.metallic);
#if HAS_TRANSMISSION_MAP && HAS_TEXCOORDS_ATTRIBUTE
    s.transmission *= transmissionTexture.Sample(standardSampler, uv * textureScale + textureOffset).r;
#endif
    // the smoothest there is blurs nothing; what bends little blurs little (three.js, and the glTF renderers after it)
    s.blur = (s.roughness - MIN_ROUGHNESS) / (1.0 - MIN_ROUGHNESS) * saturate(refractionIndex * 2.0 - 2.0);
#endif
    return s;
}

#if IS_GLASS
#include "behind.hlsli"

// The light that comes through glass: what is behind it where the bent view ray comes out, coloured by the way through it. As glTF's
// KHR_materials_transmission and _volume mean it: the ray is bent once, going in, and goes as far as the glass is thick.
// Without the fog that is before the glass.
float3 LightThroughGlass(Surface s, StandardVertexOutput input, float3 V)
{
    const float2 size = BehindSize();
    const float thick = max(thickness * input.glassScale, 0.0);
    const float3 inside = refract(-TowardsEye(V), s.normal, 1.0 / max(refractionIndex, 1.0));
    float3 light;
    [branch]
    if (size.x < 1.0)                                   // no picture: the sky, for want of anything better
        light = ApplyFog(EvaluateEnvironmentLight(input.worldPos.xyz, s.normal, inside, s.roughness).specular, -input.viewDir);
    else
    {
        const float2 here = input.position.xy / size;
        float2 uv = here;
        [branch]
        if (thick > 0.0)
        {
            uv = BentTo(input.worldPos.xyz + inside * thick, here);
            // what stands before the glass is not seen through it
            if (SolidDepthAt(uv, size) < mul(float4(input.worldPos.xyz, 1.0), View).z)
                uv = here;
        }
        light = BehindAt(uv, size, s.blur);
    }
    light -= FogBefore(-input.viewDir);
    if (absorbDistance > 0.0 && thick > 0.0)
        light *= pow(max(absorbColor.rgb, 0.0001), thick / absorbDistance);
    return light;
}
#endif

// ==========================================================================================================
// Lighting: ambient + every directional / local light + image-based lighting + emissive.
// Returns LINEAR HDR colour, exactly what the shader writes: tone mapping and the display encoding are the last pass's job (Tonemap.ps.hlsl).
// ==========================================================================================================
// 'ambient': the part of it that ambient occlusion takes away where the sky is hidden (AmbientOcclusionPass): the light from all around, a
// smooth surface's reflection of it only as far as SpecularOcclusion says.
float3 ShadeSurface(Surface s, StandardVertexOutput input, float3 V, out float3 ambient)
{
    const float3 N = s.normal;
#if HAS_NORMAL_ATTRIBUTE
    const float3 Ng = normalize(input.normal);          // the geometry's normal, before any normal map
#else
    const float3 Ng = N;
#endif
    const float4 arriving = DirectionalLightsArriving(N, Ng, any(s.through > 0.0), ShadowNoise(input.position), input.worldPos.xyz);   // first: see there

    s.roughness = SpecularAntiAliasing(s.roughness, N);       // a bumpy normal far away shades as its average, without sparkle

    // dielectrics reflect ~4% at normal incidence, metals reflect their colour; metals have no diffuse (energy conservation)
    const float3 F0   = lerp((0.04 * s.specular).xxx, s.baseColor, s.metallic);
    const float3 body = s.baseColor * ((1.0 - s.metallic) * (1.0 - s.transmission));      // (glass scatters back only what does not go through)
    // What a thin surface lets through comes on top: its colour (a photo, a measurement) is what it sends BACK. The two together are never
    // more than all of the light.
    const float3 through = min(body * s.through, 1.0 - saturate(body));
    const float3 albedo  = body;

    LitSurface lit = MakeLitSurface(N, V, albedo, s.roughness, F0);
    lit.through = through;
    lit.coat = s.coat;
    lit.coatRoughness = s.coatRoughness;
    const float NdotV = lit.NdotV;

    // ---------------- the environment (ibl.hlsli): the scene's sky, or a flat ambient colour ----------------
    // Energy accounting (EnvBake::ShadeEnvironment is the tested CPU copy): diffuse gets what the surface did NOT reflect, specular gets
    // what it did plus the energy a rough surface loses to multiple scattering, so no material returns more light than it receives.
    lit.geometric = Ng;
    const float3 R = DominantDirection(N, reflect(-V, N), s.roughness);

    const EnvironmentLight sky = EvaluateEnvironmentLight(input.worldPos.xyz, N, R, s.roughness);
    const float2 envAB = EnvBrdf(NdotV, s.roughness);
    const float mirrored = SpecularOcclusion(NdotV, s.occlusion, s.roughness), horizon = HorizonOcclusion(R, Ng);
    float3 color = ShadeEnvironment(sky, albedo, F0, envAB, s.occlusion, mirrored, horizon);
    const float dims = saturate(2.0 * (1.0 - SpecularOcclusion(NdotV, 0.5, s.roughness)));       // half hidden: how much of the half it loses
    float3 hidden = ShadeEnvironment(sky, albedo, F0, envAB, s.occlusion, mirrored * dims, horizon);

    [branch]
    if (any(through > 0.0))                             // the sky on the other side
    {
        const float3 behind = EvaluateEnvironmentLight(input.worldPos.xyz, -N, -N, 1.0).diffuse * through * s.occlusion;
        color += behind;
        hidden += behind;
    }
    float3 glass = s.transmission * saturate(s.baseColor) * (1.0 - ReflectedShare(F0, envAB));       // what goes through it
    [branch]
    if (s.coat > 0.0)                                   // the varnish mirrors the sky once more, and lets the rest through
    {
        const float NcV = max(dot(Ng, V), 0.001);
        const float share = ReflectedShare(float3(0.04, 0.04, 0.04), EnvBrdf(NcV, s.coatRoughness)).x * s.coat;
        const float3 Rc = DominantDirection(Ng, reflect(-V, Ng), s.coatRoughness);
        color = color * (1.0 - share) + EvaluateEnvironmentLight(input.worldPos.xyz, Ng, Rc, s.coatRoughness).specular * (share * SpecularOcclusion(NcV, s.occlusion, s.coatRoughness));
        hidden *= 1.0 - share;
        glass *= 1.0 - share;
    }
    ambient = ThroughFog(hidden, -input.viewDir);

    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
        color += CalculateDirectionalLight(directionalLights[i], lit, arriving[i]);

    color += ShadeLocalLights(input.position, input.worldPos.xyz, lit);

    color += s.emissive;

#if IS_GLASS
    return ApplyFog(color, -input.viewDir) + glass * LightThroughGlass(s, input, V);
#else
    return ApplyFog(color, -input.viewDir);
#endif
}

#endif // SURFACE_HLSLI
