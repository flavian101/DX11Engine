#include "dxpch.h"
#include "scene/terrain/TerrainSettings.h"
#include "scene/terrain/TerrainChunks.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        // finite and inside [lo, hi]; anything else becomes 'fallback' (NaN and infinity cannot be clamped to something sensible)
        void Fit(float& value, float lo, float hi, float fallback, bool& changed)
        {
            const float before = value;
            value = std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
            if (value != before) changed = true;
        }

        void FitCount(uint32_t& value, uint32_t lo, uint32_t hi, bool& changed)
        {
            const uint32_t before = value;
            value = std::clamp(value, lo, hi);
            if (value != before) changed = true;
        }
    }

    bool TerrainSettings::Sanitize()
    {
        bool changed = false;

        // 0 = "as many as the heightmap has" (the builder uses the picture's size). Only that source has a picture.
        const bool fromPicture = source == Source::Heightmap;
        if (columns != 0 || !fromPicture) FitCount(columns, kMinSamples, kMaxSamples, changed);
        if (rows    != 0 || !fromPicture) FitCount(rows,    kMinSamples, kMaxSamples, changed);

        Fit(spacing,     0.01f, 1000.0f, 1.5f,  changed);
        Fit(uvRepeat,    0.01f, 1000.0f, 1.0f,  changed);
        Fit(amplitude,   0.0f,  10000.0f, 12.0f, changed);
        Fit(featureSize, 0.01f, 100000.0f, 60.0f, changed);
        FitCount(octaves, 1u, 8u, changed);
        if (chunkCells < TerrainChunks::kMinCells || chunkCells > TerrainChunks::kMaxCells)
        { chunkCells = TerrainChunks::ClampCells(chunkCells); changed = true; }
        Fit(baseHeight,  -10000.0f, 10000.0f, 0.0f, changed);
        Fit(heightScale, 0.0f,  10000.0f, 50.0f, changed);
        return changed;
    }
}
