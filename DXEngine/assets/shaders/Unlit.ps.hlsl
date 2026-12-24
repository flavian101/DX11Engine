// Unlit.ps.hlsl: colour x texture (+ emission), no lights. Writes linear HDR light like every other shader; the tone-mapping
// pass encodes it. With the Linear tone mapper (and neutral gamma and exposure) an unlit texture comes out exactly as it is
// in the file; a filmic curve treats it like everything else in the picture (that is what makes them consistent, I-16).

#include "common.hlsli"
#include "surface.hlsli"

SceneOutput main(StandardVertexOutput input)
{
    const Surface surface = EvaluateSurface(input, normalize(input.viewDir));

#if ENABLE_ALPHA_TEST
    clip(surface.alpha - ALPHA_TEST_THRESHOLD);
#endif

    return Unshaded(float4(ApplyFog(surface.baseColor + surface.emissive, -input.viewDir), surface.alpha));
}
