#include "dxpch.h"
#include "AutoExposure.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::AutoExposure
{
    float ShareOfWay(float speed, float seconds)
    {
        return 1.0f - std::exp(-std::max(speed, 0.0f) * std::max(seconds, 0.0f));
    }

    ExposureConstants MakeConstants(const SceneAutoExposure& settings, float seconds, bool started)
    {
        const SceneAutoExposure d;
        const auto keep = [](float v, float low, float high, float fallback) { return v == v ? std::clamp(v, low, high) : fallback; };
        ExposureConstants c{};
        c.ignoreDarkest   = keep(settings.ignoreDarkest, 0.0f, 0.9f, d.ignoreDarkest);
        c.ignoreBrightest = std::min(keep(settings.ignoreBrightest, 0.0f, 0.9f, d.ignoreBrightest), 0.95f - c.ignoreDarkest);    // something is left
        c.middle   = settings.middle ? 1.0f : 0.0f;
        c.strength = keep(settings.strength, 0.0f, 1.0f, d.strength);
        c.darken   = keep(settings.darken, 0.0f, 16.0f, d.darken);
        c.brighten = keep(settings.brighten, 0.0f, 16.0f, d.brighten);
        c.towardBright = started ? ShareOfWay(keep(settings.speedToBright, 0.0f, 100.0f, d.speedToBright), seconds) : 1.0f;
        c.towardDark   = started ? ShareOfWay(keep(settings.speedToDark, 0.0f, 100.0f, d.speedToDark), seconds) : 1.0f;
        return c;
    }

    float MeasuredLight(const std::vector<float>& cells, const ExposureConstants& c)
    {
        float bins[kBins] = {}, lights[kBins] = {};         // how much of the picture is in it, and that times its light
        float total = 0.0f;
        for (int y = 0; y < kCellsY; ++y)
            for (int x = 0; x < kCellsX; ++x)
            {
                const float dx = (x + 0.5f) / kCellsX * 2.0f - 1.0f, dy = (y + 0.5f) / kCellsY * 2.0f - 1.0f;
                const float weight = 1.0f + (0.1f + 0.9f * std::exp(-3.0f * (dx * dx + dy * dy)) - 1.0f) * c.middle;
                const float light = std::clamp(cells[static_cast<size_t>(y) * kCellsX + x], kDarkest, kBrightest);
                const int bin = std::min(static_cast<int>((light - kDarkest) / (kBrightest - kDarkest) * kBins), kBins - 1);
                bins[bin] += weight;
                lights[bin] += weight * light;
                total += weight;
            }

        float skip = total * c.ignoreDarkest, take = total * (1.0f - c.ignoreDarkest - c.ignoreBrightest);
        float sum = 0.0f, taken = 0.0f;
        for (int b = 0; b < kBins; ++b)
        {
            const float skipped = std::min(skip, bins[b]);
            skip -= skipped;
            const float amount = std::min(bins[b] - skipped, take);
            take -= amount;
            sum += amount * lights[b] / std::max(bins[b], 1e-6f);
            taken += amount;
        }
        return sum / std::max(taken, 1e-6f);
    }

    float WantedStops(float measured, const ExposureConstants& c)
    {
        return std::clamp(c.strength * (kMiddleGrey - measured), -c.darken, c.brighten);
    }

    float AdaptedStops(float before, float wanted, const ExposureConstants& c)
    {
        const float share = wanted < before ? c.towardBright : c.towardDark;
        return share >= 1.0f ? wanted : before + (wanted - before) * share;
    }
}
