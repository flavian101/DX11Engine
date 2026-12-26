// ImpostorPackSurface.ps.hlsl: roughness and the rest, half as large as the colour.
#include "impostorpack.hlsli"

float4 main(float4 position : SV_Position) : SV_Target
{
    const int2 first = int2(position.xy - packOrigin) * 8;             // (2 * ImpostorMath::kOversample)
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float covered = 0.0;
    [loop] for (int y = 0; y < 8; ++y)
    [loop] for (int x = 0; x < 8; ++x)
    {
        const int3 at = int3(first + int2(x, y), 0);
        const float a = bakedColour.Load(at).a;
        sum += bakedSurface.Load(at) * a;
        covered += a;
    }
    return covered > 0.0 ? sum / covered : packSurface;
}
