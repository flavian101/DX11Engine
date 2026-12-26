#include "dxpch.h"
#include "scene/water/RiverSurface.h"
#include "scene/water/TerrainWater.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kG = 9.81f;
        constexpr float kCell = 0.4f;            // metres between points, where the river is not too long for it
        constexpr size_t kMostPoints = 60000;

        float Smooth(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

        // Smooth noise 0..1
        float Noise(float x, float y, uint32_t seed)
        {
            const auto at = [seed](int i, int j)
            {
                uint32_t h = static_cast<uint32_t>(i) * 0x8da6b343u + static_cast<uint32_t>(j) * 0xd8163841u + seed * 0xcb1ab31fu;
                h = (h ^ (h >> 13)) * 0x5bd1e995u;
                return static_cast<float>((h ^ (h >> 15)) & 0xffffffu) / 16777215.0f;
            };
            const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
            const float s = Smooth(0.0f, 1.0f, x - i), t = Smooth(0.0f, 1.0f, y - j);
            return (at(i, j) * (1.0f - s) + at(i + 1, j) * s) * (1.0f - t) + (at(i, j + 1) * (1.0f - s) + at(i + 1, j + 1) * s) * t;
        }

        // How far the mesh goes to each side of a node (towards -side, towards +side).
        XMFLOAT2 Reach(const std::vector<RiverNode>& nodes, size_t i)
        {
            const RiverNode &node = nodes[i], &before = nodes[i > 0 ? i - 1 : 0], &after = nodes[std::min(i + 1, nodes.size() - 1)];
            // wider than the water, so its edge is where the ground comes up through it, not the end of the ribbon
            const float margin = node.slope > 0.8f ? 0.1f * node.half : 0.35f + 0.3f * node.half;
            float most[2] = { node.half + margin, node.half + margin };
            // on the inside of a tight bend no further than the middle of the bend, or the ribbon folds over itself
            const float ux = node.centre.x - before.centre.x, uz = node.centre.z - before.centre.z;
            const float vx = after.centre.x - node.centre.x, vz = after.centre.z - node.centre.z;
            const float turn = std::atan2(ux * vz - uz * vx, ux * vx + uz * vz);
            if (std::fabs(turn) > 1e-3f)
            {
                const float radius = 0.5f * (std::hypot(ux, uz) + std::hypot(vx, vz)) / std::fabs(turn);
                float& inner = most[turn > 0.0f ? 1 : 0];
                inner = std::min(inner, std::max(radius * 0.95f, node.half * 0.5f));
            }
            return { most[0], most[1] };
        }

        // The rows of the mesh: every node, and as many between two as there are points for.
        struct Row { size_t node; float part; };
        std::vector<Row> RowsOf(const RiverShape& shape, int& columns)
        {
            const std::vector<RiverNode>& nodes = shape.nodes;
            float widest = 0.0f;
            for (size_t i = 0; i < nodes.size(); ++i) { const XMFLOAT2 r = Reach(nodes, i); widest = std::max(widest, r.x + r.y); }
            columns = std::clamp(static_cast<int>(std::ceil(widest / kCell)) | 1, 11, 33);
            const float length = std::max(nodes.back().along - nodes.front().along, 1e-3f);
            const float step = std::max(kCell, length * static_cast<float>(columns) / static_cast<float>(kMostPoints));
            std::vector<Row> rows;
            for (size_t i = 0; i + 1 < nodes.size(); ++i)
            {
                const int parts = std::clamp(static_cast<int>(std::lround((nodes[i + 1].along - nodes[i].along) / step)), 1, 16);
                for (int k = 0; k < parts; ++k) rows.push_back({ i, static_cast<float>(k) / static_cast<float>(parts) });
            }
            rows.push_back({ nodes.size() - 2, 1.0f });
            return rows;
        }

        struct Place { XMFLOAT3 centre; XMFLOAT2 side, reach; float half, depth, speed, foam, slope, along; };
        Place Between(const std::vector<RiverNode>& nodes, const Row& row)
        {
            const RiverNode &a = nodes[row.node], &b = nodes[row.node + 1];
            const float t = row.part;
            const auto mix = [t](float x, float y) { return x + (y - x) * t; };
            const XMFLOAT2 ra = Reach(nodes, row.node), rb = Reach(nodes, row.node + 1);
            Place p;
            p.centre = { mix(a.centre.x, b.centre.x), mix(a.centre.y, b.centre.y), mix(a.centre.z, b.centre.z) };
            p.side = { mix(a.side.x, b.side.x), mix(a.side.y, b.side.y) };
            const float l = std::max(std::hypot(p.side.x, p.side.y), 1e-4f);
            p.side = { p.side.x / l, p.side.y / l };
            p.reach = { mix(ra.x, rb.x), mix(ra.y, rb.y) };
            p.half = mix(a.half, b.half); p.depth = mix(a.depth, b.depth); p.speed = mix(a.speed, b.speed);
            p.foam = mix(a.foam, b.foam); p.slope = mix(a.slope, b.slope); p.along = mix(a.along, b.along);
            return p;
        }
    }

    RiverFlow FlowOf(const RiverShape& shape, const std::vector<RiverStone>& stones, const std::vector<Fall>& falls, float flowSpeed, float relief, uint32_t seed)
    {
        RiverFlow f;
        if (shape.nodes.size() < 2) return f;
        const std::vector<Row> rows = RowsOf(shape, f.columns);
        f.rows = static_cast<int>(rows.size());
        const size_t count = rows.size() * f.columns;
        f.along.resize(rows.size());
        f.lateral.resize(count); f.run.resize(count); f.cross.assign(count, 0.0f); f.foam.assign(count, 0.0f); f.height.assign(count, 0.0f);
        std::vector<Place> places;
        places.reserve(rows.size());
        for (const Row& row : rows) places.push_back(Between(shape.nodes, row));
        const float metres = std::max(flowSpeed, 0.0f);          // a second, where run is 1

        std::vector<float> fresh(count, 0.0f);                   // foam that is made here
        float turned = 0.0f;                                     // the standing waves: how far round, from the source on
        for (int r = 0; r < f.rows; ++r)
        {
            const Place& p = places[r];
            f.along[r] = p.along;
            const float ds = r > 0 ? p.along - places[r - 1].along : kCell;
            // Fast water stands in waves: each keeps its place while the water runs through it, as long as fits its speed (2 pi v^2 / g)
            const float speed = metres * p.speed, length = std::clamp(XM_2PI * speed * speed / kG, 0.3f, 7.0f);
            turned += XM_2PI * ds / length;
            const float apart = (p.reach.x + p.reach.y) / static_cast<float>(f.columns - 1);           // metres between points across: more than kCell on a wide river
            const float stands = std::clamp((p.speed - 1.02f) * 4.5f, 0.0f, 1.0f) * std::clamp((length / std::max(ds, 0.1f) - 3.5f) * 0.5f, 0.0f, 1.0f)
                               * (1.0f - Smooth(0.45f, 1.0f, apart / std::max(length, 0.6f)));
            for (int k = 0; k < f.columns; ++k)
            {
                const size_t at = f.At(r, k);
                const float u = static_cast<float>(k) / static_cast<float>(f.columns - 1) * 2.0f - 1.0f;
                const float lateral = u * (u > 0.0f ? p.reach.y : p.reach.x), edge = std::min(std::fabs(lateral) / p.half, 1.0f);
                f.lateral[at] = lateral;
                f.run[at] = p.speed * (1.0f - 0.55f * edge * edge);
                // steep places tear it, more in some patches than in others
                const float patch = 0.65f * Noise(p.along / 3.1f, lateral / 1.3f, seed) + 0.35f * Noise(p.along / 1.1f, lateral / 0.5f, seed + 5u);
                const float torn = std::max(Smooth(0.05f, 0.40f, p.slope), p.foam * p.foam * 0.9f);
                fresh[at] = torn * Smooth(0.95f - torn, 1.35f - torn, patch + 0.25f);
                if (stands > 0.0f)
                {
                    const float wander = Noise(p.along / (length * 1.6f), lateral / (length * 0.8f), seed + 9u);
                    const float top = 0.5f + 0.5f * std::sin(turned + wander * 6.0f + lateral * 0.35f);
                    const float much = stands * (1.0f - edge * edge) * (0.35f + 1.1f * Noise(p.along / (length * 2.3f), lateral / length, seed + 13u));
                    f.height[at] += 0.055f * length * much * (top * top - 0.375f);
                    fresh[at] = std::max(fresh[at], much * Smooth(0.75f, 1.0f, top) * 0.75f * std::clamp(speed - 1.0f, 0.0f, 1.0f));
                }
                // it wells up and sinks a little everywhere it runs
                f.height[at] += 0.030f * (Noise(p.along / 2.7f, lateral / 1.5f, seed + 17u) + 0.5f * Noise(p.along / 1.2f, lateral / 0.9f, seed + 19u) - 0.75f) * std::clamp(speed, 0.0f, 1.5f);
            }
        }

        // ---- the stones: the water goes round each as round a post, and leaves slack water behind it
        for (const RiverStone& stone : stones)
        {
            const float radius = stone.radius;
            if (radius < 0.12f) continue;
            const auto from = std::lower_bound(f.along.begin(), f.along.end(), stone.along - 4.0f * radius - 0.5f);
            for (int r = static_cast<int>(from - f.along.begin()); r < f.rows && f.along[r] < stone.along + 9.0f * radius + 1.0f; ++r)
            {
                const Place& p = places[r];
                const float ds = f.along[r] - stone.along;
                // a stone much smaller than the cells would show as a patch of nothing round whatever point lies near it
                const float apart = (p.reach.x + p.reach.y) / static_cast<float>(f.columns - 1), rows = r > 0 ? f.along[r] - f.along[r - 1] : f.along[1] - f.along[0];
                const float shown = apart <= 0.45f && rows <= 0.6f ? 1.0f : Smooth(0.5f, 1.0f, radius / std::max(apart, rows));
                if (shown <= 0.0f) continue;
                for (int k = 0; k < f.columns; ++k)
                {
                    const size_t at = f.At(r, k);
                    const float dn = f.lateral[at] - stone.lateral, d2 = ds * ds + dn * dn, r2 = radius * radius;
                    const float edge = std::min(std::fabs(f.lateral[at]) / p.half, 1.0f), free = p.speed * (1.0f - 0.55f * edge * edge);
                    const float speed = metres * free;
                    if (std::fabs(dn) > 4.0f * radius + 1.0f) continue;
                    const float was[4] = { f.run[at], f.cross[at], fresh[at], f.height[at] };
                    if (d2 < r2) { f.run[at] = 0.0f; f.cross[at] = 0.0f; }
                    else
                    {
                        const float close = r2 / (d2 * d2);
                        f.run[at] -= free * close * (ds * ds - dn * dn);
                        f.cross[at] -= free * close * 2.0f * ds * dn * (1.0f - edge * edge * 0.8f);
                    }
                    float wake = 0.0f;
                    if (ds > 0.0f)
                    {
                        const float wide = radius * std::sqrt(1.0f + 0.5f * ds / radius);
                        wake = std::exp(-(dn * dn) / (wide * wide)) * std::exp(-ds / (4.0f * radius)) * Smooth(0.0f, radius, ds);
                        f.run[at] *= 1.0f - 0.9f * wake;
                        // the slack water's sides roll up, and the foam gathers there
                        fresh[at] = std::max(fresh[at], 4.0f * wake * (1.0f - wake) * std::exp(-ds / (2.5f * radius)) * std::clamp(speed * 0.5f, 0.0f, 1.0f) * 0.55f);
                    }
                    // the height that its speed gives up or takes: it piles up before the stone and dips beside it
                    const float v2 = f.run[at] * f.run[at] + f.cross[at] * f.cross[at];
                    const float most = std::min({ 0.22f, 0.4f * p.depth, 0.6f * stone.stands + 0.03f });
                    const float ahead = ds > 0.0f ? std::exp(-ds / radius) : 1.0f;
                    if (d2 < 9.0f * r2) f.height[at] += std::clamp(0.7f * (free * free - v2) * metres * metres / (2.0f * kG), -0.10f, most) * ahead * Smooth(9.0f, 2.0f, d2 / r2);
                    // waves that stand behind it
                    const float length = XM_2PI * speed * speed / kG;
                    if (ds > 0.0f && length > 0.9f && std::fabs(dn) < radius + 0.45f * ds)
                        f.height[at] += 0.035f * length * std::min(radius / 0.5f, 1.0f) * std::exp(-ds / (2.0f * length)) * (1.0f - Smooth(0.4f, 1.0f, std::fabs(dn) / (radius + 0.45f * ds)))
                                      * std::cos(XM_2PI * (ds + 0.35f * dn * dn / (ds + radius)) / length);
                    // foam is made round its front and at its shoulders, where the fast water meets the slack
                    const float off = std::sqrt(d2) - radius, wide = std::max(0.35f * radius, 0.22f);
                    if (off < wide && ds < 0.8f * radius)
                        fresh[at] = std::max(fresh[at], (off > 0.0f ? 1.0f - off / wide : 1.0f) * std::clamp(speed / 1.6f, 0.0f, 1.0f) * 0.85f);
                    if (shown < 1.0f)
                    {
                        f.run[at] = was[0] + (f.run[at] - was[0]) * shown; f.cross[at] = was[1] + (f.cross[at] - was[1]) * shown;
                        fresh[at] = was[2] + (fresh[at] - was[2]) * shown; f.height[at] = was[3] + (f.height[at] - was[3]) * shown;
                    }
                }
            }
        }

        // ---- where a fall lands, all of it is white
        for (const Fall& fall : falls)
            for (const Fall::Landing& landing : fall.landings)
            {
                const float reach = 1.2f + 0.28f * landing.speed;
                const auto from = std::lower_bound(f.along.begin(), f.along.end(), landing.along - reach);
                for (int r = static_cast<int>(from - f.along.begin()); r < f.rows && f.along[r] < landing.along + reach; ++r)
                    for (int k = 0; k < f.columns; ++k)
                    {
                        const float ds = std::fabs(f.along[r] - landing.along) / reach, dn = std::max(std::fabs(f.lateral[f.At(r, k)]) - fall.rows.back().half, 0.0f) / reach;
                        const float much = 1.0f - Smooth(0.35f, 1.0f, std::hypot(ds, dn));
                        fresh[f.At(r, k)] = std::max(fresh[f.At(r, k)], much * 0.86f);
                        f.height[f.At(r, k)] += 0.12f * much * (Noise(f.along[r] / 0.9f, f.lateral[f.At(r, k)] / 0.9f, seed + 23u) - 0.35f);
                    }
            }

        // ---- the foam drifts down the river, spreads and comes apart: one walk from the source to the mouth
        for (int r = 0; r < f.rows; ++r)
        {
            const float ds = r > 0 ? f.along[r] - f.along[r - 1] : 0.0f;
            for (int k = 0; k < f.columns; ++k)
            {
                const size_t at = f.At(r, k);
                float carried = 0.0f;
                if (r > 0 && f.run[at] > 0.02f)
                {
                    const float run = std::max(f.run[at], 0.15f), came = f.lateral[at] - std::clamp(f.cross[at] / run, -1.0f, 1.0f) * ds;
                    const Place& p = places[r - 1];
                    const float u = came > 0.0f ? came / p.reach.y : came / p.reach.x;
                    const float column = std::clamp((u * 0.5f + 0.5f) * static_cast<float>(f.columns - 1), 0.0f, static_cast<float>(f.columns - 1) - 1e-3f);
                    const int c = static_cast<int>(column);
                    const auto was = [&](int i) { return f.foam[f.At(r - 1, std::clamp(i, 0, f.columns - 1))]; };
                    const float here = was(c) + (was(c + 1) - was(c)) * (column - c);
                    carried = (0.92f * here + 0.04f * (was(c - 1) + was(c + 2))) * std::exp(-ds / (run * std::max(metres, 0.2f) * 6.0f));
                }
                f.foam[at] = std::clamp(std::max(carried, fresh[at]), 0.0f, 1.0f);
            }
        }

        for (int r = 0; r < f.rows; ++r)
        {
            // the banks are not flooded, and what falls has no relief
            const float here = relief * (1.0f - Smooth(0.45f, 0.75f, places[r].slope));
            for (int k = 0; k < f.columns; ++k)
            {
                const size_t at = f.At(r, k);
                f.height[at] = std::clamp(f.height[at], -0.18f, 0.35f) * here * (1.0f - Smooth(0.80f, 1.0f, std::fabs(f.lateral[at]) / places[r].half));
            }
        }
        return f;
    }

    std::vector<uint32_t> RiverSheet(WaterSurface& out, const RiverShape& shape, const RiverFlow& flow, const std::vector<Fall>& falls, const XMFLOAT3& origin)
    {
        std::vector<uint32_t> hidden;
        const std::vector<RiverNode>& nodes = shape.nodes;
        const size_t n = nodes.size();
        if (n < 2 || flow.rows < 2) return hidden;
        // which way the water goes and which way is up at each node: smooth, and the same in every mesh of the river
        std::vector<XMFLOAT3> ways(n), ups(n);
        for (size_t i = 0; i < n; ++i)
        {
            const XMVECTOR way = XMVector3Normalize(XMLoadFloat3(&nodes[std::min(i + 1, n - 1)].centre) - XMLoadFloat3(&nodes[i > 0 ? i - 1 : 0].centre));
            XMVECTOR up = XMVector3Normalize(XMVector3Cross(way, XMVectorSet(nodes[i].side.x, 0.0f, nodes[i].side.y, 0.0f)));
            if (XMVectorGetY(up) < 0.0f) up = -up;
            XMStoreFloat3(&ways[i], way);
            XMStoreFloat3(&ups[i], up);
        }

        int columns = 0;
        const std::vector<Row> rows = RowsOf(shape, columns);
        const uint32_t first = static_cast<uint32_t>(out.positions.size());
        float along = 0.0f;                                      // metres on the surface: a slope is longer than the ground under it
        XMFLOAT3 before{};
        for (int r = 0; r < flow.rows; ++r)
        {
            const Place p = Between(nodes, rows[r]);
            if (r > 0) along += std::sqrt((p.centre.x - before.x) * (p.centre.x - before.x) + (p.centre.y - before.y) * (p.centre.y - before.y) + (p.centre.z - before.z) * (p.centre.z - before.z));
            before = p.centre;
            const XMVECTOR way = XMVector3Normalize(XMVectorLerp(XMLoadFloat3(&ways[rows[r].node]), XMLoadFloat3(&ways[rows[r].node + 1]), rows[r].part));
            const XMVECTOR up = XMVector3Normalize(XMVectorLerp(XMLoadFloat3(&ups[rows[r].node]), XMLoadFloat3(&ups[rows[r].node + 1]), rows[r].part));
            const XMVECTOR side = XMVectorSet(p.side.x, 0.0f, p.side.y, 0.0f);
            XMFLOAT3 tangent;
            XMStoreFloat3(&tangent, way);
            for (int k = 0; k < columns; ++k)
            {
                const size_t at = flow.At(r, k);
                const float lateral = flow.lateral[at];
                const int r0 = std::max(r - 1, 0), r1 = std::min(r + 1, flow.rows - 1), k0 = std::max(k - 1, 0), k1 = std::min(k + 1, columns - 1);
                const float rises = (flow.height[flow.At(r1, k)] - flow.height[flow.At(r0, k)]) / std::max(flow.along[r1] - flow.along[r0], 1e-3f);
                const float tilts = (flow.height[flow.At(r, k1)] - flow.height[flow.At(r, k0)]) / std::max(flow.lateral[flow.At(r, k1)] - flow.lateral[flow.At(r, k0)], 1e-3f);
                XMFLOAT3 normal;
                XMStoreFloat3(&normal, XMVector3Normalize(up - way * rises - side * tilts));
                out.positions.push_back({ p.centre.x + p.side.x * lateral - origin.x, p.centre.y + flow.height[at] - origin.y, p.centre.z + p.side.y * lateral - origin.z });
                out.normals.push_back(normal);
                out.tangents.push_back(tangent);
                out.uvs.push_back({ lateral, along });
                out.colors.push_back({ std::clamp(flow.run[at] / 4.0f, -1.0f, 1.0f), flow.foam[at], std::min(std::fabs(lateral) / p.half, 1.0f), std::clamp(0.5f + flow.cross[at] / 8.0f, 0.0f, 1.0f) });
            }
            if (r == 0) continue;
            const float middle = 0.5f * (flow.along[r - 1] + flow.along[r]);
            const bool falling = std::any_of(falls.begin(), falls.end(), [&](const Fall& f) { return middle > nodes[f.lipNode].along && middle < nodes[f.footNode].along; });
            std::vector<uint32_t>& into = falling ? hidden : out.indices;
            const uint32_t row = first + static_cast<uint32_t>((r - 1) * columns), next = static_cast<uint32_t>(columns);
            for (uint32_t k = 0; k + 1 < next; ++k)
                into.insert(into.end(), { row + k, row + next + k, row + 1 + k, row + 1 + k, row + next + k, row + next + 1 + k });
        }
        return hidden;
    }
}
