// tonemap.hlsli
//
// HDR scene light -> what a monitor can show. Used by exactly one shader: Tonemap.ps.hlsl, the last pass of every picture.
// Every lit, unlit and sky shader now writes LINEAR HDR (values above 1.0 are fine: a bright sun, a lamp) into a
// floating point scene target, so blending and anything that follows (bloom, reflections) work on real light. This file
// is the ONE place that squeezes it into [0, 1] and encodes it for the display.
//
// The curves are mirrored by plain C++ in renderer/Core/ToneMapping.h, which tonemap_tests checks (and the tests check
// that the numbers below are the enumerators' values). Change a curve here => change it there.
//
// LINEAR WORKFLOW (see the note in common.hlsli): everything the lighting maths touches is linear light, the display
// encoding is applied once, here, at the very end.

#ifndef TONEMAP_HLSLI
#define TONEMAP_HLSLI

// = ToneMapper in renderer/Core/ToneMapping.h
#define TONEMAP_LINEAR       0
#define TONEMAP_REINHARD     1
#define TONEMAP_ACES_FILMIC  2
#define TONEMAP_ACES_FITTED  3
#define TONEMAP_UNCHARTED2   4
#define TONEMAP_AGX          5
#define TONEMAP_PBR_NEUTRAL  6

// ---------------------------------------------------------------- the curves (input: linear light after exposure)

float3 ToneMapReinhard(float3 c)
{
    return c / (1.0 + c);
}

// Narkowicz, "ACES Filmic Tone Mapping Curve": five constants, per channel.
float3 ToneMapACESFilmic(float3 x)
{
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

// Stephen Hill's fit of the real ACES RRT + ODT (BakingLab, ACES.hlsl). The input matrix takes sRGB into the ACES working
// space (with the RRT's saturation tweak), the fit is the curve, the output matrix goes back to sRGB. Because it mixes the
// channels, a very bright saturated colour rolls off toward white instead of keeping its hue (as a real film print does).
static const float3x3 ACESInputMat =
{
    { 0.59719, 0.35458, 0.04823 },
    { 0.07600, 0.90834, 0.01566 },
    { 0.02840, 0.13383, 0.83777 }
};
static const float3x3 ACESOutputMat =
{
    {  1.60475, -0.53108, -0.07367 },
    { -0.10208,  1.10813, -0.00605 },
    { -0.00327, -0.07276,  1.07602 }
};

float3 RRTAndODTFit(float3 v)
{
    const float3 a = v * (v + 0.0245786) - 0.000090537;
    const float3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

float3 ToneMapACESFitted(float3 c)
{
    c = mul(ACESInputMat, c);
    c = RRTAndODTFit(c);
    c = mul(ACESOutputMat, c);
    return saturate(c);
}

// John Hable, "Uncharted 2: HDR Lighting" (GDC 2010).
float3 HablePartial(float3 x)
{
    const float A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, F = 0.30;
    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

float3 ToneMapUncharted2(float3 c)
{
    const float exposureBias = 2.0;
    const float whiteScale = 1.0 / HablePartial(float3(11.2, 11.2, 11.2)).x;
    return saturate(HablePartial(c * exposureBias) * whiteScale);
}

// Troy Sobotka's AgX (Blender 4), Benjamin Wrensch's polynomial fit of the curve. HLSL matrices are written as rows and used as
// mul(matrix, colour), so these are the transposes of the GLSL mat3 literals of the published code (which are columns).
static const float3x3 AgxInsetMat =
{
    { 0.842479062253094,  0.0784335999999992, 0.0792237451477643 },
    { 0.0423282422610123, 0.878468636469772,  0.0791661274605434 },
    { 0.0423756549057051, 0.0784336,          0.879142973793104  }
};
static const float3x3 AgxOutsetMat =
{
    {  1.19687900512017,   -0.0980208811401368, -0.0990297440797205 },
    { -0.0528968517574562,  1.15190312990417,   -0.0989611768448433 },
    { -0.0529716355144438, -0.0980434501171241,  1.15107367264116   }
};

float3 AgxCurve(float3 x)
{
    const float3 x2 = x * x, x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 ToneMapAgX(float3 c)
{
    const float minEv = -12.47393, maxEv = 4.026069;
    c = mul(AgxInsetMat, c);
    c = saturate((log2(max(c, 1e-10)) - minEv) / (maxEv - minEv));
    c = mul(AgxOutsetMat, AgxCurve(c));
    return pow(saturate(c), 2.2);         // the curve's result is display encoded: back to linear (ApplyGamma encodes it again)
}

// Khronos PBR Neutral (2024): colours stay as authored until the highlights, which compress toward white.
float3 ToneMapPbrNeutral(float3 c)
{
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;
    const float x = min(c.r, min(c.g, c.b));
    const float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    c -= offset;
    const float peak = max(c.r, max(c.g, c.b));
    if (peak < startCompression)
        return saturate(c);
    const float d = 1.0 - startCompression;
    const float newPeak = 1.0 - d * d / (peak + d - startCompression);
    c *= newPeak / peak;
    const float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return saturate(lerp(c, newPeak.xxx, g));
}

// 'mapper' is a TONEMAP_* value (it comes from the constant buffer: switching the curve costs no shader recompile).
float3 ToneMap(uint mapper, float3 c)
{
    switch (mapper)
    {
    case TONEMAP_REINHARD:    return ToneMapReinhard(c);
    case TONEMAP_ACES_FILMIC: return ToneMapACESFilmic(c);
    case TONEMAP_ACES_FITTED: return ToneMapACESFitted(c);
    case TONEMAP_UNCHARTED2:  return ToneMapUncharted2(c);
    case TONEMAP_AGX:         return ToneMapAgX(c);
    case TONEMAP_PBR_NEUTRAL: return ToneMapPbrNeutral(c);
    default:                  return saturate(c);          // TONEMAP_LINEAR
    }
}

// ---------------------------------------------------------------- display encoding

// The exact sRGB transfer function (the inverse of what the GPU does when it samples an RGBA8_SRGB texture).
float3 LinearToSRGB(float3 c)
{
    c = saturate(c);
    const float3 low  = c * 12.92;
    const float3 high = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return float3(c.r <= 0.0031308 ? low.r : high.r,
                  c.g <= 0.0031308 ? low.g : high.g,
                  c.b <= 0.0031308 ? low.b : high.b);
}

// gamma == 2.2 is NEUTRAL and gives the exact sRGB curve, so a texture drawn with the Linear mapper comes out bit for bit
// as it was in the file; any other value bends the curve (a brightness knob: higher = brighter midtones).
float3 ApplyGamma(float3 color, float gamma)
{
    const float3 encoded = LinearToSRGB(color);
    return gamma == 2.2 ? encoded : pow(encoded, 2.2 / gamma);       // (x to the power of 1 is not quite x on a GPU)
}

#endif // TONEMAP_HLSLI
