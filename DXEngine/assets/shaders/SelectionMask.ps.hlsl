// SelectionMask.ps.hlsl: SelectionOutlinePass draws the meshes of highlighted entities with their own vertex shader and this pixel
// shader, into an RGBA8 mask: r = in front (the depth tested draw), g = covered at all, b = the style / 3. It reads only SV_POSITION,
// the first output of every mesh vertex shader, so it links with all of them.

// Mirrors HighlightMaskConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer MaskData : register(b6)
{
    float maskVisible;
    float maskStyle;
    float2 maskPadding;
};

float4 main(float4 position : SV_POSITION) : SV_Target
{
    return float4(maskVisible, 1.0, maskStyle, 1.0);
}
