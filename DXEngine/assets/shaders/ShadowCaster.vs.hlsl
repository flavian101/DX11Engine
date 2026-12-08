// ShadowCaster.vs.hlsl
//
// The ONLY shader of the shadow pass: a depth-only vertex shader (there is no pixel shader).
//
// It reuses the bindings the normal vertex shaders use, so the renderer does not need a second set of uploads:
//   b0 TransformBuffer : ViewProjection (once per shadow view)
//   b9 DrawBuffer      : InstanceBase
//   t41 Instances      : the world matrix of every caster of the shadow pass (ShadowFrame::instances)
//   b1 BoneMatrices    : skinning palette
// The shadow pass puts the LIGHT's view*projection matrix in ViewProjection, so
//   clip = (local * world) * lightViewProj
// for static AND skinned meshes (a skinned mesh's world is its Animator entity's: the bones map it into the skeleton's
// root space), so both vertex paths below land in the light's clip space with the same transform.
// One draw may draw many casters (instances) that share the mesh: SV_InstanceID picks the matrix.
//
// Defines (from ShaderCache::GetShadowCasterShader):
//   HAS_SKINNING_ATTRIBUTES  the mesh has bone indices/weights
//   SHADOW_ALPHA_TEST        the caster is a CUT-OUT (RenderState::alphaTest): ShadowCaster.ps.hlsl discards the holes of its picture
//   HAS_TEXCOORDS_ATTRIBUTE  (cut-out only) the picture is read, so the UV is passed on (raw: the pixel shader applies the
//                            material's scale and offset, like the colour pass does)

#include "common.hlsli"

#ifndef SHADOW_ALPHA_TEST
#define SHADOW_ALPHA_TEST 0
#endif
#define SHADOW_PASSES_UV (SHADOW_ALPHA_TEST && HAS_TEXCOORDS_ATTRIBUTE)

struct ShadowVSInput
{
    float3 position : POSITION;
    uint   instanceId : SV_InstanceID;
#if HAS_SKINNING_ATTRIBUTES
    uint4  blendIndices : BLENDINDICES;
    float4 blendWeights : BLENDWEIGHT;
#endif
#if SHADOW_PASSES_UV
    float2 texCoord : TEXCOORD0;
#endif
};

// Without SHADOW_ALPHA_TEST this is just the position, as before.
struct ShadowVSOutput
{
    float4 position : SV_POSITION;
#if SHADOW_PASSES_UV
    float2 texCoord : TEXCOORD0;
#endif
};

ShadowVSOutput main(ShadowVSInput input)
{
    ShadowVSOutput output;
#if SHADOW_PASSES_UV
    output.texCoord = input.texCoord;
#endif
    float4 localPos = float4(input.position, 1.0f);
    const float4x4 world = LoadWorldMatrix(input.instanceId);

#if HAS_SKINNING_ATTRIBUTES
    // EXACTLY the blend StandardVertexShader does (weights re-normalised, bone index validated), or a shadow would
    // not line up with the mesh it belongs to.
    float4 skinnedPos = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float totalWeight = input.blendWeights.x + input.blendWeights.y + input.blendWeights.z + input.blendWeights.w;
    float4 weights = input.blendWeights;
    if (totalWeight > 0.0001f)
        weights /= totalWeight;

    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        if (weights[i] > 0.0001f)
        {
            uint boneIndex = input.blendIndices[i];
            if (boneIndex < 128)
                skinnedPos += weights[i] * mul(localPos, BoneMatrices[boneIndex]);
        }
    }
    output.position = mul(mul(skinnedPos, world), ViewProjection);
#else
    output.position = mul(mul(localPos, world), ViewProjection);
#endif
    return output;
}
