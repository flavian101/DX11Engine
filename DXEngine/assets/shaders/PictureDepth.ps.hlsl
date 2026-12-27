// PictureDepth.ps.hlsl: the scene's depth for every pixel of a picture that is larger (PictureDepthPass), to draw an editor's lines and outlines
// against. The FARTHEST of the four pixels around: what lies on a surface must not sink into it where the surface is seen at a slant.

Texture2D<float> sceneDepth : register(t43);

// Mirrors PictureDepthConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer PictureDepthData : register(b6)
{
    float2 toScene;            // the scene's size / the picture's
    float2 moved;              // the jitter in the scene's pixels: it was drawn this far off
};

float main(float4 position : SV_POSITION) : SV_Depth
{
    uint width, height;
    sceneDepth.GetDimensions(width, height);
    const int2 last = int2(width, height) - 1;
    const int2 low = int2(floor(position.xy * toScene + moved - 0.5));
    const float4 d = float4(sceneDepth.Load(int3(clamp(low, 0, last), 0)), sceneDepth.Load(int3(clamp(low + int2(1, 0), 0, last), 0)),
                            sceneDepth.Load(int3(clamp(low + int2(0, 1), 0, last), 0)), sceneDepth.Load(int3(clamp(low + 1, 0, last), 0)));
    return max(max(d.x, d.y), max(d.z, d.w));
}
