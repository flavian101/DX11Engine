#include "dxpch.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterBed.h"
#include "scene/water/FallSheets.h"
#include "scene/water/RiverSurface.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/ComponentSerialization.h"
#include "scene/TransformSystem.h"
#include "resources/material/Material.h"
#include "resources/mesh/IndexData.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kNone = std::numeric_limits<float>::infinity();       // no ground here

        // A terrain that water can lie on: moved, but not turned or scaled.
        struct Land
        {
            Entity entity;
            const Heightfield* ground = nullptr;
            float x = 0.0f, y = 0.0f, z = 0.0f;       // world position of its middle
            uint64_t id = 0;                          // its data id
            std::unordered_map<uint32_t, float> dug;  // what one river changed, to see the land without it

            float Left() const { return x - ground->Width() * 0.5f; }
            float Front() const { return z - ground->Depth() * 0.5f; }
            bool Holds(float wx, float wz) const
            {
                return std::fabs(wx - x) <= ground->Width() * 0.5f + 1e-3f && std::fabs(wz - z) <= ground->Depth() * 0.5f + 1e-3f;
            }
            bool Hole(float wx, float wz) const { return ground->HoleAt(wx - x, wz - z); }
            // the height of a sample as it was before the river dug
            float Sample(uint32_t c, uint32_t r) const
            {
                float h = ground->At(c, r);
                if (!dug.empty())
                    if (const auto it = dug.find(r * ground->Columns() + c); it != dug.end()) h -= it->second;
                return h;
            }
            float Height(float wx, float wz) const
            {
                if (dug.empty()) return y + ground->HeightAt(wx - x, wz - z);
                const float fx = std::clamp((wx - Left()) / ground->Spacing(), 0.0f, static_cast<float>(ground->Columns() - 1));
                const float fz = std::clamp((wz - Front()) / ground->Spacing(), 0.0f, static_cast<float>(ground->Rows() - 1));
                const uint32_t c = std::min(static_cast<uint32_t>(fx), ground->Columns() - 2), r = std::min(static_cast<uint32_t>(fz), ground->Rows() - 2);
                const float tx = fx - static_cast<float>(c), tz = fz - static_cast<float>(r);
                const float front = Sample(c, r) + (Sample(c + 1, r) - Sample(c, r)) * tx;
                const float back = Sample(c, r + 1) + (Sample(c + 1, r + 1) - Sample(c, r + 1)) * tx;
                return y + front + (back - front) * tz;
            }
        };

        // Every terrain water can lie on; with 'without', as it is without what that river dug.
        std::vector<Land> AllLand(Scene& scene, const RiverBed* without = nullptr)
        {
            std::vector<Land> land;
            for (auto [id, terrain, transform] : scene.Registry().view<TerrainComponent, TransformComponent>().each())
            {
                if (!terrain.heightfield) continue;
                const XMFLOAT4X4& w = transform.world;
                const float unit[9] = { w._11 - 1, w._12, w._13, w._21, w._22 - 1, w._23, w._31, w._32, w._33 - 1 };
                if (std::any_of(std::begin(unit), std::end(unit), [](float off) { return std::fabs(off) > 1e-4f; })) continue;
                Land l;
                l.entity = scene.Wrap(id);
                l.ground = terrain.heightfield.get();
                l.x = w._41; l.y = w._42; l.z = w._43;
                l.id = terrain.settings.source == TerrainSettings::Source::Data ? terrain.settings.dataId : 0;
                if (without && l.id != 0)
                    for (const RiverBed::Dug& d : without->terrains)
                        if (d.terrain == l.id)
                            for (size_t i = 0; i < d.samples.size() && i < d.change.size(); ++i) l.dug[d.samples[i]] = d.change[i];
                land.push_back(std::move(l));
            }
            return land;
        }

        // Where terrains lie over each other the ground is what one sees from above (as TerrainQuery::HeightAt): the highest that is not cut
        // away there. 'top' starts as kNone, 'topIsHole' as true.
        void OnTop(float& top, bool& topIsHole, float height, bool hole)
        {
            if (top != kNone && (hole != topIsHole ? hole : height <= top)) return;
            top = height;
            topIsHole = hole;
        }

        float HeightOfLand(const std::vector<Land>& land, float x, float z)
        {
            float top = kNone;
            bool topIsHole = true;
            for (const Land& l : land)
                if (l.Holds(x, z)) OnTop(top, topIsHole, l.Height(x, z), l.Hole(x, z));
            return top;
        }

        GroundFunction GroundOf(const std::vector<Land>& land)
        {
            return [&land](float x, float z, float& height)
            {
                const float h = HeightOfLand(land, x, z);
                if (h == kNone) return false;
                height = h;
                return true;
            };
        }

        // ---------------------------------------------------------------- seas and lakes
        // The ground of all the terrains on one grid: what seas and lakes are cut from.
        struct GroundMap
        {
            static constexpr size_t kMostPoints = 1500000;
            float x0 = 0.0f, z0 = 0.0f, step = 1.0f;
            int columns = 0, rows = 0;
            std::vector<float> height;          // kNone where there is no ground

            float At(int c, int r) const { return height[static_cast<size_t>(r) * columns + c]; }
        };

        GroundMap MapGround(const std::vector<Land>& land)
        {
            GroundMap map;
            if (land.empty()) return map;
            float x1 = -kNone, z1 = -kNone, step = kNone;
            map.x0 = map.z0 = kNone;
            for (const Land& l : land)
            {
                map.x0 = std::min(map.x0, l.Left());
                map.z0 = std::min(map.z0, l.Front());
                x1 = std::max(x1, l.Left() + l.ground->Width());
                z1 = std::max(z1, l.Front() + l.ground->Depth());
                step = std::min(step, l.ground->Spacing());
            }
            while (static_cast<double>((x1 - map.x0) / step + 1.0f) * static_cast<double>((z1 - map.z0) / step + 1.0f) > static_cast<double>(GroundMap::kMostPoints))
                step *= 2.0f;
            map.step = step;
            map.columns = static_cast<int>(std::floor((x1 - map.x0) / step + 0.5f)) + 1;
            map.rows = static_cast<int>(std::floor((z1 - map.z0) / step + 0.5f)) + 1;
            map.height.assign(static_cast<size_t>(map.columns) * map.rows, kNone);
            std::vector<bool> hole(map.height.size(), true);
            for (const Land& l : land)
            {
                const int c0 = std::max(static_cast<int>(std::ceil((l.Left() - map.x0) / step - 1e-3f)), 0);
                const int r0 = std::max(static_cast<int>(std::ceil((l.Front() - map.z0) / step - 1e-3f)), 0);
                const int c1 = std::min(static_cast<int>(std::floor((l.Left() + l.ground->Width() - map.x0) / step + 1e-3f)), map.columns - 1);
                const int r1 = std::min(static_cast<int>(std::floor((l.Front() + l.ground->Depth() - map.z0) / step + 1e-3f)), map.rows - 1);
                for (int r = r0; r <= r1; ++r)
                    for (int c = c0; c <= c1; ++c)
                    {
                        const size_t at = static_cast<size_t>(r) * map.columns + c;
                        const float x = map.x0 + c * step, z = map.z0 + r * step;
                        bool topIsHole = hole[at];
                        OnTop(map.height[at], topIsHole, l.Height(x, z), l.Hole(x, z));
                        hole[at] = topIsHole;
                    }
            }
            return map;
        }

        // A level rectangle [x0, x1] x [z0, z1] of the surface, in the entity's space.
        void Sheet(WaterSurface& out, float x0, float z0, float x1, float z1)
        {
            const uint32_t first = static_cast<uint32_t>(out.positions.size());
            const float corners[4][2] = { { x0, z0 }, { x1, z0 }, { x0, z1 }, { x1, z1 } };
            for (const auto& c : corners)
            {
                out.positions.push_back({ c[0], 0.0f, c[1] });
                out.normals.push_back({ 0.0f, 1.0f, 0.0f });
                out.tangents.push_back({ 1.0f, 0.0f, 0.0f });
                out.uvs.push_back({ c[0], c[1] });
                out.colors.push_back({ 0.0f, 0.0f, 0.0f, 1.0f });
            }
            out.indices.insert(out.indices.end(), { first, first + 2, first + 1, first + 1, first + 2, first + 3 });
        }

        // Every wet cell of the map as sheets, one for each run of cells along a row.
        void Sheets(WaterSurface& out, const GroundMap& map, const std::vector<uint8_t>& wet, const XMFLOAT3& origin)
        {
            const int across = map.columns - 1;
            for (int r = 0; r + 1 < map.rows; ++r)
                for (int c = 0; c < across; )
                {
                    if (!wet[static_cast<size_t>(r) * across + c]) { ++c; continue; }
                    int end = c + 1;
                    while (end < across && wet[static_cast<size_t>(r) * across + end]) ++end;
                    Sheet(out, map.x0 + c * map.step - origin.x, map.z0 + r * map.step - origin.z,
                          map.x0 + end * map.step - origin.x, map.z0 + (r + 1) * map.step - origin.z);
                    c = end;
                }
        }

        // The cells a lake at 'at' covers: below its level and reached from its own place, side to side, no further than 'reach'
        // metres from it (0 = no limit). True when the water would run on past that.
        bool Flood(const GroundMap& map, const XMFLOAT3& at, float reach, std::vector<uint8_t>& wet)
        {
            const int across = map.columns - 1, down = map.rows - 1;
            if (across < 1 || down < 1) { wet.clear(); return false; }
            wet.assign(static_cast<size_t>(across) * down, 0);
            const float level = at.y, furthest = reach * reach;
            bool spills = false;
            std::vector<int> waiting;
            const auto visit = [&](int column, int row)
            {
                if (column < 0 || row < 0 || column >= across || row >= down) return;
                const size_t i = static_cast<size_t>(row) * across + column;
                if (wet[i]) return;
                const float h[4] = { map.At(column, row), map.At(column + 1, row), map.At(column, row + 1), map.At(column + 1, row + 1) };
                if (h[0] == kNone || h[1] == kNone || h[2] == kNone || h[3] == kNone) return;          // no ground
                if (std::min({ h[0], h[1], h[2], h[3] }) >= level) return;                             // dry
                if (reach > 0.0f)
                {
                    const float dx = map.x0 + (column + 0.5f) * map.step - at.x, dz = map.z0 + (row + 0.5f) * map.step - at.z;
                    if (dx * dx + dz * dz > furthest) { spills = true; return; }
                }
                wet[i] = 1;
                waiting.push_back(static_cast<int>(i));
            };
            visit(static_cast<int>(std::floor((at.x - map.x0) / map.step)), static_cast<int>(std::floor((at.z - map.z0) / map.step)));
            while (!waiting.empty())
            {
                const int i = waiting.back();
                waiting.pop_back();
                const int column = i % across, row = i / across;
                visit(column - 1, row); visit(column + 1, row); visit(column, row - 1); visit(column, row + 1);
            }
            return spills;
        }

        // The cells of the map the sea at 'level' stands in. 'open': where there is no ground too.
        std::vector<uint8_t> LowCells(const GroundMap& map, float level, bool open)
        {
            const int across = map.columns - 1, down = map.rows - 1;
            std::vector<uint8_t> low(static_cast<size_t>(across) * down, 0);       // 1 = water could stand in this cell
            for (int r = 0; r < down; ++r)
                for (int c = 0; c < across; ++c)
                {
                    const float h[4] = { map.At(c, r), map.At(c + 1, r), map.At(c, r + 1), map.At(c + 1, r + 1) };
                    const bool onGround = h[0] != kNone && h[1] != kNone && h[2] != kNone && h[3] != kNone;
                    low[static_cast<size_t>(r) * across + c] = onGround ? std::min({ h[0], h[1], h[2], h[3] }) < level : open;
                }
            return low;
        }

        // 'reach': for a sea, its open water round the land; for a lake, how far it may spread.
        WaterSurface SeaOrLake(bool lake, float reach, const GroundMap& map, const XMFLOAT3& at)
        {
            WaterSurface out;
            const float level = at.y;
            const bool open = !lake && reach > 0.0f;
            const auto done = [&] { out.waterIndices = static_cast<uint32_t>(out.indices.size()); return out; };
            if (map.columns < 2 || map.rows < 2)
            {
                if (open) Sheet(out, -reach, -reach, reach, reach);
                return done();
            }
            if (lake)
            {
                std::vector<uint8_t> wet;
                out.spills = Flood(map, at, reach, wet);
                Sheets(out, map, wet, at);
                return done();
            }
            const int across = map.columns - 1, down = map.rows - 1;
            Sheets(out, map, LowCells(map, level, open), at);
            if (open)
            {
                const float x0 = map.x0 - at.x, z0 = map.z0 - at.z, x1 = x0 + across * map.step, z1 = z0 + down * map.step;
                Sheet(out, x0 - reach, z0 - reach, x1 + reach, z0);
                Sheet(out, x0 - reach, z1, x1 + reach, z1 + reach);
                Sheet(out, x0 - reach, z0, x0, z1);
                Sheet(out, x1, z0, x1 + reach, z1);
            }
            return done();
        }

        // ---------------------------------------------------------------- rivers
        // A rock: an icosahedron, knocked about and flattened, flat faces. Returns its half sizes.
        XMFLOAT3 Stone(WaterSurface& out, const XMFLOAT3& at, float size, std::mt19937& random)
        {
            static constexpr float t = 1.6180340f;
            static const XMFLOAT3 kCorners[12] = { { -1, t, 0 }, { 1, t, 0 }, { -1, -t, 0 }, { 1, -t, 0 }, { 0, -1, t }, { 0, 1, t },
                                                   { 0, -1, -t }, { 0, 1, -t }, { t, 0, -1 }, { t, 0, 1 }, { -t, 0, -1 }, { -t, 0, 1 } };
            static const uint8_t kFaces[20][3] = { {0,11,5}, {0,5,1}, {0,1,7}, {0,7,10}, {0,10,11}, {1,5,9}, {5,11,4}, {11,10,2}, {10,7,6}, {7,1,8},
                                                   {3,9,4}, {3,4,2}, {3,2,6}, {3,6,8}, {3,8,9}, {4,9,5}, {2,4,11}, {6,2,10}, {8,6,7}, {9,8,1} };
            const auto unit = [&] { return static_cast<float>(random() & 0xffff) / 65535.0f; };
            const float yaw = unit() * XM_2PI, c = std::cos(yaw), s = std::sin(yaw);
            const float sx = size * (0.6f + 0.35f * unit()), sy = size * (0.35f + 0.3f * unit()), sz = size * (0.5f + 0.4f * unit());
            XMFLOAT3 p[12];
            for (int i = 0; i < 12; ++i)
            {
                const float k = (0.75f + 0.5f * unit()) / 1.9021f;
                const float x = kCorners[i].x * k * sx, y = kCorners[i].y * k * sy, z = kCorners[i].z * k * sz;
                p[i] = { at.x + x * c - z * s, at.y + y, at.z + x * s + z * c };
            }
            const float shade = 0.7f + 0.55f * unit(), warm = 0.94f + 0.12f * unit();
            for (const auto& f : kFaces)
            {
                const XMVECTOR a = XMLoadFloat3(&p[f[0]]), b = XMLoadFloat3(&p[f[1]]), d = XMLoadFloat3(&p[f[2]]);
                XMFLOAT3 normal;
                XMStoreFloat3(&normal, XMVector3Normalize(XMVector3Cross(b - a, d - a)));
                for (int k = 0; k < 3; ++k)
                {
                    out.indices.push_back(static_cast<uint32_t>(out.positions.size()));
                    out.positions.push_back(p[f[k]]);
                    out.normals.push_back(normal);
                    out.tangents.push_back({ 1.0f, 0.0f, 0.0f });
                    out.uvs.push_back({ p[f[k]].x, p[f[k]].z });
                    out.colors.push_back({ shade * warm, shade, shade / warm, 1.0f });
                }
            }
            return { sx, sy, sz };
        }

        // Clumps of them along the banks, and in the rapids out in the stream. 'stones': the ones the water meets.
        WaterSurface Stones(const RiverComponent& river, const RiverShape& shape, const GroundFunction& ground, const XMFLOAT3& origin, std::vector<RiverStone>& stones)
        {
            WaterSurface out;
            const std::vector<RiverNode>& nodes = shape.nodes;
            const size_t n = nodes.size();
            if (river.stones <= 0.0f || river.stoneSize <= 0.0f) return out;
            std::mt19937 random(river.seed * 2654435761u + 7u);
            const auto unit = [&] { return static_cast<float>(random() & 0xffff) / 65535.0f; };
            const float size = std::clamp(river.stoneSize, 0.1f, 6.0f), every = size * 0.9f, density = std::clamp(river.stones, 0.0f, 1.0f);
            constexpr size_t kMostStones = 2500;
            size_t count = 0;
            float next = 0.0f;
            for (size_t i = 0; i < n && count < kMostStones; ++i)
            {
                const RiverNode& node = nodes[i];
                while (node.along >= next && count < kMostStones)
                {
                    next += every;
                    if (node.slope > 0.7f) continue;            // none hanging on the face of a fall
                    const auto place = [&](float lateral, float scale, bool inStream)
                    {
                        const float x = node.centre.x + node.side.x * lateral, z = node.centre.z + node.side.y * lateral;
                        float y = 0.0f;
                        if (!ground(x, z, y)) return;
                        if (y > node.centre.y + 2.0f) return;                        // up a cliff: not a river stone
                        if (inStream) y = node.centre.y - scale * 0.12f;             // breaking the surface
                        else y -= scale * 0.08f;
                        const XMFLOAT3 half = Stone(out, { x - origin.x, y - origin.y, z - origin.z }, scale, random);
                        const float below = (node.centre.y - y) / half.y;              // where the water cuts it
                        if (std::fabs(below) < 0.98f)
                            stones.push_back({ node.along, lateral, 0.5f * (half.x + half.z) * std::sqrt(1.0f - below * below), y + half.y - node.centre.y });
                        ++count;
                    };
                    // clumps along both banks
                    for (const float bank : { -1.0f, 1.0f })
                    {
                        if (unit() > density) continue;
                        const float at = node.half * (0.92f + 0.25f * unit()), big = size * (0.45f + 1.3f * unit() * unit() + (unit() < 0.04f ? 1.2f : 0.0f));      // now and then a boulder
                        place(bank * at, big, false);
                        for (int extra = 0; extra < 2; ++extra)
                            if (unit() < 0.6f) place(bank * (at + (unit() - 0.4f) * size * 1.6f), big * (0.3f + 0.3f * unit()), false);
                    }
                    // and in the rapids, out in the stream
                    if (node.foam > 0.3f && node.slope < 0.8f && unit() < density * node.foam * 0.8f)
                        place((unit() * 2.0f - 1.0f) * node.half * 0.75f, size * (0.4f + 0.8f * unit()), true);
                }
            }
            return out;
        }

        WaterSurface River(const RiverComponent& river, const RiverShape& shape, const GroundFunction& ground, const XMFLOAT3& origin, float flowSpeed)
        {
            WaterSurface out;
            const std::vector<RiverNode>& nodes = shape.nodes;
            if (nodes.size() < 2) return out;
            // the stones first: the water goes round them
            std::vector<RiverStone> stones;
            WaterSurface rocks = Stones(river, shape, ground, origin, stones);
            const std::vector<Fall> falls = ShapeFalls(shape, flowSpeed);
            const std::vector<uint32_t> hidden = RiverSheet(out, shape, FlowOf(shape, stones, falls, flowSpeed, std::max(river.relief, 0.0f), river.seed), falls, origin);
            out.waterIndices = static_cast<uint32_t>(out.indices.size());

            const uint32_t first = static_cast<uint32_t>(out.positions.size());
            const auto append = [](auto& to, const auto& from) { to.insert(to.end(), from.begin(), from.end()); };
            append(out.positions, rocks.positions); append(out.normals, rocks.normals); append(out.tangents, rocks.tangents);
            append(out.uvs, rocks.uvs); append(out.colors, rocks.colors);
            for (const uint32_t i : rocks.indices) out.indices.push_back(first + i);
            out.stoneIndices = static_cast<uint32_t>(rocks.indices.size());
            for (const Fall& fall : falls) FallSheets(out, fall, origin);
            out.fallIndices = static_cast<uint32_t>(out.indices.size()) - out.waterIndices - out.stoneIndices;
            append(out.indices, hidden);
            return out;
        }

        std::shared_ptr<Mesh> MeshOf(const WaterSurface& surface, bool colored, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            if (surface.indices.empty()) return nullptr;
            VertexLayout layout = VertexLayout::CreateLit();
            if (colored)
            {
                layout = VertexLayout();
                layout.Position().Normal().Tangent().TexCoord(0).Color(0).Finalize();
            }
            auto vertices = std::make_unique<VertexData>(layout);
            vertices->Resize(surface.positions.size());
            for (size_t i = 0; i < surface.positions.size(); ++i)
            {
                const XMFLOAT3& t = surface.tangents[i];
                vertices->SetAttribute(i, RHI::VertexAttributeType::Position, surface.positions[i]);
                vertices->SetAttribute(i, RHI::VertexAttributeType::Normal, surface.normals[i]);
                vertices->SetAttribute(i, RHI::VertexAttributeType::Tangent, XMFLOAT4(t.x, t.y, t.z, 1.0f));
                vertices->SetAttribute(i, RHI::VertexAttributeType::TexCoord0, surface.uvs[i]);
                if (colored) vertices->SetAttribute(i, RHI::VertexAttributeType::Color0, surface.colors[i]);
            }
            auto indices = std::make_unique<IndexData>(IndexType::UInt32);
            indices->SetIndices(surface.indices);
            auto resource = std::make_unique<MeshResource>("Water");
            resource->SetVertexData(std::move(vertices));
            resource->SetIndexData(std::move(indices));
            resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
            const uint32_t total = static_cast<uint32_t>(surface.indices.size());
            if (surface.waterIndices < total)                                   // a river: each part with a material of its own, the last with none
            {
                const uint32_t stones = surface.waterIndices, falls = stones + surface.stoneIndices, hidden = falls + surface.fallIndices;
                resource->AddSubMesh("water", 0, surface.waterIndices, 0);
                resource->AddSubMesh("stones", stones, surface.stoneIndices, 1);
                if (surface.fallIndices > 0) resource->AddSubMesh("falls", falls, surface.fallIndices, 2);
                if (hidden < total) resource->AddSubMesh("under the falls", hidden, total - hidden, 3);
            }
            return std::make_shared<Mesh>(std::move(resource), device);
        }

        // ---------------------------------------------------------------- materials
        void Apply(const WaterComponent& water, Material& look, bool running)
        {
            look.SetDiffuseColor({ water.deepColor.x, water.deepColor.y, water.deepColor.z, 1.0f });
            look.SetSpecularColor({ water.shallowColor.x, water.shallowColor.y, water.shallowColor.z, 1.0f });
            look.SetAlpha(water.opacity);
            look.SetRoughness(water.roughness);
            look.SetNormalScale(water.rippleStrength);
            look.SetTextureScale({ water.rippleSize, water.rippleSpeed });
            look.SetTextureOffset({ water.whiteWater, 0.0f });
            look.SetDetailTextureScale({ water.clarity, water.shoreFoam });
            look.SetMetallic(running ? std::clamp(water.flowSpeed / 4.0f, 0.001f, 1.0f) : 0.0f);    // (Water.ps.hlsl)
        }

        void ApplyLook(Entity e)
        {
            const WaterComponent* water = e.TryGet<WaterComponent>();
            MeshRendererComponent* renderer = e.TryGet<MeshRendererComponent>();
            if (!water || !renderer) return;
            const bool river = e.Has<RiverComponent>();
            if (renderer->materials.empty()) renderer->materials.resize(1);
            if (!renderer->materials[0] || renderer->materials[0]->GetShadingModel() != ShadingModel::Water)
                renderer->materials[0] = MaterialFactory::CreateWaterMaterial("Water");
            Apply(*water, *renderer->materials[0], river);
            if (!river) { renderer->materials.resize(1); return; }
            if (renderer->materials.size() < 2 || !renderer->materials[1])
            {
                auto stone = MaterialFactory::CreateLitMaterial("River stones");
                stone->SetDiffuseColor({ 0.30f, 0.27f, 0.23f, 1.0f });
                stone->SetRoughness(0.75f);
                stone->SetMetallic(0.0f);
                renderer->materials.resize(std::max<size_t>(renderer->materials.size(), 2));
                renderer->materials[1] = std::move(stone);
            }
            renderer->materials.resize(3);
            if (!renderer->materials[2] || renderer->materials[2]->GetShadingModel() != ShadingModel::Waterfall)
                renderer->materials[2] = MaterialFactory::CreateWaterfallMaterial("Waterfall");
            renderer->materials[2]->SetSpecularColor({ water->shallowColor.x, water->shallowColor.y, water->shallowColor.z, 1.0f });
            renderer->materials[2]->SetTextureOffset({ water->whiteWater, 0.0f });
        }

        // ---------------------------------------------------------------- hashing
        struct Hash
        {
            uint64_t value = 1469598103934665603ull;
            void Mix(uint64_t v) { value = (value ^ v) * 1099511628211ull; }
            void Mix(float f) { uint32_t u; std::memcpy(&u, &f, 4); Mix(static_cast<uint64_t>(u)); }
            void Mix(const void* p) { Mix(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p))); }
        };

        // What the materials of a body were made from.
        uint64_t LookKey(Entity e)
        {
            static_assert(sizeof(WaterComponent) % sizeof(float) == 0);
            float values[sizeof(WaterComponent) / sizeof(float)];
            std::memcpy(values, &e.Get<WaterComponent>(), sizeof(values));
            Hash h;
            for (const float v : values) h.Mix(v);
            h.Mix(static_cast<uint64_t>(e.Has<RiverComponent>() ? 1 : 2));
            const auto& materials = e.Get<MeshRendererComponent>().materials;
            h.Mix(static_cast<const void*>(materials.empty() ? nullptr : materials[0].get()));
            h.Mix(static_cast<uint64_t>(materials.size()));
            return h.value;
        }

        void MixCourse(Hash& h, const RiverComponent& r, const XMFLOAT3& origin)
        {
            h.Mix(origin.x); h.Mix(origin.z);
            for (const RiverPoint& p : r.points) { h.Mix(p.x); h.Mix(p.z); h.Mix(p.width); }
            for (const float f : { r.width, r.widthVariation, r.widening, r.meander, r.meanderLength, r.depth, r.bendDepth, r.bankHeight, r.bankWidth }) h.Mix(f);
            h.Mix(static_cast<uint64_t>(r.seed));
            h.Mix(static_cast<uint64_t>(r.carve ? 1 : 2));
        }

        WaterSurface SurfaceOf(Scene& scene, Entity water, const GroundMap* map)
        {
            const XMFLOAT3 at = water.Get<TransformComponent>().WorldPosition();
            if (const RiverComponent* river = water.TryGet<RiverComponent>())
            {
                const std::vector<Land> without = AllLand(scene, river->bed.get()), now = AllLand(scene);
                return River(*river, ShapeRiver(*river, at, GroundOf(without)), GroundOf(now), at, water.Get<WaterComponent>().flowSpeed);
            }
            const LakeComponent* lake = water.TryGet<LakeComponent>();
            const SeaComponent* sea = water.TryGet<SeaComponent>();
            if (!lake && !sea) return {};
            const GroundMap own = map ? GroundMap{} : MapGround(AllLand(scene));
            return SeaOrLake(lake != nullptr, lake ? lake->reach : sea->reach, map ? *map : own, at);
        }

        Entity NewBody(Scene& scene, const char* name, const XMFLOAT3& at, const char* look)
        {
            Entity e = scene.CreateEntity(name);
            e.Get<TransformComponent>().position = at;
            e.Add<WaterComponent>(TerrainWater::LookNamed(look));
            e.Add<MeshRendererComponent>().castsShadows = true;          // only the stones cast: water is transparent
            return e;
        }

        void Finish(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            TransformSystem::Update(scene);
            ApplyLook(e);
            const WaterSurface surface = SurfaceOf(scene, e, nullptr);
            e.Get<MeshRendererComponent>().mesh = MeshOf(surface, e.Has<RiverComponent>(), device);
        }

        // ---------------------------------------------------------------- the bed
        // New heights for the samples of one terrain that the river's channel and banks cover.
        std::unordered_map<uint32_t, float> Channel(const std::vector<Land>& land, const Land& l, const RiverComponent& river, const RiverShape& shape)
        {
            std::unordered_map<uint32_t, float> out;
            const std::vector<RiverNode>& nodes = shape.nodes;
            const float spacing = l.ground->Spacing();
            const int columns = static_cast<int>(l.ground->Columns()), rows = static_cast<int>(l.ground->Rows());
            const float mostBank = 2.0f * river.width + 30.0f;
            const float lip = std::max(spacing * 1.2f, 0.6f + river.bankHeight);

            // for each sample in reach, the nearest stretch of the river
            struct Near { float distance, surface, half, depth, thalweg, lateral; };
            std::unordered_map<uint32_t, Near> nearest;
            for (size_t i = 0; i + 1 < nodes.size(); ++i)
            {
                const RiverNode &p = nodes[i], &q = nodes[i + 1];
                const float reach = std::max(p.half, q.half) + lip + mostBank;
                const int c0 = std::max(static_cast<int>(std::floor((std::min(p.centre.x, q.centre.x) - reach - l.Left()) / spacing)), 0);
                const int c1 = std::min(static_cast<int>(std::ceil((std::max(p.centre.x, q.centre.x) + reach - l.Left()) / spacing)), columns - 1);
                const int r0 = std::max(static_cast<int>(std::floor((std::min(p.centre.z, q.centre.z) - reach - l.Front()) / spacing)), 0);
                const int r1 = std::min(static_cast<int>(std::ceil((std::max(p.centre.z, q.centre.z) + reach - l.Front()) / spacing)), rows - 1);
                const float dx = q.centre.x - p.centre.x, dz = q.centre.z - p.centre.z, length2 = std::max(dx * dx + dz * dz, 1e-6f);
                for (int r = r0; r <= r1; ++r)
                    for (int c = c0; c <= c1; ++c)
                    {
                        const float x = l.Left() + c * spacing, z = l.Front() + r * spacing;
                        const float t = std::clamp(((x - p.centre.x) * dx + (z - p.centre.z) * dz) / length2, 0.0f, 1.0f);
                        const float ox = x - p.centre.x - dx * t, oz = z - p.centre.z - dz * t;
                        const float d = std::hypot(ox, oz);
                        if (d > reach) continue;
                        const uint32_t at = static_cast<uint32_t>(r * columns + c);
                        const auto found = nearest.find(at);
                        if (found != nearest.end() && d >= found->second.distance) continue;
                        const auto mix = [t](float a, float b) { return a + (b - a) * t; };
                        nearest[at] = { d, mix(p.centre.y, q.centre.y), mix(p.half, q.half), mix(p.depth, q.depth), mix(p.thalweg, q.thalweg),
                                        (ox * p.side.x + oz * p.side.y) >= 0.0f ? d : -d };
                    }
            }

            for (const auto& [at, n] : nearest)
            {
                const uint32_t c = at % l.ground->Columns(), r = at / l.ground->Columns();
                // under another terrain the river does not run (joined ones share their edge: there both are dug)
                if (land.size() > 1 && HeightOfLand(land, l.Left() + c * spacing, l.Front() + r * spacing) > l.y + l.Sample(c, r) + 0.05f) continue;
                const float h = l.Sample(c, r), surface = n.surface - l.y, rim = surface - 0.12f;
                float next = h;
                if (n.distance <= n.half)
                {
                    // deepest at the thalweg, coming up to the edge on both sides
                    const float u = n.lateral / n.half, t = std::clamp(n.thalweg / n.half, -0.7f, 0.7f);
                    const float p = u < t ? (u - t) / (t + 1.0f) : (u - t) / (1.0f - t);
                    next = std::min(h, rim - n.depth * std::max(0.0f, 1.0f - p * p));
                }
                else
                {
                    // ragged banks: a little higher here, lower there
                    const float x = l.Left() + c * spacing, z = l.Front() + r * spacing;
                    const float rough = std::sin(x * 0.71f + std::sin(z * 0.37f) * 2.0f) * std::sin(z * 0.63f + std::sin(x * 0.29f) * 2.0f);
                    const float edge = surface + river.bankHeight * (1.0f + 0.5f * rough);
                    const float beyond = n.distance - n.half;
                    if (beyond <= lip)
                    {
                        const float v = beyond / lip;
                        next = rim + (edge - rim) * v * v * (3.0f - 2.0f * v);
                    }
                    else
                    {
                        const float bank = std::min(std::max({ river.bankWidth * n.half * 2.0f * (1.0f + 0.3f * rough), 2.0f * spacing,
                                                               1.7f * std::fabs(h - edge) }), mostBank);
                        const float v = (beyond - lip) / bank;
                        if (v < 1.0f) next = h + (edge - h) * (1.0f - v * v * (3.0f - 2.0f * v));
                    }
                }
                if (std::fabs(next - h) > 1e-4f) out[at] = next;
            }
            return out;
        }

        // The terrains that could not be loaded and have the ground with this id (a deleted one's is nobody's; a duplicate has the same).
        std::vector<Entity> WaitingFor(Scene& scene, uint64_t ground)
        {
            char name[48];
            std::snprintf(name, sizeof name, "terrains/%016llx.terrain", static_cast<unsigned long long>(ground));
            std::vector<Entity> found;
            for (auto [id, unloaded] : scene.Registry().view<UnloadedComponent>().each())
                if (const UnloadedComponent::Part* part = unloaded.Find("terrain"))
                    if (std::find(part->files.begin(), part->files.end(), name) != part->files.end()) found.push_back(scene.Wrap(id));
            return found;
        }

        // What rivers dug that went while this terrain's ground was away, put back into it.
        bool FillIn(Scene& scene, Entity owner, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            UnloadedComponent& unloaded = owner.Get<UnloadedComponent>();
            const Json::Value beds = Json::Parse(unloaded.Find("riverBeds")->text).value;
            std::erase_if(unloaded.parts, [](const UnloadedComponent::Part& p) { return p.key == "riverBeds"; });
            if (unloaded.parts.empty()) owner.Remove<UnloadedComponent>();
            SampleRect rect;
            const TerrainSettings settings = owner.Get<TerrainComponent>().settings;      // (it gets a ground of its own when it shares this one)
            for (size_t i = 0; i < beds.Size(); ++i)
            {
                RiverBed::Dug dug;
                if (!SceneJson::DugFromJson(beds.At(i), dug) || settings.source != TerrainSettings::Source::Data || settings.dataId != dug.terrain) continue;
                if (!TerrainEditing::MakeSculptable(scene, owner)) return false;
                Heightfield& ground = *owner.Get<TerrainComponent>().heightfield;
                for (size_t k = 0; k < dug.samples.size(); ++k)
                {
                    const uint32_t c = dug.samples[k] % ground.Columns(), r = dug.samples[k] / ground.Columns();
                    if (r >= ground.Rows()) continue;
                    ground.At(c, r) = static_cast<const Heightfield&>(ground).At(c, r) - dug.change[k];
                    rect.Include(SampleRect{ c, r, c, r });
                }
            }
            if (rect.empty()) return false;
            TerrainEditing::Publish(scene, owner, rect, device);
            return true;
        }

        // Puts back what the river dug and, when 'dig', digs for the course it has now.
        bool Redig(Scene& scene, Entity river, bool dig, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            TransformSystem::Update(scene);
            const RiverComponent settings = river.Get<RiverComponent>();
            const XMFLOAT3 origin = river.Get<TransformComponent>().WorldPosition();
            const std::vector<Land> land = AllLand(scene, settings.bed.get());        // as it is without this river
            const RiverShape shape = ShapeRiver(settings, origin, GroundOf(land));

            auto bed = std::make_shared<RiverBed>();
            bed->course = TerrainWater::CourseOf(scene, river);
            // What it dug into a terrain that is not loaded now cannot be put back: it stays written down, and is when that terrain is there again
            if (settings.bed)
                for (const RiverBed::Dug& d : settings.bed->terrains)
                    if (std::none_of(land.begin(), land.end(), [&](const Land& l) { return l.id == d.terrain; }) && !WaitingFor(scene, d.terrain).empty())
                    {
                        bed->terrains.push_back(d);
                        bed->terrains.back().stale = true;
                    }
            // (all of them before the first one changes: each looks at the others, and digging gives a terrain new heights)
            std::vector<std::unordered_map<uint32_t, float>> channels(land.size());
            if (dig && settings.carve && shape.nodes.size() > 1)
                for (size_t i = 0; i < land.size(); ++i) channels[i] = Channel(land, land[i], settings, shape);
            bool changed = false;
            for (size_t i = 0; i < land.size(); ++i)
            {
                const Land& l = land[i];
                std::unordered_map<uint32_t, float>& wanted = channels[i];
                if (wanted.empty() && l.dug.empty()) continue;

                Entity owner = l.entity;
                if (!TerrainEditing::MakeSculptable(scene, owner)) continue;
                TerrainComponent& terrain = owner.Get<TerrainComponent>();
                Heightfield& ground = *terrain.heightfield;
                const Heightfield& read = ground;
                const uint32_t samples = ground.Columns() * ground.Rows();
                SampleRect rect;
                RiverBed::Dug record;
                record.terrain = terrain.settings.dataId;
                const auto set = [&](uint32_t at, float height)
                {
                    const uint32_t c = at % ground.Columns(), r = at / ground.Columns();
                    if (read.At(c, r) == height) return;
                    ground.At(c, r) = height;
                    rect.Include(SampleRect{ c, r, c, r });
                };
                const auto original = [&](uint32_t at)
                {
                    float h = read.At(at % ground.Columns(), at / ground.Columns());
                    if (const auto it = l.dug.find(at); it != l.dug.end()) h -= it->second;
                    return h;
                };
                for (const auto& [at, change] : l.dug)                       // put back what is not dug again
                    if (at < samples && !wanted.count(at)) set(at, original(at));
                std::vector<uint32_t> ordered;
                for (const auto& [at, height] : wanted) ordered.push_back(at);
                std::sort(ordered.begin(), ordered.end());
                for (const uint32_t at : ordered)
                {
                    const float height = wanted[at];
                    record.samples.push_back(at);
                    record.change.push_back(height - original(at));
                    set(at, height);
                }
                if (!record.samples.empty()) bed->terrains.push_back(std::move(record));
                if (!rect.empty()) { TerrainEditing::Publish(scene, owner, rect, device); changed = true; }
            }
            river.Get<RiverComponent>().bed = std::move(bed);
            return changed;
        }
    }

    std::shared_ptr<const WaterBed> TerrainWater::BedOf(Scene& scene, Entity water)
    {
        if (!water.IsValid() || !water.Has<TransformComponent>()) return nullptr;
        const LakeComponent* lake = water.TryGet<LakeComponent>();
        const SeaComponent* sea = water.TryGet<SeaComponent>();
        if (!lake && !sea) return nullptr;
        const XMFLOAT3 at = water.Get<TransformComponent>().WorldPosition();
        const GroundMap map = MapGround(AllLand(scene));

        auto bed = std::make_shared<WaterBed>();
        bed->level = at.y;
        bed->open = sea && sea->reach > 0.0f;
        const bool land = map.columns >= 2 && map.rows >= 2;
        if (!land)
        {
            if (!bed->open) return bed;                                          // (nothing holds it: no water)
            bed->left = at.x - sea->reach; bed->right = at.x + sea->reach;
            bed->front = at.z - sea->reach; bed->back = at.z + sea->reach;
            bed->x0 = at.x; bed->z0 = at.z;
            bed->columns = bed->rows = 1;
            bed->depth.assign(1, WaterBed::kDeep);
            return bed;
        }
        bed->x0 = map.x0; bed->z0 = map.z0; bed->step = map.step;
        bed->columns = map.columns; bed->rows = map.rows;
        bed->depth.resize(map.height.size());
        for (size_t i = 0; i < map.height.size(); ++i) bed->depth[i] = map.height[i] == kNone ? (bed->open ? WaterBed::kDeep : 0.0f) : at.y - map.height[i];
        if (lake) Flood(map, at, lake->reach, bed->wet);
        else      bed->wet = LowCells(map, at.y, bed->open);
        bed->Finish();
        if (bed->open)
        {
            bed->left = map.x0 - sea->reach; bed->right = map.x0 + (map.columns - 1) * map.step + sea->reach;
            bed->front = map.z0 - sea->reach; bed->back = map.z0 + (map.rows - 1) * map.step + sea->reach;
            return bed;
        }
        // only as far as the water goes
        const int across = map.columns - 1;
        int c0 = across, c1 = -1, r0 = map.rows, r1 = -1;
        for (int r = 0; r + 1 < map.rows; ++r)
            for (int c = 0; c < across; ++c)
                if (bed->wet[static_cast<size_t>(r) * across + c]) { c0 = std::min(c0, c); c1 = std::max(c1, c); r0 = std::min(r0, r); r1 = std::max(r1, r); }
        if (c1 < 0) return bed;
        bed->left = map.x0 + c0 * map.step; bed->right = map.x0 + (c1 + 1) * map.step;
        bed->front = map.z0 + r0 * map.step; bed->back = map.z0 + (r1 + 1) * map.step;
        return bed;
    }

    namespace TerrainWater
    {
        const std::vector<WaterLook>& Looks()
        {
            static const std::vector<WaterLook> looks = []
            {
                // deep, shallow (linear), clarity, opacity, roughness, ripples, size, speed, flow, shore foam, white water
                const auto make = [](XMFLOAT3 deep, XMFLOAT3 shallow, float clarity, float opacity, float roughness, float strength,
                                     float size, float speed, float flow, float shore, float white)
                { return WaterComponent{ deep, shallow, clarity, opacity, roughness, strength, size, speed, flow, shore, white }; };
                return std::vector<WaterLook>{
                    { "River",         make({ 0.016f, 0.062f, 0.062f }, { 0.10f, 0.19f, 0.13f }, 2.2f, 0.86f, 0.07f, 0.55f, 2.6f, 0.30f, 1.3f, 0.30f, 1.0f) },
                    { "Clear stream",  make({ 0.012f, 0.085f, 0.095f }, { 0.13f, 0.30f, 0.24f }, 4.5f, 0.72f, 0.05f, 0.50f, 1.8f, 0.30f, 1.6f, 0.25f, 1.0f) },
                    { "Muddy river",   make({ 0.075f, 0.048f, 0.022f }, { 0.20f, 0.14f, 0.07f }, 0.7f, 0.97f, 0.14f, 0.45f, 3.0f, 0.25f, 0.9f, 0.30f, 0.7f) },
                    { "Glacial melt",  make({ 0.030f, 0.160f, 0.200f }, { 0.22f, 0.45f, 0.44f }, 1.1f, 0.95f, 0.09f, 0.60f, 2.2f, 0.35f, 2.0f, 0.35f, 1.0f) },
                    { "Swamp",         make({ 0.014f, 0.022f, 0.008f }, { 0.07f, 0.085f, 0.03f }, 0.8f, 0.96f, 0.05f, 0.15f, 4.0f, 0.10f, 0.1f, 0.05f, 0.2f) },
                    { "Lake",          make({ 0.010f, 0.055f, 0.080f }, { 0.08f, 0.22f, 0.20f }, 5.0f, 0.92f, 0.05f, 0.45f, 4.0f, 0.35f, 0.3f, 0.20f, 0.5f) },
                    { "Sea",           make({ 0.012f, 0.070f, 0.095f }, { 0.09f, 0.28f, 0.24f }, 4.0f, 0.92f, 0.08f, 1.00f, 7.0f, 0.60f, 0.0f, 0.35f, 1.0f) },
                    { "Tropical sea",  make({ 0.006f, 0.090f, 0.150f }, { 0.16f, 0.55f, 0.46f }, 7.0f, 0.82f, 0.06f, 0.80f, 6.0f, 0.55f, 0.0f, 0.55f, 1.0f) },
                };
            }();
            return looks;
        }

        WaterComponent LookNamed(const char* name)
        {
            for (const WaterLook& look : Looks())
                if (std::strcmp(look.name, name) == 0) return look.water;
            return {};
        }

        RiverShape ShapeOf(Scene& scene, Entity river)
        {
            const RiverComponent* body = river.IsValid() ? river.TryGet<RiverComponent>() : nullptr;
            if (!body) return {};
            const std::vector<Land> land = AllLand(scene, body->bed.get());
            return ShapeRiver(*body, river.Get<TransformComponent>().WorldPosition(), GroundOf(land));
        }

        WaterSurface Build(Scene& scene, Entity water)
        {
            return water.IsValid() ? SurfaceOf(scene, water, nullptr) : WaterSurface{};
        }

        Entity CreateSea(Scene& scene, float level, float reach, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            Entity e = NewBody(scene, reach > 0.0f ? "Ocean" : "Sea", { 0.0f, level, 0.0f }, "Sea");
            e.Add<SeaComponent>(SeaComponent{ std::max(reach, 0.0f) });
            Finish(scene, e, device);
            return e;
        }

        Entity CreateLake(Scene& scene, float x, float z, float level, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            Entity e = NewBody(scene, "Lake", { x, level, z }, "Lake");
            e.Add<LakeComponent>();
            Finish(scene, e, device);
            return e;
        }

        float LakeLevel(Scene& scene, float x, float z, float level, float reach)
        {
            TransformSystem::Update(scene);
            float ground = level;
            if (!TerrainQuery::HeightAt(scene, x, z, ground)) return level;
            const GroundMap map = MapGround(AllLand(scene));
            std::vector<uint8_t> wet;
            const auto spills = [&](float y) { return Flood(map, XMFLOAT3{ x, y, z }, reach, wet); };
            if (level <= ground || !spills(level)) return level;
            if (spills(ground)) return ground;                         // a slope: no hollow here
            float low = ground, high = level;                          // the water stays in at 'low' and runs out at 'high'
            for (int i = 0; i < 24 && high - low > 0.01f; ++i)
            {
                const float middle = 0.5f * (low + high);
                (spills(middle) ? high : low) = middle;
            }
            return low;
        }

        Entity CreateRiver(Scene& scene, const std::vector<XMFLOAT3>& course, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            TransformSystem::Update(scene);
            XMFLOAT3 origin{ 0.0f, 0.0f, 0.0f };
            if (!course.empty())
            {
                origin = { course.front().x, 0.0f, course.front().z };
                TerrainQuery::HeightAt(scene, origin.x, origin.z, origin.y);
            }
            RiverComponent body;
            for (const XMFLOAT3& p : course) body.points.push_back({ p.x - origin.x, p.z - origin.z, 1.0f });
            Entity e = NewBody(scene, "River", origin, "River");
            e.Add<RiverComponent>(std::move(body));
            TransformSystem::Update(scene);
            if (course.size() > 1) Dig(scene, e, device);
            Finish(scene, e, device);
            return e;
        }

        bool AddBody(Scene& scene, Entity entity, WaterKind kind)
        {
            if (!entity.IsValid() || entity.Has<TerrainComponent>() || entity.Has<RiverComponent>() || entity.Has<LakeComponent>() || entity.Has<SeaComponent>())
                return false;
            if (!entity.Has<WaterComponent>())
                entity.Add<WaterComponent>(LookNamed(kind == WaterKind::River ? "River" : kind == WaterKind::Lake ? "Lake" : "Sea"));
            if (!entity.Has<MeshRendererComponent>()) entity.Add<MeshRendererComponent>();
            MeshRendererComponent& renderer = entity.Get<MeshRendererComponent>();
            renderer.mesh = nullptr;                                   // WaterBodies builds it
            renderer.materials.clear();
            TransformComponent& t = entity.Get<TransformComponent>();
            t.rotation = { 0.0f, 0.0f, 0.0f, 1.0f };
            t.scale = { 1.0f, 1.0f, 1.0f };
            t.MarkDirty();
            if (kind == WaterKind::River) entity.Add<RiverComponent>();
            else if (kind == WaterKind::Lake) entity.Add<LakeComponent>();
            else entity.Add<SeaComponent>();
            TransformSystem::Update(scene);
            return true;
        }

        uint64_t CourseOf(Scene& scene, Entity river)
        {
            TransformSystem::Update(scene);
            Hash h;
            MixCourse(h, river.Get<RiverComponent>(), river.Get<TransformComponent>().WorldPosition());
            return h.value;
        }

        bool Dig(Scene& scene, Entity river, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            return river.IsValid() && river.Has<RiverComponent>() && Redig(scene, river, true, device);
        }

        bool DigChanged(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool onlyWaiting)
        {
            std::vector<Entity> rivers;
            const auto IsLoaded = [&](uint64_t ground)
            {
                for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
                    if (terrain.heightfield && terrain.settings.source == TerrainSettings::Source::Data && terrain.settings.dataId == ground) return true;
                return false;
            };
            for (const auto id : scene.Registry().view<RiverComponent>()) rivers.push_back(scene.Wrap(id));
            bool changed = false;
            std::vector<Entity> filled;
            for (auto [id, unloaded, terrain] : scene.Registry().view<UnloadedComponent, TerrainComponent>().each())
                if (terrain.heightfield && unloaded.Find("riverBeds")) filled.push_back(scene.Wrap(id));
            for (const Entity& owner : filled) changed |= FillIn(scene, owner, device);
            for (Entity river : rivers)
            {
                const RiverComponent& body = river.Get<RiverComponent>();
                if (body.bed && body.bed->course == CourseOf(scene, river)
                    && std::none_of(body.bed->terrains.begin(), body.bed->terrains.end(), [&](const RiverBed::Dug& d) { return d.stale && IsLoaded(d.terrain); })) continue;
                if (!body.bed && body.points.size() < 2) continue;
                if (onlyWaiting && (!body.bed || std::none_of(body.bed->terrains.begin(), body.bed->terrains.end(), [](const RiverBed::Dug& d) { return d.stale; }))) continue;
                changed |= Redig(scene, river, true, device);
            }
            return changed;
        }

        bool Heal(Scene& scene, Entity river, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            if (!river.IsValid() || !river.Has<RiverComponent>() || !river.Get<RiverComponent>().bed) return false;
            const bool changed = Redig(scene, river, false, device);
            // (it goes, or is another kind of water now: what could not be put back is the terrain's to remember)
            for (const RiverBed::Dug& dug : river.Get<RiverComponent>().bed->terrains)
            {
                for (Entity owner : WaitingFor(scene, dug.terrain))
                {
                    UnloadedComponent& unloaded = owner.Get<UnloadedComponent>();
                    const auto part = std::find_if(unloaded.parts.begin(), unloaded.parts.end(), [](const UnloadedComponent::Part& p) { return p.key == "riverBeds"; });
                    Json::Value beds = part != unloaded.parts.end() ? Json::Parse(part->text).value : Json::Value::MakeArray();
                    beds.Push(SceneJson::DugToJson(dug));
                    if (part != unloaded.parts.end()) part->text = beds.Dump(0);
                    else unloaded.parts.push_back({ "riverBeds", beds.Dump(0) });
                }
            }
            river.Get<RiverComponent>().bed.reset();
            return changed;
        }
    }

    namespace
    {
        struct KeptLand
        {
            std::shared_ptr<const Heightfield> ground;
            float x, y, z;
        };
        struct KeptWater
        {
            uint64_t shape = 0;                          // what the body is (kind, reach, place): BodyKey
            std::vector<KeptLand> land;                  // what it lay on
            std::shared_ptr<Mesh> mesh;
            bool spills = false;
        };
        // per scene (a snapshot is loaded into the same Scene object), then per body; main thread only
        std::unordered_map<const Scene*, std::unordered_map<Uuid, KeptWater>>& KeptWaterMeshes()
        {
            static std::unordered_map<const Scene*, std::unordered_map<Uuid, KeptWater>> kept;
            return kept;
        }

        // What each lake or sea mesh was made from, recorded when it is made (the ground may change after, before the next build):
        // only a mesh found here can be kept. Main thread only.
        struct MadeFrom
        {
            std::weak_ptr<Mesh> mesh;
            uint64_t shape = 0;
            std::vector<KeptLand> land;
        };
        std::unordered_map<const Mesh*, MadeFrom>& WaterMeshesMade()
        {
            static std::unordered_map<const Mesh*, MadeFrom> made;
            return made;
        }

        // A lake or sea as it stands, without what it is made over (0 for a river: rivers are not kept).
        uint64_t BodyKey(Entity e)
        {
            const SeaComponent* sea = e.TryGet<SeaComponent>();
            const LakeComponent* lake = e.TryGet<LakeComponent>();
            if (!sea && !lake) return 0;
            const XMFLOAT3 at = e.Get<TransformComponent>().WorldPosition();
            Hash h;
            h.Mix(static_cast<uint64_t>(lake ? 3 : 4));
            h.Mix(sea ? sea->reach : lake->reach);
            h.Mix(at.x); h.Mix(at.y); h.Mix(at.z);
            return h.value == 0 ? 1 : h.value;
        }

        // The land under the water. 'record': copies of the heights (they share every tile with the ground, so a later write to the
        // ground gives it a tile of its own, which SameLand then sees), for what a mesh was made from.
        std::vector<KeptLand> LandOf(Scene& scene, bool record)
        {
            std::vector<KeptLand> kept;
            for (const Land& l : AllLand(scene))
                if (const TerrainComponent* t = l.entity.TryGet<TerrainComponent>(); t && t->heightfield)
                    kept.push_back({ record ? std::make_shared<const Heightfield>(*t->heightfield) : std::shared_ptr<const Heightfield>(t->heightfield), l.x, l.y, l.z });
            return kept;
        }

        // The same ground: as many terrains, each at the same place with every tile of its heights the same tile object.
        bool SameLand(const std::vector<KeptLand>& was, const std::vector<KeptLand>& now)
        {
            if (was.size() != now.size()) return false;
            for (const KeptLand& n : now)
            {
                const auto match = std::find_if(was.begin(), was.end(), [&](const KeptLand& w)
                {
                    if (w.x != n.x || w.y != n.y || w.z != n.z) return false;
                    const Heightfield& a = *w.ground;
                    const Heightfield& b = *n.ground;
                    if (a.Columns() != b.Columns() || a.Rows() != b.Rows() || a.Spacing() != b.Spacing()) return false;
                    if (&a == &b) return true;
                    for (uint32_t row = 0; row < b.Rows(); row += Heightfield::kTile)
                        for (uint32_t column = 0; column < b.Columns(); column += Heightfield::kTile)
                            if (!b.SharesTileWith(a, column, row)) return false;
                    return true;
                });
                if (match == was.end()) return false;
            }
            return true;
        }
    }

    void TerrainWater::KeepBuilt(Scene& alive)
    {
        auto& kept = KeptWaterMeshes()[&alive];
        kept.clear();
        for (const auto id : alive.Registry().view<WaterComponent, TransformComponent, MeshRendererComponent>())
        {
            Entity e = alive.Wrap(id);
            const std::shared_ptr<Mesh>& mesh = e.Get<MeshRendererComponent>().mesh;
            if (!mesh || BodyKey(e) == 0) continue;
            const auto made = WaterMeshesMade().find(mesh.get());
            if (made == WaterMeshesMade().end() || made->second.mesh.lock() != mesh) continue;     // not made by WaterBodies (or a stale entry)
            const LakeComponent* lake = e.TryGet<LakeComponent>();
            kept[alive.GetUuid(e)] = { made->second.shape, made->second.land, mesh, lake && lake->spills };
        }
        if (kept.empty()) KeptWaterMeshes().erase(&alive);
    }

    size_t TerrainWater::KeptCount(const Scene& scene)
    {
        const auto it = KeptWaterMeshes().find(&scene);
        return it == KeptWaterMeshes().end() ? 0 : it->second.size();
    }

    std::vector<IndexRange> SurfaceParts(const MeshResource& mesh, bool stones)
    {
        const size_t count = mesh.GetSubMeshCount();
        if (count == 0) return { { 0, mesh.GetIndexData() ? static_cast<uint32_t>(mesh.GetIndexData()->GetIndexCount()) : 0u } };
        std::vector<IndexRange> parts{ mesh.GetIndexRange(0, 0) };
        if (stones && count > 1) parts.push_back(mesh.GetIndexRange(1, 0));
        if (count > 3) parts.push_back(mesh.GetIndexRange(3, 0));                       // (MeshOf)
        return parts;
    }

    bool WaterBodies::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool stroking)
    {
        if (stroking) return false;
        std::vector<Entity> bodies;
        for (const auto id : scene.Registry().view<WaterComponent, TransformComponent, MeshRendererComponent>()) bodies.push_back(scene.Wrap(id));

        std::unordered_map<Uuid, KeptWater> kept;
        if (const auto it = KeptWaterMeshes().find(&scene); it != KeptWaterMeshes().end())
        {
            kept = std::move(it->second);
            KeptWaterMeshes().erase(it);
        }
        // (forget what the meshes that are gone were made from)
        for (auto it = WaterMeshesMade().begin(); it != WaterMeshesMade().end(); )
            it = it->second.mesh.expired() ? WaterMeshesMade().erase(it) : std::next(it);
        if (bodies.empty()) { m_Built.clear(); m_Looks.clear(); m_Currents.clear(); return false; }
        std::vector<KeptLand> landNow, landRecord;
        bool landRead = false, landMade = false;

        Hash ground;
        for (const Land& l : AllLand(scene))
        {
            ground.Mix(static_cast<const void*>(l.ground));
            ground.Mix(static_cast<uint64_t>(l.ground->Version()));
            ground.Mix(l.x); ground.Mix(l.y); ground.Mix(l.z);
        }

        GroundMap map;
        bool mapped = false, built = false;
        for (Entity e : bodies)
        {
            const RiverComponent* river = e.TryGet<RiverComponent>();
            const SeaComponent* sea = e.TryGet<SeaComponent>();
            const bool lake = e.Has<LakeComponent>();
            if (!river && !sea && !lake) continue;
            const XMFLOAT3 at = e.Get<TransformComponent>().WorldPosition();
            const uint32_t key = static_cast<uint32_t>(e.Id());

            // the look, when it changed
            const auto known = m_Looks.find(key);
            if (known == m_Looks.end() || known->second != LookKey(e))
            {
                ApplyLook(e);
                m_Looks[key] = LookKey(e);              // with the new materials in it
            }

            // the shape, when it or the ground changed
            Hash shape = ground;
            if (river)
            {
                MixCourse(shape, *river, at);
                shape.Mix(river->stones); shape.Mix(river->stoneSize); shape.Mix(river->relief); shape.Mix(at.y);
                const float wanted = e.Get<WaterComponent>().flowSpeed;
                const auto now = std::chrono::steady_clock::now();
                const auto [it, fresh] = m_Currents.try_emplace(key);
                Current& current = it->second;
                if (current.wanted != wanted) current.since = now;
                current.wanted = wanted;
                if (fresh || current.rest != shape.value || now - current.since > std::chrono::milliseconds(250)) current.built = wanted;
                current.rest = shape.value;
                shape.Mix(current.built);
                shape.Mix(static_cast<const void*>(river->bed.get()));
            }
            else
            {
                shape.Mix(static_cast<uint64_t>(lake ? 3 : 4));
                shape.Mix(sea ? sea->reach : e.Get<LakeComponent>().reach);
                shape.Mix(at.x); shape.Mix(at.y); shape.Mix(at.z);
            }
            const auto withMesh = [&] { Hash h = shape; h.Mix(static_cast<const void*>(e.Get<MeshRendererComponent>().mesh.get())); return h.value; };
            if (const auto it = m_Built.find(key); it != m_Built.end() && it->second == withMesh()) continue;

            // the mesh it had before the scene was put back from text, when it is the same body over the same ground
            if (!kept.empty())
                if (const auto k = kept.find(scene.GetUuid(e)); k != kept.end() && k->second.shape == BodyKey(e))
                {
                    if (!landRead) { landNow = LandOf(scene, false); landRead = true; }
                    if (SameLand(k->second.land, landNow))
                    {
                        if (LakeComponent* body = e.TryGet<LakeComponent>()) body->spills = k->second.spills;
                        e.Get<MeshRendererComponent>().mesh = k->second.mesh;
                        m_Built[key] = withMesh();
                        continue;
                    }
                }

            if (!river && !mapped) { map = MapGround(AllLand(scene)); mapped = true; }
            const WaterSurface surface = SurfaceOf(scene, e, river ? nullptr : &map);
            if (LakeComponent* body = e.TryGet<LakeComponent>()) body->spills = surface.spills;
            e.Get<MeshRendererComponent>().mesh = MeshOf(surface, river != nullptr, device);
            if (!river && e.Get<MeshRendererComponent>().mesh)
            {
                if (!landMade) { landRecord = LandOf(scene, true); landMade = true; }
                const std::shared_ptr<Mesh>& made = e.Get<MeshRendererComponent>().mesh;
                WaterMeshesMade()[made.get()] = { made, BodyKey(e), landRecord };
            }
            m_Built[key] = withMesh();                  // with the new mesh in it
            built = true;
        }
        return built;
    }
}
