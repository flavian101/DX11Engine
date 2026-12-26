// WaterWaves.vs.hlsl: a lake or a sea with waves that have a height (WaterWavesComponent). One small grid, the patch (33 x 33 points at (gx, 0, gz)),
// is drawn once for each node the CPU chose (scene/water/WaveGrid.cpp): small ones near the eye, large ones far away. This shader puts each
// point on the still water, slides it onto the coarser grid towards the end of its node's range (WaveGrid::PointAt: both sides of a join
// come to the same place, so there is no gap), and lets the waves carry it.
//
// The node is in the instance's first row: (its first column, its first row, its level).

#include "common.hlsli"
#include "waterwaves.hlsli"

struct WaveVertexInput
{
    float3 position : POSITION;
    uint   instanceId : SV_InstanceID;
};

WaveVertexOutput main(WaveVertexInput input)
{
    const float3 node = Instances[InstanceBase + input.instanceId].row0.xyz;
    float2 cr = min(node.xy + input.position.xz * exp2(node.z), waveLast);

    const uint levels = (uint)waveLevels;
    float distance = 0.0;
    [loop]
    for (uint level = (uint)node.z; level + 1 < levels; ++level)
    {
        const float2 xz = waveCorner + cr * waveSpacing;
        const float range = waveFirstRange * exp2((float)level), start = range * 0.85, end = range * 0.99;      // WaveGrid::kSlides, kSlid
        const float slid = saturate((length(float3(xz.x, waveLevel, xz.y) - waveEye) - start) / (end - start));
        if (slid <= 0.0)
            break;
        const float big = exp2((float)level + 1.0);
        cr = min(cr - (cr - big * floor(cr / big)) * slid, waveLast);
        if (slid < 1.0)
            break;
    }

    WaveVertexOutput output;
    const float2 rest = waveCorner + cr * waveSpacing;
    const float depth = WaterDepthAt(rest);
    const float3 still = float3(rest.x, waveLevel, rest.y);
    output.worldPos = float4(still + WaveDisplace(rest, depth, length(still - waveEye)), 1.0);
    output.position = mul(output.worldPos, ViewProjection);
    output.viewDir = CameraPosition - output.worldPos.xyz;
    output.rest = float3(rest, depth);
    const float away = length(output.viewDir);
    output.shown = WaveShown(4, depth, away);
    WaveSum sum = (WaveSum)0;
    WaveAdd(sum, 0, rest, WaveShown(0, depth, away));
    output.squeeze = sum.squeeze;
    output.sum = float4(sum.rise, sum.height, sum.passed);
    return output;
}
