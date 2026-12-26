#include "dxpch.h"
#include "scene/water/FallSheets.h"
#include "scene/water/TerrainWater.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kSteep = 0.8f;           // RiverShape's kFall
        constexpr float kLeast = 1.0f;           // metres: less is a step in the rapids
        constexpr float kG = 9.81f;
        constexpr float kStep = 1.0f / 120.0f;   // seconds
        constexpr int   kAcross = 17;
        constexpr size_t kMostRows = 64;
    }

    std::vector<Fall> ShapeFalls(const RiverShape& shape, float flowSpeed)
    {
        std::vector<Fall> falls;
        const std::vector<RiverNode>& nodes = shape.nodes;
        const size_t n = nodes.size();
        const auto steep = [&](size_t i)          // from node i to the next
        {
            return nodes[i].centre.y - nodes[i + 1].centre.y > kSteep * std::max(nodes[i + 1].along - nodes[i].along, 1e-3f);
        };
        for (size_t i = 0; i + 1 < n; ++i)
        {
            if (!steep(i)) continue;
            size_t foot = i + 1;
            while (foot + 1 < n && steep(foot)) ++foot;
            const RiverNode& lip = nodes[i];
            Fall fall;
            fall.lipNode = i;
            fall.footNode = foot;
            fall.drop = lip.centre.y - nodes[foot].centre.y;
            i = foot - 1;                         // (the loop goes on at the foot)
            if (fall.drop < kLeast) continue;

            // the river so many metres along it
            struct Place { XMFLOAT3 at; XMFLOAT2 side; float half; };
            size_t node = fall.lipNode;
            const auto placeAt = [&](float s)
            {
                while (node + 2 < n && nodes[node + 1].along < s) ++node;
                while (node > 0 && nodes[node].along > s) --node;
                const RiverNode &a = nodes[node], &b = nodes[node + 1];
                const float t = std::clamp((s - a.along) / std::max(b.along - a.along, 1e-4f), 0.0f, 1.0f);
                const auto mix = [t](float x, float y) { return x + (y - x) * t; };
                Place p{ { mix(a.centre.x, b.centre.x), mix(a.centre.y, b.centre.y), mix(a.centre.z, b.centre.z) }, { mix(a.side.x, b.side.x), mix(a.side.y, b.side.y) }, mix(a.half, b.half) };
                const float l = std::max(std::hypot(p.side.x, p.side.y), 1e-4f);
                p.side = { p.side.x / l, p.side.y / l };
                return p;
            };
            // the way it runs there, level
            const auto wayAt = [&](float s)
            {
                const Place p = placeAt(s);
                const RiverNode &a = nodes[node], &b = nodes[node + 1];
                const XMFLOAT2 way{ p.side.y, -p.side.x };
                return way.x * (b.centre.x - a.centre.x) + way.y * (b.centre.z - a.centre.z) < 0.0f ? XMFLOAT2(-way.x, -way.y) : way;
            };
            const float speed = std::max(flowSpeed, 0.1f), end = nodes.back().along, bottom = nodes[foot].along;
            // Over the edge it goes as fast as it comes there (the node's own speed has the cliff below it in it already), at least as fast as a sheet of
            // that depth does by its weight alone
            const float before = std::max((placeAt(lip.along - 0.04f).at.y - placeAt(lip.along - 0.002f).at.y) / 0.038f, 0.0f);
            float along = std::max(speed * (1.0f + 2.0f * std::min(before, 1.5f)), std::clamp(std::sqrt(0.25f * kG * lip.depth), 1.0f, 3.0f)), down = 0.0f;
            fall.flow = std::max(speed, 0.3f) * lip.depth * 0.5f;

            struct Point { XMFLOAT3 at; XMFLOAT2 side; float half, seconds, speed, path; };
            std::vector<Point> path;
            float s = lip.along, y = lip.centre.y, highest = 0.0f, clear = 0.0f, travelled = 0.0f;
            Place here = placeAt(s);
            float leftAt = s;                                        // where it left the rock last, and which way: in the air it does not turn
            XMFLOAT2 from{ here.at.x, here.at.z }, way = wayAt(s), beside{ 0.0f, 0.0f };    // 'beside': where it came down lies beside the river, which it joins again
            path.push_back({ { from.x, y, from.y }, here.side, here.half, 0.0f, along, 0.0f });
            const int most = 2400 + static_cast<int>((bottom - lip.along) / (0.2f * kStep));      // (it goes 0.2 m/s and more, and stops at the bottom)
            for (int step = 1; step < most; ++step)
            {
                down += kG * kStep;
                s += along * kStep;
                y -= down * kStep;
                const Place river = placeAt(s);
                bool done = false;
                if (y <= river.at.y)
                {
                    // on the rock, or in the water. The slope is that BEHIND it: with the drop before it taken in, it would never leave the edge
                    const float slope = std::max((placeAt(s - 0.04f).at.y - placeAt(s - 0.002f).at.y) / 0.038f, 0.0f);
                    if (highest > 0.0f) beside = { from.x + way.x * (s - leftAt) - river.at.x, from.y + way.y * (s - leftAt) - river.at.z };
                    if (highest > 0.15f) fall.landings.push_back({ river.at, std::hypot(along, down), std::min(s, end) });
                    highest = 0.0f;
                    const float c = 1.0f / std::sqrt(1.0f + slope * slope), sn = slope * c;
                    float v = along * c + down * sn;
                    v += (speed * (1.0f + 2.0f * std::min(slope, 1.5f)) - v) * (1.0f - std::exp(-kStep / 0.35f));
                    along = std::max(v * c, 0.2f);
                    down = v * sn;
                    y = river.at.y;
                    const float back = std::exp(-kStep * std::max(v, 1.0f) / 1.5f), turn = 1.0f - std::exp(-kStep / 0.25f);
                    beside = { beside.x * back, beside.y * back };
                    here.half += (river.half - here.half) * turn;
                    here.side = { here.side.x + (river.side.x - here.side.x) * turn, here.side.y + (river.side.y - here.side.y) * turn };
                    const float l = std::max(std::hypot(here.side.x, here.side.y), 1e-4f);
                    here.side = { here.side.x / l, here.side.y / l };
                    here.at = { river.at.x + beside.x, y, river.at.z + beside.y };
                    leftAt = s;
                    from = { here.at.x, here.at.z };
                    way = wayAt(s);
                    // (down at its foot; or, on a slope that goes on, where the steep part ends)
                    done = s >= end || (lip.centre.y - y > 0.6f * fall.drop && (slope < 0.1f || s >= bottom));
                }
                else
                {
                    highest = std::max(highest, y - river.at.y);
                    clear = std::max(clear, highest);
                    here.at = { from.x + way.x * (s - leftAt), y, from.y + way.y * (s - leftAt) };
                }
                const XMFLOAT3& was = path.back().at;
                travelled += std::sqrt((here.at.x - was.x) * (here.at.x - was.x) + (here.at.y - was.y) * (here.at.y - was.y) + (here.at.z - was.z) * (here.at.z - was.z));
                path.push_back({ here.at, here.side, here.half, step * kStep, std::hypot(along, down), travelled });
                if (done) break;
            }
            // it never leaves the rock: a chute, and the river's own surface shows that well
            if (path.size() < 3 || clear < 0.25f) continue;
            if (fall.landings.empty()) fall.landings.push_back({ path.back().at, path.back().speed, std::min(s, end) });

            // a row every so many metres of the way
            const float every = std::max(0.35f, travelled / static_cast<float>(kMostRows - 2));
            float wanted = 0.0f;
            for (size_t k = 0; k < path.size(); ++k)
            {
                const Point& p = path[k];
                if (p.path < wanted && k + 1 < path.size()) continue;
                wanted = p.path + every;
                const Point &before = path[k > 2 ? k - 3 : 0], &after = path[std::min(k + 3, path.size() - 1)];
                FallRow row;
                row.at = p.at;
                XMStoreFloat3(&row.flight, XMVector3Normalize(XMLoadFloat3(&after.at) - XMLoadFloat3(&before.at)));
                row.side = p.side;
                row.half = p.half;
                row.seconds = p.seconds;
                row.speed = p.speed;
                row.fallen = std::max(lip.centre.y - p.at.y, 0.0f);
                fall.rows.push_back(row);
            }
            if (fall.rows.size() >= 2) falls.push_back(std::move(fall));
        }
        return falls;
    }

    void FallSheets(WaterSurface& out, const Fall& fall, const XMFLOAT3& origin)
    {
        const auto strip = [&](size_t rows)
        {
            const uint32_t first = static_cast<uint32_t>(out.positions.size() - rows * kAcross);
            for (uint32_t r = 0; r + 1 < rows; ++r)
                for (uint32_t k = 0; k + 1 < kAcross; ++k)
                {
                    const uint32_t a = first + r * kAcross + k;
                    out.indices.insert(out.indices.end(), { a, a + kAcross, a + 1, a + 1, a + kAcross, a + kAcross + 1 });
                }
        };
        const auto add = [&](const XMFLOAT3& at, FXMVECTOR normal, const XMFLOAT3& tangent, XMFLOAT2 uv, XMFLOAT4 colour)
        {
            XMFLOAT3 n;
            XMStoreFloat3(&n, XMVector3Normalize(normal));
            out.positions.push_back({ at.x - origin.x, at.y - origin.y, at.z - origin.z });
            out.normals.push_back(n);
            out.tangents.push_back(tangent);
            out.uvs.push_back(uv);
            out.colors.push_back(colour);
        };

        for (int sheet = 0; sheet < 2; ++sheet)
        {
            for (const FallRow& row : fall.rows)
            {
                const XMVECTOR flight = XMLoadFloat3(&row.flight), side = XMVectorSet(row.side.x, 0.0f, row.side.y, 0.0f);
                XMVECTOR away = XMVector3Normalize(XMVector3Cross(flight, side));             // from the rock
                if (XMVectorGetY(away) < 0.0f || (XMVectorGetY(away) < 0.05f && XMVectorGetX(XMVector3Dot(away, XMVectorSet(row.flight.x, 0, row.flight.z, 0))) < 0.0f)) away = -away;
                const float out3 = sheet == 0 ? 0.0f : 0.08f + 0.22f * std::min(row.seconds, 1.5f);
                for (int k = 0; k < kAcross; ++k)
                {
                    const float u = static_cast<float>(k) / (kAcross - 1) * 2.0f - 1.0f, edge = std::fabs(u);
                    const float lateral = u * row.half * (1.0f + 0.10f * std::min(row.seconds, 3.0f));
                    // the sides hang back towards the rock: seen from beside it, the curtain has a depth
                    const float off = out3 - 0.30f * std::min(row.half, 3.0f) * edge * edge * edge * edge * std::min(row.seconds * 1.5f, 1.0f);
                    XMFLOAT3 at;
                    XMStoreFloat3(&at, XMLoadFloat3(&row.at) + side * lateral + away * off);
                    // thin water breaks up sooner: after 5.5 q^0.3 metres
                    const float q = std::max(fall.flow * (1.0f - 0.9f * edge * edge), 0.02f);
                    const float broken = 1.0f - std::exp(-row.fallen / (5.5f * std::pow(q, 0.3f)));
                    add(at, away + side * (u * 0.55f), row.flight, { lateral, row.seconds }, { std::min(row.speed / 20.0f, 1.0f), std::clamp(broken, 0.0f, 1.0f), edge, sheet == 0 ? 0.0f : 0.5f });
                }
            }
            strip(fall.rows.size());
        }

        // mist: bowed strips that stand round the foot
        const FallRow& last = fall.rows.back();
        const XMVECTOR side = XMVectorSet(last.side.x, 0.0f, last.side.y, 0.0f);
        XMVECTOR ahead = XMVectorSet(last.side.y, 0.0f, -last.side.x, 0.0f);
        if (XMVectorGetX(XMVector3Dot(ahead, XMVectorSet(last.flight.x, 0.0f, last.flight.z, 0.0f))) < 0.0f) ahead = -ahead;
        const float strength = std::clamp(fall.landings.back().speed / 9.0f, 0.35f, 1.0f);
        for (int card = 0; card < 3; ++card)
        {
            const float high = (1.4f + 0.20f * fall.drop) * strength * (1.0f - 0.18f * card), before = 0.4f + 1.1f * card;
            constexpr size_t kUp = 4;
            for (size_t r = 0; r < kUp; ++r)
            {
                const float t = static_cast<float>(r) / (kUp - 1);
                for (int k = 0; k < kAcross; ++k)
                {
                    const float u = static_cast<float>(k) / (kAcross - 1) * 2.0f - 1.0f;
                    const float lateral = u * (last.half * 1.15f + 0.8f + 0.5f * card), out3 = before + (0.5f + 0.25f * std::min(last.half, 10.0f)) * (1.0f - u * u) + 0.5f * t;
                    XMFLOAT3 at;
                    XMStoreFloat3(&at, XMLoadFloat3(&last.at) + side * lateral + ahead * out3);
                    at.y = last.at.y + high * t;
                    add(at, ahead + XMVectorSet(0, 0.5f, 0, 0), { 0.0f, -1.0f, 0.0f }, { lateral + 7.0f * card, t }, { strength, 1.0f, std::fabs(u), 1.0f });
                }
            }
            strip(kUp);
        }
    }
}
