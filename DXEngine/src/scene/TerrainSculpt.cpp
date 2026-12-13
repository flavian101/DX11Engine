#include "dxpch.h"
#include "TerrainSculpt.h"
#include "Heightfield.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace DXEngine
{
    void TerrainBrush::Clamp()
    {
        radius   = std::isfinite(radius)   ? std::clamp(radius, kMinRadius, kMaxRadius) : 15.0f;
        strength = std::isfinite(strength) ? std::clamp(strength, 0.0f, 1.0f) : 0.5f;
        hardness = std::isfinite(hardness) ? std::clamp(hardness, 0.0f, 1.0f) : 0.3f;
    }

    void SampleRect::Include(const SampleRect& o)
    {
        if (o.empty()) return;
        if (empty()) { *this = o; return; }
        column0 = std::min(column0, o.column0); row0 = std::min(row0, o.row0);
        column1 = std::max(column1, o.column1); row1 = std::max(row1, o.row1);
    }

    SampleRect SampleRect::Grown(uint32_t n, uint32_t columns, uint32_t rows) const
    {
        if (empty() || columns == 0 || rows == 0) return SampleRect{};
        SampleRect r;
        r.column0 = column0 > n ? column0 - n : 0;
        r.row0    = row0 > n ? row0 - n : 0;
        r.column1 = std::min(column1 + n, columns - 1);
        r.row1    = std::min(row1 + n, rows - 1);
        return r;
    }

    namespace TerrainSculpt
    {
        float Weight(float distance, float radius, float hardness)
        {
            if (!(distance < radius) || radius <= 0.0f) return 0.0f;
            const float u = distance / radius;
            if (u <= hardness) return 1.0f;
            const float t = (u - hardness) / (1.0f - hardness);          // 0 at the edge of the full-strength disc, 1 at the radius
            return 1.0f - t * t * (3.0f - 2.0f * t);
        }

        SampleRect Stamp(Heightfield& ground, TerrainTool tool, const TerrainBrush& rawBrush, float x, float z, float amount, float flattenHeight)
        {
            TerrainBrush brush = rawBrush;
            brush.Clamp();
            if (!std::isfinite(x) || !std::isfinite(z) || !(amount > 0.0f)) return {};

            // the samples whose position is within the radius: a window on the grid
            const float spacing = ground.Spacing();
            const float gx = (x + ground.Width() * 0.5f) / spacing, gz = (z + ground.Depth() * 0.5f) / spacing;
            const float reach = brush.radius / spacing;
            const float maxC = static_cast<float>(ground.Columns() - 1), maxR = static_cast<float>(ground.Rows() - 1);
            if (gx + reach < 0.0f || gz + reach < 0.0f || gx - reach > maxC || gz - reach > maxR) return {};      // all off the ground

            SampleRect rect;
            rect.column0 = static_cast<uint32_t>(std::max(0.0f, std::ceil(gx - reach)));
            rect.row0    = static_cast<uint32_t>(std::max(0.0f, std::ceil(gz - reach)));
            rect.column1 = static_cast<uint32_t>(std::min(maxC, std::floor(gx + reach)));
            rect.row1    = static_cast<uint32_t>(std::min(maxR, std::floor(gz + reach)));
            if (rect.empty()) return {};

            // Smooth reads the ground as it was before the stamp (each sample from its neighbours' OLD values), so the result does not
            // depend on the order the samples are visited in
            std::vector<float> before;
            const uint32_t width = rect.column1 - rect.column0 + 3;       // one sample of margin on every side
            if (tool == TerrainTool::Smooth)
            {
                const uint32_t height = rect.row1 - rect.row0 + 3;
                before.resize(static_cast<size_t>(width) * height);
                for (uint32_t r = 0; r < height; ++r)
                    for (uint32_t c = 0; c < width; ++c)
                    {
                        const int32_t col = std::clamp<int32_t>(static_cast<int32_t>(rect.column0) - 1 + static_cast<int32_t>(c), 0, static_cast<int32_t>(ground.Columns()) - 1);
                        const int32_t row = std::clamp<int32_t>(static_cast<int32_t>(rect.row0) - 1 + static_cast<int32_t>(r), 0, static_cast<int32_t>(ground.Rows()) - 1);
                        before[static_cast<size_t>(r) * width + c] = static_cast<const Heightfield&>(ground).At(static_cast<uint32_t>(col), static_cast<uint32_t>(row));
                    }
            }

            const float raise = brush.strength * TerrainBrush::kRaiseSpeed * amount;
            const float blend = brush.strength * amount * 8.0f;           // the share of the way to the target, at the centre

            for (uint32_t row = rect.row0; row <= rect.row1; ++row)
                for (uint32_t column = rect.column0; column <= rect.column1; ++column)
                {
                    const float dx = ground.SampleX(column) - x, dz = ground.SampleZ(row) - z;
                    const float w = Weight(std::sqrt(dx * dx + dz * dz), brush.radius, brush.hardness);
                    if (w <= 0.0f) continue;

                    const float h = static_cast<const Heightfield&>(ground).At(column, row);
                    float result = h;
                    switch (tool)
                    {
                    case TerrainTool::Raise:   result = h + raise * w; break;
                    case TerrainTool::Lower:   result = h - raise * w; break;
                    case TerrainTool::Flatten: result = h + (flattenHeight - h) * std::min(1.0f, blend * w); break;
                    case TerrainTool::Smooth:
                    {
                        const uint32_t c = column - rect.column0 + 1, r = row - rect.row0 + 1;       // this sample inside 'before'
                        float sum = 0.0f;
                        for (int j = -1; j <= 1; ++j)
                            for (int i = -1; i <= 1; ++i)
                                sum += before[static_cast<size_t>(r + j) * width + (c + i)];
                        result = h + (sum / 9.0f - h) * std::min(1.0f, blend * w);
                        break;
                    }
                    }
                    if (result != h) ground.At(column, row) = result;
                }
            return rect;
        }

        Stroke::Stroke(TerrainTool tool, const TerrainBrush& brush, float startHeight)
            : m_Tool(tool), m_Brush(brush), m_FlattenHeight(startHeight)
        {
            m_Brush.Clamp();
            if (!std::isfinite(m_FlattenHeight)) m_FlattenHeight = 0.0f;
        }

        SampleRect Stroke::Move(Heightfield& ground, float x, float z, float dt)
        {
            SampleRect changed;
            if (!std::isfinite(x) || !std::isfinite(z)) return changed;
            dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, 0.25f) : 0.0f;      // a hitch must not turn into a crater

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
                const float t = static_cast<float>(i) / static_cast<float>(count);       // the last stamp is at the new position
                changed.Include(Stamp(ground, m_Tool, m_Brush, fromX + (x - fromX) * t, fromZ + (z - fromZ) * t, share, m_FlattenHeight));
                ++m_Stamps;
            }
            m_HasLast = true;
            m_LastX = x; m_LastZ = z;
            return changed;
        }
    }
}
