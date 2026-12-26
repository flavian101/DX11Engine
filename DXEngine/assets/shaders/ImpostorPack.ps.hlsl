// ImpostorPack.ps.hlsl: colour and shape. Both are multiplied by how much of the pixel is covered, so that nothing of the emptiness around a leaf
// gets into its colour, here or in the smaller mips.
#include "impostorpack.hlsli"

struct PackOutput { float4 colour : SV_Target0; float4 shape : SV_Target1; };

PackOutput main(float4 position : SV_Position)
{
    const int2 first = int2(position.xy - packOrigin) * 4;             // (4 = ImpostorMath::kOversample)
    PackOutput o;
    o.colour = o.shape = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (int y = 0; y < 4; ++y)
    [unroll] for (int x = 0; x < 4; ++x)
    {
        const int3 at = int3(first + int2(x, y), 0);
        const float4 colour = bakedColour.Load(at);
        o.colour += float4(colour.rgb * colour.a, colour.a);
        o.shape += bakedShape.Load(at) * colour.a;
    }
    o.colour /= 16.0;
    o.shape /= 16.0;
    return o;
}
