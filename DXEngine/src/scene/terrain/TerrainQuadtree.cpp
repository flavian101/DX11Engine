#include "dxpch.h"
#include "scene/terrain/TerrainQuadtree.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        uint32_t CeilDiv(uint32_t a, uint32_t b) { return (a + b - 1) / b; }
    }

    void TerrainQuadtree::Build(const Heightfield& ground, uint32_t fine)
    {
        m_Fine = std::min(fine, kMaxFine);
        m_SampleColumns = ground.Columns();
        m_SampleRows = ground.Rows();
        m_SampleSpacing = ground.Spacing();
        const uint32_t per = 1u << m_Fine;                   // grid points per sample
        m_Columns = m_SampleColumns >= 2 ? (m_SampleColumns - 1) * per + 1 : m_SampleColumns;
        m_Rows = m_SampleRows >= 2 ? (m_SampleRows - 1) * per + 1 : m_SampleRows;
        m_Spacing = m_SampleSpacing / static_cast<float>(per);
        m_Version = ground.Version();
        m_Heights.clear();
        m_NodesX.clear();
        m_NodesZ.clear();
        m_Levels = 0;
        if (m_Columns < 2 || m_Rows < 2) return;

        const uint32_t cellsX = m_Columns - 1, cellsZ = m_Rows - 1;
        uint32_t nx = std::max(1u, CeilDiv(cellsX, kPatchCells)), nz = std::max(1u, CeilDiv(cellsZ, kPatchCells));

        // level 0: every sample of each leaf, its far border included (it is shared with the next leaf). A leaf's borders fall on samples
        // (a leaf is kPatchCells >> fine samples across), and between samples the height is bilinear, so the samples bound it.
        const uint32_t shift = 5 - m_Fine;                   // a leaf is 2^shift samples across (kPatchCells = 32 = 2^5): shifts, not divisions
        static_assert(kPatchCells == 32 && kMaxFine <= 5, "the leaf's width in samples is a power of two");
        std::vector<Range2> level(static_cast<size_t>(nx) * nz, Range2{ std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest() });
        std::vector<float> row(m_SampleColumns);
        for (uint32_t r = 0; r < m_SampleRows; ++r)
        {
            ground.CopyRect(0, r, m_SampleColumns, 1, row.data());
            // a sample on a border between leaves belongs to both
            const uint32_t jLo = r == 0 ? 0 : (r - 1) >> shift, jHi = std::min(r >> shift, nz - 1);
            for (uint32_t c = 0; c < m_SampleColumns; ++c)
            {
                const float h = row[c];
                const uint32_t iLo = c == 0 ? 0 : (c - 1) >> shift, iHi = std::min(c >> shift, nx - 1);
                for (uint32_t j = jLo; j <= jHi; ++j)
                    for (uint32_t i = iLo; i <= iHi; ++i)
                    {
                        Range2& range = level[static_cast<size_t>(j) * nx + i];
                        range.lo = std::min(range.lo, h);
                        range.hi = std::max(range.hi, h);
                    }
            }
        }
        m_Heights.push_back(std::move(level));
        m_NodesX.push_back(nx);
        m_NodesZ.push_back(nz);

        // the levels above: each node holds its (up to) four children
        while (nx > 1 || nz > 1)
        {
            const uint32_t px = CeilDiv(nx, 2), pz = CeilDiv(nz, 2);
            const std::vector<Range2>& below = m_Heights.back();
            std::vector<Range2> above(static_cast<size_t>(px) * pz, Range2{ std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest() });
            for (uint32_t j = 0; j < nz; ++j)
                for (uint32_t i = 0; i < nx; ++i)
                {
                    const Range2& child = below[static_cast<size_t>(j) * nx + i];
                    Range2& parent = above[static_cast<size_t>(j / 2) * px + i / 2];
                    parent.lo = std::min(parent.lo, child.lo);
                    parent.hi = std::max(parent.hi, child.hi);
                }
            m_Heights.push_back(std::move(above));
            m_NodesX.push_back(px);
            m_NodesZ.push_back(pz);
            nx = px;
            nz = pz;
        }
        m_Levels = static_cast<uint32_t>(m_Heights.size());
    }

    TerrainQuadtree::Range2 TerrainQuadtree::LeafHeights(const Heightfield& ground, uint32_t i, uint32_t j) const
    {
        // every sample of the leaf, its far border included
        const uint32_t leaf = LeafSamples();
        const uint32_t c0 = i * leaf, r0 = j * leaf;
        const uint32_t c1 = std::min(c0 + leaf, m_SampleColumns - 1), r1 = std::min(r0 + leaf, m_SampleRows - 1);
        Range2 range;
        ground.RangeIn(c0, r0, c1, r1, range.lo, range.hi);
        return range;
    }

    void TerrainQuadtree::Refit(const Heightfield& ground, uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1)
    {
        if (Empty() || ground.Columns() != m_SampleColumns || ground.Rows() != m_SampleRows || ground.Spacing() != m_SampleSpacing)
        {
            Build(ground, m_Fine);
            return;
        }
        column1 = std::min(column1, m_SampleColumns - 1);
        row1 = std::min(row1, m_SampleRows - 1);
        if (column0 > column1 || row0 > row1) { m_Version = ground.Version(); return; }

        // the leaves holding these samples (a sample on a border between leaves is in both)
        const uint32_t leaf = LeafSamples();
        uint32_t i0 = column0 == 0 ? 0 : (column0 - 1) / leaf, i1 = std::min(column1 / leaf, m_NodesX[0] - 1);
        uint32_t j0 = row0 == 0 ? 0 : (row0 - 1) / leaf, j1 = std::min(row1 / leaf, m_NodesZ[0] - 1);
        for (uint32_t j = j0; j <= j1; ++j)
            for (uint32_t i = i0; i <= i1; ++i)
                m_Heights[0][static_cast<size_t>(j) * m_NodesX[0] + i] = LeafHeights(ground, i, j);

        // and the nodes above them
        for (uint32_t level = 1; level < m_Levels; ++level)
        {
            i0 /= 2; i1 /= 2; j0 /= 2; j1 /= 2;
            const uint32_t below = level - 1;
            for (uint32_t j = j0; j <= j1; ++j)
                for (uint32_t i = i0; i <= i1; ++i)
                {
                    Range2 r{ std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest() };
                    for (uint32_t dj = 0; dj < 2; ++dj)
                        for (uint32_t di = 0; di < 2; ++di)
                        {
                            const uint32_t ci = 2 * i + di, cj = 2 * j + dj;
                            if (ci >= m_NodesX[below] || cj >= m_NodesZ[below]) continue;
                            const Range2& child = m_Heights[below][static_cast<size_t>(cj) * m_NodesX[below] + ci];
                            r.lo = std::min(r.lo, child.lo);
                            r.hi = std::max(r.hi, child.hi);
                        }
                    m_Heights[level][static_cast<size_t>(j) * m_NodesX[level] + i] = r;
                }
        }
        m_Version = ground.Version();
    }

    TerrainQuadtree::Settings TerrainQuadtree::Sanitize(const Settings& settings) const
    {
        Settings s = settings;
        const float leaf = static_cast<float>(kPatchCells) * m_Spacing;
        // a level's range must hold a whole node of the level above, or two neighbours could be two levels apart
        if (!(s.firstRange >= kMinRangeFactor * leaf)) s.firstRange = kMinRangeFactor * leaf;
        s.morphFraction = std::clamp(s.morphFraction, 0.05f, 0.5f);
        if (!(s.morphFraction == s.morphFraction)) s.morphFraction = 0.3f;
        s.displacement = std::isfinite(s.displacement) ? std::max(s.displacement, 0.0f) : 0.0f;
        return s;
    }

    float TerrainQuadtree::Range(const Settings& settings, uint32_t level) const
    {
        return settings.firstRange * static_cast<float>(1u << std::min(level, 30u));
    }

    // A level slides over the last 'morphFraction' of the stretch between the range below it and its own (the same share at every level,
    // level 0 included, so the shader needs no table).
    float TerrainQuadtree::MorphStart(const Settings& s, uint32_t level) const
    {
        if (level + 1 >= m_Levels) return std::numeric_limits<float>::max();      // the biggest nodes have no coarser grid to slide onto
        return Range(s, level) * (1.0f - 0.5f * s.morphFraction);
    }

    // A hair short of the range: the selection guarantees every vertex where a node meets a coarser one is at least the range away, and the
    // GPU's distance (float, another order of operations) must not fall a rounding error short of finishing the slide there.
    float TerrainQuadtree::MorphEnd(const Settings& s, uint32_t level) const
    {
        if (level + 1 >= m_Levels) return std::numeric_limits<float>::max();
        return Range(s, level) * kMorphEndShare;
    }

    float TerrainQuadtree::MorphFactor(const Settings& s, uint32_t level, float distance) const
    {
        if (level + 1 >= m_Levels) return 0.0f;
        const float start = MorphStart(s, level), end = MorphEnd(s, level);
        return std::clamp((distance - start) / (end - start), 0.0f, 1.0f);
    }

    XMFLOAT3 TerrainQuadtree::VertexPosition(const Heightfield& ground, const Node& node, uint32_t gx, uint32_t gz, const XMFLOAT3& eye,
                                             const Settings& settings) const
    {
        const Settings s = Sanitize(settings);
        const float halfW = 0.5f * static_cast<float>(m_Columns - 1) * m_Spacing, halfD = 0.5f * static_cast<float>(m_Rows - 1) * m_Spacing;
        const float lastColumn = static_cast<float>(m_Columns - 1), lastRow = static_cast<float>(m_Rows - 1);
        // the vertex in samples, clamped to the ground (a node may reach past the far edge: its vertices there fold onto it)
        float c = std::min(static_cast<float>(node.column0 + gx * node.Step()), lastColumn);
        float r = std::min(static_cast<float>(node.row0 + gz * node.Step()), lastRow);
        for (uint32_t level = node.level; level + 1 < m_Levels; ++level)
        {
            const float x = -halfW + c * m_Spacing, z = -halfD + r * m_Spacing;
            const float y = ground.HeightAt(x, z);
            const float dx = x - eye.x, dy = y - eye.y, dz = z - eye.z;
            const float k = MorphFactor(s, level, std::sqrt(dx * dx + dy * dy + dz * dz));
            if (k <= 0.0f) break;
            // onto the grid of the level above: a vertex between two of its points slides toward the lower one
            const float big = static_cast<float>(2u << level);
            c = std::min(c - (c - big * std::floor(c / big)) * k, lastColumn);
            r = std::min(r - (r - big * std::floor(r / big)) * k, lastRow);
            if (k < 1.0f) break;                                // still sliding: the levels above do not move it yet
        }
        const float x = -halfW + c * m_Spacing, z = -halfD + r * m_Spacing;
        return { x, ground.HeightAt(x, z), z };
    }

    TerrainQuadtree::Range2 TerrainQuadtree::HeightsOf(uint32_t level, uint32_t column0, uint32_t row0) const
    {
        const uint32_t cells = kPatchCells << level;
        return m_Heights[level][static_cast<size_t>(row0 / cells) * m_NodesX[level] + column0 / cells];
    }

    BoundingBox TerrainQuadtree::BoxOf(uint32_t level, uint32_t column0, uint32_t row0, float displacement) const
    {
        const uint32_t cells = kPatchCells << level;
        const float x0 = -0.5f * static_cast<float>(m_Columns - 1) * m_Spacing + static_cast<float>(column0) * m_Spacing;
        const float z0 = -0.5f * static_cast<float>(m_Rows - 1) * m_Spacing + static_cast<float>(row0) * m_Spacing;
        const float x1 = x0 + static_cast<float>(std::min(column0 + cells, m_Columns - 1) - column0) * m_Spacing;
        const float z1 = z0 + static_cast<float>(std::min(row0 + cells, m_Rows - 1) - row0) * m_Spacing;
        const Range2 h = HeightsOf(level, column0, row0);
        BoundingBox box;
        BoundingBox::CreateFromPoints(box, XMVectorSet(x0, h.lo - displacement, z0, 0.0f), XMVectorSet(x1, h.hi + displacement, z1, 0.0f));
        return box;
    }

    void TerrainQuadtree::Emit(uint32_t level, uint32_t column0, uint32_t row0, const Settings& s, std::vector<Node>& out) const
    {
        Node node;
        node.column0 = column0;
        node.row0 = row0;
        node.level = level;
        node.morphStart = MorphStart(s, level);
        node.morphEnd = MorphEnd(s, level);
        node.box = BoxOf(level, column0, row0, s.displacement);
        out.push_back(node);
    }

    // CDLOD: false when the node is too far for its level (the caller draws that part coarser); true when it was handled (drawn or culled).
    bool TerrainQuadtree::SelectNode(uint32_t level, uint32_t column0, uint32_t row0, const XMFLOAT3& eye, const Settings& s,
                                     const BoundingFrustum* frustum, std::vector<Node>& out) const
    {
        const BoundingBox box = BoxOf(level, column0, row0, s.displacement);
        if (!box.Intersects(BoundingSphere(eye, Range(s, level)))) return false;
        if (frustum && frustum->Contains(box) == DISJOINT) return true;
        if (level == 0 || !box.Intersects(BoundingSphere(eye, Range(s, level - 1))))
        {
            Emit(level, column0, row0, s, out);
            return true;
        }
        const uint32_t half = kPatchCells << (level - 1);
        for (uint32_t dz = 0; dz < 2; ++dz)
            for (uint32_t dx = 0; dx < 2; ++dx)
            {
                const uint32_t c = column0 + dx * half, r = row0 + dz * half;
                if (c >= m_Columns - 1 || r >= m_Rows - 1) continue;          // past the ground's far edge: no such child
                if (SelectNode(level - 1, c, r, eye, s, frustum, out)) continue;
                // the child is out of its own range: it is drawn at its level all the same, and its vertices, all past their morph end, lie on
                // this node's grid (so it looks like this level, and meets this level's neighbours)
                if (frustum && frustum->Contains(BoxOf(level - 1, c, r, s.displacement)) == DISJOINT) continue;
                Emit(level - 1, c, r, s, out);
            }
        return true;
    }

    void TerrainQuadtree::Select(const XMFLOAT3& eye, const Settings& settings, const BoundingFrustum* frustum, std::vector<Node>& out) const
    {
        out.clear();
        if (Empty()) return;
        const Settings s = Sanitize(settings);
        const uint32_t top = m_Levels - 1;
        const uint32_t cells = kPatchCells << top;
        for (uint32_t j = 0; j < m_NodesZ[top]; ++j)
            for (uint32_t i = 0; i < m_NodesX[top]; ++i)
            {
                const uint32_t c = i * cells, r = j * cells;
                if (SelectNode(top, c, r, eye, s, frustum, out)) continue;
                if (frustum && frustum->Contains(BoxOf(top, c, r, s.displacement)) == DISJOINT) continue;
                Emit(top, c, r, s, out);                    // further than every range: the biggest nodes
            }
    }
}
