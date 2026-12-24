// ambientocclusion.hlsli: what the four shaders of AmbientOcclusionPass share.
#ifndef AMBIENTOCCLUSION_HLSLI
#define AMBIENTOCCLUSION_HLSLI

Texture2D<float> sceneDepth : register(t43);

// Mirrors AmbientOcclusionConstants in renderer/ConstantBufferTypes.h (b6 = CB_Post_Process).
cbuffer AmbientOcclusionData : register(b6)
{
    float4 projection;       // the camera's _33, _34, _43, _44: depth <-> metres, perspective or orthographic
    float2 toView;           // 1 / _11, 1 / _22
    float2 jitter;           // the temporal anti-aliasing's, clip space
    float2 fullSize;
    float2 halfSize;
    float2 pick;             // which of 2 x 2 pixels the half size ones are: 0 or 1
    float  radius;           // metres
    float  strength;
    float  pixelsPerMetre;   // of the half size picture, at w = 1
    float  turn;             // the pattern's rotation (0 .. 1) and shift, another one each picture with temporal anti-aliasing
    float  shift;
    float  occlusionPadding;
};

static const float kNothing = 1e6;       // the sky: farther than any thing
static const float kFar = 60000.0;       // the same where metres are kept in 16 bit floats

float Metres(float depth)
{
    return depth >= 1.0 ? kNothing : (projection.z - depth * projection.w) / (depth * projection.y - projection.x);
}

// The place (camera space: x right, y up, z away) of pixel 'full' of the full size picture, 'z' metres away
float3 Place(float2 full, float z)
{
    const float2 ndc = (full + 0.5) / fullSize * float2(2.0, -2.0) + float2(-1.0, 1.0) - jitter;
    return float3(ndc * toView * (z * projection.y + projection.w), z);
}

#endif // AMBIENTOCCLUSION_HLSLI
