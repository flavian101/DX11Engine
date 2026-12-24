// probefilter.hlsli: what the two shaders that turn a Reflection probe's pictures into light share (ReflectionProbeSystem::Blur).

#ifndef PROBEFILTER_HLSLI
#define PROBEFILTER_HLSLI

TextureCube  taken       : register(t40);       // the six pictures, with their mips
SamplerState linearClamp : register(s2);

// MIRRORS ProbeFilterConstants
cbuffer ProbeFilterData : register(b6)
{
    float filterFace;            // the side of the cube that is drawn: +X -X +Y -Y +Z -Z
    float filterRoughness;       // perceptual
    float filterSize;            // of the picture drawn, texels
    float filterSourceSize;      // of the largest mip of 'taken'
};

static const float kPi = 3.14159265;

// The way a texel of a cube's side looks, uv from its top left. Not unit length. (EnvBake::FaceTexelDirection)
float3 CubeDirection(int face, float2 uv)
{
    const float2 c = uv * 2.0 - 1.0;
    switch (face)
    {
    case 0:  return float3(1.0, -c.y, -c.x);
    case 1:  return float3(-1.0, -c.y, c.x);
    case 2:  return float3(c.x, 1.0, c.y);
    case 3:  return float3(c.x, -1.0, -c.y);
    case 4:  return float3(c.x, -c.y, 1.0);
    default: return float3(-c.x, -c.y, -1.0);
    }
}

// some shader's accident must not spread over a whole room
float3 Sane(float3 light)
{
    return (any(isnan(light)) || any(isinf(light))) ? float3(0.0, 0.0, 0.0) : clamp(light, 0.0, 60000.0);
}

#endif
