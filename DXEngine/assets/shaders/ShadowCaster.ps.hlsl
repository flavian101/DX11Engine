// ShadowCaster.ps.hlsl
//
// The pixel shader of a CUT-OUT caster (a material with RenderState::alphaTest: leaves, grass, fences). It writes no colour: the
// shadow map is depth only. It only DISCARDS the pixels the colour pass discards, so a leaf card casts the shadow of its leaf and
// not of its whole square.
//
// The alpha is the one surface.hlsli makes for the colour pass (diffuseColor.a x alpha x diffuse texture.a x opacity map), tested
// against the same ALPHA_TEST_THRESHOLD (common.hlsli). Not repeated here: the vertex colour's alpha and a parallax-shifted UV,
// which foliage does not use and which would need more vertex data in every shadow draw.
//
// It reuses the colour pass's bindings: b2 MaterialBufferData and the material's textures (Material binding of MeshDrawer),
// sampler s0. Defines (ShaderCache::GetShadowCasterShader), only those that this material has:
//   HAS_TEXCOORDS_ATTRIBUTE, HAS_DIFFUSE_TEXTURE, HAS_OPACITY_MAP
// With SHADOW_GRAPH the material's graph has the last word about the alpha, as in surface.hlsli (its text, MaterialGraphOpacity, stands before this file).
// With MOTION_VECTORS (MotionPass) it also writes how far the pixel went, and then a solid object has it too (no SHADOW_ALPHA_TEST).
// Or, for the GPU terrain's patch with holes (TerrainPatch.vs.hlsl): TERRAIN_PATCH, TERRAIN_PATCH_HOLES, and only the holes are discarded.

#include "common.hlsli"

#ifndef MOTION_VECTORS
#define MOTION_VECTORS 0
#endif
#ifndef SHADOW_ALPHA_TEST
#define SHADOW_ALPHA_TEST 0
#endif

#ifndef SHADOW_GRAPH
#define SHADOW_GRAPH 0
#endif

struct ShadowPSInput
{
    float4 position : SV_POSITION;
#if TERRAIN_PATCH_HOLES
    float2 terrainCell : TERRAINCELL;
#endif
#if HAS_TEXCOORDS_ATTRIBUTE
    float2 texCoord : TEXCOORD0;
#endif
#if SHADOW_GRAPH
    float3 worldPos : TEXCOORD3;
#endif
#if MOTION_VECTORS
    float4 now : TEXCOORD1;
    float4 before : TEXCOORD2;
#endif
};

#if MOTION_VECTORS
float2 main(ShadowPSInput input) : SV_Target
#else
void main(ShadowPSInput input)
#endif
{
#if TERRAIN_PATCH_HOLES
    if (IsTerrainHole(input.terrainCell)) discard;
#elif SHADOW_ALPHA_TEST || !MOTION_VECTORS
    float a = diffuseColor.a * alpha;
#if HAS_TEXCOORDS_ATTRIBUTE
    const float2 uv = FlipbookCoord(input.texCoord);
    a *= SampleDiffuseTexture(uv).a;                   // 1 when the material has no diffuse picture
    a *= SampleOpacityMap(uv);                         // 1 when it has no opacity map
#endif
#if SHADOW_GRAPH
    GraphInput g;
#if HAS_TEXCOORDS_ATTRIBUTE
    g.uv = uv;
    g.baseColor = diffuseColor.rgb * SampleDiffuseTexture(uv).rgb;
#else
    g.uv = float2(0.0, 0.0);
    g.baseColor = diffuseColor.rgb;
#endif
    g.time = Time;
    g.worldPos = input.worldPos;
    g.normal = normalize(cross(ddy(input.worldPos), ddx(input.worldPos)));
    g.view = g.normal;
    g.vertexColor = float4(1.0, 1.0, 1.0, 1.0);
    g.glow = emissiveColor.rgb * emissiveIntensity;
    g.opacity = a;
    g.roughness = roughness;
    g.metallic = metallic;
    a = saturate(MaterialGraphOpacity(g));
#endif
    clip(a - ALPHA_TEST_THRESHOLD);
#endif
#if MOTION_VECTORS
    return (input.before.xy / input.before.w - input.now.xy / input.now.w) * float2(0.5, -0.5);      // in uv: where it was, minus where it is
#endif
}
