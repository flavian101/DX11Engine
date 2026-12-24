// AmbientOcclusionBlur.ps.hlsl: averages the 4 x 4 pattern of AmbientOcclusion.ps.hlsl (AmbientOcclusionPass, step 3, half size), over pixels of
// the same surface only: those as far away as its slope says.
#include "ambientocclusion.hlsli"

Texture2D<float2> occlusion : register(t57);

float2 main(float4 position : SV_POSITION) : SV_Target
{
    const int2 pixel = int2(position.xy), last = int2(halfSize) - 1;
    const float2 here = occlusion.Load(int3(pixel, 0));
    const float z = here.y;
    if (z >= kFar) return here;

    float values[25], depths[25];
    [unroll] for (int i = 0; i < 25; ++i)
    {
        const float2 o = occlusion.Load(int3(clamp(pixel + int2(i % 5, i / 5) - 2, 0, last), 0));
        values[i] = o.x;
        depths[i] = o.y;
    }
    const float right = depths[13] - z, left = z - depths[11], down = depths[17] - z, up = z - depths[7];
    const float2 slope = float2(abs(right) < abs(left) ? right : left, abs(down) < abs(up) ? down : up);
    const float tolerance = 0.1 * radius + 0.01 * z;

    float sum = 0.0, weights = 0.0;
    [unroll] for (int k = 0; k < 25; ++k)
    {
        const int2 off = int2(k % 5, k / 5) - 2;
        const float w = (abs(off.x) == 2 ? 0.5 : 1.0) * (abs(off.y) == 2 ? 0.5 : 1.0)       // exactly one 4 x 4 pattern, centred
                      * saturate(1.0 - abs(depths[k] - z - dot(slope, float2(off))) / tolerance);
        sum += values[k] * w;
        weights += w;
    }
    return float2(weights > 0.0 ? sum / weights : here.x, z);
}
