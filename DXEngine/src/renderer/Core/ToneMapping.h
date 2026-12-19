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
        AgX        = 5,   // Troy Sobotka's AgX (Blender 4's default): bright colours drift gently to white instead of skewing hue (no
                          // orange fire turning yellow, no blue sky turning cyan). Soft, natural, a little less contrast than ACES.
        PbrNeutral = 6,   // Khronos PBR Neutral: leaves colours as they are up to bright highlights, then compresses. For product shots
                          // and when a material's colour must read exactly as authored.
    };
    constexpr uint32_t kToneMapperCount = 7;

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
        case ToneMapper::AgX:        return "AgX";
        case ToneMapper::PbrNeutral: return "Khronos PBR Neutral";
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
        case ToneMapper::AgX:        return "AGX";
        case ToneMapper::PbrNeutral: return "PBR_NEUTRAL";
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

        // AgX (Sobotka), with Benjamin Wrensch's polynomial fit of its curve. 3x3 matrices as rows: out_i = sum_j m[i][j] * c_j.
        constexpr float kAgxInset[3][3] = {
            { 0.842479062253094f,  0.0784335999999992f, 0.0792237451477643f },
            { 0.0423282422610123f, 0.878468636469772f,  0.0791661274605434f },
            { 0.0423756549057051f, 0.0784336f,          0.879142973793104f  } };
        constexpr float kAgxOutset[3][3] = {
            {  1.19687900512017f,   -0.0980208811401368f, -0.0990297440797205f },
            { -0.0528968517574562f,  1.15190312990417f,   -0.0989611768448433f },
            { -0.0529716355144438f, -0.0980434501171241f,  1.15107367264116f   } };
        constexpr float kAgxMinEv = -12.47393f, kAgxMaxEv = 4.026069f;

        inline ToneRgb Mul(const float m[3][3], ToneRgb c)
        {
            return { m[0][0] * c.r + m[0][1] * c.g + m[0][2] * c.b,
                     m[1][0] * c.r + m[1][1] * c.g + m[1][2] * c.b,
                     m[2][0] * c.r + m[2][1] * c.g + m[2][2] * c.b };
        }

        // the curve, on log2 light normalised to [0, 1]; its result is display-encoded (about gamma 2.2)
        inline float AgxCurve(float x)
        {
            const float x2 = x * x, x4 = x2 * x2;
            return 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x + 0.4298f * x2 + 0.1191f * x - 0.00232f;
        }

        inline float AgxChannel(float v)
        {
            const float ev = std::log2(std::max(v, 1e-10f));
            const float x = Saturate((ev - kAgxMinEv) / (kAgxMaxEv - kAgxMinEv));
            return AgxCurve(x);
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

        case ToneMapper::AgX:
        {
            const ToneRgb in = Mul(kAgxInset, c);
            ToneRgb e{ AgxChannel(in.r), AgxChannel(in.g), AgxChannel(in.b) };
            e = Mul(kAgxOutset, e);
            // the curve's result is display encoded: back to linear light, which the display encoding then re-applies
            return { std::pow(Saturate(e.r), 2.2f), std::pow(Saturate(e.g), 2.2f), std::pow(Saturate(e.b), 2.2f) };
        }

        case ToneMapper::PbrNeutral:
        {
            // Khronos PBR Neutral (2024), as published with the glTF sample viewer
            const float startCompression = 0.8f - 0.04f, desaturation = 0.15f;
            const float x = std::min(c.r, std::min(c.g, c.b));
            const float offset = x < 0.08f ? x - 6.25f * x * x : 0.04f;
            c.r -= offset; c.g -= offset; c.b -= offset;
            const float peak = std::max(c.r, std::max(c.g, c.b));
            if (peak < startCompression) return { Saturate(c.r), Saturate(c.g), Saturate(c.b) };
            const float d = 1.0f - startCompression;
            const float newPeak = 1.0f - d * d / (peak + d - startCompression);
            const float scale = newPeak / peak;
            c.r *= scale; c.g *= scale; c.b *= scale;
            const float g = 1.0f - 1.0f / (desaturation * (peak - newPeak) + 1.0f);
            return { Saturate(c.r + (newPeak - c.r) * g), Saturate(c.g + (newPeak - c.g) * g), Saturate(c.b + (newPeak - c.b) * g) };
        }
        }
        return { Saturate(c.r), Saturate(c.g), Saturate(c.b) };
    }
}
