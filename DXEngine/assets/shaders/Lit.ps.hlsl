// Lit.ps.hlsl: the surface shader for every material that is lit by the scene's lights (opaque, cut-out or blended: the
// BLEND STATE is not decided here, it is part of the material's render state).
//
// All the work is in surface.hlsli: EvaluateSurface() reads the material, ShadeSurface() lights it.

#include "common.hlsli"
#include "surface.hlsli"

SceneOutput main(StandardVertexOutput input, bool front : SV_IsFrontFace)
{
    const float3 V = normalize(input.viewDir);
    FaceTheViewer(input, front, V);
    const Surface surface = EvaluateSurface(input, V);

#if ENABLE_ALPHA_TEST
    clip(surface.alpha - ALPHA_TEST_THRESHOLD);
#endif

    // Debug view: lights per cluster (Renderer environment: LightCullingMode::ClusterHeatmap)
    if (lightCullingMode == LIGHT_CULLING_HEATMAP)
        return Unshaded(float4(LightHeatmap(input.position), 1.0));

    // linear HDR light: the tone-mapping pass does exposure, the curve and the display encoding
    float3 ambient;
    const float3 color = ShadeSurface(surface, input, V, ambient);
    return Shaded(float4(color, surface.alpha), ambient);
}
