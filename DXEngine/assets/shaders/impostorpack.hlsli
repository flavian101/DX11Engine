// impostorpack.hlsli: one view of an impostor, drawn several times too large, averaged into its place on the sheets (ImpostorSystem).

Texture2D<float4> bakedColour  : register(t70);
Texture2D<float4> bakedShape   : register(t71);
Texture2D<float4> bakedSurface : register(t72);

// Mirrors ImpostorPackConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer ImpostorPackData : register(b6)
{
    float2 packOrigin;                 // the view's corner on the sheet, pixels
    float2 packPadding;
    float4 packSurface;                // roughness, metallic ... where there is nothing: what the thing has on average
};
