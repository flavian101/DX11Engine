#include "dxpch.h"
#include "WaterQuery.h"
#include "scene/water/TerrainWater.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kLarge = 64.0f;              // metres
        constexpr float kMostCells = 256.0f;         // along a side

        const MeshResource* MeshOfWater(Entity water)
        {
            if (!water.IsValid() || !water.Has<WaterComponent>() || !water.Has<TransformComponent>()) return nullptr;
            const MeshRendererComponent* renderer = water.TryGet<MeshRendererComponent>();
            return renderer && renderer->mesh ? renderer->mesh->GetResource().get() : nullptr;
        }
    }

    uint64_t WaterQuery::StampOf(Entity water)
    {
        const MeshResource* mesh = MeshOfWater(water);
        if (!mesh) return 0;
        uint64_t h = (1469598103934665603ull ^ mesh->GetDataVersion()) * 1099511628211ull;
        h = (h ^ static_cast<uint64_t>(reinterpret_cast<uintptr_t>(mesh))) * 1099511628211ull;
        uint32_t bits[16];
        std::memcpy(bits, &water.Get<TransformComponent>().world, sizeof bits);
        for (const uint32_t b : bits) h = (h ^ b) * 1099511628211ull;
        return h | 1u;
    }

    std::shared_ptr<const WaterQuery> WaterQuery::Of(Entity water)
    {
        const MeshResource* mesh = MeshOfWater(water);
        const VertexData* vertices = mesh ? mesh->GetVertexData() : nullptr;
        const IndexData* indices = mesh ? mesh->GetIndexData() : nullptr;
        if (!vertices || !indices) return nullptr;
        // (a river: its water, and what of it is not seen under a fall; not its stones and curtains)
        const std::vector<IndexRange> parts = SurfaceParts(*mesh);
        size_t count = 0;
        for (const IndexRange& part : parts) count += part.count;

        auto query = std::make_shared<WaterQuery>();
        const XMMATRIX world = XMLoadFloat4x4(&water.Get<TransformComponent>().world);
        query->m_X0 = query->m_Z0 = 3.0e38f;
        query->m_X1 = query->m_Z1 = -3.0e38f;
        query->m_Triangles.reserve(count / 3);
        for (const IndexRange& part : parts)
        for (size_t i = part.start; i + 2 < static_cast<size_t>(part.start) + part.count; i += 3)
        {
            XMFLOAT3 p[3];
            for (size_t corner = 0; corner < 3; ++corner)
            {
                const XMFLOAT3 local = vertices->GetAttribute<XMFLOAT3>(indices->GetIndex(i + corner), RHI::VertexAttributeType::Position);
                XMStoreFloat3(&p[corner], XMVector3TransformCoord(XMLoadFloat3(&local), world));
            }
            Triangle t{ std::min({ p[0].x, p[1].x, p[2].x }), std::min({ p[0].z, p[1].z, p[2].z }), std::max({ p[0].x, p[1].x, p[2].x }), std::max({ p[0].z, p[1].z, p[2].z }),
                        p[0].x, p[0].z, p[1].x, p[1].z, p[2].x, p[2].z, p[0].y, p[1].y, p[2].y, 0.0f };
            t.area = (t.bx - t.ax) * (t.cz - t.az) - (t.cx - t.ax) * (t.bz - t.az);
            if (!std::isfinite(t.area + t.ya + t.yb + t.yc) || std::fabs(t.area) < 1e-9f) continue;           // seen from above it is a line
            query->m_X0 = std::min(query->m_X0, t.x0); query->m_Z0 = std::min(query->m_Z0, t.z0);
            query->m_X1 = std::max(query->m_X1, t.x1); query->m_Z1 = std::max(query->m_Z1, t.z1);
            query->m_Triangles.push_back(t);
        }
        if (query->m_Triangles.empty()) return nullptr;

        // the small ones by place; an ocean's few huge ones are always looked at
        float x0 = 3.0e38f, z0 = 3.0e38f, x1 = -3.0e38f, z1 = -3.0e38f;
        std::vector<uint32_t> little;
        for (uint32_t i = 0; i < query->m_Triangles.size(); ++i)
        {
            const Triangle& t = query->m_Triangles[i];
            if (t.x1 - t.x0 > kLarge || t.z1 - t.z0 > kLarge) { query->m_Large.push_back(i); continue; }
            little.push_back(i);
            x0 = std::min(x0, t.x0); z0 = std::min(z0, t.z0); x1 = std::max(x1, t.x1); z1 = std::max(z1, t.z1);
        }
        if (little.empty()) return query;
        query->m_Left = x0;
        query->m_Front = z0;
        query->m_Cell = std::max(16.0f, std::max(x1 - x0, z1 - z0) / kMostCells);
        query->m_Columns = static_cast<int>((x1 - x0) / query->m_Cell) + 1;
        query->m_Rows = static_cast<int>((z1 - z0) / query->m_Cell) + 1;
        query->m_Cells.resize(static_cast<size_t>(query->m_Columns) * query->m_Rows);
        for (const uint32_t i : little)
        {
            const Triangle& t = query->m_Triangles[i];
            const auto cell = [&](float at, float from, int most) { return std::clamp(static_cast<int>((at - from) / query->m_Cell), 0, most - 1); };
            for (int r = cell(t.z0, z0, query->m_Rows); r <= cell(t.z1, z0, query->m_Rows); ++r)
                for (int c = cell(t.x0, x0, query->m_Columns); c <= cell(t.x1, x0, query->m_Columns); ++c)
                    query->m_Cells[static_cast<size_t>(r) * query->m_Columns + c].push_back(i);
        }
        return query;
    }

    bool WaterQuery::Over(const Triangle& t, float x, float z, float& height)
    {
        if (x < t.x0 || x > t.x1 || z < t.z0 || z > t.z1) return false;
        const float b = ((x - t.ax) * (t.cz - t.az) - (t.cx - t.ax) * (z - t.az)) / t.area;
        const float c = ((t.bx - t.ax) * (z - t.az) - (x - t.ax) * (t.bz - t.az)) / t.area;
        constexpr float kEdge = -1.0e-4f;            // on the line between two it is over both, not over none
        if (b < kEdge || c < kEdge || b + c > 1.0f - kEdge) return false;
        height = t.ya + (t.yb - t.ya) * b + (t.yc - t.ya) * c;
        return true;
    }

    bool WaterQuery::HeightAt(float x, float z, float& height) const
    {
        bool any = false;
        const auto look = [&](uint32_t i)
        {
            float h = 0.0f;
            if (!Over(m_Triangles[i], x, z, h)) return;
            height = any ? std::max(height, h) : h;
            any = true;
        };
        for (const uint32_t i : m_Large) look(i);
        const float c = (x - m_Left) / m_Cell, r = (z - m_Front) / m_Cell;
        if (c >= 0.0f && r >= 0.0f && c < m_Columns && r < m_Rows)
            for (const uint32_t i : m_Cells[static_cast<size_t>(static_cast<int>(r)) * m_Columns + static_cast<int>(c)]) look(i);
        return any;
    }

    void WaterQuery::Heights(float x, float z, float step, int columns, int rows, float* heights) const
    {
        std::fill_n(heights, static_cast<size_t>(columns) * rows, kNone);
        const auto draw = [&](const Triangle& t)
        {
            const auto place = [](float at, int most) { return static_cast<int>(std::clamp(at, -1.0f, static_cast<float>(most))); };
            const int c0 = std::max(place(std::ceil((t.x0 - x) / step), columns), 0), c1 = std::min(place(std::floor((t.x1 - x) / step), columns), columns - 1);
            const int r0 = std::max(place(std::ceil((t.z0 - z) / step), rows), 0), r1 = std::min(place(std::floor((t.z1 - z) / step), rows), rows - 1);
            for (int r = r0; r <= r1; ++r)
                for (int c = c0; c <= c1; ++c)
                {
                    float h = 0.0f;
                    float& to = heights[static_cast<size_t>(r) * columns + c];
                    if (Over(t, x + c * step, z + r * step, h)) to = std::max(to, h);
                }
        };
        for (const uint32_t i : m_Large) draw(m_Triangles[i]);
        if (m_Cells.empty()) return;
        const auto cell = [&](float at, int most) { return static_cast<int>(std::clamp(std::floor(at / m_Cell), -1.0f, static_cast<float>(most))); };
        const int c0 = std::max(cell(x - m_Left, m_Columns), 0), c1 = std::min(cell(x + (columns - 1) * step - m_Left, m_Columns), m_Columns - 1);
        const int r0 = std::max(cell(z - m_Front, m_Rows), 0), r1 = std::min(cell(z + (rows - 1) * step - m_Front, m_Rows), m_Rows - 1);
        std::vector<uint32_t> around;                          // each once, though it is listed in every cell it covers
        for (int r = r0; r <= r1; ++r)
            for (int c = c0; c <= c1; ++c)
                around.insert(around.end(), m_Cells[static_cast<size_t>(r) * m_Columns + c].begin(), m_Cells[static_cast<size_t>(r) * m_Columns + c].end());
        std::sort(around.begin(), around.end());
        around.erase(std::unique(around.begin(), around.end()), around.end());
        for (const uint32_t i : around) draw(m_Triangles[i]);
    }
}
