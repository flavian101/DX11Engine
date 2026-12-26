// What rivers, falls and small ripples are drawn with, as numbers: the pattern squares (they join, they are as steep as they say, the shader knows what
// their smaller levels have lost), the water that parts round a stone and slackens behind it, and falls that leave the rock and land in the pool. No GPU.
#include "scene/water/FallSheets.h"
#include "scene/water/RippleImage.h"
#include "scene/water/RiverSurface.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterImages.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// ---------------------------------------------------------------- the pattern squares
static void TestDetailImage(bool print)
{
    const std::vector<WaterImages::Texel> t = WaterImages::Detail();
    size_t all = 0;
    for (uint32_t size = WaterImages::kSize, level = 0; level < WaterImages::kLevels; ++level, size /= 2) all += static_cast<size_t>(size) * size;
    CHECK(t.size() == all);
    const int n = WaterImages::kSize;
    const auto at = [&](int x, int y) -> const WaterImages::Texel& { return t[static_cast<size_t>((y % n + n) % n) * n + (x % n + n) % n]; };
    const auto slope = [](uint8_t v) { return (v / 255.0 * 2.0 - 1.0) * WaterImages::kMostSlope; };

    // the ripples: 1 steep on average, as much one way as the other, and the square joins itself as smoothly as it goes on inside
    double xx = 0, yy = 0, xy = 0, light = 0, inner = 0, seam = 0;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            const double a = slope(at(x, y).r), b = slope(at(x, y).g);
            xx += a * a; yy += b * b; xy += a * b; light += at(x, y).a;
            const double step = std::fabs(a - slope(at(x + 1, y).r)) + std::fabs(at(x, y).b - at(x + 1, y).b) / 64.0;
            (x == n - 1 ? seam : inner) += step;
        }
    const double cells = double(n) * n;
    CHECK(std::fabs(std::sqrt((xx + yy) / cells) - 1.0) < 0.03);
    CHECK(std::fabs(xx - yy) < 0.12 * (xx + yy) && std::fabs(xy) < 0.06 * (xx + yy));
    CHECK(seam / n < 1.4 * inner / (cells - n));
    // the light on the bed is 1 on average, or the bed would grow brighter or darker by being looked at
    CHECK(std::fabs(light / cells / 255.0 * WaterImages::kMostLight - 1.0) < 0.05);

    // the foam: as much of the square is over 1 - c as c says
    for (const double c : { 0.1, 0.25, 0.5, 0.75, 0.9 })
    {
        size_t over = 0;
        for (int i = 0; i < n * n; ++i) over += t[i].b / 255.0 > 1.0 - c;
        CHECK(std::fabs(over / cells - c) < 0.02);
    }

    // what each level has lost
    size_t first = 0;
    for (uint32_t size = n, level = 0; level < WaterImages::kLevels; ++level, size /= 2)
    {
        double left = 0;
        for (size_t i = first; i < first + static_cast<size_t>(size) * size; ++i) left += slope(t[i].r) * slope(t[i].r) + slope(t[i].g) * slope(t[i].g);
        first += static_cast<size_t>(size) * size;
        const double lost = 1.0 - left / (static_cast<double>(size) * size) / ((xx + yy) / cells);
        if (print) std::printf("detail level %u has lost %.3f (says %.3f)\n", level, lost, WaterImages::kDetailLost[level]);
        CHECK(std::fabs(lost - WaterImages::kDetailLost[level]) < 0.02);
    }
    const std::vector<PackedVector::XMHALF2> ripples = RippleImage::Slopes();
    first = 0;
    double whole = 0;
    for (uint32_t size = RippleImage::kSize, level = 0; level < RippleImage::kLevels; ++level, size /= 2)
    {
        double left = 0;
        for (size_t i = first; i < first + static_cast<size_t>(size) * size; ++i)
        {
            XMFLOAT2 s;
            XMStoreFloat2(&s, PackedVector::XMLoadHalf2(&ripples[i]));
            left += double(s.x) * s.x + double(s.y) * s.y;
        }
        first += static_cast<size_t>(size) * size;
        left /= static_cast<double>(size) * size;
        if (level == 0) whole = left;
        if (print) std::printf("ripple level %u has lost %.3f (says %.3f)\n", level, 1.0 - left / whole, WaterImages::kRippleLost[level]);
        CHECK(std::fabs(1.0 - left / whole - WaterImages::kRippleLost[level]) < 0.02);
    }

    // the smaller of two reads that know nothing of each other, as the bed gets it (Water.ps.hlsl): its mean makes up for the factor there
    double least = 0;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) least += std::min(at(x, y).a, at(y * 3 + 71, -x * 3 + 23).a);
    {
        if (print) std::printf("light on the bed %.3f; mean of the smaller of two:", light / cells / 255.0 * WaterImages::kMostLight);
        size_t from = 0;
        int level = 0;
        for (int size = n; size >= 1; from += static_cast<size_t>(size) * size, size /= 2)
        {
            double sum = 0;
            const auto a = [&](int x, int y) { return t[from + static_cast<size_t>((y % size + size) % size) * size + (x % size + size) % size].a; };
            for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) sum += std::min(a(x, y), a(y * 3 + size / 3, -x * 3 + size / 7));
            const double mean = sum / size / size / 255.0 * WaterImages::kMostLight;
            if (print) std::printf(" %.3f", mean);
            if (size >= 8) CHECK(std::fabs(mean - WaterImages::kLeastLight[level]) < 0.05);
            ++level;
        }
        if (print) std::printf("\n");
    }
    CHECK(std::memcmp(t.data(), WaterImages::Detail().data(), t.size() * sizeof t[0]) == 0);
}

static void TestFallImage()
{
    const std::vector<WaterImages::Texel> t = WaterImages::Fall();
    const int n = WaterImages::kSize;
    const auto r = [&](int x, int y) { return int(t[static_cast<size_t>((y + n) % n) * n + (x + n) % n].r); };
    double seam = 0, inner = 0, across = 0, along = 0, mean = 0;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            (y == n - 1 ? seam : inner) += std::abs(r(x, y) - r(x, y + 1));
            across += std::abs(r(x, y) - r(x + 4, y));
            along += std::abs(r(x, y) - r(x, y + 4));
            mean += r(x, y);
        }
    CHECK(seam / n < 1.5 * inner / (double(n) * n - n));
    CHECK(mean / n / n > 15 && mean / n / n < 200);
    // clumps and not threads: they may be drawn out, but not ten times as long as they are wide
    CHECK(along < across && along > 0.15 * across);
}

#ifdef SHADER_DIR
// the shader's own copy of the two tables
static void TestShaderTables()
{
    std::ifstream file(std::string(SHADER_DIR) + "/waterdetail.hlsli");
    std::stringstream text;
    text << file.rdbuf();
    const std::string s = text.str();
    CHECK(!s.empty());
    const auto same = [&](const char* name, const float* table)
    {
        size_t p = s.find(std::string(name) + "[9] = {");
        if (p == std::string::npos) return false;
        std::stringstream numbers(s.substr(s.find('{', p) + 1));
        for (int i = 0; i < 9; ++i)
        {
            float v = -1; char comma;
            numbers >> v >> comma;
            if (std::fabs(v - table[i]) > 1e-4f) return false;
        }
        return true;
    };
    CHECK(same("kRippleLost", WaterImages::kRippleLost));
    CHECK(same("kDetailLost", WaterImages::kDetailLost));
    CHECK(same("kLeastLight", WaterImages::kLeastLight));
}
#endif

// ---------------------------------------------------------------- rivers
// A straight river towards +x, 8 m wide, one node a metre; 'level(along)' its height.
template <class Level> static RiverShape Straight(float length, Level&& level, float depth = 1.0f)
{
    RiverShape shape;
    for (float s = 0.0f; s <= length; s += 1.0f)
    {
        RiverNode node;
        node.centre = { s, level(s), 0.0f };
        node.side = { 0.0f, 1.0f };
        node.half = 4.0f;
        node.depth = depth;
        node.slope = std::max(level(s) - level(s + 1.0f), 0.0f);
        node.speed = 1.0f + std::min(node.slope * 4.0f, 2.0f);
        node.along = s;
        shape.nodes.push_back(node);
    }
    return shape;
}

static void Nearest(const RiverFlow& f, float along, float lateral, size_t& at)
{
    int row = 0, column = 0;
    for (int r = 0; r < f.rows; ++r) if (std::fabs(f.along[r] - along) < std::fabs(f.along[row] - along)) row = r;
    for (int k = 0; k < f.columns; ++k) if (std::fabs(f.lateral[f.At(row, k)] - lateral) < std::fabs(f.lateral[f.At(row, column)] - lateral)) column = k;
    at = f.At(row, column);
}

static void TestWaterGoesRoundAStone()
{
    const RiverShape shape = Straight(60.0f, [](float) { return 0.0f; });
    const RiverFlow still = FlowOf(shape, {}, {}, 2.0f, 1.0f, 1), f = FlowOf(shape, { { 30.0f, 0.0f, 0.8f, 0.4f } }, {}, 2.0f, 1.0f, 1);
    CHECK(f.columns >= 11 && f.columns % 2 == 1 && f.rows >= 60 && still.run.size() == f.run.size());
    const auto of = [&](const std::vector<float>& v, float along, float lateral) { size_t at; Nearest(f, along, lateral, at); return v[at]; };
    CHECK(of(f.run, 30.0f, 0.0f) == 0.0f);                                                    // none through it
    CHECK(of(f.run, 30.0f, 1.2f) > 1.15f * of(still.run, 30.0f, 1.2f));                       // faster past its sides
    CHECK(of(f.run, 32.0f, 0.0f) < 0.6f * of(still.run, 32.0f, 0.0f));                        // slack behind it
    CHECK(of(f.cross, 29.2f, 0.9f) > 0.1f && of(f.cross, 29.2f, -0.9f) < -0.1f);              // it parts: away from the middle on both sides
    CHECK(of(f.height, 28.8f, 0.0f) > of(still.height, 28.8f, 0.0f) + 0.01f);                 // piled up before it
    CHECK(of(f.foam, 29.2f, 0.0f) > 0.3f && of(still.foam, 29.2f, 0.0f) < 0.05f);             // white at its front
    CHECK(of(f.foam, 33.0f, 1.2f) > 0.05f && of(f.foam, 55.0f, 1.0f) < of(f.foam, 33.0f, 1.2f));   // it trails off down the river
    for (size_t i = 0; i < f.run.size(); ++i)
    {
        size_t up;
        Nearest(f, 10.0f, f.lateral[i], up);
        (void)up;
        CHECK(std::isfinite(f.run[i]) && std::fabs(f.run[i]) <= 4.0f && std::fabs(f.cross[i]) <= 4.0f && f.foam[i] >= 0.0f && f.foam[i] <= 1.0f && std::fabs(f.height[i]) < 0.5f);
        if (std::fabs(f.lateral[i]) >= 4.0f) CHECK(f.height[i] == 0.0f);                      // the banks are not flooded
    }
    // far from the stone nothing has changed
    size_t away;
    Nearest(f, 10.0f, 1.0f, away);
    CHECK(f.run[away] == still.run[away] && f.height[away] == still.height[away] && f.foam[away] == still.foam[away]);
    // no relief: flat
    const RiverFlow flat = FlowOf(shape, { { 30.0f, 0.0f, 0.8f, 0.4f } }, {}, 2.0f, 0.0f, 1);
    CHECK(std::all_of(flat.height.begin(), flat.height.end(), [](float h) { return h == 0.0f; }));
    // and what does not run neither foams nor piles up
    const RiverFlow stands = FlowOf(shape, { { 30.0f, 0.0f, 0.8f, 0.4f } }, {}, 0.0f, 1.0f, 1);
    CHECK(std::all_of(stands.height.begin(), stands.height.end(), [](float h) { return std::fabs(h) < 0.001f; }));
}

// (RiverShape makes 3000 nodes at most)
static void TestALongRiverStaysSmall()
{
    const RiverShape shape = Straight(3000.0f, [](float s) { return -0.01f * s; });
    WaterSurface out;
    const RiverFlow f = FlowOf(shape, {}, {}, 1.2f, 1.0f, 1);
    CHECK(RiverSheet(out, shape, f, {}, { 0, 0, 0 }).empty());
    CHECK(out.positions.size() == f.run.size() && out.positions.size() < 100000);
    CHECK(out.positions.size() == out.normals.size() && out.positions.size() == out.colors.size() && out.positions.size() == out.uvs.size() && out.positions.size() == out.tangents.size());
}

// ---------------------------------------------------------------- falls
static void TestAFall()
{
    // calm, then 8 m down over two metres, then the pool
    const auto level = [](float s) { return s <= 30.0f ? 0.0f : s >= 32.0f ? -8.0f : -4.0f * (s - 30.0f); };
    const RiverShape shape = Straight(60.0f, level);
    const std::vector<Fall> falls = ShapeFalls(shape, 1.2f);
    CHECK(falls.size() == 1);
    if (falls.empty()) return;
    const Fall& fall = falls[0];
    CHECK(fall.lipNode == 30 && fall.footNode == 32 && std::fabs(fall.drop - 8.0f) < 0.01f && fall.rows[0].half == 4.0f && !fall.landings.empty());
    CHECK(fall.rows.size() > 10 && fall.rows.size() <= 65);
    bool free = false;
    for (size_t i = 1; i < fall.rows.size(); ++i)
    {
        const FallRow &a = fall.rows[i - 1], &b = fall.rows[i];
        CHECK(b.seconds > a.seconds && b.at.y <= a.at.y + 1e-3f && b.fallen >= a.fallen - 1e-3f);
        CHECK(b.at.y > level(b.at.x) - 0.05f);                                               // never inside the rock
        CHECK(std::fabs(std::hypot(std::hypot(b.flight.x, b.flight.y), b.flight.z) - 1.0f) < 1e-3f);
        free |= b.at.y > level(b.at.x) + 0.2f;
    }
    CHECK(free);                                                                             // it leaves the rock
    const FallRow& last = fall.rows.back();
    CHECK(std::fabs(last.at.y + 8.0f) < 0.3f);
    // as long and as fast as anything falls 8 m
    CHECK(last.seconds > 1.0f && last.seconds < 1.8f);
    float fastest = 0.0f;
    for (const FallRow& row : fall.rows) fastest = std::max(fastest, row.speed);
    CHECK(fastest > 10.0f && fastest < 14.5f);
    CHECK(std::fabs(fall.landings.back().at.y + 8.0f) < 0.05f && fall.landings.back().speed > 9.0f);

    // its curtains and the river without the rows under it: together they still cover the river from end to end
    WaterSurface out;
    const RiverFlow f = FlowOf(shape, {}, falls, 1.2f, 1.0f, 1);
    const std::vector<uint32_t> hidden = RiverSheet(out, shape, f, falls, { 0, 0, 0 });
    CHECK(!hidden.empty() && hidden.size() + out.indices.size() == static_cast<size_t>(f.rows - 1) * (f.columns - 1) * 6);
    for (const uint32_t i : hidden) CHECK(out.positions[i].x >= 29.99f && out.positions[i].x <= 32.01f);
    size_t pool;
    Nearest(f, fall.landings.back().along, 0.0f, pool);
    CHECK(f.foam[pool] > 0.8f);
    const size_t before = out.positions.size(), indices = out.indices.size();
    FallSheets(out, fall, { 0, 0, 0 });
    CHECK(out.indices.size() > indices && out.positions.size() == out.colors.size() && out.positions.size() == out.normals.size() && out.positions.size() == out.uvs.size());
    for (size_t i = indices; i < out.indices.size(); ++i) CHECK(out.indices[i] >= before && out.indices[i] < out.positions.size());
    int layers[3] = {};
    for (size_t i = before; i < out.positions.size(); ++i)
    {
        const XMFLOAT4& c = out.colors[i];
        CHECK(c.x >= 0 && c.x <= 1 && c.y >= 0 && c.y <= 1 && c.z >= 0 && c.z <= 1.0001f);
        ++layers[c.w > 0.75f ? 2 : c.w > 0.25f ? 1 : 0];
        CHECK(std::isfinite(out.normals[i].x) && std::fabs(std::hypot(std::hypot(out.normals[i].x, out.normals[i].y), out.normals[i].z) - 1.0f) < 1e-3f);
        if (c.w < 0.25f) CHECK(out.normals[i].x > -0.75f);                                   // away from the rock, which is behind it
    }
    CHECK(layers[0] > 0 && layers[0] == layers[1] && layers[2] > 0);

    // ground that goes on downhill below the cliff: the curtain still ends at its foot
    const auto slopes = [&](float s) { return level(s) - 0.15f * std::max(s - 32.0f, 0.0f); };
    const std::vector<Fall> onSlope = ShapeFalls(Straight(60.0f, slopes), 1.2f);
    CHECK(onSlope.size() == 1);
    for (const Fall& f2 : onSlope) CHECK(f2.rows.back().at.x < 40.0f && std::fabs(f2.rows.back().at.y - slopes(f2.rows.back().at.x)) < 0.3f);
    // a river that ends at the foot of its fall: the water still comes all the way down
    const std::vector<Fall> atEnd = ShapeFalls(Straight(32.0f, level), 1.2f);
    CHECK(atEnd.size() == 1);
    for (const Fall& f2 : atEnd) CHECK(std::fabs(f2.rows.back().at.y + 8.0f) < 0.3f && f2.landings.back().along <= 32.0f);
    // level water leaves the edge no faster than it came there, and lands near the rock
    CHECK(fall.rows[0].speed < 2.5f && fall.landings[0].at.x < 34.0f);
    // a face as high as a mountain: down to its foot as well
    for (const float slope : { 1.0f, 1.2f, 2.0f })
    {
        const auto face = [slope](float s) { return s <= 20.0f ? 0.0f : -slope * std::min(s - 20.0f, 150.0f); };
        for (const float flow : { 0.3f, 1.3f, 4.0f })
            for (const Fall& f2 : ShapeFalls(Straight(240.0f, face), flow)) CHECK(f2.rows.back().at.y < -150.0f * slope + 2.0f);
    }
    // a bend on the way down: what lies on the rock stays with the river, what flies goes straight
    {
        RiverShape bends = Straight(80.0f, [](float s) { return s <= 20.0f ? 0.0f : s >= 60.0f ? -44.0f : -1.1f * (s - 20.0f); });
        for (RiverNode& node : bends.nodes)
        {
            const float turn = 0.6f * std::sin(std::max(node.along - 20.0f, 0.0f) * 0.12f);
            node.centre.z = 5.0f * (1.0f - std::cos(std::max(node.along - 20.0f, 0.0f) * 0.12f));
            const float l = std::sqrt(1.0f + turn * turn);
            node.side = { -turn / l, 1.0f / l };
        }
        for (const Fall& f2 : ShapeFalls(bends, 1.2f))
            for (const FallRow& row : f2.rows)
            {
                float off = 1e9f;
                for (const RiverNode& node : bends.nodes) off = std::min(off, std::hypot(node.centre.x - row.at.x, node.centre.z - row.at.z));
                CHECK(off < 2.5f);
            }
    }

    // rapids are no fall, nor is a step, nor a chute the water never leaves
    CHECK(ShapeFalls(Straight(60.0f, [](float s) { return s < 20.0f ? 0.0f : -0.85f * (s - 20.0f); }), 0.5f).empty());
    CHECK(ShapeFalls(Straight(60.0f, [](float s) { return -0.4f * s; }), 1.2f).empty());
    CHECK(ShapeFalls(Straight(60.0f, [](float s) { return s <= 30.0f ? 0.0f : -0.9f; }), 1.2f).empty());
    // stairs: what falls far enough goes over the steps, and lands on more than one
    const auto stairs = [](float s) { return s < 20.0f ? 0.0f : s > 32.0f ? -12.0f : -3.0f * std::floor((s - 20.0f) / 3.0f) - 3.0f * std::clamp((s - 20.0f) - 3.0f * std::floor((s - 20.0f) / 3.0f), 0.0f, 1.0f); };
    const std::vector<Fall> steps = ShapeFalls(Straight(60.0f, stairs), 1.2f);
    CHECK(steps.size() >= 3);
    for (const Fall& s : steps) CHECK(s.rows.size() >= 2 && !s.landings.empty());
}

int main(int argc, char** argv)
{
    const bool cost = argc > 1 && std::strcmp(argv[1], "--cost") == 0;
    TestDetailImage(cost);
    TestFallImage();
#ifdef SHADER_DIR
    TestShaderTables();
#endif
    TestWaterGoesRoundAStone();
    TestALongRiverStaysSmall();
    TestAFall();
    if (cost)
    {
        const RiverFlow f = FlowOf(Straight(60.0f, [](float) { return 0.0f; }), { { 30.0f, 0.0f, 0.8f, 0.4f } }, {}, 2.0f, 1.0f, 1);
        for (int r = 0; r < f.rows; ++r)
            if (f.along[r] > 28.0f && f.along[r] < 36.0f)
            {
                std::printf("%5.1f:", f.along[r]);
                for (int k = f.columns / 2; k < f.columns - 2; ++k) std::printf("  %.2f/%.2f/%.2f", f.run[f.At(r, k)], f.foam[f.At(r, k)], f.height[f.At(r, k)]);
                std::printf("\n");
            }
        const auto ms = [](auto&& work) { const auto t = std::chrono::steady_clock::now(); work(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
        std::printf("the water's pattern, once: %.1f ms; the falls': %.1f ms\n", ms([] { WaterImages::Detail(); }), ms([] { WaterImages::Fall(); }));
        const RiverShape shape = Straight(1500.0f, [](float s) { return -0.02f * s; });
        std::vector<RiverStone> stones;
        for (int i = 0; i < 600; ++i) stones.push_back({ i * 2.5f, static_cast<float>(i % 7) - 3.0f, 0.5f, 0.3f });
        std::printf("1.5 km of river with 600 stones: %.1f ms\n", ms([&] { WaterSurface out; RiverSheet(out, shape, FlowOf(shape, stones, {}, 1.2f, 1.0f, 1), {}, { 0, 0, 0 }); }));
    }
    std::printf(g_failed ? "%d FAILED\n" : "all water shape tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
