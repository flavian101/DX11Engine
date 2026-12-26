// Lit.ps.hlsl: the surface shader for every material that is lit by the scene's lights (opaque, cut-out or blended: the
// BLEND STATE is not decided here, it is part of the material's render state).
//
// All the work is in surface.hlsli: EvaluateSurface() reads the material, ShadeSurface() lights it.

#include "common.hlsli"
#include "surface.hlsli"

SceneOutput main(StandardVertexOutput input, bool front : SV_IsFrontFace)
{
#if GIVES_WAY
    clip(HandoverNoise(input.position) - input.gone);
#endif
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
    float3 color = ShadeSurface(surface, input, V, ambient);
#if IS_GLASS
    // it replaces the pixel (it has read what is behind it). One that is blended as well is only partly there.
#if IS_BLENDED
    const float2 size = BehindSize();
    if (size.x >= 1.0)
        color = lerp(BehindAt(input.position.xy / size, size, 0.0), color, saturate(surface.alpha));
#endif
    return Shaded(float4(color, 1.0), ambient);
#else
    return Shaded(float4(color, surface.alpha), ambient);
#endif
}
