// ImpostorBake.ps.hlsl: a thing's material as an impostor's pictures keep it (ShaderFeature::ImpostorBake, ImpostorSystem): what surface.hlsli
// reads from the material, unlit. The normals are in the thing's own space: it is drawn there, not in the world.
#include "common.hlsli"
#include "surface.hlsli"

struct BakeOutput
{
    float4 colour  : SV_Target0;       // a: something is here
    float4 shape   : SV_Target1;       // the normal, and how near it is: 1 the nearest there can be, 0 the furthest
    float4 surface : SV_Target2;       // roughness, metallic, occlusion, light let through
};

BakeOutput main(StandardVertexOutput input, bool front : SV_IsFrontFace)
{
    const float3 V = normalize(input.viewDir);
    FaceTheViewer(input, front, V);
    const Surface s = EvaluateSurface(input, V);
#if ENABLE_ALPHA_TEST
    clip(s.alpha - ALPHA_TEST_THRESHOLD);
#endif
    BakeOutput o;
    o.colour = float4(saturate(s.baseColor), 1.0);
    o.shape = float4(s.normal * 0.5 + 0.5, 1.0 - input.position.z);
    o.surface = float4(s.roughness, s.metallic, s.occlusion, saturate(lightThrough));
    return o;
}
