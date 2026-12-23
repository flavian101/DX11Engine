#include "dxpch.h"
#include "ConvexPieces.h"
#include "PhysicsShape.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>

namespace DXEngine
{
    using DirectX::XMFLOAT3;

    namespace ConvexPieces
    {
        namespace
        {
            constexpr int kDirections = 96;                      // a piece's wrap is measured by its furthest point in each
            using Furthest = std::array<XMFLOAT3, kDirections>;

            const std::array<XMFLOAT3, kDirections>& Directions()
            {
                static const std::array<XMFLOAT3, kDirections> all = []
                {
                    std::array<XMFLOAT3, kDirections> d{};
                    for (int i = 0; i < kDirections; ++i)        // spread evenly over the sphere
                    {
                        const float y = 1.0f - (i + 0.5f) * 2.0f / kDirections, r = std::sqrt(1.0f - y * y), turn = i * 2.39996323f;
                        d[i] = { std::cos(turn) * r, y, std::sin(turn) * r };
                    }
                    return d;
                }();
                return all;
            }

            float Dot(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

            struct Box { int lo[3]; int hi[3]; };                // cubes, 'hi' not included

            struct Piece
            {
                std::vector<int> cubes;
                Furthest furthest{};
                float wrap = 0.0f;                               // the volume of its wrap, in cubes
                float Air() const { return std::max(0.0f, wrap - static_cast<float>(cubes.size())); }
                Box box{};                                       // what the cuts left it
                std::vector<int> leaves;                         // (at the end) the pieces it was put together from
                bool done = false;
            };

            class Cutter
            {
            public:
                Cutter(const std::vector<XMFLOAT3>& corners, const Settings& settings) : m_Corners(corners), m_Settings(settings) {}

                std::vector<std::vector<XMFLOAT3>> Run()
                {
                    if (!Fill()) return {};
                    Piece whole;
                    whole.box = { { 0, 0, 0 }, { m_N[0], m_N[1], m_N[2] } };
                    for (int i = 0; i < static_cast<int>(m_Solid.size()); ++i) if (m_Solid[i]) whole.cubes.push_back(i);
                    if (whole.cubes.empty()) return {};
                    Measure(whole);
                    m_Whole = whole.wrap;
                    m_Least = std::max<size_t>(2, whole.cubes.size() / 1000);

                    std::vector<Piece> pieces;
                    pieces.push_back(std::move(whole));
                    CutUp(pieces);
                    PutTogether(pieces);
                    return Points(pieces);
                }

            private:
                int At(int x, int y, int z) const { return (y * m_N[2] + z) * m_N[0] + x; }
                void Place(int cube, int out[3]) const
                {
                    out[0] = cube % m_N[0];
                    const int row = cube / m_N[0];
                    out[2] = row % m_N[2];
                    out[1] = row / m_N[2];
                }

                // ---- the model as cubes
                bool Fill()
                {
                    XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
                    for (const XMFLOAT3& p : m_Corners)
                    {
                        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
                        lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
                        hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
                    }
                    if (m_Corners.size() < 3) return false;
                    const float size[3] = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z };
                    const float longest = std::max({ size[0], size[1], size[2] });
                    if (!(longest > 1e-4f)) return false;
                    // (a thin thing counts as at least a cube thick, and no side gets more than 96)
                    const float least = longest / 96.0f;
                    const float volume = std::max(size[0], least) * std::max(size[1], least) * std::max(size[2], least);
                    m_Size = std::max(std::cbrt(volume / static_cast<float>(std::max<size_t>(m_Settings.cubes, 64))), least);
                    // one empty cube all round, for the outside to flow through
                    const float from[3] = { lo.x, lo.y, lo.z };
                    for (int a = 0; a < 3; ++a)
                    {
                        const int inside = std::max(1, static_cast<int>(std::ceil(size[a] / m_Size - 1e-3f)));
                        m_N[a] = inside + 2;
                        m_From[a] = from[a] - m_Size - (static_cast<float>(inside) * m_Size - size[a]) * 0.5f;
                    }
                    const size_t count = static_cast<size_t>(m_N[0]) * m_N[1] * m_N[2];
                    std::vector<uint8_t> skin(count, 0);
                    for (size_t t = 0; t + 2 < m_Corners.size(); t += 3) Mark(&m_Corners[t], skin);

                    // the outside, from the corner of the grid
                    std::vector<uint8_t> outside(count, 0);
                    std::vector<int> open{ 0 };
                    outside[0] = 1;
                    while (!open.empty())
                    {
                        const int cube = open.back();
                        open.pop_back();
                        Neighbours(cube, [&](int n) { if (!outside[n] && !skin[n]) { outside[n] = 1; open.push_back(n); } });
                    }
                    // Open from below only (a scanned statue has no floor): closed all the same. A cube is covered when the model is somewhere
                    // on all four sides of it and above it.
                    std::vector<uint8_t> covered(count, 0);
                    const int nx = m_N[0], ny = m_N[1], nz = m_N[2];
                    const auto sweep = [&](int n1, int n2, int n3, uint8_t bit, auto&& index)
                    {
                        for (int a = 0; a < n1; ++a) for (int b = 0; b < n2; ++b)
                        {
                            bool met = false;
                            for (int c = 0; c < n3; ++c)
                            {
                                const int i = index(a, b, c);
                                met = met || skin[i];
                                if (met) covered[i] |= bit;
                            }
                        }
                    };
                    sweep(ny, nz, nx, 1, [&](int y, int z, int x) { return At(x, y, z); });
                    sweep(ny, nz, nx, 2, [&](int y, int z, int x) { return At(nx - 1 - x, y, z); });
                    sweep(ny, nx, nz, 4, [&](int y, int x, int z) { return At(x, y, z); });
                    sweep(ny, nx, nz, 8, [&](int y, int x, int z) { return At(x, y, nz - 1 - z); });
                    sweep(nx, nz, ny, 16, [&](int x, int z, int y) { return At(x, ny - 1 - y, z); });
                    m_Solid.resize(count);
                    for (size_t i = 0; i < count; ++i) m_Solid[i] = skin[i] || !outside[i] || covered[i] == 31;
                    m_Seen.assign(count, 0);
                    m_RowStamp.assign(static_cast<size_t>(ny) * nz, 0);
                    m_RowEnds.resize(static_cast<size_t>(ny) * nz);
                    return true;
                }

                template<class F> void Neighbours(int cube, F&& f) const
                {
                    int p[3];
                    Place(cube, p);
                    const int step[3] = { 1, m_N[0] * m_N[2], m_N[0] };
                    for (int a = 0; a < 3; ++a)
                    {
                        if (p[a] > 0) f(cube - step[a]);
                        if (p[a] + 1 < m_N[a]) f(cube + step[a]);
                    }
                }

                // every cube the triangle passes through
                void Mark(const XMFLOAT3* t, std::vector<uint8_t>& skin) const
                {
                    float v[3][3];                               // in cubes
                    int lo[3], hi[3];
                    for (int k = 0; k < 3; ++k)
                    {
                        const float p[3] = { t[k].x, t[k].y, t[k].z };
                        for (int a = 0; a < 3; ++a) v[k][a] = (p[a] - m_From[a]) / m_Size;
                    }
                    for (int a = 0; a < 3; ++a)
                    {
                        const auto [least, most] = std::minmax({ v[0][a], v[1][a], v[2][a] });
                        lo[a] = std::clamp(static_cast<int>(least), 1, m_N[a] - 2);
                        hi[a] = std::clamp(static_cast<int>(most), 1, m_N[a] - 2);
                    }
                    if (lo[0] == hi[0] && lo[1] == hi[1] && lo[2] == hi[2]) { skin[At(lo[0], lo[1], lo[2])] = 1; return; }

                    const float e[3][3] = { { v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2] },
                                            { v[2][0] - v[1][0], v[2][1] - v[1][1], v[2][2] - v[1][2] },
                                            { v[0][0] - v[2][0], v[0][1] - v[2][1], v[0][2] - v[2][2] } };
                    const float n[3] = { e[0][1] * e[1][2] - e[0][2] * e[1][1], e[0][2] * e[1][0] - e[0][0] * e[1][2], e[0][0] * e[1][1] - e[0][1] * e[1][0] };
                    const float reach = 0.5f * (std::fabs(n[0]) + std::fabs(n[1]) + std::fabs(n[2]));
                    for (int y = lo[1]; y <= hi[1]; ++y) for (int z = lo[2]; z <= hi[2]; ++z) for (int x = lo[0]; x <= hi[0]; ++x)
                    {
                        const float c[3] = { x + 0.5f, y + 0.5f, z + 0.5f };
                        if (std::fabs(n[0] * (v[0][0] - c[0]) + n[1] * (v[0][1] - c[1]) + n[2] * (v[0][2] - c[2])) > reach + 1e-5f) continue;
                        // the nine directions across an edge of the triangle and one of the cube
                        bool apart = false;
                        for (int k = 0; k < 3 && !apart; ++k)
                            for (int a = 0; a < 3 && !apart; ++a)
                            {
                                const int b = (a + 1) % 3, d = (a + 2) % 3;
                                const float ab = -e[k][d], ad = e[k][b];
                                float least = FLT_MAX, most = -FLT_MAX;
                                for (int i = 0; i < 3; ++i)
                                {
                                    const float at = ab * (v[i][b] - c[b]) + ad * (v[i][d] - c[d]);
                                    least = std::min(least, at);
                                    most = std::max(most, at);
                                }
                                const float half = 0.5f * (std::fabs(ab) + std::fabs(ad)) + 1e-5f;
                                apart = least > half || most < -half;
                            }
                        if (!apart) skin[At(x, y, z)] = 1;
                    }
                }

                // ---- how big its wrap is
                void Measure(Piece& piece)
                {
                    // of every row along x only its two ends matter
                    ++m_Stamp;
                    m_Rows.clear();
                    for (int cube : piece.cubes)
                    {
                        const int row = cube / m_N[0], x = cube % m_N[0];
                        if (m_RowStamp[row] != m_Stamp) { m_RowStamp[row] = m_Stamp; m_RowEnds[row] = { x, x + 1 }; m_Rows.push_back(row); }
                        else { m_RowEnds[row].first = std::min(m_RowEnds[row].first, x); m_RowEnds[row].second = std::max(m_RowEnds[row].second, x + 1); }
                    }
                    const auto& directions = Directions();
                    for (int d = 0; d < kDirections; ++d)
                    {
                        const XMFLOAT3 to = directions[d];
                        const int up = to.y > 0.0f ? 1 : 0, along = to.z > 0.0f ? 1 : 0;
                        float best = -FLT_MAX;
                        for (int row : m_Rows)
                        {
                            const XMFLOAT3 p(static_cast<float>(to.x > 0.0f ? m_RowEnds[row].second : m_RowEnds[row].first), static_cast<float>(row / m_N[2] + up),
                                             static_cast<float>(row % m_N[2] + along));
                            if (const float at = Dot(p, to); at > best) { best = at; piece.furthest[d] = p; }
                        }
                    }
                    piece.wrap = PhysicsShapes::HullVolume(piece.furthest.data(), piece.furthest.size());
                }

                // What hangs together, the largest first; more than 'most' of them: the smallest ones count as one. Scraps go.
                std::vector<std::vector<int>> Groups(const std::vector<int>& cubes, size_t most)
                {
                    const uint32_t in = ++m_SeenStamp, taken = ++m_SeenStamp;
                    for (int c : cubes) m_Seen[c] = in;
                    std::vector<std::vector<int>> groups;
                    for (int c : cubes)
                    {
                        if (m_Seen[c] != in) continue;
                        std::vector<int> group{ c };
                        m_Seen[c] = taken;
                        for (size_t i = 0; i < group.size(); ++i)
                            Neighbours(group[i], [&](int n) { if (m_Seen[n] == in) { m_Seen[n] = taken; group.push_back(n); } });
                        if (group.size() >= m_Least) groups.push_back(std::move(group));
                    }
                    std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });
                    while (groups.size() > std::max<size_t>(most, 1))
                    {
                        std::vector<int>& last = groups[groups.size() - 2];
                        last.insert(last.end(), groups.back().begin(), groups.back().end());
                        groups.pop_back();
                    }
                    return groups;
                }

                // ---- cutting
                void CutUp(std::vector<Piece>& pieces)
                {
                    const size_t most = std::max<size_t>(m_Settings.mostPieces, 1) * 2;          // more than wanted: some go together again
                    while (pieces.size() < most)
                    {
                        Piece* worst = nullptr;
                        for (Piece& p : pieces)
                            if (!p.done && p.Air() > m_Settings.air * m_Whole && (!worst || p.Air() > worst->Air())) worst = &p;
                        if (!worst) return;

                        std::vector<Piece> best;
                        float bestScore = FLT_MAX;
                        const size_t room = most - pieces.size() + 1;
                        const auto attempt = [&](int axis, int at)
                        {
                            std::vector<Piece> parts;
                            float score = 0.0f;
                            size_t sizes[2] = { 0, 0 };
                            for (int side = 0; side < (axis < 0 ? 1 : 2); ++side)
                            {
                                std::vector<int> half;
                                if (axis < 0) half = worst->cubes;
                                else
                                    for (int c : worst->cubes)
                                    {
                                        int p[3];
                                        Place(c, p);
                                        if ((p[axis] >= at) == (side == 1)) half.push_back(c);
                                    }
                                sizes[side] = half.size();
                                for (std::vector<int>& group : Groups(half, axis < 0 ? room : std::max<size_t>(1, room / 2)))
                                {
                                    Piece part;
                                    part.cubes = std::move(group);
                                    part.box = worst->box;
                                    if (axis >= 0) (side == 0 ? part.box.hi : part.box.lo)[axis] = at;
                                    Measure(part);
                                    score += part.wrap;
                                    parts.push_back(std::move(part));
                                }
                            }
                            if (parts.size() < 2) return;
                            // even halves when it makes no other difference (a ring: only the second cut helps)
                            if (axis >= 0) score += 0.02f * worst->wrap * std::fabs(static_cast<float>(sizes[0]) - static_cast<float>(sizes[1])) / static_cast<float>(worst->cubes.size());
                            if (score < bestScore) { bestScore = score; best = std::move(parts); }
                        };

                        attempt(-1, 0);                          // it may be several things already
                        if (best.empty())
                        {
                            int lo[3] = { INT_MAX, INT_MAX, INT_MAX }, hi[3] = { 0, 0, 0 };
                            for (int c : worst->cubes)
                            {
                                int p[3];
                                Place(c, p);
                                for (int a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], p[a]); hi[a] = std::max(hi[a], p[a] + 1); }
                            }
                            for (int a = 0; a < 3; ++a)
                            {
                                const int length = hi[a] - lo[a], step = std::max(1, length / 8);
                                for (int at = lo[a] + step; at < hi[a]; at += step) attempt(a, at);
                            }
                            // then exactly there: just above the base, just beside the neck
                            if (!best.empty())
                            {
                                int axis = 0, at = 0;
                                for (int a = 0; a < 3; ++a)
                                    for (const Piece& p : best)
                                        if (p.box.lo[a] != worst->box.lo[a]) { axis = a; at = p.box.lo[a]; }
                                for (int step = std::max(1, (hi[axis] - lo[axis]) / 8) / 2; step >= 1; step /= 2)
                                {
                                    const float before = bestScore;
                                    int better = at;
                                    for (int to : { at - step, at + step })
                                        if (to > lo[axis] && to < hi[axis]) { const float was = bestScore; attempt(axis, to); if (bestScore < was) better = to; }
                                    if (bestScore < before) at = better;
                                }
                            }
                        }
                        if (best.empty()) { worst->done = true; continue; }
                        *worst = std::move(best.front());
                        for (size_t i = 1; i < best.size(); ++i) pieces.push_back(std::move(best[i]));
                    }
                }

                // ---- pieces that are as good as one, and the cheapest ones while there are too many
                void PutTogether(std::vector<Piece>& pieces)
                {
                    m_Owner.assign(m_Solid.size(), -1);
                    m_Boxes.clear();
                    for (size_t i = 0; i < pieces.size(); ++i)
                    {
                        for (int c : pieces[i].cubes) m_Owner[c] = static_cast<int>(i);
                        m_Boxes.push_back(pieces[i].box);
                        pieces[i].leaves = { static_cast<int>(i) };
                    }
                    const auto together = [](const Piece& a, const Piece& b, Furthest& out)
                    {
                        const auto& directions = Directions();
                        for (int d = 0; d < kDirections; ++d)
                            out[d] = Dot(a.furthest[d], directions[d]) >= Dot(b.furthest[d], directions[d]) ? a.furthest[d] : b.furthest[d];
                        return PhysicsShapes::HullVolume(out.data(), out.size());
                    };
                    // the air two pieces would take in between them
                    const auto cost = [&](size_t i, size_t j) { Furthest f; return together(pieces[i], pieces[j], f) - pieces[i].wrap - pieces[j].wrap; };
                    std::vector<std::vector<float>> costs(pieces.size());
                    for (size_t i = 0; i < pieces.size(); ++i) for (size_t j = 0; j < i; ++j) costs[i].push_back(cost(i, j));
                    while (pieces.size() > 1)
                    {
                        size_t a = 1, b = 0;
                        for (size_t i = 0; i < pieces.size(); ++i) for (size_t j = 0; j < i; ++j) if (costs[i][j] < costs[a][b]) { a = i; b = j; }
                        if (pieces.size() <= m_Settings.mostPieces && costs[a][b] > m_Settings.air * 0.25f * m_Whole) break;
                        Furthest f;
                        pieces[b].wrap = together(pieces[a], pieces[b], f);
                        pieces[b].furthest = f;
                        pieces[b].leaves.insert(pieces[b].leaves.end(), pieces[a].leaves.begin(), pieces[a].leaves.end());
                        pieces.erase(pieces.begin() + static_cast<ptrdiff_t>(a));
                        costs.erase(costs.begin() + static_cast<ptrdiff_t>(a));
                        for (size_t i = a; i < costs.size(); ++i) costs[i].erase(costs[i].begin() + static_cast<ptrdiff_t>(a));
                        for (size_t i = 0; i < pieces.size(); ++i) if (i != b) costs[std::max(i, b)][std::min(i, b)] = cost(std::max(i, b), std::min(i, b));
                    }
                }

                // ---- the model's own points, cut off at the planes
                std::vector<std::vector<XMFLOAT3>> Points(const std::vector<Piece>& pieces) const
                {
                    std::vector<int> pieceOf(m_Boxes.size(), -1);
                    for (size_t i = 0; i < pieces.size(); ++i) for (int leaf : pieces[i].leaves) pieceOf[leaf] = static_cast<int>(i);
                    std::vector<std::vector<XMFLOAT3>> points(pieces.size());
                    if (pieces.size() == 1) { points[0] = m_Corners; return points; }

                    std::vector<Box> boxes;                      // pieces that one cut separated share a box
                    for (const Box& b : m_Boxes)
                        if (std::none_of(boxes.begin(), boxes.end(), [&](const Box& o) { return std::equal(o.lo, o.lo + 3, b.lo) && std::equal(o.hi, o.hi + 3, b.hi); })) boxes.push_back(b);
                    std::vector<XMFLOAT3> polygon, next;
                    for (const Box& box : boxes)
                    {
                        float lo[3], hi[3];
                        for (int a = 0; a < 3; ++a)              // (the grid's own edge cuts nothing)
                        {
                            lo[a] = box.lo[a] <= 0 ? -FLT_MAX : m_From[a] + box.lo[a] * m_Size;
                            hi[a] = box.hi[a] >= m_N[a] ? FLT_MAX : m_From[a] + box.hi[a] * m_Size;
                        }
                        for (size_t t = 0; t + 2 < m_Corners.size(); t += 3)
                        {
                            const XMFLOAT3* c = &m_Corners[t];
                            bool out = false, cut = false;
                            for (int a = 0; a < 3 && !out; ++a)
                            {
                                const float v0 = (&c[0].x)[a], v1 = (&c[1].x)[a], v2 = (&c[2].x)[a];
                                const float least = std::min({ v0, v1, v2 }), most = std::max({ v0, v1, v2 });
                                out = most < lo[a] || least > hi[a];
                                cut = cut || least < lo[a] || most > hi[a];
                            }
                            if (out) continue;
                            polygon.assign(c, c + 3);
                            for (int a = 0; cut && a < 3; ++a)
                                for (int side = 0; side < 2; ++side)
                                {
                                    const float plane = side ? hi[a] : lo[a], sign = side ? -1.0f : 1.0f;
                                    if (std::fabs(plane) == FLT_MAX) continue;
                                    next.clear();
                                    for (size_t i = 0; i < polygon.size(); ++i)
                                    {
                                        const XMFLOAT3 &p = polygon[i], &q = polygon[(i + 1) % polygon.size()];
                                        const float dp = ((&p.x)[a] - plane) * sign, dq = ((&q.x)[a] - plane) * sign;
                                        if (dp >= 0.0f) next.push_back(p);
                                        if ((dp > 0.0f && dq < 0.0f) || (dp < 0.0f && dq > 0.0f))
                                        {
                                            const float s = dp / (dp - dq);
                                            next.push_back({ p.x + (q.x - p.x) * s, p.y + (q.y - p.y) * s, p.z + (q.z - p.z) * s });
                                        }
                                    }
                                    polygon.swap(next);
                                }
                            if (polygon.empty()) continue;
                            // whose it is: a flat piece hangs together, so the cube of its middle says
                            XMFLOAT3 middle{ 0, 0, 0 };
                            for (const XMFLOAT3& p : polygon) { middle.x += p.x; middle.y += p.y; middle.z += p.z; }
                            int at[3];
                            for (int a = 0; a < 3; ++a)
                                at[a] = std::clamp(static_cast<int>(((&middle.x)[a] / static_cast<float>(polygon.size()) - m_From[a]) / m_Size), box.lo[a], box.hi[a] - 1);
                            const int owner = m_Owner[At(at[0], at[1], at[2])];
                            if (owner < 0) continue;             // a scrap
                            std::vector<XMFLOAT3>& to = points[static_cast<size_t>(pieceOf[owner])];
                            to.insert(to.end(), polygon.begin(), polygon.end());
                        }
                    }
                    std::erase_if(points, [](const std::vector<XMFLOAT3>& p) { return p.size() < 3; });
                    return points;
                }

                const std::vector<XMFLOAT3>& m_Corners;
                const Settings m_Settings;
                float m_From[3] = {}, m_Size = 1.0f;             // where the grid starts, and the side of a cube
                int m_N[3] = {};
                std::vector<uint8_t> m_Solid;
                float m_Whole = 0.0f;
                size_t m_Least = 2;                              // fewer cubes than this are a scrap

                std::vector<uint32_t> m_Seen;
                uint32_t m_SeenStamp = 0;
                std::vector<uint32_t> m_RowStamp;
                uint32_t m_Stamp = 0;
                std::vector<std::pair<int, int>> m_RowEnds;
                std::vector<int> m_Rows;

                std::vector<int> m_Owner;                        // cube -> the piece the cutting left it in
                std::vector<Box> m_Boxes;
            };
        }

        std::vector<std::vector<XMFLOAT3>> Split(const std::vector<XMFLOAT3>& corners, const Settings& settings)
        {
            return Cutter(corners, settings).Run();
        }
    }
}
