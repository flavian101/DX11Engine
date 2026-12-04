#pragma once
// ============================================================================
// ToneMapping: which curve turns the scene's HDR light into what a monitor can show, and the plain-C++ copy of each curve.
//
// WHY THERE IS A C++ COPY. The real work happens in the tone-mapping pixel shader (assets/shaders/tonemap.hlsli). A shader
// cannot be unit tested, so every curve exists twice, written the same way, and tonemap_tests checks the C++ one for the
// properties any tone mapper must have (0 stays 0, never gets darker as the light gets brighter, never leaves [0, 1], a
// grey stays grey). The same test checks that the HLSL names the same enumerators with the same numbers, so the two lists
// cannot drift apart. If you change a curve, change both files.
//
// The enumerator values are what the shader receives (cbuffer ToneMapData): the numbers are part of the shader interface.
// ============================================================================
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace DXEngine
{
    enum class ToneMapper : uint32_t
    {
        Linear     = 0,   // no curve: clamp to [0, 1]. Neutral: an unlit texture comes out as it is in the file.
        Reinhard   = 1,   // x / (1 + x), per channel. Soft, never clips, but flat and washed out.
        ACESFilmic = 2,   // Narkowicz's fit of the ACES curve: the "filmic" look (contrast, a toe, a gentle shoulder). The default.
        ACESFitted = 3,   // Stephen Hill's fit of the real ACES RRT + ODT: also mixes the channels, so very bright colours roll off to white.
        Uncharted2 = 4,   // John Hable's filmic curve from Uncharted 2: strong toe, long shoulder.
    };
    constexpr uint32_t kToneMapperCount = 5;

    inline bool IsValid(ToneMapper mapper) { return static_cast<uint32_t>(mapper) < kToneMapperCount; }

    // For a UI. Same order as the enumerators, so a combo box index IS the enumerator value.
    inline const char* ToneMapperName(ToneMapper mapper)
    {
        switch (mapper)
        {
        case ToneMapper::Linear:     return "Linear (clamp)";
        case ToneMapper::Reinhard:   return "Reinhard";
        case ToneMapper::ACESFilmic: return "ACES Filmic";
        case ToneMapper::ACESFitted: return "ACES Fitted (RRT + ODT)";
        case ToneMapper::Uncharted2: return "Uncharted 2 (Hable)";
        }
        return "?";
    }

    // The word the HLSL uses: tonemap.hlsli has "#define TONEMAP_<this> <the enumerator's value>".
    inline const char* ToneMapperShaderName(ToneMapper mapper)
    {
        switch (mapper)
        {
        case ToneMapper::Linear:     return "LINEAR";
        case ToneMapper::Reinhard:   return "REINHARD";
        case ToneMapper::ACESFilmic: return "ACES_FILMIC";
        case ToneMapper::ACESFitted: return "ACES_FITTED";
        case ToneMapper::Uncharted2: return "UNCHARTED2";
        }
        return "";
    }

    // Exposure is set in STOPS (EV): +1 doubles the light, -1 halves it, 0 changes nothing. Stops are what a photographer
    // thinks in, and they add up (two +1 are one +2), where a multiplier does not.
    inline float ExposureScale(float exposureEV) { return std::exp2(exposureEV); }

    // ------------------------------------------------------------------ reference curves
    struct ToneRgb { float r = 0, g = 0, b = 0; };

    namespace ToneMapDetail
    {
        inline float Saturate(float x) { return std::min(std::max(x, 0.0f), 1.0f); }

        // Narkowicz, "ACES Filmic Tone Mapping Curve" (2016): a fit of the ACES curve with five constants, per channel.
        inline float AcesNarkowicz(float x)
        {
            const float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
            return Saturate((x * (a * x + b)) / (x * (c * x + d) + e));
        }

        // Hable's partial curve and the constants of the Uncharted 2 talk.
        inline float HablePartial(float x)
        {
            const float A = 0.15f, B = 0.50f, C = 0.10f, D = 0.20f, E = 0.02f, F = 0.30f;
            return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
        }

        // Hill's RRT + ODT fit (from the BakingLab ACES.hlsl): sRGB -> the ACES working space, the curve, and back.
        inline float RrtAndOdtFit(float v)
        {
            const float a = v * (v + 0.0245786f) - 0.000090537f;
            const float b = v * (0.983729f * v + 0.4329510f) + 0.238081f;
            return a / b;
        }
    }

    // The curve for ONE colour, exactly as the shader computes it: 'c' is linear light AFTER exposure; the result is
    // linear display light in [0, 1] (the shader then encodes it for the screen).
    inline ToneRgb ApplyToneMapper(ToneMapper mapper, ToneRgb c)
    {
        using namespace ToneMapDetail;
        c.r = std::max(c.r, 0.0f); c.g = std::max(c.g, 0.0f); c.b = std::max(c.b, 0.0f);
        switch (mapper)
        {
        case ToneMapper::Linear:
            return { Saturate(c.r), Saturate(c.g), Saturate(c.b) };

        case ToneMapper::Reinhard:
            return { c.r / (1.0f + c.r), c.g / (1.0f + c.g), c.b / (1.0f + c.b) };

        case ToneMapper::ACESFilmic:
            return { AcesNarkowicz(c.r), AcesNarkowicz(c.g), AcesNarkowicz(c.b) };

        case ToneMapper::ACESFitted:
        {
            // mul(ACESInputMat, color): each output is the dot product of one matrix ROW with the colour.
            const float r = 0.59719f * c.r + 0.35458f * c.g + 0.04823f * c.b;
            const float g = 0.07600f * c.r + 0.90834f * c.g + 0.01566f * c.b;
            const float b = 0.02840f * c.r + 0.13383f * c.g + 0.83777f * c.b;
            const float fr = RrtAndOdtFit(r), fg = RrtAndOdtFit(g), fb = RrtAndOdtFit(b);
            return { Saturate( 1.60475f * fr - 0.53108f * fg - 0.07367f * fb),
                     Saturate(-0.10208f * fr + 1.10813f * fg - 0.00605f * fb),
                     Saturate(-0.00327f * fr - 0.07276f * fg + 1.07602f * fb) };
        }

        case ToneMapper::Uncharted2:
        {
            const float bias = 2.0f;                                   // Hable's exposure bias
            const float whiteScale = 1.0f / HablePartial(11.2f);       // 11.2 = the linear white point of the talk
            return { Saturate(HablePartial(c.r * bias) * whiteScale),
                     Saturate(HablePartial(c.g * bias) * whiteScale),
                     Saturate(HablePartial(c.b * bias) * whiteScale) };
        }
        }
        return { Saturate(c.r), Saturate(c.g), Saturate(c.b) };
    }
}
