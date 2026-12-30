#pragma once
// ============================================================================
// ColorTemperature: the colour of a black body at a temperature (Kelvin), as linear sRGB. Used by a light's "temperature" and by the
// picture's white balance. Plain C++ (no GPU), so color_temperature_tests can check it.
//
// How: the Planckian locus in CIE xy (Kang et al. 2002, cubic fits valid 1667 K .. 25000 K), then xy -> XYZ (Y = 1) -> linear sRGB.
// The result is divided by the colour of 6500 K, so 6500 K is exactly white (the engine's white is sRGB's D65, which sits just off
// the black-body curve; without this a "white" 6500 K light would be faintly pink), and then scaled to a luminance of 1, so changing
// the temperature changes the colour of a light, never how bright it is.
// ============================================================================
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    struct LinearRgb { float r = 1.0f, g = 1.0f, b = 1.0f; };

    namespace ColorTemperatureDetail
    {
        inline LinearRgb PlanckianRgb(float kelvin)
        {
            const double t = std::min(std::max(static_cast<double>(kelvin), 1667.0), 25000.0);
            const double t2 = t * t, t3 = t2 * t;
            const double x = t <= 4000.0
                ? -0.2661239e9 / t3 - 0.2343589e6 / t2 + 0.8776956e3 / t + 0.179910
                : -3.0258469e9 / t3 + 2.1070379e6 / t2 + 0.2226347e3 / t + 0.240390;
            const double x2 = x * x, x3 = x2 * x;
            double y;
            if (t <= 2222.0)      y = -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683;
            else if (t <= 4000.0) y = -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867;
            else                  y =  3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483;

            const double X = x / y, Y = 1.0, Z = (1.0 - x - y) / y;
            LinearRgb c;
            c.r = static_cast<float>(std::max( 3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z, 0.0));
            c.g = static_cast<float>(std::max(-0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z, 0.0));
            c.b = static_cast<float>(std::max( 0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z, 0.0));
            return c;
        }

        // Rec. 709 / sRGB luminance of a linear colour
        inline float Luminance(const LinearRgb& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

        inline LinearRgb ToUnitLuminance(LinearRgb c)
        {
            const float y = Luminance(c);
            if (!(y > 1e-6f)) return {};
            c.r /= y; c.g /= y; c.b /= y;
            return c;
        }
    }

    // The neutral temperature: what a light of this temperature (or a white balance set to it) leaves unchanged.
    constexpr float kNeutralTemperature = 6500.0f;
    constexpr float kMinTemperature = 1700.0f;          // a match / candle flame
    constexpr float kMaxTemperature = 20000.0f;         // a clear blue northern sky

    // The colour of light of 'kelvin', relative to the engine's white, with a luminance of 1: 2700 K (a tungsten bulb) is orange,
    // 6500 K is (1, 1, 1), 10000 K is blue. Out of range values are clamped; NaN gives white.
    inline LinearRgb TemperatureToRgb(float kelvin)
    {
        using namespace ColorTemperatureDetail;
        if (!(kelvin == kelvin)) return {};
        kelvin = std::min(std::max(kelvin, kMinTemperature), kMaxTemperature);
        const LinearRgb c = PlanckianRgb(kelvin), white = PlanckianRgb(kNeutralTemperature);
        return ToUnitLuminance({ c.r / white.r, c.g / white.g, c.b / white.b });
    }

    // A white balance: the per-channel gain that makes light of 'kelvin' look white, like a camera's white balance setting. So a HIGHER
    // setting makes the picture WARMER (it assumes bluer light and corrects for it). 'tint' -1..1 moves along green (-) .. magenta (+).
    // Luminance 1: white balance never changes the exposure. 6500 K with no tint = (1, 1, 1).
    inline LinearRgb WhiteBalanceGain(float kelvin, float tint)
    {
        using namespace ColorTemperatureDetail;
        const LinearRgb light = TemperatureToRgb(kelvin);
        LinearRgb gain{ 1.0f / std::max(light.r, 1e-3f), 1.0f / std::max(light.g, 1e-3f), 1.0f / std::max(light.b, 1e-3f) };
        if (tint == tint)
        {
            tint = std::min(std::max(tint, -1.0f), 1.0f);
            gain.r *= 1.0f + 0.1f * tint;
            gain.g *= 1.0f - 0.2f * tint;
            gain.b *= 1.0f + 0.1f * tint;
        }
        return ToUnitLuminance(gain);
    }
}
