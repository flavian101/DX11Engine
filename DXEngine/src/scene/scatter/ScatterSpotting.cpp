#include "dxpch.h"
#include "ScatterSpotting.h"
#include "core/JobSystem.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>

namespace DXEngine::ScatterSpotting
{
    using namespace DirectX;

    constexpr int kTries = 6;                        // places tried in a terrain's cell before it stays empty
    constexpr double kSamples = 8.0;                 // places tried per cell's worth of a model's surface

    // ---------------------------------------------------------------- 1. the spots of a terrain
    GroundPlan PlanGround(const ScatterInputs& in, const ScatterSurface& surface, float spacing)
    {
        GroundPlan plan;
        plan.halfWidth = surface.ground->Width() * 0.5f * std::fabs(surface.stretch._11);
        plan.halfDepth = surface.ground->Depth() * 0.5f * std::fabs(surface.stretch._33);
        float x0 = -plan.halfWidth, z0 = -plan.halfDepth, x1 = plan.halfWidth, z1 = plan.halfDepth;
        bool clipped = false;
        if (in.useArea)
        {
            const XMMATRIX fromArea = XMMatrixInverse(nullptr, XMLoadFloat4x4(&in.toArea));
            XMFLOAT4X4 a;
            XMStoreFloat4x4(&a, fromArea);
            const float tall = std::sqrt(a._21 * a._21 + a._22 * a._22 + a._23 * a._23);
            if (surface.rigid._22 > 0.9999f && a._22 > 0.9999f * tall)      // both upright: the rectangle is one on the ground too
            {
                const XMMATRIX toMetric = fromArea * XMMatrixInverse(nullptr, XMLoadFloat4x4(&surface.rigid));
                XMFLOAT2 low{ FLT_MAX, FLT_MAX }, high{ -FLT_MAX, -FLT_MAX };
                for (int corner = 0; corner < 4; ++corner)
                {
                    XMFLOAT3 p;
                    XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet((corner & 1 ? 0.5f : -0.5f) * in.area.x, 0.0f, (corner & 2 ? 0.5f : -0.5f) * in.area.y, 1.0f), toMetric));
                    low = { std::min(low.x, p.x), std::min(low.y, p.z) };
                    high = { std::max(high.x, p.x), std::max(high.y, p.z) };
                }
                x0 = std::max(x0, low.x); z0 = std::max(z0, low.y); x1 = std::min(x1, high.x); z1 = std::min(z1, high.y);
                clipped = true;
            }
        }
        plan.spacing = spacing;
        if (x1 <= x0 || z1 <= z0) return plan;       // nothing of it lies in the area: no cells
        const double room = static_cast<double>(x1 - x0) * (z1 - z0);
        if (room / (static_cast<double>(spacing) * spacing) > ScatterGenerator::kMaxCells)
        {
            plan.spacing = static_cast<float>(std::sqrt(room / ScatterGenerator::kMaxCells));
            plan.limited = true;
        }
        const float s = plan.spacing;
        plan.cells = { Cell(x0, s), Cell(z0, s), Cell(x1, s), Cell(z1, s) };
        if (clipped)
        {
            // a cell's spot depends on its neighbours', at most three cells away: with four more on each side, what is inside the area
            // is what it would be without one. And in steps of eight, so that dragging the area does not start over at every move.
            const auto down = [](int32_t v) { return static_cast<int32_t>(std::floor((v - 4) / 8.0)) * 8; };
            const auto up = [](int32_t v) { return static_cast<int32_t>(std::floor((v + 4) / 8.0)) * 8 + 7; };
            plan.cells = { std::max(down(plan.cells[0]), Cell(-plan.halfWidth, s)), std::max(down(plan.cells[1]), Cell(-plan.halfDepth, s)),
                           std::min(up(plan.cells[2]), Cell(plan.halfWidth, s)), std::min(up(plan.cells[3]), Cell(plan.halfDepth, s)) };
        }
        return plan;
    }

    std::shared_ptr<const ScatterSpots> SpotsOnGround(uint64_t key, const GroundPlan& plan, const std::function<bool()>& stop)
    {
        auto out = std::make_shared<ScatterSpots>();
        const int32_t x0 = plan.cells[0], z0 = plan.cells[1];
        const int columns = plan.cells[2] - x0 + 1, rows = plan.cells[3] - z0 + 1;
        if (plan.halfWidth <= 0.0f || plan.halfDepth <= 0.0f || columns <= 0 || rows <= 0) return out;

        // Four passes over every other cell of every other row: the cells of one pass are a whole cell apart, so they cannot be closer
        // than the spacing, do not depend on each other, and can be done side by side in any order.
        struct Found { float x = 0.0f, z = 0.0f; uint64_t id = 0; bool there = false; };
        std::vector<Found> grid(static_cast<size_t>(columns) * rows);
        Found* cells = grid.data();
        const float s = plan.spacing, apart = s * s;
        for (int pass = 0; pass < 4; ++pass)
            JobSystem::Get().ParallelFor(static_cast<size_t>(rows), [&, pass](size_t r)
            {
                const int row = static_cast<int>(r);
                const int32_t cz = z0 + row;
                if ((cz & 1) != (pass >> 1) || stop()) return;
                for (int column = 0; column < columns; ++column)
                {
                    const int32_t cx = x0 + column;
                    if ((cx & 1) != (pass & 1)) continue;
                    const uint64_t id = Mix(key, static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32 | static_cast<uint32_t>(cz));
                    for (int t = 0; t < kTries; ++t)
                    {
                        const uint64_t bits = Mix(id, 1000u + static_cast<uint64_t>(t));
                        const float x = (static_cast<float>(cx) + ToUnit(bits)) * s, z = (static_cast<float>(cz) + ToUnit(bits << 24)) * s;
                        if (std::fabs(x) > plan.halfWidth || std::fabs(z) > plan.halfDepth) continue;
                        bool free = true;
                        for (int nr = std::max(row - 1, 0); free && nr <= std::min(row + 1, rows - 1); ++nr)
                            for (int nc = std::max(column - 1, 0); nc <= std::min(column + 1, columns - 1); ++nc)
                            {
                                const Found& n = cells[static_cast<size_t>(nr) * columns + nc];
                                if (n.there && (n.x - x) * (n.x - x) + (n.z - z) * (n.z - z) < apart) { free = false; break; }
                            }
                        if (!free) continue;
                        cells[static_cast<size_t>(row) * columns + column] = { x, z, id, true };
                        break;
                    }
                }
            });

        std::map<std::array<int32_t, 3>, std::vector<ScatterSpots::Spot>> tiles;
        std::vector<ScatterSpots::Spot>* into = nullptr;
        std::array<int32_t, 3> at{ INT32_MIN, 0, 0 };
        for (const Found& f : grid)
        {
            if (!f.there) continue;
            const std::array<int32_t, 3> tile{ Cell(f.x, ScatterGenerator::kTile), 0, Cell(f.z, ScatterGenerator::kTile) };
            if (!into || tile != at) { if (stop()) return out; into = &tiles[tile]; at = tile; }
            into->push_back({ { f.x, 0.0f, f.z }, { 0.0f, 1.0f, 0.0f }, f.id });
        }
        for (auto& [tile, spots] : tiles) out->tiles.push_back({ tile, std::move(spots) });
        return out;
    }

    // ---------------------------------------------------------------- 1. the spots of a model
    double AreaOf(const ScatterSurface& surface)
    {
        const XMMATRIX stretch = StretchOf(surface);
        double area = 0.0;
        for (const MeshBvh::Triangle& t : *surface.triangles)
        {
            const XMVECTOR a = XMVector3TransformNormal(XMLoadFloat3(&t.a), stretch);
            const XMVECTOR n = XMVector3Cross(XMVector3TransformNormal(XMLoadFloat3(&t.b), stretch) - a, XMVector3TransformNormal(XMLoadFloat3(&t.c), stretch) - a);
            const float twice = XMVectorGetX(XMVector3Length(n));
            if (std::isfinite(twice)) area += 0.5 * twice;
        }
        return area;
    }

    std::shared_ptr<const ScatterSpots> SpotsOnModel(uint64_t key, const ScatterSurface& surface, float spacing)
    {
        auto out = std::make_shared<ScatterSpots>();
        const XMMATRIX stretch = StretchOf(surface);
        const float inside = XMVectorGetX(XMMatrixDeterminant(stretch)) < 0.0f ? -1.0f : 1.0f;       // mirrored: the triangles turn the other way
        const float offset = 0.37f * spacing;        // a flat side of a box often lies on a round number: keep the cells' edges off it

        // Places spread over the triangles, each triangle's own (from its number), so reshaping some moves only what is on those.
        struct Sample { uint64_t cell; uint64_t order; XMFLOAT3 at, normal; };
        std::vector<Sample> samples;
        const auto pack = [](int32_t x, int32_t y, int32_t z)
        {
            const auto part = [](int32_t v) { return static_cast<uint64_t>(v + (1 << 20)) & 0x1FFFFFull; };
            return part(x) << 42 | part(y) << 21 | part(z);
        };
        for (size_t i = 0; i < surface.triangles->size(); ++i)
        {
            const MeshBvh::Triangle& t = (*surface.triangles)[i];
            const XMVECTOR a = XMVector3TransformNormal(XMLoadFloat3(&t.a), stretch);
            const XMVECTOR ab = XMVector3TransformNormal(XMLoadFloat3(&t.b), stretch) - a, ac = XMVector3TransformNormal(XMLoadFloat3(&t.c), stretch) - a;
            const XMVECTOR n = XMVector3Cross(ab, ac);
            const float twice = XMVectorGetX(XMVector3Length(n));
            if (!(twice > 1e-12f) || !std::isfinite(twice)) continue;
            XMFLOAT3 normal;
            XMStoreFloat3(&normal, XMVectorScale(n, inside / twice));
            const uint64_t own = Mix(key, 0xA5A5A5A500000000ull + i);
            const double wanted = 0.5 * twice * kSamples / (static_cast<double>(spacing) * spacing);
            const uint32_t count = static_cast<uint32_t>(wanted + ToUnit(own));        // (the part of one that is left over: now and then)
            for (uint32_t k = 0; k < count; ++k)
            {
                const uint64_t bits = Mix(own, k + 1u);
                const float u = std::sqrt(ToUnit(bits)), v = ToUnit(bits << 24);       // even over the triangle
                Sample s;
                XMStoreFloat3(&s.at, a + XMVectorScale(ab, u * (1.0f - v)) + XMVectorScale(ac, u * v));
                s.normal = normal;
                s.order = Mix(bits, 7);
                s.cell = pack(Cell(s.at.x + offset, spacing), Cell(s.at.y + offset, spacing), Cell(s.at.z + offset, spacing));
                samples.push_back(s);
            }
        }
        std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) { return a.cell != b.cell ? a.cell < b.cell : a.order < b.order; });

        // One a cell at most, in eight passes over every other cell each way, as on a terrain.
        struct Run { size_t first, count; const Sample* taken = nullptr; };
        std::vector<uint64_t> order;
        std::unordered_map<uint64_t, Run> cells;
        for (size_t i = 0; i < samples.size();)
        {
            size_t end = i + 1;
            while (end < samples.size() && samples[end].cell == samples[i].cell) ++end;
            order.push_back(samples[i].cell);
            cells.emplace(samples[i].cell, Run{ i, end - i });
            i = end;
        }
        const float apart = spacing * spacing;
        for (uint64_t pass = 0; pass < 8; ++pass)
            for (const uint64_t cell : order)
            {
                if (((cell >> 42 & 1) | (cell >> 21 & 1) << 1 | (cell & 1) << 2) != pass) continue;
                std::array<const Sample*, 26> near26{};
                size_t neighbours = 0;
                for (int64_t dx = -1; dx <= 1; ++dx)
                    for (int64_t dy = -1; dy <= 1; ++dy)
                        for (int64_t dz = -1; dz <= 1; ++dz)
                            if (dx || dy || dz)
                                if (const auto n = cells.find(cell + static_cast<uint64_t>(dx * (int64_t(1) << 42) + dy * (int64_t(1) << 21) + dz)); n != cells.end() && n->second.taken)
                                    near26[neighbours++] = n->second.taken;
                Run& run = cells.find(cell)->second;
                for (size_t k = 0; k < run.count && !run.taken; ++k)
                {
                    const Sample& s = samples[run.first + k];
                    const bool free = std::none_of(near26.begin(), near26.begin() + neighbours, [&](const Sample* n)
                    {
                        const float x = n->at.x - s.at.x, y = n->at.y - s.at.y, z = n->at.z - s.at.z;
                        return x * x + y * y + z * z < apart;
                    });
                    if (free) run.taken = &s;
                }
            }

        std::map<std::array<int32_t, 3>, std::vector<ScatterSpots::Spot>> tiles;
        for (const uint64_t cell : order)
            if (const Sample* s = cells.find(cell)->second.taken)
                tiles[{ Cell(s->at.x, ScatterGenerator::kTile), Cell(s->at.y, ScatterGenerator::kTile), Cell(s->at.z, ScatterGenerator::kTile) }]
                    .push_back({ s->at, s->normal, Mix(key, cell) });
        for (auto& [tile, spots] : tiles) out->tiles.push_back({ tile, std::move(spots) });
        return out;
    }
}
