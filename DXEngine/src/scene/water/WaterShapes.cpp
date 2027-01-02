#include "dxpch.h"
#include "scene/water/WaterShapes.h"
#include "scene/water/FallSheets.h"
#include "scene/water/RiverSurface.h"
#include "scene/terrain/Heightfield.h"
#include "resources/mesh/IndexData.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace DXEngine::WaterShapes
{
    using namespace DirectX;
    using namespace GroundLand;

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
    static void Sheet(WaterSurface& out, float x0, float z0, float x1, float z1)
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
    static void Sheets(WaterSurface& out, const GroundMap& map, const std::vector<uint8_t>& wet, const XMFLOAT3& origin)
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

    // A stone somewhere: its size, turn and kind. Its middle is at 'at'.
    static LooseStone Stone(const XMFLOAT3& at, float size, std::mt19937& random)
    {
        const auto unit = [&] { return static_cast<float>(random() & 0xffff) / 65535.0f; };
        LooseStone s;
        s.at = at;
        s.turn = unit() * XM_2PI;
        s.half.x = size * (0.6f + 0.35f * unit());
        s.half.y = size * (0.35f + 0.3f * unit());
        s.half.z = size * (0.5f + 0.4f * unit());
        s.kind = static_cast<uint32_t>(random() >> 4);
        random.discard(13);          // (as many as a stone took when it was made on the spot: a river's stones stay where they were)
        return s;
    }

    // How big one of a clump is: now and then a boulder.
    static float StoneSize(const StoneSettings& s, float a, float b) { return std::clamp(s.stoneSize, 0.1f, 6.0f) * (0.45f + 1.3f * a * a + (b < 0.04f ? 1.2f : 0.0f)); }

    // Stones where the land comes out of the water: 'wet' are the cells the water covers.
    static std::vector<LooseStone> ShoreStones(const StoneSettings& settings, const GroundMap& map, const std::vector<uint8_t>& wet, const XMFLOAT3& at)
    {
        std::vector<LooseStone> out;
        if (settings.stones <= 0.0f || wet.empty()) return out;
        const int across = map.columns - 1, down = map.rows - 1;
        const float level = at.y, size = std::clamp(settings.stoneSize, 0.1f, 6.0f);
        constexpr size_t kMostStones = 6000;
        const auto height = [&](int c, int r, float fx, float fz)
        {
            const float a = map.At(c, r), b = map.At(c + 1, r), d = map.At(c, r + 1), e = map.At(c + 1, r + 1);
            return (a + (b - a) * fx) * (1.0f - fz) + (d + (e - d) * fx) * fz;
        };
        std::vector<std::pair<int, int>> shore;
        for (int r = 0; r < down; ++r)
            for (int c = 0; c < across; ++c)
            {
                if (!wet[static_cast<size_t>(r) * across + c]) continue;
                const float h[4] = { map.At(c, r), map.At(c + 1, r), map.At(c, r + 1), map.At(c + 1, r + 1) };
                if (std::find(std::begin(h), std::end(h), kNone) == std::end(h) && *std::max_element(std::begin(h), std::end(h)) > level - size * 0.5f) shore.push_back({ c, r });
            }
        // as many a metre of shore as a river's bank has
        float each = settings.stones * 0.9f * map.step / size;
        each = std::min(each, static_cast<float>(kMostStones) / std::max<float>(static_cast<float>(shore.size()), 1.0f));
        for (const auto& [c, r] : shore)
        {
            // (numbers of its own for every place, so that a cell more or less moves nothing elsewhere)
            const uint32_t x = static_cast<uint32_t>(std::lround(map.x0 / map.step) + c), z = static_cast<uint32_t>(std::lround(map.z0 / map.step) + r);
            std::mt19937 random((x * 73856093u) ^ (z * 19349663u) ^ 977u);
            random.discard(3);
            const auto unit = [&] { return static_cast<float>(random() & 0xffff) / 65535.0f; };
            const int count = static_cast<int>(each + unit());
            for (int k = 0; k < count && out.size() < kMostStones; ++k)
            {
                const float scale = StoneSize(settings, unit(), unit()) * (k % 3 ? 0.45f : 1.0f);
                float fx = 0.0f, fz = 0.0f, y = 0.0f;
                bool fits = false;
                for (int tries = 0; tries < 4 && !fits; ++tries)
                {
                    fx = unit();
                    fz = unit();
                    y = height(c, r, fx, fz);
                    fits = y > level - scale * 0.8f && y < level + 0.25f + scale * 0.6f;
                }
                if (fits) out.push_back(Stone({ map.x0 + (c + fx) * map.step - at.x, y - scale * 0.08f - level, map.z0 + (r + fz) * map.step - at.z }, scale, random));
            }
        }
        return out;
    }

    // 'reach': for a sea, its open water round the land; for a lake, how far it may spread.
    WaterSurface SeaOrLake(bool lake, float reach, const GroundMap& map, const XMFLOAT3& at, const StoneSettings& stones)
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
            out.stones = ShoreStones(stones, map, wet, at);
            return done();
        }
        const int across = map.columns - 1, down = map.rows - 1;
        const std::vector<uint8_t> low = LowCells(map, level, open);
        Sheets(out, map, low, at);
        out.stones = ShoreStones(stones, map, low, at);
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
    // Clumps of them along the banks, and in the rapids out in the stream. 'stones': the ones the water meets.
    static std::vector<LooseStone> Stones(const RiverComponent& river, const RiverShape& shape, const GroundFunction& ground, const XMFLOAT3& origin, std::vector<RiverStone>& stones)
    {
        std::vector<LooseStone> out;
        const std::vector<RiverNode>& nodes = shape.nodes;
        const size_t n = nodes.size();
        if (river.stones <= 0.0f || river.stoneSize <= 0.0f) return out;
        std::mt19937 random(river.seed * 2654435761u + 7u);
        const auto unit = [&] { return static_cast<float>(random() & 0xffff) / 65535.0f; };
        const float size = std::clamp(river.stoneSize, 0.1f, 6.0f), every = size * 0.9f, density = std::clamp(river.stones, 0.0f, 1.0f);
        constexpr size_t kMostStones = 2500;
        float next = 0.0f;
        for (size_t i = 0; i < n && out.size() < kMostStones; ++i)
        {
            const RiverNode& node = nodes[i];
            while (node.along >= next && out.size() < kMostStones)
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
                    out.push_back(Stone({ x - origin.x, y - origin.y, z - origin.z }, scale, random));
                    const XMFLOAT3 half = out.back().half;
                    const float below = (node.centre.y - y) / half.y;              // where the water cuts it
                    if (std::fabs(below) < 0.98f)
                        stones.push_back({ node.along, lateral, 0.5f * (half.x + half.z) * std::sqrt(1.0f - below * below), y + half.y - node.centre.y });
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
        out.stones = Stones(river, shape, ground, origin, stones);
        const std::vector<Fall> falls = ShapeFalls(shape, flowSpeed);
        const std::vector<uint32_t> hidden = RiverSheet(out, shape, FlowOf(shape, stones, falls, flowSpeed, std::max(river.relief, 0.0f), river.seed), falls, origin);
        out.waterIndices = static_cast<uint32_t>(out.indices.size());

        for (const Fall& fall : falls) FallSheets(out, fall, origin);
        out.fallIndices = static_cast<uint32_t>(out.indices.size()) - out.waterIndices;
        out.indices.insert(out.indices.end(), hidden.begin(), hidden.end());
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
            const uint32_t falls = surface.waterIndices, hidden = falls + surface.fallIndices;
            resource->AddSubMesh("water", 0, surface.waterIndices, 0);
            if (surface.fallIndices > 0) resource->AddSubMesh("falls", falls, surface.fallIndices, 1);
            if (hidden < total) resource->AddSubMesh("under the falls", hidden, total - hidden, 2);
        }
        return std::make_shared<Mesh>(std::move(resource), device);
    }
}
