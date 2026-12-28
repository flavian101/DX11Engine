#include "dxpch.h"
#include "WaterSheets.h"
#include "scene/water/TerrainWater.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/rock/LooseStones.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/Scene.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        const MeshResource* WaterMesh(const MeshRendererComponent& renderer)
        {
            if (!renderer.mesh || !renderer.mesh->GetResource() || renderer.materials.empty() || !renderer.materials[0]
                || renderer.materials[0]->GetShadingModel() != ShadingModel::Water) return nullptr;
            return renderer.mesh->GetResource().get();
        }
    }

    uint64_t WaterSheets::StampOf(Scene& scene)
    {
        uint64_t stamp = 0;
        for (auto [id, renderer, transform] : scene.Registry().view<MeshRendererComponent, TransformComponent>().each())
        {
            const MeshResource* mesh = WaterMesh(renderer);
            if (!mesh) continue;
            uint64_t h = 1469598103934665603ull ^ mesh->GetDataVersion();
            const float* m = &transform.world._11;
            for (int i = 0; i < 16; ++i)
            {
                uint32_t bits;
                std::memcpy(&bits, m + i, sizeof bits);
                h = (h ^ bits) * 1099511628211ull;
            }
            stamp += h | 1u;                              // (a sum: the order the scene keeps them in does not matter)
        }
        return stamp;
    }

    bool WaterSheets::SameAs(const WaterSheets& other) const
    {
        if (m_Sheets.size() != other.m_Sheets.size()) return false;
        if (m_Sheets == other.m_Sheets) return true;
        std::vector<Sheet> a = m_Sheets, b = other.m_Sheets;
        const auto before = [](const Sheet& x, const Sheet& y) { return (x <=> y) < 0; };
        std::sort(a.begin(), a.end(), before);
        std::sort(b.begin(), b.end(), before);
        return a == b;
    }

    int WaterSheets::CellOf(float offset, int count) const
    {
        return std::clamp(static_cast<int>(std::floor(offset / m_Cell)), 0, count - 1);
    }

    std::shared_ptr<const WaterSheets> WaterSheets::Over(Scene& scene, const Area& area)
    {
        auto water = std::make_shared<WaterSheets>();
        for (auto [id, renderer, transform] : scene.Registry().view<MeshRendererComponent, TransformComponent>().each())
        {
            const MeshResource* resource = WaterMesh(renderer);
            const VertexData* vertices = resource ? resource->GetVertexData() : nullptr;
            const IndexData* indices = resource ? resource->GetIndexData() : nullptr;
            if (!vertices || !indices) continue;
            const XMMATRIX world = XMLoadFloat4x4(&transform.world);
            const auto keep = [&](const Sheet& s) { if (s.x1 >= area.x0 && s.z1 >= area.z0 && s.x0 <= area.x1 && s.z0 <= area.z1) water->m_Sheets.push_back(s); };
            // (its stones too: nothing grows through them)
            if (const PlacedStones* stones = LooseStones::Of(scene.Registry(), id))
                for (const auto& tile : stones->scatter.runtime.placed->patches[0].tiles)
                    for (const std::vector<XMFLOAT4X4>& kind : tile->matrices)
                        for (const XMFLOAT4X4& m : kind)
                        {
                            DirectX::BoundingBox box({ 0, 0, 0 }, { 0.8f, 1.0f, 0.8f });
                            box.Transform(box, XMLoadFloat4x4(&m) * world);
                            keep({ box.Center.x - box.Extents.x, box.Center.z - box.Extents.z, box.Center.x + box.Extents.x, box.Center.z + box.Extents.z, box.Center.y + box.Extents.y });
                        }
            for (const IndexRange& part : SurfaceParts(*resource))
            for (size_t i = part.start; i + 2 < static_cast<size_t>(part.start) + part.count; i += 3)
            {
                Sheet s{};
                for (size_t corner = 0; corner < 3; ++corner)
                {
                    const XMFLOAT3 local = vertices->GetAttribute<XMFLOAT3>(indices->GetIndex(i + corner), RHI::VertexAttributeType::Position);
                    XMFLOAT3 p;
                    XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&local), world));
                    if (corner == 0) s = { p.x, p.z, p.x, p.z, p.y };
                    s = { std::min(s.x0, p.x), std::min(s.z0, p.z), std::max(s.x1, p.x), std::max(s.z1, p.z), std::max(s.level, p.y) };
                }
                keep(s);
            }
        }
        if (water->m_Sheets.empty()) return nullptr;

        const float width = std::max(area.x1 - area.x0, 0.0f), depth = std::max(area.z1 - area.z0, 0.0f);
        water->m_Left = area.x0;
        water->m_Front = area.z0;
        water->m_Cell = std::max(16.0f, std::max(width, depth) / 512.0f);      // at most 513 x 513 of them
        water->m_Columns = static_cast<int>(width / water->m_Cell) + 1;
        water->m_Rows = static_cast<int>(depth / water->m_Cell) + 1;
        water->m_Cells.resize(static_cast<size_t>(water->m_Columns) * water->m_Rows);
        for (uint32_t i = 0; i < water->m_Sheets.size(); ++i)
        {
            const Sheet& s = water->m_Sheets[i];
            for (int r = water->CellOf(s.z0 - area.z0, water->m_Rows); r <= water->CellOf(s.z1 - area.z0, water->m_Rows); ++r)
                for (int c = water->CellOf(s.x0 - area.x0, water->m_Columns); c <= water->CellOf(s.x1 - area.x0, water->m_Columns); ++c)
                    water->m_Cells[static_cast<size_t>(r) * water->m_Columns + c].push_back(i);
        }
        return water;
    }

    bool WaterSheets::LevelAt(float x, float z, float& level) const
    {
        bool any = false;
        for (const uint32_t i : m_Cells[static_cast<size_t>(CellOf(z - m_Front, m_Rows)) * m_Columns + CellOf(x - m_Left, m_Columns)])
        {
            const Sheet& s = m_Sheets[i];
            if (x < s.x0 || x > s.x1 || z < s.z0 || z > s.z1) continue;
            level = any ? std::max(level, s.level) : s.level;
            any = true;
        }
        return any;
    }
}
