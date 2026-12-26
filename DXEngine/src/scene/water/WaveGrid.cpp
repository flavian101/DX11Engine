#include "dxpch.h"
#include "WaveGrid.h"
#include "WaterBed.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    WaveGrid::WaveGrid(const WaterBed& bed, float shortest)
    {
        if (bed.Empty()) return;
        m_Left = bed.left;
        m_Front = bed.front;
        m_Spacing = std::clamp(shortest / 10.0f, 0.2f, 2.0f);
        const float widest = std::max(bed.right - bed.left, bed.back - bed.front);
        while (widest / m_Spacing > 4.0e6f) m_Spacing *= 2.0f;                 // (whole numbers a float can hold)
        m_Columns = std::max(1u, static_cast<uint32_t>(std::ceil((bed.right - bed.left) / m_Spacing)));
        m_Rows = std::max(1u, static_cast<uint32_t>(std::ceil((bed.back - bed.front) / m_Spacing)));
        m_Levels = 1;
        while ((kPatchCells << (m_Levels - 1)) < std::max(m_Columns, m_Rows)) ++m_Levels;
        // The border is on the coarsest grid too, or its points would slide inwards. (A little too far out: the pixel shader knows where water is.)
        const uint32_t coarsest = 1u << (m_Levels - 1);
        m_Columns = (m_Columns + coarsest - 1) / coarsest * coarsest;
        m_Rows = (m_Rows + coarsest - 1) / coarsest * coarsest;
    }

    BoundingBox WaveGrid::BoxOf(const Node& n, float level, float high, float wide) const
    {
        const uint32_t cells = kPatchCells << n.level;
        const float x0 = m_Left + n.column * m_Spacing, z0 = m_Front + n.row * m_Spacing;
        const float x1 = m_Left + std::min(n.column + cells, m_Columns) * m_Spacing, z1 = m_Front + std::min(n.row + cells, m_Rows) * m_Spacing;
        BoundingBox box;
        BoundingBox::CreateFromPoints(box, XMVectorSet(x0 - wide, level - high, z0 - wide, 0.0f), XMVectorSet(x1 + wide, level + high, z1 + wide, 0.0f));
        return box;
    }

    bool WaveGrid::Seen(const Asked& a, const Node& n) const
    {
        const uint32_t cells = kPatchCells << n.level;
        const float x0 = m_Left + n.column * m_Spacing, z0 = m_Front + n.row * m_Spacing;
        if (!a.bed.AnyWet(x0, z0, x0 + cells * m_Spacing, z0 + cells * m_Spacing)) return false;
        return !a.frustum || a.frustum->Contains(BoxOf(n, a.bed.level, a.high, a.wide)) != DISJOINT;
    }

    // False when the node is too far away for its level: what holds it draws it coarser. (The ranges are to the still water, as the shader's.)
    bool WaveGrid::Descend(const Asked& a, const Node& n) const
    {
        const BoundingBox flat = BoxOf(n, a.bed.level, 0.0f, 0.0f);
        const auto within = [&](uint32_t level) { return flat.Intersects(BoundingSphere(a.eye, FirstRange() * static_cast<float>(1u << level))); };
        if (!within(n.level)) return false;
        if (!Seen(a, n)) return true;
        if (n.level == 0 || !within(n.level - 1)) { a.out.push_back(n); return true; }
        const uint32_t half = kPatchCells << (n.level - 1);
        for (uint32_t j = 0; j < 2; ++j)
            for (uint32_t i = 0; i < 2; ++i)
            {
                const Node child{ n.column + i * half, n.row + j * half, n.level - 1 };
                if (child.column >= m_Columns || child.row >= m_Rows) continue;
                // (one that is out of its own range is drawn all the same: all its points have slid onto this node's grid)
                if (!Descend(a, child) && Seen(a, child)) a.out.push_back(child);
            }
        return true;
    }

    void WaveGrid::Select(const WaterBed& bed, const XMFLOAT3& eye, float high, float wide, const ViewVolume* frustum, std::vector<Node>& out) const
    {
        out.clear();
        if (Empty()) return;
        const Asked asked{ bed, eye, high, wide, frustum, out };
        const Node all{ 0, 0, m_Levels - 1 };
        if (!Descend(asked, all) && Seen(asked, all)) out.push_back(all);
        const auto nearness = [&](const Node& n)
        {
            const float half = 0.5f * (kPatchCells << n.level) * m_Spacing;
            const float dx = m_Left + n.column * m_Spacing + half - eye.x, dz = m_Front + n.row * m_Spacing + half - eye.z;
            return dx * dx + dz * dz;
        };
        std::sort(out.begin(), out.end(), [&](const Node& a, const Node& b) { return nearness(a) < nearness(b); });
    }

    XMFLOAT2 WaveGrid::PointAt(const Node& n, uint32_t gx, uint32_t gz, const XMFLOAT3& eye, float level) const
    {
        const float lastC = static_cast<float>(m_Columns), lastR = static_cast<float>(m_Rows);
        float c = std::min(static_cast<float>(n.column + (gx << n.level)), lastC), r = std::min(static_cast<float>(n.row + (gz << n.level)), lastR);
        for (uint32_t l = n.level; l + 1 < m_Levels; ++l)
        {
            const float dx = m_Left + c * m_Spacing - eye.x, dy = level - eye.y, dz = m_Front + r * m_Spacing - eye.z;
            const float range = FirstRange() * static_cast<float>(1u << l), start = range * (1.0f - 0.5f * kSlides), end = range * kSlid;
            const float slid = std::clamp((std::sqrt(dx * dx + dy * dy + dz * dz) - start) / (end - start), 0.0f, 1.0f);
            if (slid <= 0.0f) break;
            const float big = static_cast<float>(2u << l);
            c = std::min(c - (c - big * std::floor(c / big)) * slid, lastC);
            r = std::min(r - (r - big * std::floor(r / big)) * slid, lastR);
            if (slid < 1.0f) break;
        }
        return { m_Left + c * m_Spacing, m_Front + r * m_Spacing };
    }
}
