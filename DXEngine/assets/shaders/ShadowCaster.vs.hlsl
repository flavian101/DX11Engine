// ShadowCaster.vs.hlsl
//
// The ONLY shader of the shadow pass: a depth-only vertex shader (there is no pixel shader). With MOTION_VECTORS it is also MotionPass's: an
// object that moved, drawn from the camera, with where each vertex was in the picture before.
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
//   SHADOW_GRAPH             (cut-out only) a material graph makes the holes: it may ask where in the world a point is
//   MOTION_VECTORS           (ShaderCache::GetMotionShader) the object is TWO instances: where it is, then where it was; and it has a second
//                            pose. ShadowCaster.ps.hlsl writes how far each pixel went.

#include "common.hlsli"

#ifndef SHADOW_ALPHA_TEST
#define SHADOW_ALPHA_TEST 0
#endif
#ifndef MOTION_VECTORS
#define MOTION_VECTORS 0
#endif
#ifndef SHADOW_GRAPH
#define SHADOW_GRAPH 0
#endif
#define SHADOW_PASSES_UV (SHADOW_ALPHA_TEST && HAS_TEXCOORDS_ATTRIBUTE)

#if MOTION_VECTORS
// Mirrors MotionConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process). Neither matrix is jittered; ViewProjection (b0) is.
cbuffer MotionData : register(b6)
{
    float4x4 CurrentViewProjection;
    float4x4 PreviousViewProjection;
};
#if HAS_SKINNING_ATTRIBUTES
cbuffer PreviousBoneMatrices : register(b12)
{
    float4x4 PreviousBones[128];
};
#endif
#endif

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
#if SHADOW_GRAPH
    float3 worldPos : TEXCOORD3;
#endif
#if MOTION_VECTORS
    float4 now : TEXCOORD1;
    float4 before : TEXCOORD2;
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
#if MOTION_VECTORS
    float4 skinnedBefore = float4(0.0f, 0.0f, 0.0f, 0.0f);
#endif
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
            {
                skinnedPos += weights[i] * mul(localPos, BoneMatrices[boneIndex]);
#if MOTION_VECTORS
                skinnedBefore += weights[i] * mul(localPos, PreviousBones[boneIndex]);
#endif
            }
        }
    }
    output.position = mul(mul(skinnedPos, world), ViewProjection);
#if SHADOW_GRAPH
    output.worldPos = mul(skinnedPos, world).xyz;
#endif
#else
    const float4 skinnedPos = localPos;
#if MOTION_VECTORS
    const float4 skinnedBefore = localPos;
#endif
    output.position = mul(mul(localPos, world), ViewProjection);
#if SHADOW_GRAPH
    output.worldPos = mul(localPos, world).xyz;
#endif
#endif
#if MOTION_VECTORS
    output.now = mul(mul(skinnedPos, world), CurrentViewProjection);
    output.before = mul(mul(skinnedBefore, LoadWorldMatrix(input.instanceId + 1)), PreviousViewProjection);
#endif
    return output;
}
