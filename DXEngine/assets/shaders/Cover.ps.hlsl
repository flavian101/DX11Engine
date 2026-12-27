// Cover.ps.hlsl: a colour, and a picture on it, over the finished picture (CoverPass). Display colours in, display colours out.

cbuffer CoverData : register(b6)         // CoverConstants
{
    float3 colour;
    float  amount;
    float2 viewSize;                     // pixels
    float2 pictureSize;                  // 0 = none
};
Texture2D<float4> picture : register(t40);
SamplerState linearClamp : register(s2);

float4 main(float4 position : SV_POSITION) : SV_Target
{
    float3 shown = colour;
    if (pictureSize.x > 0.0 && pictureSize.y > 0.0)
    {
        // as large as the view holds, in the middle, never stretched
        const float scale = min(viewSize.x / pictureSize.x, viewSize.y / pictureSize.y);
        const float2 uv = (position.xy - 0.5 * viewSize) / (pictureSize * scale) + 0.5;
        if (all(uv >= 0.0) && all(uv <= 1.0))
        {
            const float4 p = picture.SampleLevel(linearClamp, uv, 0);
            shown = lerp(shown, p.rgb, p.a);
        }
    }
    return float4(shown, amount);
}
