#include "dxpch.h"
#include "ScatterPoints.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using DirectX::XMFLOAT3;

    namespace
    {
        float Along(const XMFLOAT3& p, int axis) { return axis == 0 ? p.x : axis == 1 ? p.y : p.z; }

        void Part(XMFLOAT3* first, XMFLOAT3* last, int axis)
        {
            if (last - first < 2) return;
            XMFLOAT3* middle = first + (last - first) / 2;
            std::nth_element(first, middle, last, [axis](const XMFLOAT3& a, const XMFLOAT3& b) { return Along(a, axis) < Along(b, axis); });
            Part(first, middle, (axis + 1) % 3);
            Part(middle + 1, last, (axis + 1) % 3);
        }

        // 'best': the square of the shortest distance so far
        void Look(const XMFLOAT3* first, const XMFLOAT3* last, int axis, const XMFLOAT3& at, float& best)
        {
            while (first < last)
            {
                const XMFLOAT3* middle = first + (last - first) / 2;
                const float x = middle->x - at.x, y = middle->y - at.y, z = middle->z - at.z;
                best = std::min(best, x * x + y * y + z * z);
                const float past = Along(at, axis) - Along(*middle, axis);
                axis = (axis + 1) % 3;
                // the side it is on first; the other only when something there could be nearer
                if (past < 0.0f) { Look(first, middle, axis, at, best); first = middle + 1; }
                else { Look(middle + 1, last, axis, at, best); last = middle; }
                if (past * past >= best) return;
            }
        }
    }

    ScatterPoints::ScatterPoints(std::vector<XMFLOAT3> points) : m_Points(std::move(points)) { Part(m_Points.data(), m_Points.data() + m_Points.size(), 0); }

    float ScatterPoints::Nearest(const XMFLOAT3& at, float most) const
    {
        const float limit = most < 1e18f ? most * most : FLT_MAX;
        float best = limit;
        Look(m_Points.data(), m_Points.data() + m_Points.size(), 0, at, best);
        return best < limit ? std::sqrt(best) : FLT_MAX;
    }
}
