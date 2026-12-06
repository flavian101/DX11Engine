#include "common.hlsli"

struct SkyboxPixelInput
{
    float4 position : SV_POSITION;
    float3 texCoord : TEXCOORD;
};

float4 main(SkyboxPixelInput input) : SV_Target
{
    // The sky the SCENE has (its environment: the same light that lights the objects), else the cube of this material, else grey.
    // Both lookups are made unconditionally and one is picked: a cube lookup (it needs derivatives) must not sit in a branch.
    float4 skyColor = float4(0.2, 0.2, 0.2, 1.0);
#if HAS_ENVIRONMENT_MAP
    skyColor = environmentTexture.Sample(standardSampler, input.texCoord);
#endif
    const float4 sceneSky = envSky.Sample(standardSampler, input.texCoord);
    skyColor = envMipCount > 0.5 ? sceneSky : skyColor;

    // Modulate with material color (useful for tinting)
    skyColor *= diffuseColor;
    
    // Add emissive contribution (useful for glowing skies)
    skyColor.rgb += emissiveColor.rgb * emissiveIntensity;
    
    // The sky is light like everything else: linear HDR. Exposure and tone mapping are the last pass's job, so a sky above 1.0
    // (a sun) tone maps like the lit surfaces it lights. Its brightness is its own setting: the IBL strength is how much the sky
    // LIGHTS the scene, and turning that down must not turn the sky black.
    return float4(skyColor.rgb * skyIntensity, 1.0); // Skybox is always opaque
}