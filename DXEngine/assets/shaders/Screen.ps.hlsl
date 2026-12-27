#include "Screen.hlsli"

Texture2D<float4> picture : register(t40);
SamplerState linearClamp : register(s2);

// How far inside a letter's outline, in pixels of the screen (Font: 128 is on it, 12.8 more is one pixel of the atlas further in)
float Inside(float2 uv, float scale) { return (picture.SampleLevel(linearClamp, uv / atlasSize, 0).r * 255.0f - 128.0f) / 12.8f * scale; }

float4 Shown(ScreenVsOut input)
{
    const ScreenQuad q = ScreenQuads[input.quad];
    if (q.kind > 1.5f)
    {
        if (q.b > 0.0f) return float4(q.colour.rgb, q.colour.a * smoothstep(-q.b, q.b, Inside(input.uv, q.a) + q.edge.a));
        // A small letter has several pixels of the atlas in one of the screen: looked at in more places, or its thin strokes come and go.
        const int n = q.a > 0.6f ? 1 : q.a > 0.3f ? 2 : 4;
        float letter = 0.0f, whole = 0.0f;
        [loop] for (int y = 0; y < n; ++y)
            [loop] for (int x = 0; x < n; ++x)
            {
                const float inside = Inside(input.uv + ((float2(x, y) + 0.5f) / n - 0.5f) / q.a, q.a);
                letter += saturate(inside * n + 0.5f);
                whole += saturate((inside + q.edge.a) * n + 0.5f);
            }
        letter /= n * n;
        whole = q.edge.a > 0.0f ? whole / (n * n) : letter;
        // (the outline is under the letter: where both are, the letter's share of what is there)
        return float4(lerp(q.edge.rgb, q.colour.rgb, whole > 0.0f ? saturate(letter / whole) : 1.0f), q.colour.a * whole);
    }

    float4 colour = q.colour;
    if (q.kind > 0.5f) colour *= picture.Sample(linearClamp, input.uv);
    if (q.a > 0.0f)
    {
        const float2 middle = 0.5f * (q.edge.xy + q.edge.zw), half_ = 0.5f * (q.edge.zw - q.edge.xy);
        const float2 beyond = abs(input.at - middle) - (half_ - q.a);
        const float outside = length(max(beyond, 0.0f)) + min(max(beyond.x, beyond.y), 0.0f) - q.a;
        colour.a *= saturate(0.5f - outside);
    }
    return colour;
}

float4 main(ScreenVsOut input) : SV_Target
{
    const float4 shown = Shown(input);
    return float4(shown.rgb * shown.a, shown.a);         // (premultiplied: the picture stays as solid as it was, whoever shows it goes by its alpha)
}
