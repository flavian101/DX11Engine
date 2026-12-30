#include "common.hlsli"
#include "sky.hlsli"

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

    // A procedural sky: the cube has its smooth colours; sun, moon, stars and clouds are drawn here, as sharp as the picture.
    const float3 dir = normalize(input.texCoord);
    const float pixel = length(fwidth(dir));
    [branch]
    if (envMipCount > 0.5 && skySun.w > 0.5)
        skyColor.rgb = PaintSky(dir, skyColor.rgb, pixel, CameraPosition.xz, Time, input.position.xy);

    // Modulate with material color (useful for tinting)
    skyColor *= diffuseColor;
    
    // Add emissive contribution (useful for glowing skies)
    skyColor.rgb += emissiveColor.rgb * emissiveIntensity;
    
    // The sky is light like everything else: linear HDR. Exposure and tone mapping are the last pass's job, so a sky above 1.0
    // (a sun) tone maps like the lit surfaces it lights. Its brightness is its own setting: the IBL strength is how much the sky
    // LIGHTS the scene, and turning that down must not turn the sky black.
    // the fog lies in front of the sky too (the cube's own position is the direction looked in)
    float3 light = skyColor.rgb * skyIntensity;
    if (fogColor.w > 0.0)
        light = lerp(light, FogLight(dir), FogAmount(dir, FOG_SKY_DISTANCE));
    return float4(light, 1.0); // Skybox is always opaque
}