// SelectionOutline.ps.hlsl: the outline around highlighted meshes, laid over the finished picture (alpha blended).
// A pixel outside the mask that has a covered pixel within 'width' gets the outline colour of the strongest style near it: full where
// that neighbour is in front, faint (hiddenAlpha) where it is only behind something. Nothing is drawn over the mesh itself: its own colours
// stay exactly as they are (a tint there gets in the way of judging a material while editing it).

Texture2D<float4> highlightMask : register(t44);

// Mirrors OutlineConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer OutlineData : register(b6)
{
    float4 outlineColours[4];   // by style: [0] unused, Hover, Selected, Primary
    float  outlineWidth;
    float  hiddenAlpha;
    float2 outlinePadding;
};

uint StyleOf(float b) { return (uint)round(saturate(b) * 3.0); }

float4 main(float4 position : SV_POSITION) : SV_Target
{
    uint width, height;
    highlightMask.GetDimensions(width, height);
    const int2 pixel = int2(position.xy);
    const float4 centre = highlightMask.Load(int3(pixel, 0));

    // inside: nothing (the outline around it shows what is selected)
    if (centre.g > 0.5) discard;

    // outside: the strongest style within the radius, and whether any of it there is in front
    const int r = clamp((int)ceil(outlineWidth), 1, 6);
    const float r2 = (outlineWidth + 0.5) * (outlineWidth + 0.5);
    uint best = 0;
    float visible = 0.0;
    float nearest = 1e9;
    [loop] for (int y = -r; y <= r; ++y)
    {
        [loop] for (int x = -r; x <= r; ++x)
        {
            const float d2 = float(x * x + y * y);
            if (d2 > r2) continue;
            const int2 at = pixel + int2(x, y);
            if (any(at < 0) || at.x >= (int)width || at.y >= (int)height) continue;
            const float4 m = highlightMask.Load(int3(at, 0));
            if (m.g < 0.5) continue;
            best = max(best, StyleOf(m.b));
            visible = max(visible, m.r);
            nearest = min(nearest, d2);
        }
    }
    if (best == 0) discard;

    // the hover outline is thinner: only the pixels right next to the mesh
    if (best == 1 && nearest > 2.0) discard;
    // a soft outer edge
    const float edge = saturate(outlineWidth + 1.0 - sqrt(nearest));
    const float alpha = (visible > 0.5 ? 1.0 : hiddenAlpha) * edge;
    return float4(outlineColours[best].rgb, alpha);
}
