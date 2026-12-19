#include "dxpch.h"
#include "scene/terrain/TerrainPaint.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::TerrainPaint
{
    Splatmap::Weights Add(const Splatmap::Weights& weights, uint32_t layer, float amount)
    {
        if (layer >= Splatmap::kLayers || !(amount > 0.0f) || !std::isfinite(amount)) return weights;

        std::array<float, Splatmap::kLayers> f{};
        float others = 0.0f;
        for (uint32_t i = 0; i < Splatmap::kLayers; ++i)
        {
            f[i] = static_cast<float>(weights[i]) / static_cast<float>(Splatmap::kOne);
            if (i != layer) others += f[i];
        }
        const float target = std::min(1.0f, f[layer] + amount);
        if (others <= 1e-6f)
        {
            // nothing else to take from: the layer already has it all
            return Splatmap::Normalize(weights);
        }
        const float scale = (1.0f - target) / others;
        for (uint32_t i = 0; i < Splatmap::kLayers; ++i)
            f[i] = (i == layer) ? target : f[i] * scale;
        return Splatmap::FromFloats(f);
    }

    SampleRect Stamp(Splatmap& splat, uint32_t layer, const TerrainBrush& rawBrush, float x, float z, float amount)
    {
        TerrainBrush brush = rawBrush;
        brush.Clamp();
        if (layer >= Splatmap::kLayers || !std::isfinite(x) || !std::isfinite(z) || !(amount > 0.0f)) return {};

        const float spacing = splat.Spacing();
        const float gx = (x + splat.Width() * 0.5f) / spacing, gz = (z + splat.Depth() * 0.5f) / spacing;
        // each sample takes the brush over its cell (TerrainSculpt::CellWeight): a small brush paints the same wherever it lands
        const uint32_t taps = TerrainSculpt::BrushTaps(brush.radius, spacing);
        const float reach = brush.radius / spacing + (taps > 1 ? 0.5f : 0.0f);
        const float maxC = static_cast<float>(splat.Columns() - 1), maxR = static_cast<float>(splat.Rows() - 1);
        if (gx + reach < 0.0f || gz + reach < 0.0f || gx - reach > maxC || gz - reach > maxR) return {};      // all off the ground

        SampleRect rect;
        rect.column0 = static_cast<uint32_t>(std::max(0.0f, std::ceil(gx - reach)));
        rect.row0    = static_cast<uint32_t>(std::max(0.0f, std::ceil(gz - reach)));
        rect.column1 = static_cast<uint32_t>(std::min(maxC, std::floor(gx + reach)));
        rect.row1    = static_cast<uint32_t>(std::min(maxR, std::floor(gz + reach)));
        if (rect.empty()) return {};

        const float speed = brush.strength * kPaintSpeed * amount;
        for (uint32_t row = rect.row0; row <= rect.row1; ++row)
            for (uint32_t column = rect.column0; column <= rect.column1; ++column)
            {
                const float w = TerrainSculpt::CellWeight(splat.SampleX(column) - x, splat.SampleZ(row) - z, spacing, taps, brush);
                if (w <= 0.0f) continue;
                const Splatmap::Weights now = splat.At(column, row);
                const Splatmap::Weights next = Add(now, layer, speed * w);
                if (next != now) splat.Set(column, row, next);
            }
        return rect;
    }

    Stroke::Stroke(uint32_t layer, const TerrainBrush& brush)
        : m_Layer(std::min(layer, Splatmap::kLayers - 1)), m_Brush(brush)
    {
        m_Brush.Clamp();
    }

    SampleRect Stroke::Move(Splatmap& splat, float x, float z, float dt)
    {
        SampleRect changed;
        if (!std::isfinite(x) || !std::isfinite(z)) return changed;
        dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, 0.25f) : 0.0f;

        const float gap = m_Brush.radius * 0.25f;
        uint32_t count = 1;
        float fromX = x, fromZ = z;
        if (m_HasLast)
        {
            fromX = m_LastX; fromZ = m_LastZ;
            const float distance = std::sqrt((x - fromX) * (x - fromX) + (z - fromZ) * (z - fromZ));
            count = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(distance / gap)), 1u, 256u);
        }

        const float share = dt / static_cast<float>(count);
        for (uint32_t i = 1; i <= count; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(count);
            changed.Include(Stamp(splat, m_Layer, m_Brush, fromX + (x - fromX) * t, fromZ + (z - fromZ) * t, share));
            ++m_Stamps;
        }
        m_HasLast = true;
        m_LastX = x; m_LastZ = z;
        return changed;
    }
}
