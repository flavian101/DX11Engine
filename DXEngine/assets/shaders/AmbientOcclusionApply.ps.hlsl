// AmbientOcclusionApply.ps.hlsl: takes the light that does not arrive out of the picture (AmbientOcclusionPass, step 4, full size, ADDED to the
// scene: the result is negative). Only the light from all around, which the opaque things wrote besides their colour: a lamp or the sun that
// shines into a corner lights it (SV_Target1 of the surface shaders).
#include "ambientocclusion.hlsli"

Texture2D<float2> occlusion : register(t57);
Texture2D<float4> ambientLight : register(t58);

float4 main(float4 position : SV_POSITION) : SV_Target
{
    const int2 pixel = int2(position.xy);
    const float3 light = ambientLight.Load(int3(pixel, 0)).rgb;
    const float z = Metres(sceneDepth.Load(int3(pixel, 0)));
    if (z >= kNothing || !any(light > 0.0)) discard;

    // of the four half size pixels around: those of the same surface
    const float2 at = (float2(pixel) - pick) * 0.5;
    const int2 base = int2(floor(at)), last = int2(halfSize) - 1;
    const float2 f = at - float2(base);
    float sum = 0.0, weights = 0.0, nearest = 1e9;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        const int2 o = int2(i & 1, i >> 1);
        const float2 there = occlusion.Load(int3(clamp(base + o, 0, last), 0));
        const float2 share = lerp(1.0 - f, f, float2(o));
        const float off = abs(there.y - z);
        const float w = (share.x * share.y + 0.01) / (off / z + 0.002);
        sum += there.x * w;
        weights += w;
        nearest = min(nearest, off);
    }
    // none of them on it (something thinner than two pixels): what they know is about something else
    const float known = saturate(2.0 - nearest / (0.25 * radius + 0.02 * z));
    const float visible = clamp(1.0 - sum / weights * known, 0.03, 1.0);
    return float4(-light * (1.0 - pow(visible, strength)), 0.0);
}
