#include "dxpch.h"
#include "WaterBed.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    void WaterBed::Finish()
    {
        m_Until.clear();
        if (columns < 2 || rows < 2 || wet.size() != static_cast<size_t>(columns - 1) * (rows - 1)) return;
        m_Until.assign(static_cast<size_t>(columns) * rows, 0);
        for (int r = 1; r < rows; ++r)
        {
            uint32_t row = 0;
            for (int c = 1; c < columns; ++c)
            {
                row += wet[static_cast<size_t>(r - 1) * (columns - 1) + c - 1] ? 1u : 0u;
                m_Until[static_cast<size_t>(r) * columns + c] = m_Until[static_cast<size_t>(r - 1) * columns + c] + row;
            }
        }
    }

    float WaterBed::DepthAt(float x, float z) const
    {
        if (depth.empty() || columns < 1 || rows < 1) return open ? kDeep : 0.0f;
        const float c = (x - x0) / step, r = (z - z0) / step;
        const float ic = std::clamp(c, 0.0f, static_cast<float>(columns - 1)), ir = std::clamp(r, 0.0f, static_cast<float>(rows - 1));
        const int c0 = std::min(static_cast<int>(ic), std::max(columns - 2, 0)), r0 = std::min(static_cast<int>(ir), std::max(rows - 2, 0));
        const int c1 = std::min(c0 + 1, columns - 1), r1 = std::min(r0 + 1, rows - 1);
        const float a = ic - c0, b = ir - r0;
        const auto at = [&](int column, int row) { return depth[static_cast<size_t>(row) * columns + column]; };
        const float here = (at(c0, r0) * (1.0f - a) + at(c1, r0) * a) * (1.0f - b) + (at(c0, r1) * (1.0f - a) + at(c1, r1) * a) * b;
        const float out = std::hypot(c - ic, r - ir) * step;
        return out > 0.0f ? std::max(here, 0.0f) + out * kFalls : here;
    }

    bool WaterBed::WetAt(float x, float z) const
    {
        if (x < left || x > right || z < front || z > back) return false;
        const int c = static_cast<int>(std::floor((x - x0) / step)), r = static_cast<int>(std::floor((z - z0) / step));
        if (c < 0 || r < 0 || c >= columns - 1 || r >= rows - 1) return open;
        return wet[static_cast<size_t>(r) * (columns - 1) + c] != 0;
    }

    bool WaterBed::AnyWet(float fromX, float fromZ, float toX, float toZ) const
    {
        if (toX < left || fromX > right || toZ < front || fromZ > back) return false;
        const int across = columns - 1, down = rows - 1;
        const auto cell = [&](float at, float from, int most) { return static_cast<int>(std::clamp(std::floor((at - from) / step), -1.0f, static_cast<float>(most))); };
        const int c0 = cell(fromX, x0, across), c1 = cell(toX, x0, across), r0 = cell(fromZ, z0, down), r1 = cell(toZ, z0, down);
        if (open && (c0 < 0 || r0 < 0 || c1 >= across || r1 >= down)) return true;
        if (m_Until.empty()) return open;
        const int a = std::max(c0, 0), b = std::max(r0, 0), c = std::min(c1 + 1, across), d = std::min(r1 + 1, down);
        if (a >= c || b >= d) return false;
        const auto until = [&](int column, int row) { return m_Until[static_cast<size_t>(row) * columns + column]; };
        return until(c, d) + until(a, b) > until(a, d) + until(c, b);
    }
}
