// AmbientOcclusionDepth.ps.hlsl: the scene's depth at half the size, as metres from the camera (AmbientOcclusionPass, step 1). One of every
// 2 x 2 pixels, always the same one ('pick'): an average or a nearest one would lie on no surface, and a flat floor would darken itself.
#include "ambientocclusion.hlsli"

float main(float4 position : SV_POSITION) : SV_Target
{
    return Metres(sceneDepth.Load(int3(min(int2(position.xy) * 2 + int2(pick), int2(fullSize) - 1), 0)));
}
