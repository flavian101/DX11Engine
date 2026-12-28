#include "dxpch.h"
#include "scene/terrain/CliffMesher.h"
#include "scene/SpaceNoise.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "resources/mesh/MeshBvh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <limits>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kSink = 0.4f;                    // metres the skin goes under the ground where no rock is
        constexpr float kBuried = 0.3f;                  // what is deeper than this is left out
        constexpr int kMostAround = 12;                  // lattice cells the nearest ground is looked for in, each way
        constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
        constexpr uint32_t kMostCells = 160;
        constexpr uint32_t kNoPoint = ~0u;

        float Smooth(float a, float b, float v)
        {
            const float t = std::clamp((v - a) / std::max(b - a, 1e-6f), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        // The height of a sample, the ground going on as it does at the edge past it.
        float HeightOf(const Heightfield& g, int c, int r)
        {
            const int lastC = static_cast<int>(g.Columns()) - 1, lastR = static_cast<int>(g.Rows()) - 1;
            const int cc = std::clamp(c, 0, lastC), rr = std::clamp(r, 0, lastR);
            const auto at = [&](int x, int z) { return g.At(static_cast<uint32_t>(x), static_cast<uint32_t>(z)); };
            float h = at(cc, rr);
            if (c < 0) h += (h - at(1, rr)) * static_cast<float>(-c);
            else if (c > lastC) h += (h - at(lastC - 1, rr)) * static_cast<float>(c - lastC);
            const float across = at(cc, rr);
            if (r < 0) h += (across - at(cc, 1)) * static_cast<float>(-r);
            else if (r > lastR) h += (across - at(cc, lastR - 1)) * static_cast<float>(r - lastR);
            return h;
        }

        // The point of a triangle nearest to the origin.
        XMFLOAT3 Nearest(const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c)
        {
            const auto dot = [](const XMFLOAT3& u, const XMFLOAT3& v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
            const XMFLOAT3 ab{ b.x - a.x, b.y - a.y, b.z - a.z }, ac{ c.x - a.x, c.y - a.y, c.z - a.z };
            const auto on = [&](float v, float w) { return XMFLOAT3{ a.x + ab.x * v + ac.x * w, a.y + ab.y * v + ac.y * w, a.z + ab.z * v + ac.z * w }; };
            const float d1 = -dot(ab, a), d2 = -dot(ac, a);
            if (d1 <= 0.0f && d2 <= 0.0f) return a;
            const float d3 = -dot(ab, b), d4 = -dot(ac, b);
            if (d3 >= 0.0f && d4 <= d3) return b;
            const float vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return on(d1 / (d1 - d3), 0.0f);
            const float d5 = -dot(ab, c), d6 = -dot(ac, c);
            if (d6 >= 0.0f && d5 <= d6) return c;
            const float vb = d5 * d2 - d1 * d6;
            if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return on(0.0f, d2 / (d2 - d6));
            const float va = d3 * d6 - d5 * d4;
            if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) { const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6)); return on(1.0f - w, w); }
            const float all = 1.0f / (va + vb + vc);
            return on(vb * all, vc * all);
        }
    }

    CliffMesher::CliffMesher(CliffInputs inputs) : m_In(std::move(inputs)), m_Rock(m_In.settings)
    {
        m_In.settings.Sanitize();
        if (!m_In.ground || m_In.ground->Columns() < 3 || m_In.ground->Rows() < 3) return;
        const Heightfield& g = *m_In.ground;
        m_Samples = Heightfield::kTile;
        while (m_Samples > 4 && static_cast<float>(m_Samples) * g.Spacing() > 40.0f) m_Samples /= 2;
        m_Size = static_cast<float>(m_Samples) * g.Spacing();
        m_Cells = std::clamp(static_cast<uint32_t>(std::lround(m_Size / m_In.settings.detail)), 8u, kMostCells);
        // the ground is looked at as far round a point as the rock may stand out: fine points for deep rock would cost without end
        while (m_Cells > 8 && (m_Rock.Most() + kSink) * static_cast<float>(m_Cells) > (kMostAround - 1) * m_Size) --m_Cells;
        m_Cell = m_Size / static_cast<float>(m_Cells);
        m_Around = static_cast<int>(std::ceil((m_Rock.Most() + kSink) / m_Cell)) + 1;
        m_Across = (g.Columns() - 1 + m_Samples - 1) / m_Samples;
        m_Along = (g.Rows() - 1 + m_Samples - 1) / m_Samples;
        m_Blur = std::clamp(static_cast<int>(std::lround(m_In.settings.reach / g.Spacing())), 1, 12);
    }

    // The ground a piece is made of, first and last sample (they may lie past the grid).
    void CliffMesher::Samples(uint32_t x, uint32_t z, int& c0, int& r0, int& c1, int& r1) const
    {
        // the lattice reaches past the piece, its heights a sample more, the steepness is spread twice and asks one sample further
        const int more = static_cast<int>(std::ceil(static_cast<float>(1 + m_Around) * m_Cell / m_In.ground->Spacing())) + 2 + 2 * m_Blur + 1;
        c0 = static_cast<int>(x * m_Samples) - more;
        r0 = static_cast<int>(z * m_Samples) - more;
        c1 = static_cast<int>((x + 1) * m_Samples) + more;
        r1 = static_cast<int>((z + 1) * m_Samples) + more;
    }

    bool CliffMesher::SameIn(const CliffMesher& other, uint32_t x, uint32_t z) const
    {
        const CliffInputs& a = m_In;
        const CliffInputs& b = other.m_In;
        if (!a.ground || !b.ground || !(a.settings == b.settings) || a.origin.x != b.origin.x || a.origin.y != b.origin.y || a.origin.z != b.origin.z) return false;
        if (a.ground->Columns() != b.ground->Columns() || a.ground->Rows() != b.ground->Rows() || a.ground->Spacing() != b.ground->Spacing()) return false;
        int c0, r0, c1, r1;
        Samples(x, z, c0, r0, c1, r1);
        const auto low = [](int v) { return static_cast<uint32_t>(std::max(v, 0)); };
        if (!a.ground->SameIn(*b.ground, low(c0), low(r0), low(c1), low(r1))) return false;
        if (!a.settings.onlyPainted || a.paint == b.paint) return true;
        if (!a.paint || !b.paint || a.paint->Columns() != b.paint->Columns() || a.paint->Rows() != b.paint->Rows()) return false;
        const uint32_t layer = static_cast<uint32_t>(std::max(a.settings.rockLayer, 0));
        const uint32_t lastC = std::min(low(c1), a.paint->Columns() - 1), lastR = std::min(low(r1), a.paint->Rows() - 1);
        for (uint32_t r = low(r0); r <= lastR; ++r)
            for (uint32_t c = low(c0); c <= lastC; ++c)
            {
                if (a.paint->SharesTileWith(*b.paint, c, r)) { c |= Splatmap::kTile - 1; continue; }
                if (a.paint->Weight(c, r, layer) != b.paint->Weight(c, r, layer)) return false;
            }
        return true;
    }

    std::shared_ptr<CliffTile> CliffMesher::Make(uint32_t tileX, uint32_t tileZ) const
    {
        if (!m_In.ground || tileX >= m_Across || tileZ >= m_Along) return nullptr;
        const Heightfield& ground = *m_In.ground;
        const CliffSettings& set = m_In.settings;
        const float spacing = ground.Spacing();

        // ---- 1. the ground of this piece and how much of it is rock (0..1), at its samples
        int c0, r0, c1, r1;
        Samples(tileX, tileZ, c0, r0, c1, r1);
        const int wide = c1 - c0 + 1, deep = r1 - r0 + 1;
        std::vector<float> heights(static_cast<size_t>(wide) * deep), rock(heights.size(), 0.0f), spread(heights.size());
        const auto at = [wide](int c, int r) { return static_cast<size_t>(r) * wide + c; };
        for (int r = 0; r < deep; ++r)
            for (int c = 0; c < wide; ++c) heights[at(c, r)] = HeightOf(ground, c0 + c, r0 + r);
        const float from = std::tan(XMConvertToRadians(std::max(set.steep - set.soft * 0.5f, 1.0f)));
        bool any = false;
        for (int r = 1; r + 1 < deep; ++r)
            for (int c = 1; c + 1 < wide; ++c)
            {
                const float dx = (heights[at(c + 1, r)] - heights[at(c - 1, r)]) / (2.0f * spacing), dz = (heights[at(c, r + 1)] - heights[at(c, r - 1)]) / (2.0f * spacing);
                const float slope = std::sqrt(dx * dx + dz * dz);
                if (slope <= from) continue;
                float share = Smooth(set.steep - set.soft * 0.5f, set.steep + set.soft * 0.5f, XMConvertToDegrees(std::atan(slope)));
                if (set.onlyPainted)
                {
                    const uint32_t pc = static_cast<uint32_t>(std::clamp(c0 + c, 0, static_cast<int>(ground.Columns()) - 1));
                    const uint32_t pr = static_cast<uint32_t>(std::clamp(r0 + r, 0, static_cast<int>(ground.Rows()) - 1));
                    const bool fits = m_In.paint && m_In.paint->Columns() == ground.Columns() && m_In.paint->Rows() == ground.Rows();
                    share *= fits ? Smooth(0.2f, 0.7f, static_cast<float>(m_In.paint->Weight(pc, pr, static_cast<uint32_t>(std::max(set.rockLayer, 0)))) / Splatmap::kOne)
                                  : (set.rockLayer <= 0 ? 1.0f : 0.0f);
                }
                rock[at(c, r)] = share;
                any |= share > 0.0f;
            }
        if (!any) return nullptr;
        // spread out twice (a single steep sample comes to nothing, a wall goes on past its foot), once along each way
        for (int pass = 0; pass < 2; ++pass)
        {
            const float part = 1.0f / static_cast<float>(2 * m_Blur + 1);
            const auto blur = [&](const std::vector<float>& in, std::vector<float>& out, bool across)
            {
                for (int r = 0; r < deep; ++r)
                    for (int c = 0; c < wide; ++c)
                    {
                        float sum = 0.0f;
                        for (int k = -m_Blur; k <= m_Blur; ++k)
                            sum += across ? in[at(std::clamp(c + k, 0, wide - 1), r)] : in[at(c, std::clamp(r + k, 0, deep - 1))];
                        out[at(c, r)] = sum * part;
                    }
            };
            // half the reach the second time would be another window: the same one keeps it round enough
            blur(rock, spread, true);
            blur(spread, rock, false);
            if (pass == 0) for (float& v : rock) v = Smooth(0.12f, 0.75f, v);
        }
        for (float& v : rock) v = v < 1e-3f ? 0.0f : Smooth(0.0f, 0.7f, v);         // (whole rock already at the crest, whose edge it has to cover)
        if (ground.HoleCount() > 0)                      // a cave's mouth stays open
            for (int r = 0; r < deep; ++r)
                for (int c = 0; c < wide; ++c)
                    for (int k = 0; k < 4; ++k)
                        if (const int hc = c0 + c - (k & 1), hr = r0 + r - (k >> 1); hc >= 0 && hr >= 0 && ground.IsHole(static_cast<uint32_t>(hc), static_cast<uint32_t>(hr)))
                            rock[at(c, r)] = 0.0f;

        // ---- 2. the lattice: its corners from one cell before the piece to its far side, i and k from -1 to n
        const int n = static_cast<int>(m_Cells), side = n + 2;
        const float x0 = static_cast<float>(tileX) * m_Size - ground.Width() * 0.5f, z0 = static_cast<float>(tileZ) * m_Size - ground.Depth() * 0.5f;
        const float most = m_Rock.Most(), away = most + kSink;
        struct Column
        {
            float height = 0, rock = 0;                  // the ground here; how much rock
            int low = 0, high = -1;                      // the levels its own surface lies between
            int first = 0, count = 0; size_t start = 0;  // the levels kept in 'values'
        };
        // the ground at the lattice's corners, 'm_Around' of them more on every side
        const int around = m_Around, field = side + 2 * around;
        std::vector<float> lattice(static_cast<size_t>(field) * field);
        const auto groundAt = [&](int i, int k) -> float& { return lattice[static_cast<size_t>(k + 1 + around) * field + (i + 1 + around)]; };
        std::vector<Column> columns(static_cast<size_t>(side) * side);
        const auto column = [&](int i, int k) -> Column& { return columns[static_cast<size_t>(k + 1) * side + (i + 1)]; };
        // (a corner on a side is worked out from the piece it belongs to, so that the next piece gets the same number to the last digit)
        const auto along = [&](uint32_t tile, int i, float half) { return static_cast<float>(static_cast<int>(tile) * n + i) * m_Cell - half; };
        for (int k = -1 - around; k <= n + around; ++k)
            for (int i = -1 - around; i <= n + around; ++i)
            {
                const float u = static_cast<float>(static_cast<int>(tileX) * n + i) * static_cast<float>(m_Samples) / static_cast<float>(n);
                const float v = static_cast<float>(static_cast<int>(tileZ) * n + k) * static_cast<float>(m_Samples) / static_cast<float>(n);
                const int cell = static_cast<int>(std::floor(u)), row = static_cast<int>(std::floor(v));
                const float fu = u - static_cast<float>(cell), fv = v - static_cast<float>(row);
                const auto flat = [&](const std::vector<float>& f)
                {
                    const size_t a = at(cell - c0, row - r0);
                    const float low = f[a] + (f[a + 1] - f[a]) * fu, high = f[a + wide] + (f[a + wide + 1] - f[a + wide]) * fu;
                    return low + (high - low) * fv;
                };
                const bool outside = u < -1.001f * m_Cell / spacing || v < -1.001f * m_Cell / spacing
                    || u > static_cast<float>(ground.Columns() - 1) + 1.001f * m_Cell / spacing || v > static_cast<float>(ground.Rows() - 1) + 1.001f * m_Cell / spacing;
                // the ground without its creases (a quadratic spline), never below what is drawn
                const int mc = static_cast<int>(std::floor(u + 0.5f)), mr = static_cast<int>(std::floor(v + 0.5f));
                const float tu = u - static_cast<float>(mc), tv = v - static_cast<float>(mr);
                const float wu[3] = { 0.5f * (0.5f - tu) * (0.5f - tu), 0.75f - tu * tu, 0.5f * (0.5f + tu) * (0.5f + tu) };
                const float wv[3] = { 0.5f * (0.5f - tv) * (0.5f - tv), 0.75f - tv * tv, 0.5f * (0.5f + tv) * (0.5f + tv) };
                float h = 0.0f;
                for (int b = 0; b < 3; ++b)
                    for (int a = 0; a < 3; ++a) h += heights[at(mc - 1 + a - c0, mr - 1 + b - r0)] * wu[a] * wv[b];
                groundAt(i, k) = std::max(h, flat(heights));
                if (i < -1 || k < -1 || i > n || k > n) continue;
                Column& col = column(i, k);
                col.height = groundAt(i, k);
                col.rock = outside ? 0.0f : flat(rock);
            }
        // the levels between which a column's rock can begin or end: as far from any ground around as it may stand out, or as deep as is of interest
        for (int k = -1; k <= n; ++k)
            for (int i = -1; i <= n; ++i)
            {
                Column& col = column(i, k);
                const float out = std::max(most - (1.0f - col.rock) * away, 0.0f) + m_Cell, in = kBuried + 2.0f * m_Cell;
                float high = col.height + out, low = col.height - in;
                if (col.rock > 0.0f)
                    for (int b = -around; b <= around; ++b)
                        for (int a = -around; a <= around; ++a)
                        {
                            const float d2 = static_cast<float>(a * a + b * b) * m_Cell * m_Cell, h = groundAt(i + a, k + b);
                            if (d2 < out * out && h + out > high) high = std::max(high, h + std::sqrt(out * out - d2));
                            if (d2 < in * in && h - in < low) low = std::min(low, h - std::sqrt(in * in - d2));
                        }
                col.low = static_cast<int>(std::floor(low / m_Cell)) - 1;
                col.high = static_cast<int>(std::ceil(high / m_Cell)) + 1;
            }

        // the cells with rock, and the levels each looks at: from the lowest to the highest of its corners
        struct Cell { int low = 0, high = -1; size_t start = 0; };       // low..high: cells, one above another
        std::vector<Cell> cells(static_cast<size_t>(n + 1) * (n + 1));
        const auto cellAt = [&](int i, int k) -> Cell& { return cells[static_cast<size_t>(k + 1) * (n + 1) + (i + 1)]; };
        size_t cellCount = 0;
        for (int k = -1; k < n; ++k)
            for (int i = -1; i < n; ++i)
            {
                Column* c[4] = { &column(i, k), &column(i + 1, k), &column(i, k + 1), &column(i + 1, k + 1) };
                if (c[0]->rock <= 0.0f && c[1]->rock <= 0.0f && c[2]->rock <= 0.0f && c[3]->rock <= 0.0f) continue;
                Cell& cell = cellAt(i, k);
                cell.low = std::min({ c[0]->low, c[1]->low, c[2]->low, c[3]->low });
                cell.high = std::max({ c[0]->high, c[1]->high, c[2]->high, c[3]->high }) - 1;
                cell.start = cellCount;
                cellCount += static_cast<size_t>(cell.high - cell.low + 1);
                for (Column* corner : c)
                {
                    const int last = corner->count > 0 ? std::max(corner->first + corner->count - 1, cell.high + 1) : cell.high + 1;
                    corner->first = corner->count > 0 ? std::min(corner->first, cell.low) : cell.low;
                    corner->count = last - corner->first + 1;
                }
            }
        if (cellCount == 0) return nullptr;

        // how far inside the rock each corner is (metres, about; below 0: outside)
        size_t valueCount = 0;
        for (Column& c : columns) { c.start = valueCount; valueCount += static_cast<size_t>(c.count); }
        std::vector<float> values(valueCount), depths(valueCount);       // (depths: how far under the ground, without any rock)
        std::vector<XMFLOAT3> feet(valueCount);          // from a point to the ground nearest to it
        // the squares of ground around a point, the nearest first, and how high each reaches
        struct Around { int a, b; float d2; };
        std::vector<Around> around_;
        for (int b = -around; b < around; ++b)
            for (int a = -around; a < around; ++a)
            {
                const float dx = static_cast<float>(a >= 0 ? a : -a - 1) * m_Cell, dz = static_cast<float>(b >= 0 ? b : -b - 1) * m_Cell;
                around_.push_back({ a, b, dx * dx + dz * dz });
            }
        std::stable_sort(around_.begin(), around_.end(), [](const Around& p, const Around& q) { return p.d2 < q.d2; });
        std::vector<XMFLOAT2> spans(static_cast<size_t>(field) * field);         // the lowest and the highest of a square
        for (int k = 0; k + 1 < field; ++k)
            for (int i = 0; i + 1 < field; ++i)
            {
                const float* h = &lattice[static_cast<size_t>(k) * field + i];
                spans[static_cast<size_t>(k) * field + i] = { std::min({ h[0], h[1], h[field], h[field + 1] }), std::max({ h[0], h[1], h[field], h[field + 1] }) };
            }
        // How deep under the ground (y at a corner) is, and the place on the ground nearest to it, as seen from it. 'some': any place on the ground, from it.
        const auto depthAt = [&](int i, int k, float y, const XMFLOAT3& some, XMFLOAT3& nearest)
        {
            const float up = groundAt(i, k) - y;
            // (that place says how far to look, no more: what comes out does not depend on it)
            float best = std::min(up * up, (some.x * some.x + some.y * some.y + some.z * some.z) * 1.001f + 1e-6f);
            nearest = up * up <= best ? XMFLOAT3{ 0.0f, up, 0.0f } : some;
            for (const Around& s : around_)
            {
                if (s.d2 >= best) break;
                const XMFLOAT2& span = spans[static_cast<size_t>(k + s.b + 1 + around) * field + (i + s.a + 1 + around)];
                const float above = std::max({ span.x - y, y - span.y, 0.0f });
                if (s.d2 + above * above >= best) continue;
                const float h00 = groundAt(i + s.a, k + s.b) - y, h10 = groundAt(i + s.a + 1, k + s.b) - y;
                const float h01 = groundAt(i + s.a, k + s.b + 1) - y, h11 = groundAt(i + s.a + 1, k + s.b + 1) - y;
                const float x0 = static_cast<float>(s.a) * m_Cell, z0 = static_cast<float>(s.b) * m_Cell, x1 = x0 + m_Cell, z1 = z0 + m_Cell;
                for (const XMFLOAT3& q : { Nearest({ x0, h00, z0 }, { x1, h10, z0 }, { x1, h11, z1 }), Nearest({ x0, h00, z0 }, { x1, h11, z1 }, { x0, h01, z1 }) })
                    if (const float d2 = q.x * q.x + q.y * q.y + q.z * q.z; d2 < best) { best = d2; nearest = q; }
            }
            return up < 0.0f ? -std::sqrt(best) : std::sqrt(best);
        };
        for (int k = -1; k <= n; ++k)
            for (int i = -1; i <= n; ++i)
            {
                const Column& c = column(i, k);
                const float x = along(tileX, i, ground.Width() * 0.5f) + m_In.origin.x, z = along(tileZ, k, ground.Depth() * 0.5f) + m_In.origin.z;
                const float back = (1.0f - c.rock) * away;
                XMFLOAT3 below{ 1e4f, 0.0f, 0.0f };           // the nearest place of the level under this one, as seen from here
                for (int l = 0; l < c.count; ++l)
                {
                    const float y = static_cast<float>(c.first + l) * m_Cell, inside = c.rock > 0.0f ? depthAt(i, k, y, below, feet[c.start + l]) : c.height - y;
                    below = feet[c.start + l];
                    below.y -= m_Cell;
                    // (whatever the rock, it is certain two cells further in or out, and nothing asks how far)
                    float value = inside - back;
                    if (value < 2.5f * m_Cell && value > -(most + 2.5f * m_Cell))
                    {
                        // The rock is asked for at the ground: all the way from there to here it is the same, so what stands out hangs together with it.
                        const XMFLOAT3& q = feet[c.start + l];
                        value = inside - back + m_Rock.Out({ x + q.x, y + q.y + m_In.origin.y, z + q.z });
                    }
                    values[c.start + l] = value != 0.0f ? value : 1e-6f;
                    depths[c.start + l] = inside;
                }
            }

        // ---- 3. a point in every cell the surface goes through, in the middle of where it crosses the cell's edges
        struct Point { XMFLOAT3 position, normal, foot; float inside; uint32_t used; float ground; bool side; };
        std::vector<Point> points;
        std::vector<uint32_t> pointOf(cellCount, kNoPoint);
        const float halfX = ground.Width() * 0.5f, halfZ = ground.Depth() * 0.5f;
        for (int k = -1; k < n; ++k)
            for (int i = -1; i < n; ++i)
            {
                const Cell& cell = cellAt(i, k);
                const Column* c[4] = { &column(i, k), &column(i + 1, k), &column(i, k + 1), &column(i + 1, k + 1) };
                for (int j = cell.low; j <= cell.high; ++j)
                {
                    float v[8];                          // bit 0: x, bit 1: z, bit 2: up
                    int inside = 0;
                    for (int b = 0; b < 8; ++b)
                    {
                        v[b] = values[c[b & 3]->start + static_cast<size_t>(j + (b >> 2) - c[b & 3]->first)];
                        inside += v[b] > 0.0f;
                    }
                    if (inside == 0 || inside == 8) continue;
                    float sum[3] = { 0, 0, 0 };
                    int crossings = 0;
                    for (int axis = 0; axis < 3; ++axis)
                        for (int b = 0; b < 8; ++b)
                        {
                            if (b & (1 << axis)) continue;
                            const int e = b | (1 << axis);
                            if ((v[b] > 0.0f) == (v[e] > 0.0f)) continue;
                            const float t = v[b] / (v[b] - v[e]);
                            for (int a = 0; a < 3; ++a) sum[a] += a == axis ? t : static_cast<float>((b >> a) & 1);
                            ++crossings;
                        }
                    const float fx = sum[0] / crossings, fz = sum[1] / crossings, fy = sum[2] / crossings;
                    const auto rise = [&](int axis) { float d = 0.0f; for (int b = 0; b < 8; ++b) d += b & (1 << axis) ? v[b] : -v[b]; return d; };
                    XMFLOAT3 normal{ -rise(0), -rise(2), -rise(1) };
                    const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
                    normal = length > 1e-12f ? XMFLOAT3{ normal.x / length, normal.y / length, normal.z / length } : XMFLOAT3{ 0, 1, 0 };

                    const auto here = [&](float Column::* f) { return (c[0]->*f * (1 - fx) + c[1]->*f * fx) * (1 - fz) + (c[2]->*f * (1 - fx) + c[3]->*f * fx) * fz; };
                    Point p;
                    p.position = { (static_cast<float>(static_cast<int>(tileX) * n + i) + fx) * m_Cell - halfX, (static_cast<float>(j) + fy) * m_Cell,
                                   (static_cast<float>(static_cast<int>(tileZ) * n + k) + fz) * m_Cell - halfZ };
                    p.normal = normal;
                    p.inside = 0.0f;
                    p.foot = p.position;
                    for (int b = 0; b < 8; ++b)
                    {
                        const size_t corner = c[b & 3]->start + static_cast<size_t>(j + (b >> 2) - c[b & 3]->first);
                        const float part = (b & 1 ? fx : 1 - fx) * (b & 2 ? fz : 1 - fz) * (b & 4 ? fy : 1 - fy);
                        p.inside += depths[corner] * part;
                        p.foot = { p.foot.x + feet[corner].x * part, p.foot.y + feet[corner].y * part, p.foot.z + feet[corner].z * part };
                    }
                    p.ground = here(&Column::rock);
                    p.used = kNoPoint;
                    p.side = i < 0 || k < 0 || i == n - 1 || k == n - 1;
                    pointOf[cell.start + static_cast<size_t>(j - cell.low)] = static_cast<uint32_t>(points.size());
                    points.push_back(p);
                }
            }

        // ---- 4. a square round every edge of the lattice that goes in or out; the edges that start in this piece are its own
        std::vector<uint32_t> indices;
        std::vector<uint32_t> order;                     // the points the triangles use, as they first do
        const auto pointIn = [&](int i, int j, int k)
        {
            const Cell& cell = cellAt(i, k);
            return j < cell.low || j > cell.high ? kNoPoint : pointOf[cell.start + static_cast<size_t>(j - cell.low)];
        };
        const auto triangle = [&](uint32_t a, uint32_t b, uint32_t c)
        {
            if (points[a].inside > kBuried && points[b].inside > kBuried && points[c].inside > kBuried) return;
            for (const uint32_t p : { a, b, c })
            {
                if (points[p].used == kNoPoint) { points[p].used = static_cast<uint32_t>(order.size()); order.push_back(p); }
                indices.push_back(points[p].used);
            }
        };
        const auto square = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d, bool turned)
        {
            if (a == kNoPoint || b == kNoPoint || c == kNoPoint || d == kNoPoint) return;
            if (turned) std::swap(b, d);
            const auto apart = [&](uint32_t p, uint32_t q)
            {
                const XMFLOAT3 &m = points[p].position, &o = points[q].position;
                return (m.x - o.x) * (m.x - o.x) + (m.y - o.y) * (m.y - o.y) + (m.z - o.z) * (m.z - o.z);
            };
            if (apart(a, c) <= apart(b, d)) { triangle(a, b, c); triangle(a, c, d); }
            else { triangle(a, b, d); triangle(b, c, d); }
        };
        for (int k = 0; k < n; ++k)
            for (int i = 0; i < n; ++i)
            {
                const Column& c = column(i, k);
                const Column& nextX = column(i + 1, k);
                const Column& nextZ = column(i, k + 1);
                for (int l = 0; l < c.count; ++l)
                {
                    const int j = c.first + l;
                    const bool in = values[c.start + l] > 0.0f;
                    const auto crosses = [&](const Column& o, int level) { return level >= o.first && level < o.first + o.count && (values[o.start + static_cast<size_t>(level - o.first)] > 0.0f) != in; };
                    if (crosses(nextX, j)) square(pointIn(i, j - 1, k - 1), pointIn(i, j, k - 1), pointIn(i, j, k), pointIn(i, j - 1, k), !in);
                    if (crosses(c, j + 1)) square(pointIn(i - 1, j, k - 1), pointIn(i - 1, j, k), pointIn(i, j, k), pointIn(i, j, k - 1), !in);
                    if (crosses(nextZ, j)) square(pointIn(i - 1, j - 1, k), pointIn(i, j - 1, k), pointIn(i, j, k), pointIn(i - 1, j, k), !in);
                }
            }
        if (indices.empty()) return nullptr;

        // ---- 5. the mesh
        auto tile = std::make_shared<CliffTile>();
        tile->x = tileX;
        tile->z = tileZ;
        tile->triangles = indices.size() / 3;
        auto vertices = std::make_unique<VertexData>(VertexLayout::CreateTerrainCliff());
        vertices->Resize(order.size());
        struct Vertex { XMFLOAT3 position, normal; uint8_t data[4]; };
        static_assert(sizeof(Vertex) == 28);
        Vertex* out = static_cast<Vertex*>(vertices->GetVertexData());
        std::vector<uint8_t> keep(order.size(), 0);
        XMVECTOR low = XMVectorReplicate(FLT_MAX), high = XMVectorReplicate(-FLT_MAX);
        for (size_t i = 0; i < order.size(); ++i)
        {
            const Point& p = points[order[i]];
            const XMFLOAT3 world{ p.position.x + m_In.origin.x, p.position.y + m_In.origin.y, p.position.z + m_In.origin.z };
            const CliffRock::Look look = m_Rock.At({ p.foot.x + m_In.origin.x, p.foot.y + m_In.origin.y, p.foot.z + m_In.origin.z });
            // (what is steep is rock whatever is painted under it; the flatter skin goes over into the ground)
            const float share = std::max({ Smooth(0.05f, 0.9f, -p.inside), Smooth(0.6f, 0.95f, p.ground), 1.0f - Smooth(0.55f, 0.8f, p.normal.y) });
            const float hollow = std::min(look.crack * 0.9f + 0.55f * (1.0f - Smooth(0.0f, 0.55f, look.out / most)), 1.0f) * set.cavity * share;
            const float ragged = 0.16f * SpaceNoise::Fbm({ world.x * 0.45f, world.y * 0.45f, world.z * 0.45f }, 2, set.seed + 71u);
            const float cover = set.cover > 0.0f ? Smooth(0.94f - 0.42f * set.cover, 1.02f - 0.32f * set.cover, p.normal.y + ragged) : 0.0f;
            const auto byte = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            out[i] = { p.position, p.normal, { byte(share), byte(1.0f - hollow * 0.8f), byte(0.5f + 0.5f * look.tone * set.variation * share), byte(cover) } };
            keep[i] = p.side;
            low = XMVectorMin(low, XMLoadFloat3(&p.position));
            high = XMVectorMax(high, XMLoadFloat3(&p.position));
        }
        DirectX::BoundingBox::CreateFromPoints(tile->box, low, high);
        // the rim, under the ground, stays there as well: a coarser level would lift it out here and there
        std::vector<uint64_t> edges;
        edges.reserve(indices.size());
        for (size_t i = 0; i < indices.size(); i += 3)
            for (size_t k = 0; k < 3; ++k)
            {
                const uint64_t a = indices[i + k], b = indices[i + (k + 1) % 3];
                edges.push_back(std::min(a, b) << 32 | std::max(a, b));
            }
        std::sort(edges.begin(), edges.end());
        for (size_t i = 0, next; i < edges.size(); i = next)
        {
            for (next = i + 1; next < edges.size() && edges[next] == edges[i]; ++next) {}
            if (next - i == 1) keep[edges[i] >> 32] = keep[edges[i] & 0xffffffffu] = 1;
        }
        auto indexData = std::make_unique<IndexData>(order.size() <= 65535 ? IndexType::UInt16 : IndexType::UInt32);
        if (order.size() <= 65535) indexData->SetIndices(std::vector<uint16_t>(indices.begin(), indices.end()));
        else indexData->SetIndices(indices);
        tile->resource = std::make_shared<MeshResource>("Cliff " + std::to_string(tileX) + ", " + std::to_string(tileZ));
        tile->resource->SetVertexData(std::move(vertices));
        tile->resource->SetIndexData(std::move(indexData));
        tile->resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        tile->resource->GetIndexData()->OptimizeForCache(order.size());
        LodSettings lods;
        lods.levels = 5;
        lods.reduction = 0.36f;
        lods.minTriangles = 128;
        lods.maxError = 0.06f;
        lods.normalWeight = 0.15f;                       // (at 0.5 a far wall is drawn finer than it needs to be, at 0.02 its ledges melt)
        lods.keep = &keep;                               // (the sides: the next piece may be drawn at another level)
        tile->resource->GenerateLods(lods);

        // ---- 6. as seen from above
        tile->top.assign(static_cast<size_t>(n + 1) * (n + 1), kNone);
        for (int k = 0; k <= n; ++k)
            for (int i = 0; i <= n; ++i)
            {
                const Column& c = column(i, k);
                for (int l = c.count - 2; l >= 0; --l)
                {
                    const float below = values[c.start + l], above = values[c.start + l + 1];
                    if (below <= 0.0f) continue;
                    const float y = (static_cast<float>(c.first + l) + (above < 0.0f ? below / (below - above) : 1.0f)) * m_Cell;
                    if (y > ground.HeightAt(x0 + static_cast<float>(i) * m_Cell, z0 + static_cast<float>(k) * m_Cell) + 0.02f) tile->top[static_cast<size_t>(k) * (n + 1) + i] = y;
                    break;
                }
            }
        return tile;
    }

    // ================================================================== CliffSkin
    CliffSkin::CliffSkin(std::shared_ptr<const CliffMesher> from, std::vector<std::shared_ptr<CliffTile>> tiles) : m_From(std::move(from))
    {
        m_Grid.resize(static_cast<size_t>(m_From->Across()) * m_From->Along());
        for (std::shared_ptr<CliffTile>& t : tiles)
        {
            if (!t) continue;
            m_Triangles += t->triangles;
            m_Grid[static_cast<size_t>(t->z) * m_From->Across() + t->x] = t;
            m_Tiles.push_back(std::move(t));
        }
    }

    std::shared_ptr<CliffTile> CliffSkin::TileAt(uint32_t x, uint32_t z) const
    {
        return x < m_From->Across() && z < m_From->Along() ? m_Grid[static_cast<size_t>(z) * m_From->Across() + x] : nullptr;
    }

    CliffSkin::Above CliffSkin::At(float x, float z, float& height, XMFLOAT3& normal) const
    {
        const Heightfield& ground = *m_From->Inputs().ground;
        const float u = (x + ground.Width() * 0.5f) / m_From->Cell(), v = (z + ground.Depth() * 0.5f) / m_From->Cell();
        const int n = static_cast<int>(m_From->Cells());
        if (!(u >= 0.0f && v >= 0.0f) || u >= static_cast<float>(m_From->Across()) * n || v >= static_cast<float>(m_From->Along()) * n) return Above::Ground;
        const int gi = static_cast<int>(u), gk = static_cast<int>(v);
        const CliffTile* tile = m_Grid[static_cast<size_t>(gk / n) * m_From->Across() + gi / n].get();
        if (!tile) return Above::Ground;
        const int i = gi % n, k = gk % n;
        float h[4];
        int bare = 0;
        for (int b = 0; b < 4; ++b)
        {
            h[b] = tile->top[static_cast<size_t>(k + (b >> 1)) * (n + 1) + i + (b & 1)];
            if (!std::isfinite(h[b]))
            {
                ++bare;
                h[b] = ground.HeightAt(static_cast<float>(gi + (b & 1)) * m_From->Cell() - ground.Width() * 0.5f, static_cast<float>(gk + (b >> 1)) * m_From->Cell() - ground.Depth() * 0.5f);
            }
        }
        if (bare == 4) return Above::Ground;
        const float fu = u - static_cast<float>(gi), fv = v - static_cast<float>(gk);
        height = (h[0] * (1 - fu) + h[1] * fu) * (1 - fv) + (h[2] * (1 - fu) + h[3] * fu) * fv;
        if (bare > 0 && height < ground.HeightAt(x, z) + 0.02f) return Above::Ground;
        if (std::max({ h[0], h[1], h[2], h[3] }) - std::min({ h[0], h[1], h[2], h[3] }) > 1.6f * m_From->Cell()) return Above::Broken;
        const float dx = ((h[1] - h[0]) * (1 - fv) + (h[3] - h[2]) * fv) / m_From->Cell(), dz = ((h[2] - h[0]) * (1 - fu) + (h[3] - h[1]) * fu) / m_From->Cell();
        const float length = std::sqrt(dx * dx + 1.0f + dz * dz);
        normal = { -dx / length, 1.0f / length, -dz / length };
        return Above::Rock;
    }

    bool CliffSkin::Raycast(const XMFLOAT3& origin, const XMFLOAT3& direction, float most, bool wait, float& distance, XMFLOAT3& normal) const
    {
        const XMVECTOR o = XMLoadFloat3(&origin), d = XMLoadFloat3(&direction);
        const float length = XMVectorGetX(XMVector3Length(d));
        if (length < 1e-12f) return false;
        bool found = false;
        for (const std::shared_ptr<CliffTile>& tile : m_Tiles)
        {
            float entry = 0.0f;
            if (tile->box.Contains(o) == DISJOINT && (!tile->box.Intersects(o, d / length, entry) || entry > most * length)) continue;
            const std::shared_ptr<const MeshBvh> tree = wait ? tile->resource->GetBvh() : tile->resource->PrepareBvh();
            MeshBvh::Hit hit;
            if (!tree || !tree->Raycast(o, d, most, nullptr, 0, hit)) continue;
            most = distance = hit.t;
            const MeshBvh::Triangle t = tree->TriangleAt(hit.triangle);
            const XMVECTOR a = XMLoadFloat3(&t.a);
            XMStoreFloat3(&normal, XMVector3Normalize(XMVector3Cross(XMLoadFloat3(&t.b) - a, XMLoadFloat3(&t.c) - a)));
            found = true;
        }
        return found;
    }
}
