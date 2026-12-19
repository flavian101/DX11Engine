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
// Or, for the GPU terrain's patch with holes (TerrainPatch.vs.hlsl): TERRAIN_PATCH, TERRAIN_PATCH_HOLES, and only the holes are discarded.

#include "common.hlsli"

struct ShadowPSInput
{
    float4 position : SV_POSITION;
#if TERRAIN_PATCH_HOLES
    float2 terrainCell : TERRAINCELL;
#endif
#if HAS_TEXCOORDS_ATTRIBUTE
    float2 texCoord : TEXCOORD0;
#endif
};

void main(ShadowPSInput input)
{
#if TERRAIN_PATCH_HOLES
    if (IsTerrainHole(input.terrainCell)) discard;
#else
    float a = diffuseColor.a * alpha;
#if HAS_TEXCOORDS_ATTRIBUTE
    a *= SampleDiffuseTexture(input.texCoord).a;      // 1 when the material has no diffuse picture
    a *= SampleOpacityMap(input.texCoord);             // 1 when it has no opacity map
#endif
    clip(a - ALPHA_TEST_THRESHOLD);
#endif
}
