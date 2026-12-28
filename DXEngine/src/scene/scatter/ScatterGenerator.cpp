#include "dxpch.h"
#include "ScatterGenerator.h"
#include "core/JobSystem.h"
#include "scene/terrain/CliffMesher.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/water/WaterSheets.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <unordered_map>

namespace DXEngine
{
    using namespace DirectX;

    bool ScatterInputs::Asks(bool ScatterRuleType::* what) const
    {
        for (const ScatterItem& item : items)
            for (const ScatterRule& r : item.rules)
                if (r.on && r.type && r.type->*what) return true;
        return false;
    }

    const ScatterMask* ScatterInputs::MaskOf(uint32_t item, Uuid surface) const
    {
        if (masks) for (const ScatterMask& m : *masks) if (m.item == item && m.surface == surface) return &m;
        return nullptr;
    }

    const ScatterPlanted* ScatterInputs::PlantedOf(uint32_t item, Uuid surface) const
    {
        if (planted) for (const ScatterPlanted& p : *planted) if (p.item == item && p.surface == surface) return &p;
        return nullptr;
    }

    namespace
    {
        constexpr float kPi = 3.14159265f;
        constexpr int kTries = 6;                        // places tried in a terrain's cell before it stays empty
        constexpr double kSamples = 8.0;                 // places tried per cell's worth of a model's surface

        // what a spot's random numbers are used for (ScatterGenerator::Unit): never renumber them, or every scene's things move
        enum Use : uint32_t { kKeep = 1, kTurn, kSize, kVariant };

        uint64_t Mix(uint64_t a, uint64_t b)             // (splitmix64's finish: well spread, the same on every machine)
        {
            uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2));
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }
        float ToUnit(uint64_t bits) { return static_cast<float>(bits >> 40) / 16777216.0f; }

        uint64_t PatchKey(const ScatterInputs& in, const ScatterSurface& surface, uint32_t item)
        {
            return Mix(Mix(in.seed, surface.entity.value), item);
        }

        int32_t Cell(float v, float size) { return static_cast<int32_t>(std::floor(v / size)); }

        XMMATRIX StretchOf(const ScatterSurface& s) { return XMLoadFloat3x3(&s.stretch); }

        // ---------------------------------------------------------------- 1. the spots of a terrain
        struct GroundPlan
        {
            float halfWidth = 0.0f, halfDepth = 0.0f;    // metric
            float spacing = 0.0f;
            std::array<int32_t, 4> cells{};
            bool limited = false;
        };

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

        // ---------------------------------------------------------------- 2. what stands
        // A terrain of the Scatter as something a model's things can be buried under.
        struct Ground { const Heightfield* field; XMFLOAT4X4 toLocal; };

        struct Standing
        {
            const ScatterInputs& in;
            const ScatterItem& item;
            const ScatterSurface& surface;
            const std::vector<Ground>& grounds;
            const ScatterMask* mask = nullptr;           // painted here (null: nothing)
            std::vector<std::vector<ScatterBox>> objects;          // of each rule that measures from some
            std::vector<std::vector<const ScatterPoints*>> others; // of each rule about other items
        };

        std::vector<Ground> GroundsOf(const ScatterInputs& in)
        {
            std::vector<Ground> grounds;
            for (const ScatterSurface& s : in.surfaces)
                if (s.ground)
                {
                    Ground g{ s.ground.get(), {} };
                    XMStoreFloat4x4(&g.toLocal, XMMatrixInverse(nullptr, StretchOf(s) * XMLoadFloat4x4(&s.rigid)));
                    grounds.push_back(g);
                }
            return grounds;
        }

        // How big a thing's model is drawn at most, against the model's own size.
        float SizeOf(const XMFLOAT4X4& m)
        {
            const XMMATRIX w = XMLoadFloat4x4(&m);
            return std::max({ XMVectorGetX(XMVector3Length(w.r[0])), XMVectorGetX(XMVector3Length(w.r[1])), XMVectorGetX(XMVector3Length(w.r[2])) });
        }

        using Held = std::vector<std::pair<uint32_t, uint32_t>>;
        std::span<const Held::value_type> HeldIn(const Held& held, size_t tile)
        {
            const uint32_t t = static_cast<uint32_t>(tile);
            const auto first = std::lower_bound(held.begin(), held.end(), Held::value_type{ t, 0u });
            return { first, std::lower_bound(first, held.end(), Held::value_type{ t + 1, 0u }) };
        }

        // What does not change from place to place on a surface.
        struct Frame
        {
            XMMATRIX rigid, toMetric, toArea, toOwn;     // toMetric: world directions -> metric space (the turn undone)
            const Splatmap* paint = nullptr;
            explicit Frame(const Standing& s)
            {
                rigid = XMLoadFloat4x4(&s.surface.rigid);
                XMMATRIX turn = rigid;
                turn.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
                toMetric = XMMatrixTranspose(turn);
                toArea = XMLoadFloat4x4(&s.in.toArea);
                toOwn = XMMatrixInverse(nullptr, StretchOf(s.surface));
                const Heightfield* ground = s.surface.ground.get();
                if (ground && s.surface.paint && s.surface.paint->Columns() == ground->Columns() && s.surface.paint->Rows() == ground->Rows()) paint = s.surface.paint.get();
            }
        };

        // A place of the surface as the rules see it. 'at': metric; on a terrain it comes back on the ground. False where nothing can stand,
        // whatever the rules: a hole, outside the area, under the ground.
        bool PlaceAt(const Standing& s, const Frame& f, XMVECTOR& at, XMVECTOR normal, ScatterPlace& place)
        {
            if (const Heightfield* ground = s.surface.ground.get())
            {
                const float x = XMVectorGetX(at) / s.surface.stretch._11, z = XMVectorGetZ(at) / s.surface.stretch._33;
                if (ground->HoleAt(x, z)) return false;
                float height = 0.0f, nx, ny, nz;
                XMFLOAT3 facing;
                const CliffSkin::Above above = s.surface.cliffs ? s.surface.cliffs->At(x, z, height, facing) : CliffSkin::Above::Ground;
                if (above == CliffSkin::Above::Broken) return false;           // (on an edge of the rock, or a face of it)
                if (above == CliffSkin::Above::Rock) { nx = facing.x; ny = facing.y; nz = facing.z; }
                else { height = ground->HeightAt(x, z); ground->NormalAt(x, z, nx, ny, nz); }
                at = XMVectorSetY(at, height * s.surface.stretch._22);
                normal = XMVector3Normalize(XMVectorSet(nx / s.surface.stretch._11, ny / s.surface.stretch._22, nz / s.surface.stretch._33, 0.0f));
                place.onTerrain = true;
                place.paint = f.paint;
                if (f.paint)
                {
                    const auto sample = [&](float v, float half, uint32_t count)
                    { return static_cast<uint32_t>(std::clamp(std::lround((v + half) / f.paint->Spacing()), 0l, static_cast<long>(count - 1))); };
                    place.column = sample(x, ground->Width() * 0.5f, f.paint->Columns());
                    place.row = sample(z, ground->Depth() * 0.5f, f.paint->Rows());
                }
            }
            const XMVECTOR world = XMVector3TransformCoord(at, f.rigid), facing = XMVector3TransformNormal(normal, f.rigid);
            XMStoreFloat3(&place.position, world);
            XMStoreFloat3(&place.normal, facing);
            if (s.in.useArea)
            {
                XMFLOAT3 p;
                XMStoreFloat3(&p, XMVector3TransformCoord(world, f.toArea));
                if (std::fabs(p.x) > s.in.area.x * 0.5f || std::fabs(p.z) > s.in.area.y * 0.5f) return false;
            }
            if (!s.surface.ground && std::any_of(s.grounds.begin(), s.grounds.end(), [&](const Ground& g)
                {
                    XMFLOAT3 p;
                    XMStoreFloat3(&p, XMVector3TransformCoord(world, XMLoadFloat4x4(&g.toLocal)));
                    return std::fabs(p.x) <= g.field->Width() * 0.5f && std::fabs(p.z) <= g.field->Depth() * 0.5f
                        && p.y < g.field->HeightAt(p.x, p.z) && !g.field->HoleAt(p.x, p.z);
                })) return false;                        // the part of the rock that is under the ground
            place.slope = std::acos(std::clamp(place.normal.y, -1.0f, 1.0f)) * 180.0f / kPi;
            place.water = s.in.water.get();
            return true;
        }

        // 'likely' times what the item's rules say; it stops as soon as that is no more than 'enough'.
        float AskRules(const Standing& s, ScatterPlace& place, float likely, float enough)
        {
            for (size_t r = 0; r < s.item.rules.size() && likely > enough; ++r)
            {
                place.objects = r < s.objects.size() ? &s.objects[r] : nullptr;
                place.others = r < s.others.size() ? &s.others[r] : nullptr;
                likely *= s.item.rules[r].Likely(place);
            }
            return likely;
        }

        // 'held': of this tile, sorted
        std::shared_ptr<const ScatterTile> PlaceTile(const Standing& s, const std::vector<ScatterSpots::Spot>& spots, std::span<const Held::value_type> held)
        {
            const ScatterItem& item = s.item;
            const Frame frame(s);

            auto tile = std::make_shared<ScatterTile>();
            tile->matrices.resize(item.variants.size());
            tile->ids.resize(item.variants.size());
            XMVECTOR low = XMVectorReplicate(FLT_MAX), high = XMVectorReplicate(-FLT_MAX);
            size_t next = 0;                             // of 'held'
            for (size_t i = 0; i < spots.size(); ++i)
            {
                if (next < held.size() && held[next].second == i) { ++next; continue; }
                const ScatterSpots::Spot& spot = spots[i];
                const float roll = ScatterGenerator::Unit(spot.id, kKeep);
                float likely = item.density;
                if (s.mask)
                {
                    XMFLOAT3 own;
                    XMStoreFloat3(&own, XMVector3TransformNormal(XMLoadFloat3(&spot.at), frame.toOwn));
                    likely = ScatterMask::Density(likely, s.mask->At(own));
                }
                if (roll >= likely) continue;            // (first: it costs next to nothing)

                XMVECTOR at = XMLoadFloat3(&spot.at);
                ScatterPlace place;
                if (!PlaceAt(s, frame, at, XMLoadFloat3(&spot.normal), place) || roll >= AskRules(s, place, likely, roll)) continue;

                // how it stands
                XMFLOAT3 sink;
                const XMFLOAT4X4 stands = ScatterGenerator::Stand(item, spot.id, place.normal, &sink);
                XMMATRIX m = XMLoadFloat4x4(&stands) * frame.toMetric;
                at = at + XMVector3TransformNormal(XMLoadFloat3(&sink), frame.toMetric);
                m.r[3] = XMVectorSetW(at, 1.0f);

                const size_t variant = ScatterGenerator::VariantOf(item, spot.id);
                XMFLOAT4X4 stored;
                XMStoreFloat4x4(&stored, m);
                tile->matrices[variant].push_back(stored);
                tile->ids[variant].push_back(spot.id);
                tile->largest = std::max(tile->largest, SizeOf(stored));
                low = XMVectorMin(low, at);
                high = XMVectorMax(high, at);
                ++tile->count;
            }
            if (tile->count == 0) return nullptr;
            DirectX::BoundingBox::CreateFromPoints(tile->box, low, high);
            return tile;
        }

        // ---------------------------------------------------------------- 3. edits
        using Edits = std::vector<const ScatterEdit*>;

        XMFLOAT3 Stretched(const XMFLOAT3& own, const ScatterSurface& surface)
        {
            XMFLOAT3 p;
            XMStoreFloat3(&p, XMVector3Transform(XMLoadFloat3(&own), StretchOf(surface)));
            return p;
        }

        // Which spots stay empty: the one each edit took over, and those too close to what was put somewhere by hand.
        Held HoldBack(const ScatterSurface& surface, const ScatterSpots& spots, float spacing, const Edits& taken, const Edits& put)
        {
            Held held;
            const std::vector<ScatterSpots::Tile>& tiles = spots.tiles;
            if (tiles.empty()) return held;
            const bool flat = surface.ground != nullptr;             // on a terrain distances are along the ground's plane
            // every spot within 'reach' of p: use(tile, index, spot, distance squared)
            const auto around = [&](const XMFLOAT3& p, float reach, auto&& use)
            {
                const auto look = [&](size_t t)
                {
                    for (size_t i = 0; i < tiles[t].spots.size(); ++i)
                    {
                        const ScatterSpots::Spot& s = tiles[t].spots[i];
                        const float x = s.at.x - p.x, y = flat ? 0.0f : s.at.y - p.y, z = s.at.z - p.z, d = x * x + y * y + z * z;
                        if (d < reach * reach) use(static_cast<uint32_t>(t), static_cast<uint32_t>(i), s, d);
                    }
                };
                const float size = ScatterGenerator::kTile;
                if (reach > size) { for (size_t t = 0; t < tiles.size(); ++t) look(t); return; }
                const auto from = [&](float v) { return Cell(v - reach, size); };
                const auto to = [&](float v) { return Cell(v + reach, size); };
                for (int32_t x = from(p.x); x <= to(p.x); ++x)
                    for (int32_t y = flat ? 0 : from(p.y); y <= (flat ? 0 : to(p.y)); ++y)
                        for (int32_t z = from(p.z); z <= to(p.z); ++z)
                        {
                            const std::array<int32_t, 3> key{ x, y, z };
                            const auto t = std::lower_bound(tiles.begin(), tiles.end(), key, [](const ScatterSpots::Tile& a, const std::array<int32_t, 3>& b) { return a.key < b; });
                            if (t != tiles.end() && t->key == key) look(static_cast<size_t>(t - tiles.begin()));
                        }
            };
            for (const ScatterEdit* e : taken)
            {
                if (ScatterPlanted::IsId(e->id)) continue;           // (it stood on no spot)
                // its own place, if it is still about there (another spacing gives the id to a place far away); else the one that is there now
                Held::value_type own, nearest;
                bool isOwn = false;
                float best = 0.25f * spacing * spacing;
                bool any = false;
                around(Stretched(e->from, surface), spacing, [&](uint32_t t, uint32_t i, const ScatterSpots::Spot& s, float d)
                {
                    if (s.id == e->id) { own = { t, i }; isOwn = true; }
                    if (d <= best) { best = d; nearest = { t, i }; any = true; }
                });
                if (isOwn || any) held.push_back(isOwn ? own : nearest);
            }
            for (const ScatterEdit* e : put)
                around(Stretched(e->at, surface), spacing * 0.999f, [&](uint32_t t, uint32_t i, const ScatterSpots::Spot&, float) { held.push_back({ t, i }); });
            std::sort(held.begin(), held.end());
            held.erase(std::unique(held.begin(), held.end()), held.end());
            return held;
        }

        void PutByHand(ScatterPatch& patch, const ScatterItem& item, const ScatterSurface& surface, const Edits& put)
        {
            std::map<std::array<int32_t, 3>, std::shared_ptr<ScatterTile>> tiles;
            for (const ScatterEdit* e : put)
            {
                const XMFLOAT4X4 m = ScatterGenerator::PlaceOf(*e, surface.ground.get(), surface.stretch);
                std::shared_ptr<ScatterTile>& tile = tiles[{ Cell(m._41, ScatterGenerator::kTile), Cell(m._42, ScatterGenerator::kTile), Cell(m._43, ScatterGenerator::kTile) }];
                const XMFLOAT3 at{ m._41, m._42, m._43 };
                if (!tile)
                {
                    tile = std::make_shared<ScatterTile>();
                    tile->matrices.resize(item.variants.size());
                    tile->ids.resize(item.variants.size());
                    tile->box = DirectX::BoundingBox(at, { 0.0f, 0.0f, 0.0f });
                }
                const size_t variant = std::min<size_t>(e->variant, item.variants.size() - 1);
                tile->matrices[variant].push_back(m);
                tile->ids[variant].push_back(e->number);
                DirectX::BoundingBox::CreateMerged(tile->box, tile->box, DirectX::BoundingBox(at, { 0.0f, 0.0f, 0.0f }));
                ++tile->count;
                tile->largest = std::max(tile->largest, SizeOf(m));
            }
            for (auto& [key, tile] : tiles) patch.byHand.push_back(std::move(tile));
            patch.count += put.size();
        }

        // Whether nothing a tile's things read from the terrain changed: the heights and holes under it (and one sample round it, for the
        // slope) and the paint.
        // 'stretchX', 'stretchZ': of the space the tile is one of, over the terrain's own.
        bool GroundAlike(const ScatterSurface& was, const ScatterSurface& now, const std::array<int32_t, 3>& tile, bool paint, float stretchX, float stretchZ)
        {
            const Heightfield& a = *was.ground;
            const Heightfield& b = *now.ground;
            if (a.Columns() != b.Columns() || a.Rows() != b.Rows() || a.Spacing() != b.Spacing()) return false;
            if (paint && (was.paint == nullptr) != (now.paint == nullptr)) return false;
            if (paint && was.paint && (was.paint->Columns() != now.paint->Columns() || was.paint->Rows() != now.paint->Rows())) return false;
            const auto range = [&](int32_t key, float stretch, float half, uint32_t count, uint32_t& first, uint32_t& last)
            {
                const float v0 = static_cast<float>(key) * ScatterGenerator::kTile / stretch, v1 = static_cast<float>(key + 1) * ScatterGenerator::kTile / stretch;
                const auto sample = [&](float v) { return std::clamp<int64_t>(static_cast<int64_t>(std::floor((v + half) / b.Spacing())), 0, count - 1); };
                first = static_cast<uint32_t>(std::max<int64_t>(sample(std::min(v0, v1)) - 2, 0));
                last = static_cast<uint32_t>(std::min<int64_t>(sample(std::max(v0, v1)) + 3, count - 1));
            };
            uint32_t c0, c1, r0, r1;
            range(tile[0], stretchX, b.Width() * 0.5f, b.Columns(), c0, c1);
            range(tile[2], stretchZ, b.Depth() * 0.5f, b.Rows(), r0, r1);
            if (was.ground != now.ground && !b.SameIn(a, c0, r0, c1, r1)) return false;
            if (was.cliffs != now.cliffs)
            {
                const CliffSkin& either = now.cliffs ? *now.cliffs : *was.cliffs;
                if (was.cliffs && now.cliffs && was.cliffs->From().TileSize() != now.cliffs->From().TileSize()) return false;
                const auto piece = [&](uint32_t sample) { return static_cast<uint32_t>(static_cast<float>(sample) * b.Spacing() / either.From().TileSize()); };
                for (uint32_t z = piece(r0); z <= piece(r1); ++z)
                    for (uint32_t x = piece(c0); x <= piece(c1); ++x)
                        if ((was.cliffs ? was.cliffs->TileAt(x, z) : nullptr) != (now.cliffs ? now.cliffs->TileAt(x, z) : nullptr)) return false;
            }
            if (!paint || was.paint == now.paint) return true;
            for (uint32_t r = r0 / Splatmap::kTile; r <= r1 / Splatmap::kTile; ++r)
                for (uint32_t c = c0 / Splatmap::kTile; c <= c1 / Splatmap::kTile; ++c)
                    if (!now.paint->SharesTileWith(*was.paint, c * Splatmap::kTile, r * Splatmap::kTile)) return false;
            return true;
        }

        // The parts of the surface's own space where what is painted changed. False: all of it may have.
        bool MaskChanges(const ScatterMask* was, const ScatterMask* now, std::vector<ScatterMask::Part>& parts)
        {
            if (!was && !now) return true;
            const ScatterMask& either = now ? *now : *was;
            const ScatterMask blank(either.item, either.surface, either.Flat(), either.Cell());
            const ScatterMask& a = was ? *was : blank;
            const ScatterMask& b = now ? *now : blank;
            if (!a.SameGrid(b)) return false;
            parts = ScatterMask::Differences(a, b);
            return true;
        }

        // Whether one of the parts reaches into a tile of spots.
        bool Touches(const std::vector<ScatterMask::Part>& parts, const std::array<int32_t, 3>& tile, bool flat, const XMMATRIX& toOwn)
        {
            if (parts.empty()) return false;
            XMVECTOR low = XMVectorReplicate(FLT_MAX), high = XMVectorReplicate(-FLT_MAX);
            for (int corner = 0; corner < 8; ++corner)
            {
                const auto at = [&](int axis) { return static_cast<float>(tile[static_cast<size_t>(axis)] + (corner >> axis & 1)) * ScatterGenerator::kTile; };
                const XMVECTOR p = XMVector3TransformNormal(XMVectorSet(at(0), at(1), at(2), 0.0f), toOwn);
                low = XMVectorMin(low, p);
                high = XMVectorMax(high, p);
            }
            XMFLOAT3 l, h;
            XMStoreFloat3(&l, low);
            XMStoreFloat3(&h, high);
            return std::any_of(parts.begin(), parts.end(), [&](const ScatterMask::Part& p)
            { return p.first.x <= h.x && p.second.x >= l.x && p.first.z <= h.z && p.second.z >= l.z && (flat || (p.first.y <= h.y && p.second.y >= l.y)); });
        }

        // ---------------------------------------------------------------- 3. what was planted
        // The planted things of a patch, and which spots they leave no room for ('asks': whether any spot could be used at all). What stands
        // on the same ground as before, and was not touched, is taken over from 'old' (may be null; its item was 'wasItem').
        void PutPlanted(ScatterPatch& patch, const ScatterItem& item, const ScatterSurface& surface, const ScatterPlanted* planted, const Edits& taken, bool asks,
                        const ScatterPatch* old, const ScatterItem* wasItem, const ScatterSurface* wasSurface, size_t& made, size_t& kept)
        {
            using Key = ScatterPlanted::Key;
            for (const ScatterEdit* e : taken) if (ScatterPlanted::IsId(e->id)) patch.plantedTaken.push_back(static_cast<uint32_t>(e->id));
            std::sort(patch.plantedTaken.begin(), patch.plantedTaken.end());
            if (planted) for (const auto& [key, tile] : planted->GetTiles()) patch.plantedOf.push_back({ key, tile });
            if (patch.plantedOf.empty() && (!old || old->plantedOf.empty())) return;
            const auto isTaken = [](const ScatterPatch& p, uint32_t number) { return std::binary_search(p.plantedTaken.begin(), p.plantedTaken.end(), number); };

            // which of the tiles hold what they held
            const size_t count = patch.plantedOf.size();
            std::vector<size_t> from(count, SIZE_MAX);               // the one of 'old' it is the same as
            std::set<Key> changed;
            if (old)
            {
                size_t o = 0;
                for (size_t i = 0; i < count; ++i)
                {
                    const auto& [key, tile] = patch.plantedOf[i];
                    while (o < old->plantedOf.size() && old->plantedOf[o].first < key) changed.insert(old->plantedOf[o++].first);
                    if (o < old->plantedOf.size() && old->plantedOf[o].first == key)
                    {
                        const auto& was = old->plantedOf[o].second;
                        const bool same = (was == tile || *was == *tile) && (patch.plantedTaken == old->plantedTaken
                            || std::none_of(tile->begin(), tile->end(), [&](const ScatterPlant& p) { return isTaken(patch, p.number) != isTaken(*old, p.number); }));
                        if (same) from[i] = o; else changed.insert(key);
                        ++o;
                    }
                    else changed.insert(key);
                }
                for (; o < old->plantedOf.size(); ++o) changed.insert(old->plantedOf[o].first);
            }

            const Heightfield& ground = *surface.ground;
            const bool alike = old && wasItem && wasSurface && wasItem->lean == item.lean && wasItem->sink == item.sink && wasItem->variants.size() == item.variants.size()
                && std::equal(item.variants.begin(), item.variants.end(), wasItem->variants.begin(), [](const ScatterVariant& a, const ScatterVariant& b) { return a.weight == b.weight; });
            patch.planted.resize(count);
            std::vector<uint8_t> again(count, 0);
            JobSystem::Get().ParallelFor(count, [&](size_t i)
            {
                const auto& [key, things] = patch.plantedOf[i];
                if (alike && from[i] != SIZE_MAX && GroundAlike(*wasSurface, surface, { key.second, 0, key.first }, false, 1.0f, 1.0f)) { patch.planted[i] = old->planted[from[i]]; return; }
                again[i] = 1;
                auto tile = std::make_shared<ScatterTile>();
                tile->matrices.resize(item.variants.size());
                tile->ids.resize(item.variants.size());
                XMVECTOR low = XMVectorReplicate(FLT_MAX), high = XMVectorReplicate(-FLT_MAX);
                for (const ScatterPlant& p : *things)
                {
                    if (isTaken(patch, p.number) || ground.HoleAt(p.x, p.z)) continue;
                    const XMFLOAT4X4 m = ScatterGenerator::PlantOf(item, p, ground, surface.stretch);
                    const uint64_t id = ScatterPlanted::IdOf(p.number);
                    const size_t variant = ScatterGenerator::VariantOf(item, id);
                    tile->matrices[variant].push_back(m);
                    tile->ids[variant].push_back(id);
                    tile->largest = std::max(tile->largest, SizeOf(m));
                    const XMVECTOR at = XMVectorSet(m._41, m._42, m._43, 1.0f);
                    low = XMVectorMin(low, at);
                    high = XMVectorMax(high, at);
                    ++tile->count;
                }
                if (tile->count == 0) return;
                DirectX::BoundingBox::CreateFromPoints(tile->box, low, high);
                patch.planted[i] = std::move(tile);
            });
            for (size_t i = 0; i < count; ++i)
            {
                if (patch.planted[i]) patch.count += patch.planted[i]->count;
                ++(again[i] ? made : kept);
            }

            // the spots that are too close to one
            const std::vector<ScatterSpots::Tile>& tiles = patch.spots->tiles;
            if (!asks || tiles.empty() || count == 0) return;
            patch.crowded.resize(tiles.size());
            const float sx = surface.stretch._11, sz = surface.stretch._33, reach = patch.spacing * 0.999f;
            const bool sameSpots = old && old->spots == patch.spots && old->spacing == patch.spacing && old->crowded.size() == tiles.size();
            JobSystem::Get().ParallelFor(tiles.size(), [&](size_t t)
            {
                constexpr float size = ScatterGenerator::kTile;
                const float x0 = static_cast<float>(tiles[t].key[0]) * size - reach, z0 = static_cast<float>(tiles[t].key[2]) * size - reach;
                const float wide = size + 2.0f * reach;
                const Key a = ScatterPlanted::KeyOf(x0 / sx, z0 / sz), b = ScatterPlanted::KeyOf((x0 + wide) / sx, (z0 + wide) / sz);
                const Key low{ std::min(a.first, b.first), std::min(a.second, b.second) }, high{ std::max(a.first, b.first), std::max(a.second, b.second) };
                const auto within = [&](const Key& k) { return k.first >= low.first && k.first <= high.first && k.second >= low.second && k.second <= high.second; };
                if (sameSpots && std::none_of(changed.begin(), changed.end(), within)) { patch.crowded[t] = old->crowded[t]; return; }
                // sorted into squares at least as wide as the distance asked for, so only a spot's own and those round it matter
                const float cell = std::max(reach, 1.0f);
                const int side = static_cast<int>(wide / cell) + 1;
                std::vector<std::vector<XMFLOAT2>> squares;
                for (auto it = std::lower_bound(patch.plantedOf.begin(), patch.plantedOf.end(), low, [](const auto& p, const Key& k) { return p.first < k; });
                     it != patch.plantedOf.end() && it->first.first <= high.first; ++it)
                {
                    if (!within(it->first)) continue;
                    for (const ScatterPlant& p : *it->second)
                    {
                        const XMFLOAT2 at{ p.x * sx, p.z * sz };
                        const int c = static_cast<int>(std::floor((at.x - x0) / cell)), r = static_cast<int>(std::floor((at.y - z0) / cell));
                        if (c < 0 || r < 0 || c >= side || r >= side || isTaken(patch, p.number)) continue;
                        if (squares.empty()) squares.resize(static_cast<size_t>(side) * side);
                        squares[static_cast<size_t>(r) * side + c].push_back(at);
                    }
                }
                if (squares.empty()) return;
                for (size_t i = 0; i < tiles[t].spots.size(); ++i)
                {
                    const XMFLOAT3& s = tiles[t].spots[i].at;
                    const int c = static_cast<int>(std::floor((s.x - x0) / cell)), r = static_cast<int>(std::floor((s.z - z0) / cell));
                    bool close = false;
                    for (int nr = std::max(r - 1, 0); nr <= std::min(r + 1, side - 1) && !close; ++nr)
                        for (int nc = std::max(c - 1, 0); nc <= std::min(c + 1, side - 1) && !close; ++nc)
                            for (const XMFLOAT2& p : squares[static_cast<size_t>(nr) * side + nc])
                                if ((p.x - s.x) * (p.x - s.x) + (p.y - s.z) * (p.y - s.z) < reach * reach) { close = true; break; }
                    if (close) patch.crowded[t].push_back(static_cast<uint32_t>(i));
                }
            });
            const size_t had = patch.held.size();
            for (size_t t = 0; t < patch.crowded.size(); ++t) for (const uint32_t i : patch.crowded[t]) patch.held.push_back({ static_cast<uint32_t>(t), i });
            if (had == 0) return;                        // (in order already)
            std::sort(patch.held.begin(), patch.held.end());
            patch.held.erase(std::unique(patch.held.begin(), patch.held.end()), patch.held.end());
        }

        const std::vector<ScatterBox>* BoxesOf(const ScatterInputs& in, Uuid object)
        {
            for (const ScatterInputs::Object& o : in.objects) if (o.entity == object) return &o.boxes;
            return nullptr;
        }

        template<class T> bool Same(const T& a, const T& b) { return std::memcmp(&a, &b, sizeof(T)) == 0; }

        // ---------------------------------------------------------------- 4. items that follow others
        // The items, each after those its rules name. A rule that would have two items wait for each other is not listened to: 'ignored' has it,
        // as (item, rule, the item it names).
        struct Order
        {
            std::vector<size_t> items;
            std::set<std::tuple<uint32_t, size_t, uint32_t>> ignored;

            explicit Order(const std::vector<ScatterItem>& all) : m_All(all), m_State(all.size(), 0) { for (size_t i = 0; i < all.size(); ++i) Visit(i); }
            bool Listens(uint32_t item, size_t rule, uint32_t to) const { return !ignored.contains({ item, rule, to }); }
            // the ones of one item
            std::vector<std::pair<size_t, uint32_t>> IgnoredOf(uint32_t item) const
            {
                std::vector<std::pair<size_t, uint32_t>> out;
                for (const auto& [i, rule, to] : ignored) if (i == item) out.push_back({ rule, to });
                return out;
            }

        private:
            void Visit(size_t i)
            {
                m_State[i] = 1;
                for (size_t r = 0; r < m_All[i].rules.size(); ++r)
                {
                    const ScatterRule& rule = m_All[i].rules[r];
                    if (!rule.on || !rule.type || !rule.type->readsItems) continue;
                    for (const uint32_t id : rule.items)
                        for (size_t k = 0; k < m_All.size(); ++k)
                        {
                            if (m_All[k].id != id) continue;
                            if (m_State[k] == 1) ignored.insert({ m_All[i].id, r, id });
                            else if (m_State[k] == 0) Visit(k);
                        }
                }
                m_State[i] = 2;
                items.push_back(i);
            }
            const std::vector<ScatterItem>& m_All;
            std::vector<uint8_t> m_State;                // 1: on the way, 2: done
        };

        // Where the things of an item stand, and where that is not as it was.
        struct Followed
        {
            std::shared_ptr<const ScatterPoints> points;
            bool all = false;                            // nothing is known about before
            std::vector<DirectX::BoundingBox> changed;   // round the things that came, went or moved, world
        };

        struct Foot
        {
            uint64_t id; uint32_t byHand; XMFLOAT3 at;
            auto Key() const { return std::tie(id, byHand, at.x, at.y, at.z); }
            bool operator<(const Foot& o) const { return Key() < o.Key(); }
        };

        // The things of a patch, but not those in the tiles of 'except'.
        void Feet(const ScatterPatch& patch, const XMFLOAT4X4& rigid, const std::set<const ScatterTile*>& except, std::vector<Foot>& out)
        {
            const XMMATRIX toWorld = XMLoadFloat4x4(&rigid);
            for (const ScatterPatch::Tiles* tiles : patch.All())
                for (const std::shared_ptr<const ScatterTile>& tile : *tiles)
                {
                    const bool byHand = tiles == &patch.byHand;
                    if (!tile || except.contains(tile.get())) continue;
                    for (size_t v = 0; v < tile->matrices.size(); ++v)
                        for (size_t i = 0; i < tile->matrices[v].size(); ++i)
                        {
                            const XMFLOAT4X4& m = tile->matrices[v][i];
                            Foot f{ tile->ids[v][i], byHand ? 1u : 0u, {} };
                            XMStoreFloat3(&f.at, XMVector3TransformCoord(XMVectorSet(m._41, m._42, m._43, 1.0f), toWorld));
                            out.push_back(f);
                        }
                }
        }

        const ScatterSurface* SurfaceOf(const ScatterInputs& in, Uuid id)
        {
            for (const ScatterSurface& s : in.surfaces) if (s.entity == id) return &s;
            return nullptr;
        }

        // 'now': the patches of the item, worked out already (none: it is switched off).
        Followed Follow(uint32_t item, const std::vector<const ScatterPatch*>& now, const ScatterInputs& in, const ScatterResult* before)
        {
            Followed f;
            f.all = !before;
            std::shared_ptr<const ScatterPoints> had;
            if (before)
            {
                for (const auto& [id, points] : before->points) if (id == item) had = points;
                std::vector<Foot> feet, wereFeet;
                for (const ScatterPatch& was : before->patches)
                {
                    if (was.item != item) continue;
                    const ScatterSurface* wasOn = SurfaceOf(before->inputs, was.surface);
                    const ScatterPatch* is = nullptr;
                    for (const ScatterPatch* p : now) if (p->surface == was.surface) is = p;
                    const ScatterSurface* on = is ? SurfaceOf(in, is->surface) : nullptr;
                    if (!wasOn) continue;
                    std::set<const ScatterTile*> both;       // the same tile in the same place: nothing in it changed
                    if (on && Same(on->rigid, wasOn->rigid))
                    {
                        for (const ScatterPatch::Tiles* tiles : { &was.tiles, &was.planted }) for (const auto& t : *tiles) if (t) both.insert(t.get());
                        std::set<const ScatterTile*> kept;
                        for (const ScatterPatch::Tiles* tiles : { &is->tiles, &is->planted }) for (const auto& t : *tiles) if (t && both.contains(t.get())) kept.insert(t.get());
                        both = std::move(kept);
                    }
                    Feet(was, wasOn->rigid, both, wereFeet);
                    if (on) Feet(*is, on->rigid, both, feet);
                }
                for (const ScatterPatch* p : now)
                    if (std::none_of(before->patches.begin(), before->patches.end(), [&](const ScatterPatch& w) { return w.item == item && w.surface == p->surface; }))
                        if (const ScatterSurface* on = SurfaceOf(in, p->surface)) Feet(*p, on->rigid, {}, feet);
                std::sort(feet.begin(), feet.end());
                std::sort(wereFeet.begin(), wereFeet.end());
                std::vector<Foot> differ;
                std::set_symmetric_difference(feet.begin(), feet.end(), wereFeet.begin(), wereFeet.end(), std::back_inserter(differ));
                std::map<std::array<int32_t, 3>, std::pair<XMFLOAT3, XMFLOAT3>> cells;         // (one box for each few metres, not one for each thing)
                for (const Foot& d : differ)
                {
                    const auto [it, first] = cells.try_emplace({ Cell(d.at.x, 8.0f), Cell(d.at.y, 8.0f), Cell(d.at.z, 8.0f) }, d.at, d.at);
                    auto& [low, high] = it->second;
                    low = { std::min(low.x, d.at.x), std::min(low.y, d.at.y), std::min(low.z, d.at.z) };
                    high = { std::max(high.x, d.at.x), std::max(high.y, d.at.y), std::max(high.z, d.at.z) };
                }
                for (const auto& [key, box] : cells)
                {
                    DirectX::BoundingBox b;
                    DirectX::BoundingBox::CreateFromPoints(b, XMLoadFloat3(&box.first), XMLoadFloat3(&box.second));
                    f.changed.push_back(b);
                }
            }
            if (had && f.changed.empty()) { f.points = std::move(had); return f; }
            std::vector<Foot> feet;
            for (const ScatterPatch* p : now) if (const ScatterSurface* on = SurfaceOf(in, p->surface)) Feet(*p, on->rigid, {}, feet);
            std::vector<XMFLOAT3> points;
            points.reserve(feet.size());
            for (const Foot& foot : feet) points.push_back(foot.at);
            f.points = std::make_shared<const ScatterPoints>(std::move(points));
            return f;
        }
    }

    XMFLOAT4X4 ScatterGenerator::PlaceOf(const ScatterEdit& e, const Heightfield* ground, const XMFLOAT3X3& stretch)
    {
        XMFLOAT3 own = e.at;
        if (ground) own.y += ground->HeightAt(own.x, own.z);
        XMMATRIX m = XMMatrixScaling(e.scale.x, e.scale.y, e.scale.z) * XMMatrixRotationQuaternion(XMLoadFloat4(&e.turn));
        m.r[3] = XMVectorSetW(XMVector3Transform(XMLoadFloat3(&own), XMLoadFloat3x3(&stretch)), 1.0f);
        XMFLOAT4X4 out;
        XMStoreFloat4x4(&out, m);
        return out;
    }

    XMFLOAT4X4 ScatterGenerator::PlantOf(const ScatterItem& item, const ScatterPlant& p, const Heightfield& ground, const XMFLOAT3X3& stretch)
    {
        // (in the terrain's own space, and only then stretched: exactly how a terrain's foliage stood)
        const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
        XMMATRIX m = XMMatrixScaling(p.scale, p.scale, p.scale) * XMMatrixRotationY(p.yaw);
        XMVECTOR stands = up;
        if (item.lean > 0.0f)
        {
            float nx, ny, nz;
            ground.NormalAt(p.x, p.z, nx, ny, nz);
            stands = XMVector3Normalize(XMVectorLerp(up, XMVectorSet(nx, ny, nz, 0.0f), item.lean));
            const XMVECTOR axis = XMVector3Cross(up, stands);
            if (XMVectorGetX(XMVector3LengthSq(axis)) > 1e-8f)
                m = m * XMMatrixRotationAxis(axis, std::acos(std::clamp(XMVectorGetX(XMVector3Dot(up, stands)), -1.0f, 1.0f)));
        }
        m.r[3] = XMVectorSetW(XMVectorSet(p.x, ground.HeightAt(p.x, p.z), p.z, 1.0f) - XMVectorScale(stands, item.sink * p.scale), 1.0f);
        XMFLOAT4X4 out;
        XMStoreFloat4x4(&out, m * XMLoadFloat3x3(&stretch));
        return out;
    }

    std::function<float(const XMFLOAT3&, const XMFLOAT3&)> ScatterGenerator::Judge(const std::shared_ptr<const ScatterResult>& result, uint32_t itemId, Uuid entity)
    {
        const ScatterItem* item = nullptr;
        if (result) for (const ScatterItem& i : result->inputs.items) if (i.id == itemId) item = &i;
        const ScatterSurface* surface = result ? SurfaceOf(result->inputs, entity) : nullptr;
        if (!item || !surface) return {};
        const ScatterInputs& in = result->inputs;
        const auto grounds = std::make_shared<const std::vector<Ground>>(GroundsOf(in));
        auto standing = std::make_shared<Standing>(Standing{ in, *item, *surface, *grounds, nullptr, {}, {} });
        standing->objects.resize(item->rules.size());
        standing->others.resize(item->rules.size());
        const Order order(in.items);
        for (size_t r = 0; r < item->rules.size(); ++r)
        {
            const ScatterRule& rule = item->rules[r];
            if (!rule.on || !rule.type) continue;
            if (rule.type->readsObjects)
                for (const Uuid id : rule.objects)
                    if (const std::vector<ScatterBox>* boxes = BoxesOf(in, id)) standing->objects[r].insert(standing->objects[r].end(), boxes->begin(), boxes->end());
            if (rule.type->readsItems)
                for (const uint32_t id : rule.items)
                    if (id != item->id && order.Listens(item->id, r, id))
                        for (const auto& [of, points] : result->points) if (of == id) standing->others[r].push_back(points.get());
        }
        return [result, grounds, standing](const XMFLOAT3& at, const XMFLOAT3& normal)
        {
            const Frame frame(*standing);
            XMVECTOR where = XMLoadFloat3(&at);
            ScatterPlace place;
            return PlaceAt(*standing, frame, where, XMLoadFloat3(&normal), place) ? AskRules(*standing, place, 1.0f, 0.0f) : 0.0f;
        };
    }

    float ScatterGenerator::Unit(uint64_t id, uint32_t which) { return ToUnit(Mix(id, which)); }
    uint64_t ScatterGenerator::MixIds(uint64_t a, uint64_t b) { return Mix(a, b); }

    XMFLOAT4X4 ScatterGenerator::Stand(const ScatterItem& item, uint64_t id, const XMFLOAT3& normal, XMFLOAT3* sink)
    {
        // its size and turn about the world's up, tipped towards the surface, a little into it
        const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), facing = XMLoadFloat3(&normal);
        const float size = item.minScale + (item.maxScale - item.minScale) * Unit(id, kSize);
        XMMATRIX m = XMMatrixScaling(size, size, size) * XMMatrixRotationY((Unit(id, kTurn) - 0.5f) * 2.0f * kPi * item.turn);
        XMVECTOR stands = up;
        if (item.lean > 0.0f)
        {
            const XMVECTOR towards = XMVectorLerp(up, facing, item.lean);
            stands = XMVectorGetX(XMVector3LengthSq(towards)) > 1e-8f ? XMVector3Normalize(towards) : facing;
            const XMVECTOR axis = XMVector3Cross(up, stands);
            if (XMVectorGetX(XMVector3LengthSq(axis)) > 1e-10f)
                m = m * XMMatrixRotationAxis(axis, std::acos(std::clamp(XMVectorGetY(stands), -1.0f, 1.0f)));
            else if (XMVectorGetY(stands) < 0.0f)
                m = m * XMMatrixRotationX(kPi);          // straight down: any way over will do
        }
        if (sink) XMStoreFloat3(sink, XMVectorScale(stands, -item.sink * size));
        XMFLOAT4X4 out;
        XMStoreFloat4x4(&out, m);
        return out;
    }

    size_t ScatterGenerator::VariantOf(const ScatterItem& item, uint64_t id)
    {
        float weights = 0.0f;
        for (const ScatterVariant& v : item.variants) weights += v.weight;
        if (item.variants.size() < 2 || !(weights > 0.0f)) return 0;
        size_t variant = 0;
        float left = Unit(id, kVariant) * weights;
        while (variant + 1 < item.variants.size() && left >= item.variants[variant].weight) left -= item.variants[variant++].weight;
        return variant;
    }

    bool ScatterGenerator::PlaceAlike(const ScatterItem& a, const ScatterItem& b)
    {
        if (a.id != b.id || a.on != b.on || a.spacing != b.spacing || a.density != b.density || a.minScale != b.minScale || a.maxScale != b.maxScale
            || a.turn != b.turn || a.lean != b.lean || a.sink != b.sink || a.rules != b.rules || a.variants.size() != b.variants.size()) return false;
        for (size_t i = 0; i < a.variants.size(); ++i) if (a.variants[i].weight != b.variants[i].weight) return false;
        return true;
    }

    void ScatterGenerator::Split(const XMFLOAT4X4& world, XMFLOAT4X4& rigid, XMFLOAT3X3& stretch)
    {
        // the turn: its x and z axes made square to each other, starting from y (so that "upright" stays exactly upright)
        const XMMATRIX w = XMLoadFloat4x4(&world);
        const auto unit = [](XMVECTOR v, XMVECTOR otherwise) { const float l = XMVectorGetX(XMVector3Length(v)); return l > 1e-12f && std::isfinite(l) ? XMVectorScale(v, 1.0f / l) : otherwise; };
        const XMVECTOR y = unit(w.r[1], XMVectorSet(0, 1, 0, 0));
        XMVECTOR z = w.r[2] - XMVectorScale(y, XMVectorGetX(XMVector3Dot(w.r[2], y)));
        const XMVECTOR other = std::fabs(XMVectorGetZ(y)) < 0.9f ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(1, 0, 0, 0);
        z = unit(z, unit(other - XMVectorScale(y, XMVectorGetX(XMVector3Dot(other, y))), other));
        const XMVECTOR x = XMVector3Cross(y, z);
        XMMATRIX turn(x, y, z, XMVectorSet(0, 0, 0, 1));
        XMMATRIX own = w;
        own.r[3] = XMVectorSet(0, 0, 0, 1);
        for (int i = 0; i < 3; ++i) own.r[i] = XMVectorSetW(own.r[i], 0.0f);
        XMStoreFloat3x3(&stretch, own * XMMatrixTranspose(turn));
        turn.r[3] = XMVectorSetW(w.r[3], 1.0f);
        XMStoreFloat4x4(&rigid, turn);
    }

    std::shared_ptr<const ScatterResult> ScatterGenerator::Generate(ScatterInputs inputs, const ScatterResult* before,
                                                                    const std::function<void(size_t, size_t)>& progress, const std::function<bool()>& unwanted)
    {
        auto out = std::make_shared<ScatterResult>();
        out->inputs = std::move(inputs);
        const ScatterInputs& in = out->inputs;
        const ScatterInputs* was = before ? &before->inputs : nullptr;

        const std::vector<Ground> grounds = GroundsOf(in);
        // what bears on every place of a model: the terrains it may be buried under
        const auto sameGrounds = [&]
        {
            std::vector<const ScatterSurface*> a, b;
            for (const ScatterSurface& s : in.surfaces) if (s.ground) a.push_back(&s);
            for (const ScatterSurface& s : was->surfaces) if (s.ground) b.push_back(&s);
            return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const ScatterSurface* x, const ScatterSurface* y)
            { return Same(x->rigid, y->rigid) && Same(x->stretch, y->stretch) && (x->ground == y->ground || x->ground->SameIn(*y->ground, 0, 0, x->ground->Columns() - 1, x->ground->Rows() - 1)); });
        };
        const bool groundsKept = was && sameGrounds();
        const bool areaKept = was && was->useArea == in.useArea && (!in.useArea || (Same(was->toArea, in.toArea) && Same(was->area, in.area)));
        // (the same water read again, after an undo, has another stamp)
        const bool waterKept = was && (was->waterStamp == in.waterStamp || (was->water && in.water && was->water->SameAs(*in.water)));
        const bool seedKept = was && was->seed == in.seed;

        // the edits by item and surface: whose place they took, and where they put something
        std::map<std::pair<uint32_t, Uuid>, Edits> taken, put;
        if (in.edits)
            for (const ScatterEdit& e : *in.edits)
            {
                if (!e.added) taken[{ e.item, e.surface }].push_back(&e);
                if (!e.removed) put[{ e.item, e.on }].push_back(&e);
            }
        const auto of = [](const std::map<std::pair<uint32_t, Uuid>, Edits>& edits, uint32_t item, Uuid surface) -> const Edits&
        {
            static const Edits none;
            const auto it = edits.find({ item, surface });
            return it == edits.end() ? none : it->second;
        };
        static const std::shared_ptr<const ScatterSpots> noSpots = std::make_shared<const ScatterSpots>();

        const std::function<bool()> stop = unwanted ? unwanted : [] { return false; };
        size_t done = 0;
        const size_t total = in.surfaces.size() * in.items.size();
        std::vector<const ScatterSurface*> wasSurfaces(in.surfaces.size(), nullptr);
        if (was)
            for (size_t n = 0; n < in.surfaces.size(); ++n)
                for (const ScatterSurface& s : was->surfaces)
                    if (s.entity == in.surfaces[n].entity && (s.ground != nullptr) == (in.surfaces[n].ground != nullptr) && Same(s.stretch, in.surfaces[n].stretch)) wasSurfaces[n] = &s;
        std::vector<double> areas(in.surfaces.size(), -1.0);           // of the models, each worked out once
        std::vector<std::optional<ScatterPatch>> patches(total);       // [surface * items + item]
        const Order order(in.items);
        const std::optional<Order> wasOrder = was ? std::optional<Order>(std::in_place, was->items) : std::nullopt;
        std::map<uint32_t, Followed> followed;           // by item, made when the first one that follows it comes

        for (const size_t itemIndex : order.items)
        {
            const ScatterItem& item = in.items[itemIndex];

            // the items its rules are about: they stand already
            std::vector<std::vector<const ScatterPoints*>> others;
            struct Near { const Followed* items; float reach; };
            std::vector<Near> follows;
            for (size_t r = 0; r < item.rules.size(); ++r)
            {
                const ScatterRule& rule = item.rules[r];
                if (!rule.on || !rule.type || !rule.type->readsItems) continue;
                others.resize(item.rules.size());
                for (const uint32_t id : rule.items)
                {
                    if (id == item.id || !order.Listens(item.id, r, id)) continue;
                    auto it = followed.find(id);
                    if (it == followed.end())
                    {
                        std::vector<const ScatterPatch*> theirs;
                        for (size_t k = 0; k < in.items.size(); ++k)
                            if (in.items[k].id == id)
                                for (size_t n = 0; n < in.surfaces.size(); ++n) if (const auto& p = patches[n * in.items.size() + k]) theirs.push_back(&*p);
                        it = followed.emplace(id, Follow(id, theirs, in, before)).first;
                    }
                    others[r].push_back(it->second.points.get());
                    follows.push_back({ &it->second, rule.type->reach ? rule.type->reach(rule.values.data()) : FLT_MAX });
                }
            }
            const bool orderKept = was && order.IgnoredOf(item.id) == wasOrder->IgnoredOf(item.id);

            for (size_t surfaceIndex = 0; surfaceIndex < in.surfaces.size(); ++surfaceIndex)
            {
                const ScatterSurface& surface = in.surfaces[surfaceIndex];
                const ScatterSurface* wasSurface = wasSurfaces[surfaceIndex];
                double& area = areas[surfaceIndex];
                if (stop()) return nullptr;
                if (progress) progress(done, total);
                ++done;
                if (!surface.ground && !surface.triangles) continue;
                const Edits& here = of(put, item.id, surface.entity);
                const bool stands = item.on == ScatterItem::On::Anything || (item.on == ScatterItem::On::Terrain) == (surface.ground != nullptr);
                const ScatterPlanted* planted = surface.ground ? in.PlantedOf(item.id, surface.entity) : nullptr;
                if (!stands && here.empty() && !planted) continue;

                const ScatterPatch* old = nullptr;
                const ScatterItem* wasItem = nullptr;
                if (wasSurface && seedKept)
                {
                    for (const ScatterPatch& p : before->patches) if (p.surface == surface.entity && p.item == item.id) old = &p;
                    for (const ScatterItem& i : was->items) if (i.id == item.id) wasItem = &i;
                }

                ScatterPatch patch;
                patch.surface = surface.entity;
                patch.item = item.id;
                const uint64_t key = PatchKey(in, surface, item.id);
                if (!stands) patch.spots = noSpots;          // (only what was put here by hand)
                else if (surface.ground)
                {
                    const GroundPlan plan = PlanGround(in, surface, item.spacing);
                    patch.spacing = plan.spacing;
                    patch.cells = plan.cells;
                    patch.limited = plan.limited;
                    const bool same = old && old->spacing == plan.spacing && old->cells == plan.cells
                        && wasSurface->ground->Width() == surface.ground->Width() && wasSurface->ground->Depth() == surface.ground->Depth();
                    patch.spots = same ? old->spots : SpotsOnGround(key, plan, stop);
                }
                else
                {
                    const bool same = old && wasSurface->triangles == surface.triangles && wasItem && wasItem->spacing == item.spacing;
                    if (same) { patch.spacing = old->spacing; patch.limited = old->limited; patch.spots = old->spots; }
                    else
                    {
                        if (area < 0.0) area = AreaOf(surface);
                        const double cells = area / (static_cast<double>(item.spacing) * item.spacing);
                        patch.limited = cells > kMaxCells * 0.25;                  // (a model's places cost more to find)
                        patch.spacing = patch.limited ? static_cast<float>(std::sqrt(area / (kMaxCells * 0.25))) : item.spacing;
                        patch.spots = SpotsOnModel(key, surface, patch.spacing);
                    }
                }

                if (stop()) return nullptr;

                // The tiles. One is taken over when its spots, how the item stands, where the surface is and everything its rules read are as before.
                bool readsWater = false, readsPaint = false;
                for (const ScatterRule& r : item.rules) if (r.on && r.type) { readsWater |= r.type->readsWater; readsPaint |= r.type->readsPaint; }
                const ScatterMask* mask = in.MaskOf(item.id, surface.entity);
                std::vector<ScatterMask::Part> repainted;
                const bool maskKept = was && MaskChanges(was->MaskOf(item.id, surface.entity), mask, repainted);
                Standing standing{ in, item, surface, grounds, mask, {}, others };
                bool objectsKept = true;
                for (size_t r = 0; r < item.rules.size(); ++r)
                {
                    const ScatterRule& rule = item.rules[r];
                    if (!rule.on || !rule.type || !rule.type->readsObjects) continue;
                    standing.objects.resize(item.rules.size());
                    for (const Uuid id : rule.objects)
                    {
                        const std::vector<ScatterBox>* now = BoxesOf(in, id);
                        const std::vector<ScatterBox>* then = was ? BoxesOf(*was, id) : nullptr;
                        objectsKept &= (now == nullptr) == (then == nullptr) && (!now || std::equal(now->begin(), now->end(), then->begin(), then->end(), [](const ScatterBox& a, const ScatterBox& b) { return Same(a, b); }));
                        if (now) standing.objects[r].insert(standing.objects[r].end(), now->begin(), now->end());
                    }
                }
                const bool keep = old && old->spots == patch.spots && wasItem && PlaceAlike(*wasItem, item) && areaKept && Same(wasSurface->rigid, surface.rigid)
                    && (!readsWater || waterKept) && (surface.ground || groundsKept) && maskKept && objectsKept && orderKept;
                const XMMATRIX toOwn = XMMatrixInverse(nullptr, StretchOf(surface));

                // whether something its rules are about came, went or moved near enough to a tile to matter there
                const auto othersMoved = [&](const std::array<int32_t, 3>& tile)
                {
                    if (follows.empty()) return false;
                    constexpr float half = ScatterGenerator::kTile * 0.5f;
                    DirectX::BoundingBox box({ tile[0] * ScatterGenerator::kTile + half, surface.ground ? 0.0f : tile[1] * ScatterGenerator::kTile + half, tile[2] * ScatterGenerator::kTile + half },
                                             { half, surface.ground ? 1.0e6f : half, half });
                    box.Transform(box, XMLoadFloat4x4(&surface.rigid));
                    return std::any_of(follows.begin(), follows.end(), [&](const Near& f)
                    {
                        if (f.items->all || (f.reach >= FLT_MAX && !f.items->changed.empty())) return true;
                        DirectX::BoundingBox wide = box;
                        wide.Extents = { box.Extents.x + f.reach, box.Extents.y + f.reach, box.Extents.z + f.reach };
                        return std::any_of(f.items->changed.begin(), f.items->changed.end(), [&](const DirectX::BoundingBox& c) { return wide.Intersects(c); });
                    });
                };

                patch.held = HoldBack(surface, *patch.spots, patch.spacing, of(taken, item.id, surface.entity), here);
                if (planted || (old && !old->plantedOf.empty()))
                    PutPlanted(patch, item, surface, planted, of(taken, item.id, surface.entity), item.density > 0.0f || mask, old, wasItem, wasSurface, out->tilesMade, out->tilesKept);

                const std::vector<ScatterSpots::Tile>& tiles = patch.spots->tiles;
                patch.tiles.resize(tiles.size());
                std::vector<uint8_t> made(tiles.size(), 0);
                JobSystem::Get().ParallelFor(tiles.size(), [&](size_t t)
                {
                    if (stop()) return;
                    const auto held = HeldIn(patch.held, t);
                    if (keep && !Touches(repainted, tiles[t].key, surface.ground != nullptr, toOwn) && !othersMoved(tiles[t].key) && std::ranges::equal(held, HeldIn(old->held, t)) && (!surface.ground || GroundAlike(*wasSurface, surface, tiles[t].key, readsPaint, surface.stretch._11, surface.stretch._33)))
                    { patch.tiles[t] = old->tiles[t]; return; }
                    patch.tiles[t] = PlaceTile(standing, tiles[t].spots, held);
                    made[t] = 1;
                });
                if (stop()) return nullptr;
                for (size_t t = 0; t < tiles.size(); ++t)
                {
                    if (patch.tiles[t]) patch.count += patch.tiles[t]->count;
                    ++(made[t] ? out->tilesMade : out->tilesKept);
                }
                PutByHand(patch, item, surface, here);
                out->count += patch.count;
                patches[surfaceIndex * in.items.size() + itemIndex] = std::move(patch);
            }
        }
        for (std::optional<ScatterPatch>& p : patches) if (p) out->patches.push_back(std::move(*p));
        for (auto& [id, f] : followed) out->points.push_back({ id, std::move(f.points) });
        if (progress) progress(total, total);
        return out;
    }
}
