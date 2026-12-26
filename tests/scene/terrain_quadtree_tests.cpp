// ============================================================================
// terrain_quadtree_tests: the level-of-detail selection of the GPU terrain (TerrainQuadtree, CDLOD). What makes it safe to draw:
//   every cell of the ground is drawn exactly once, two neighbours are never more than one level apart, every node's box holds its
//   heights, and where a finer node meets a coarser one the finer one's vertices have finished sliding onto the coarser grid while the
//   coarser one has not started to slide (so the two edges are the same line: no cracks).
// ============================================================================
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainQuadtree.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <set>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

namespace
{
    // rolling hills plus a steep ridge, 'amplitude' metres high
    Heightfield MakeGround(uint32_t columns, uint32_t rows, float spacing, float amplitude)
    {
        Heightfield ground(columns, rows, spacing);
        for (uint32_t r = 0; r < rows; ++r)
            for (uint32_t c = 0; c < columns; ++c)
            {
                const float x = static_cast<float>(c) * spacing, z = static_cast<float>(r) * spacing;
                float h = std::sin(x * 0.021f) * std::cos(z * 0.017f) + 0.4f * std::sin(x * 0.11f + z * 0.07f);
                if (c > columns / 2 && c < columns / 2 + 6) h += 1.5f;               // a ridge: steep on both sides
                ground.At(c, r) = h * amplitude;
            }
        return ground;
    }

    // Which node draws each cell of the tree's grid (cx x cz cells; index into 'nodes'), -1 for none, -2 for more than one.
    std::vector<int> CellOwners(uint32_t cx, uint32_t cz, const std::vector<TerrainQuadtree::Node>& nodes)
    {
        std::vector<int> owner(static_cast<size_t>(cx) * cz, -1);
        for (size_t n = 0; n < nodes.size(); ++n)
        {
            const auto& node = nodes[n];
            for (uint32_t r = node.row0; r < std::min(node.row0 + node.Cells(), cz); ++r)
                for (uint32_t c = node.column0; c < std::min(node.column0 + node.Cells(), cx); ++c)
                {
                    int& o = owner[static_cast<size_t>(r) * cx + c];
                    o = o == -1 ? static_cast<int>(n) : -2;
                }
        }
        return owner;
    }

    XMFLOAT3 SamplePoint(const Heightfield& ground, uint32_t c, uint32_t r)
    {
        return { ground.SampleX(c), ground.At(c, r), ground.SampleZ(r) };
    }

    float Distance(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    struct Report { size_t nodes = 0, uncovered = 0, twice = 0, levelJumps = 0, cracks = 0, boxMisses = 0; uint32_t finest = 99, coarsest = 0; };

    // (the tree's grid is 2^Fine() points per sample: its cells, and the ground's height at its points)
    Report Check(const Heightfield& ground, const TerrainQuadtree& tree, const XMFLOAT3& eye, const TerrainQuadtree::Settings& settings)
    {
        Report rep;
        std::vector<TerrainQuadtree::Node> nodes;
        tree.Select(eye, settings, nullptr, nodes);
        rep.nodes = nodes.size();
        const uint32_t per = 1u << tree.Fine();
        const uint32_t cx = (ground.Columns() - 1) * per, cz = (ground.Rows() - 1) * per;
        const auto heightAt = [&](uint32_t c, uint32_t r)
        {
            return per == 1 ? ground.At(c, r) : ground.HeightAt(ground.SampleX(0) + static_cast<float>(c) * tree.Spacing(),
                                                                ground.SampleZ(0) + static_cast<float>(r) * tree.Spacing());
        };
        const std::vector<int> owner = CellOwners(cx, cz, nodes);
        for (int o : owner) { rep.uncovered += o == -1; rep.twice += o == -2; }

        for (const auto& node : nodes)
        {
            rep.finest = std::min(rep.finest, node.level);
            rep.coarsest = std::max(rep.coarsest, node.level);
            for (uint32_t r = node.row0; r <= std::min(node.row0 + node.Cells(), cz); ++r)
                for (uint32_t c = node.column0; c <= std::min(node.column0 + node.Cells(), cx); ++c)
                {
                    const float h = heightAt(c, r);
                    if (h < node.box.Center.y - node.box.Extents.y - 1e-3f || h > node.box.Center.y + node.box.Extents.y + 1e-3f) ++rep.boxMisses;
                }
        }

        // Every pair of nodes of different levels that share a side: the vertices both draw along it, where the shader puts them. Each
        // vertex of one side must land on a vertex of the other (a finer vertex between two coarse ones has slid onto one of them).
        std::set<std::pair<int, int>> pairs;
        for (uint32_t r = 0; r < cz; ++r)
            for (uint32_t c = 0; c < cx; ++c)
            {
                const int a = owner[static_cast<size_t>(r) * cx + c];
                for (const auto& [c1, r1] : { std::pair{ c + 1, r }, std::pair{ c, r + 1 } })
                {
                    if (c1 >= cx || r1 >= cz) continue;
                    const int b = owner[static_cast<size_t>(r1) * cx + c1];
                    if (a < 0 || b < 0 || a == b) continue;
                    const uint32_t la = nodes[static_cast<size_t>(a)].level, lb = nodes[static_cast<size_t>(b)].level;
                    if ((la > lb ? la - lb : lb - la) > 1) { ++rep.levelJumps; continue; }
                    if (la != lb) pairs.insert({ std::min(a, b), std::max(a, b) });
                }
            }
        // the vertices of 'node' on the ground's sample line column == line (vertical) or row == line, inside [from, to] along it
        const auto sideVertices = [&](const TerrainQuadtree::Node& node, bool vertical, uint32_t line, uint32_t from, uint32_t to)
        {
            std::vector<XMFLOAT3> out;
            for (uint32_t g = 0; g <= TerrainQuadtree::kPatchCells; ++g)
                for (uint32_t h = 0; h <= TerrainQuadtree::kPatchCells; ++h)
                {
                    const uint32_t c = node.column0 + g * node.Step(), r = node.row0 + h * node.Step();
                    if (c > cx || r > cz) continue;                          // past the far edge (folded onto it: drawn by the edge's own vertex)
                    if (vertical ? (c != line || r < from || r > to) : (r != line || c < from || c > to)) continue;
                    out.push_back(tree.VertexPosition(ground, node, g, h, eye, settings));
                }
            return out;
        };
        const auto covered = [](const std::vector<XMFLOAT3>& points, const std::vector<XMFLOAT3>& by)
        {
            size_t missing = 0;
            for (const XMFLOAT3& p : points)
                if (std::none_of(by.begin(), by.end(), [&](const XMFLOAT3& q) { return Distance(p, q) < 1e-3f; })) ++missing;
            return missing;
        };
        for (const auto& [a, b] : pairs)
        {
            const auto& na = nodes[static_cast<size_t>(a)];
            const auto& nb = nodes[static_cast<size_t>(b)];
            const uint32_t a0c = na.column0, a1c = std::min(na.column0 + na.Cells(), cx), a0r = na.row0, a1r = std::min(na.row0 + na.Cells(), cz);
            const uint32_t b0c = nb.column0, b1c = std::min(nb.column0 + nb.Cells(), cx), b0r = nb.row0, b1r = std::min(nb.row0 + nb.Cells(), cz);
            bool vertical = false;
            uint32_t line = 0, from = 0, to = 0;
            if (a1c == b0c || b1c == a0c) { vertical = true; line = a1c == b0c ? a1c : b1c; from = std::max(a0r, b0r); to = std::min(a1r, b1r); }
            else if (a1r == b0r || b1r == a0r) { line = a1r == b0r ? a1r : b1r; from = std::max(a0c, b0c); to = std::min(a1c, b1c); }
            else continue;                                              // they only touch at a corner
            if (from >= to) continue;
            const std::vector<XMFLOAT3> va = sideVertices(na, vertical, line, from, to), vb = sideVertices(nb, vertical, line, from, to);
            const size_t missing = covered(va, vb) + covered(vb, va);
            if (missing && rep.cracks < 3 && std::getenv("QT_DEBUG"))
                std::printf("    levels %u / %u, %s line %u [%u, %u]: %zu vertices on one side only\n", na.level, nb.level, vertical ? "column" : "row", line, from, to, missing);
            rep.cracks += missing;
        }
        return rep;
    }

    void Expect(const char* what, const Report& r)
    {
        if (r.uncovered || r.twice || r.levelJumps || r.cracks || r.boxMisses)
            std::printf("  %s: %zu nodes, %zu uncovered, %zu twice, %zu level jumps, %zu crack points, %zu heights outside boxes\n",
                        what, r.nodes, r.uncovered, r.twice, r.levelJumps, r.cracks, r.boxMisses);
        CHECK(r.nodes > 0);
        CHECK(r.uncovered == 0);
        CHECK(r.twice == 0);
        CHECK(r.levelJumps == 0);
        CHECK(r.cracks == 0);
        CHECK(r.boxMisses == 0);
    }
}

static void TestLevels()
{
    TerrainQuadtree tree;
    CHECK(tree.Empty());
    tree.Build(MakeGround(257, 257, 1.0f, 10.0f));
    CHECK(tree.Levels() == 4);                                       // 8 x 8 leaves of 32 cells, then 4, 2, 1
    tree.Build(MakeGround(33, 33, 1.0f, 10.0f));
    CHECK(tree.Levels() == 1);                                       // one leaf is the whole ground
    tree.Build(MakeGround(300, 90, 2.0f, 10.0f));                    // not a power of two, not square
    CHECK(tree.Levels() == 5);                                       // 10 x 3 leaves -> 5 x 2 -> 3 x 1 -> 2 x 1 -> 1

    TerrainQuadtree::Settings s;
    s.firstRange = 1.0f;                                             // too short: a level could not hold a node of the next
    s.morphFraction = 5.0f;
    const TerrainQuadtree::Settings clean = tree.Sanitize(s);
    CHECK(clean.firstRange >= TerrainQuadtree::kMinRangeFactor * 32.0f * 2.0f);
    CHECK(clean.morphFraction <= 0.5f && clean.morphFraction > 0.0f);
    CHECK(tree.Range(clean, 3) == clean.firstRange * 8.0f);
}

static void TestSelectionIsSafeEverywhere()
{
    for (const float amplitude : { 0.0f, 20.0f, 120.0f })           // flat, hills, mountains (steep next to the node sizes)
    {
        const Heightfield ground = MakeGround(513, 385, 1.0f, amplitude);
        TerrainQuadtree tree;
        tree.Build(ground);
        TerrainQuadtree::Settings s;
        for (const XMFLOAT3 eye : { XMFLOAT3{ 0, 2, 0 }, XMFLOAT3{ -250, 30, -180 }, XMFLOAT3{ 100, 400, 50 }, XMFLOAT3{ 900, 50, 0 },
                                    XMFLOAT3{ 3.7f, amplitude + 1.0f, -91.3f } })
        {
            char what[96];
            std::snprintf(what, sizeof(what), "amplitude %.0f, eye (%.0f, %.0f, %.0f)", amplitude, eye.x, eye.y, eye.z);
            Expect(what, Check(ground, tree, eye, s));
        }
        s.firstRange = 300.0f;                                       // a longer first range: more detail, same guarantees
        s.morphFraction = 0.5f;
        Expect("long range", Check(ground, tree, XMFLOAT3{ 10, 5, 10 }, s));
    }
}

static void TestDetailFallsOffWithDistance()
{
    const Heightfield ground = MakeGround(1025, 1025, 1.0f, 30.0f);
    TerrainQuadtree tree;
    tree.Build(ground);
    std::vector<TerrainQuadtree::Node> nodes;
    const XMFLOAT3 eye{ 0, 40, 0 };
    tree.Select(eye, {}, nullptr, nodes);
    CHECK(nodes.size() < 300);                                       // 32 x 32 leaves would be 1024
    uint32_t near = 99, far = 0;
    for (const auto& n : nodes)
    {
        const float d = Distance(n.box.Center, eye);
        if (d < 30.0f) near = std::min(near, n.level);
        if (d > 400.0f) far = std::max(far, n.level);
    }
    CHECK(near == 0);                                                // under the camera: every sample
    CHECK(far >= 3);                                                 // far away: every 8th or coarser
    for (const auto& n : nodes)
        if (n.level + 1 < tree.Levels()) CHECK(n.morphStart < n.morphEnd);
        else CHECK(n.morphStart == std::numeric_limits<float>::max());     // the biggest nodes never morph

    // far above the whole ground: a handful of big nodes
    tree.Select(XMFLOAT3{ 0, 5000, 0 }, {}, nullptr, nodes);
    CHECK(nodes.size() <= 4 && !nodes.empty());
}

// A brush stroke refits only the leaves it touched: the result is what building the whole tree again gives
static void TestRefitEqualsBuild()
{
    Heightfield ground = MakeGround(513, 385, 1.0f, 20.0f);
    TerrainQuadtree refit, built;
    refit.Build(ground);
    // raise a mound straddling leaf borders (columns 60..100 cross 64 and 96), and dig one sample on a border
    for (uint32_t r = 150; r <= 170; ++r)
        for (uint32_t c = 60; c <= 100; ++c) ground.At(c, r) += 40.0f;
    ground.At(128, 32) -= 70.0f;
    refit.Refit(ground, 60, 150, 100, 170);
    refit.Refit(ground, 128, 32, 128, 32);
    built.Build(ground);
    CHECK(refit.BuiltFrom() == ground.Version());
    TerrainQuadtree::Settings s;
    for (const XMFLOAT3 eye : { XMFLOAT3{ 0, 2, 0 }, XMFLOAT3{ -100, 60, 40 }, XMFLOAT3{ 300, 900, 0 } })
    {
        std::vector<TerrainQuadtree::Node> a, b;
        refit.Select(eye, s, nullptr, a);
        built.Select(eye, s, nullptr, b);
        CHECK(a.size() == b.size());
        for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        {
            CHECK(a[i].column0 == b[i].column0 && a[i].row0 == b[i].row0 && a[i].level == b[i].level);
            CHECK(a[i].box.Center.y == b[i].box.Center.y && a[i].box.Extents.y == b[i].box.Extents.y);
        }
    }
    Expect("after a refit", Check(ground, refit, XMFLOAT3{ -40, 30, 10 }, s));
}

// A grid finer than the samples (for the layers' displacement): every guarantee holds on it, the finest nodes are that fine, a refit is a
// build, and the boxes grow by the displacement
static void TestFinerThanTheSamples()
{
    Heightfield ground = MakeGround(129, 97, 1.5f, 25.0f);
    TerrainQuadtree coarse, fine;
    coarse.Build(ground);
    fine.Build(ground, 3);
    CHECK(fine.Fine() == 3 && coarse.Fine() == 0);
    CHECK(fine.Levels() == coarse.Levels() + 3);
    CHECK(std::fabs(fine.Spacing() - 1.5f / 8.0f) < 1e-6f && coarse.Spacing() == 1.5f);
    fine.Build(ground, 99);
    CHECK(fine.Fine() == TerrainQuadtree::kMaxFine);

    // the same reach in metres: 4 patches of the grid
    TerrainQuadtree::Settings s;
    s.firstRange = 4.0f * TerrainQuadtree::kPatchCells * fine.Spacing();
    for (const XMFLOAT3 eye : { XMFLOAT3{ 0, 30, 0 }, XMFLOAT3{ -60, 10, 31 }, XMFLOAT3{ 3.3f, 26.0f, -40.1f }, XMFLOAT3{ 400, 50, 0 } })
    {
        char what[96];
        std::snprintf(what, sizeof(what), "a grid 8 x finer, eye (%.0f, %.0f, %.0f)", eye.x, eye.y, eye.z);
        Expect(what, Check(ground, fine, eye, s));
    }
    std::vector<TerrainQuadtree::Node> nodes;
    fine.Select(XMFLOAT3{ 0, 30, 0 }, s, nullptr, nodes);
    uint32_t finest = 99;
    for (const auto& n : nodes) finest = std::min(finest, n.level);
    CHECK(finest == 0);                                               // under the camera: a vertex every 0.19 m

    // the boxes hold the displaced ground
    TerrainQuadtree::Settings moved = s;
    moved.displacement = 0.75f;
    std::vector<TerrainQuadtree::Node> plain, grown;
    fine.Select(XMFLOAT3{ 0, 30, 0 }, s, nullptr, plain);
    fine.Select(XMFLOAT3{ 0, 30, 0 }, moved, nullptr, grown);
    size_t same = 0;                                                  // (taller boxes may reach a range sooner: compare the nodes both chose)
    for (const auto& g : grown)
        for (const auto& p : plain)
            if (g.column0 == p.column0 && g.row0 == p.row0 && g.level == p.level)
            {
                ++same;
                CHECK(std::fabs(g.box.Extents.y - p.box.Extents.y - 0.75f) < 1e-4f && std::fabs(g.box.Center.y - p.box.Center.y) < 1e-4f);
            }
    CHECK(same > 0);
    Expect("a fine grid, displaced", Check(ground, fine, XMFLOAT3{ 0, 30, 0 }, moved));

    // a stroke: a refit of the fine tree is a build of it
    TerrainQuadtree refit;
    refit.Build(ground, 3);
    for (uint32_t r = 30; r <= 45; ++r)
        for (uint32_t c = 10; c <= 40; ++c) ground.At(c, r) += 30.0f;
    refit.Refit(ground, 10, 30, 40, 45);
    fine.Build(ground, 3);
    std::vector<TerrainQuadtree::Node> a, b;
    refit.Select(XMFLOAT3{ -70, 40, -20 }, s, nullptr, a);
    fine.Select(XMFLOAT3{ -70, 40, -20 }, s, nullptr, b);
    CHECK(a.size() == b.size());
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        CHECK(a[i].level == b[i].level && a[i].box.Center.y == b[i].box.Center.y && a[i].box.Extents.y == b[i].box.Extents.y);
    Expect("a fine grid after a refit", Check(ground, refit, XMFLOAT3{ -70, 40, -20 }, s));
}

// What a sculpt stroke costs every frame it moves on the largest terrain: the quadtree is built again (printed, not checked: Debug is slow)
static void TestBuildTime()
{
    const Heightfield ground = MakeGround(1025, 1025, 1.0f, 30.0f);
    TerrainQuadtree tree;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i) tree.Build(ground);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 5.0;
    std::printf("  building the quadtree of a 1025 x 1025 ground: %.2f ms\n", ms);
    CHECK(tree.Levels() == 6);
}

static void TestFrustumLeavesOutWhatIsBehind()
{
    const Heightfield ground = MakeGround(513, 513, 1.0f, 10.0f);
    TerrainQuadtree tree;
    tree.Build(ground);
    // looking along +x from the middle, 60 degrees wide
    const XMMATRIX view = XMMatrixLookAtLH(XMVectorSet(0, 20, 0, 1), XMVectorSet(100, 0, 0, 1), XMVectorSet(0, 1, 0, 0));
    BoundingFrustum frustum(XMMatrixPerspectiveFovLH(XMConvertToRadians(60.0f), 1.0f, 0.1f, 2000.0f));
    frustum.Transform(frustum, XMMatrixInverse(nullptr, view));
    std::vector<TerrainQuadtree::Node> all, seen;
    tree.Select(XMFLOAT3{ 0, 20, 0 }, {}, nullptr, all);
    const ViewVolume volume(frustum);
    tree.Select(XMFLOAT3{ 0, 20, 0 }, {}, &volume, seen);
    CHECK(!seen.empty() && seen.size() < all.size());
    for (const auto& n : seen) CHECK(frustum.Contains(n.box) != DISJOINT);
    for (const auto& n : seen) CHECK(n.box.Center.x + n.box.Extents.x > -1.0f);      // nothing wholly behind the camera
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "levels, settings", TestLevels },
        { "every cell once, neighbours one level apart, no cracks", TestSelectionIsSafeEverywhere },
        { "detail falls off with distance", TestDetailFallsOffWithDistance },
        { "the frustum leaves out what is behind", TestFrustumLeavesOutWhatIsBehind },
        { "a refit is a build of what changed", TestRefitEqualsBuild },
        { "a grid finer than the samples (displacement)", TestFinerThanTheSamples },
        { "build time", TestBuildTime },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    if (g_failed) { std::printf("%d check(s) failed\n", g_failed); return 1; }
    std::printf("All terrain quadtree tests passed\n");
    return 0;
}
