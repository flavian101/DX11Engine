#include "dxpch.h"
#include "scene/foliage/TerrainFoliage.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainSculpt.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kPi = 3.14159265f;
        // how far each kind leans with the slope it stands on: a rock lies on it, a tree grows straight up
        constexpr float kLean[kFoliageKinds] = { 0.8f, 0.0f, 0.4f, 0.6f };
    }

    const char* FoliageName(FoliageKind kind)
    {
        static const char* kNames[kFoliageKinds] = { "Rock", "Pine", "Bush", "Grass" };
        return kNames[static_cast<uint32_t>(kind) % kFoliageKinds];
    }

    void FoliageRule::Sanitize()
    {
        const auto clean = [](float v, float lowest, float highest, float fallback) { return std::isfinite(v) ? std::clamp(v, lowest, highest) : fallback; };
        spacing = clean(spacing, 0.25f, 100.0f, 4.0f);
        minScale = clean(minScale, 0.05f, 20.0f, 1.0f);
        maxScale = clean(maxScale, minScale, 20.0f, minScale);
        maxSlope = clean(maxSlope, 0.0f, 90.0f, 35.0f);
        viewDistance = clean(viewDistance, 5.0f, 10000.0f, 300.0f);
    }

    FoliageRules DefaultFoliageRules()
    {
        return { {
            //  spacing  smallest  biggest  slope  drawn up to  shadows
            { 5.0f,      0.5f,     1.6f,    45.0f, 400.0f,      true  },     // rock
            { 5.0f,      0.7f,     1.4f,    30.0f, 600.0f,      true  },     // pine
            { 2.5f,      0.7f,     1.3f,    35.0f, 250.0f,      true  },     // bush
            { 0.7f,      0.7f,     1.3f,    35.0f, 80.0f,       false },     // grass: too many and too thin for shadows to pay
        } };
    }

    // ---------------------------------------------------------------- the map
    FoliageMap::Key FoliageMap::KeyOf(float x, float z)
    {
        return { static_cast<int32_t>(std::floor(z / kTileSize)), static_cast<int32_t>(std::floor(x / kTileSize)) };
    }

    FoliageMap::Tile& FoliageMap::Writable(const Key& key)
    {
        std::shared_ptr<Tile>& tile = m_Tiles[key];
        if (!tile) tile = std::make_shared<Tile>();
        else if (tile.use_count() > 1) tile = std::make_shared<Tile>(*tile);     // another version (or the cache) still reads it
        return *tile;
    }

    size_t FoliageMap::Count(FoliageKind kind) const
    {
        size_t n = 0;
        for (const auto& [key, tile] : m_Tiles)
            n += static_cast<size_t>(std::count_if(tile->begin(), tile->end(), [kind](const FoliageInstance& i) { return i.kind == kind; }));
        return n;
    }

    bool FoliageMap::Add(const FoliageInstance& instance)
    {
        if (m_Count >= kMaxInstances) return false;
        Writable(KeyOf(instance.x, instance.z)).push_back(instance);
        ++m_Count;
        return true;
    }

    bool FoliageMap::HasNear(float x, float z, FoliageKind kind, float distance) const
    {
        const Key low = KeyOf(x - distance, z - distance), high = KeyOf(x + distance, z + distance);
        for (int32_t row = low.first; row <= high.first; ++row)
            for (int32_t column = low.second; column <= high.second; ++column)
            {
                const auto found = m_Tiles.find({ row, column });
                if (found == m_Tiles.end()) continue;
                for (const FoliageInstance& i : *found->second)
                    if (i.kind == kind && (i.x - x) * (i.x - x) + (i.z - z) * (i.z - z) < distance * distance) return true;
            }
        return false;
    }

    size_t FoliageMap::Erase(float x, float z, float radius, FoliageKind kind)
    {
        const auto inside = [&](const FoliageInstance& i) { return i.kind == kind && (i.x - x) * (i.x - x) + (i.z - z) * (i.z - z) <= radius * radius; };
        const Key low = KeyOf(x - radius, z - radius), high = KeyOf(x + radius, z + radius);
        size_t removed = 0;
        for (int32_t row = low.first; row <= high.first; ++row)
            for (int32_t column = low.second; column <= high.second; ++column)
            {
                const Key key{ row, column };
                const auto found = m_Tiles.find(key);
                if (found == m_Tiles.end() || std::none_of(found->second->begin(), found->second->end(), inside)) continue;
                Tile& tile = Writable(key);
                const size_t before = tile.size();
                std::erase_if(tile, inside);
                removed += before - tile.size();
                if (tile.empty()) m_Tiles.erase(key);
            }
        m_Count -= removed;
        return removed;
    }

    bool FoliageMap::SameAs(const FoliageMap& other) const
    {
        if (m_Count != other.m_Count || m_Tiles.size() != other.m_Tiles.size()) return false;
        return std::equal(m_Tiles.begin(), m_Tiles.end(), other.m_Tiles.begin(),
                          [](const auto& a, const auto& b) { return a.first == b.first && (a.second == b.second || *a.second == *b.second); });
    }

    // ---------------------------------------------------------------- the brush
    FoliageStroke::FoliageStroke(FoliageKind kind, const FoliageRule& rule, const TerrainBrush& brush, bool erase, uint32_t seed)
        : m_Kind(kind), m_Rule(rule), m_Radius(brush.radius), m_Strength(brush.strength), m_Hardness(brush.hardness), m_Erase(erase), m_Random(seed)
    {
        m_Rule.Sanitize();
    }

    float FoliageStroke::Unit()
    {
        // mt19937 is specified exactly by the standard (the distributions are not): the same places on every compiler
        return static_cast<float>(m_Random() & 0xFFFFFFu) / 16777216.0f;
    }

    bool FoliageStroke::Move(FoliageMap& map, const Heightfield& ground, float x, float z, float dt)
    {
        if (m_Erase) return map.Erase(x, z, m_Radius, m_Kind) > 0;

        // as many tries a second as fill the brush a few times over, at the strength asked for
        const float room = kPi * m_Radius * m_Radius / (m_Rule.spacing * m_Rule.spacing);
        m_Owed = std::min(m_Owed + room * m_Strength * std::max(dt, 0.0f) * 8.0f, 2000.0f);

        const float halfWidth = ground.Width() * 0.5f, halfDepth = ground.Depth() * 0.5f;
        const float flattest = std::cos(m_Rule.maxSlope * kPi / 180.0f);       // flat ground has normal.y = 1
        bool changed = false;
        for (; m_Owed >= 1.0f; m_Owed -= 1.0f)
        {
            const float angle = Unit() * 2.0f * kPi, share = std::sqrt(Unit());   // even over the disc, not bunched at its middle
            const float keep = Unit(), yaw = Unit() * 2.0f * kPi, size = Unit();
            const float px = x + std::cos(angle) * share * m_Radius, pz = z + std::sin(angle) * share * m_Radius;

            // beyond the hard part of the brush fewer and fewer stay: a soft edge
            if (share > m_Hardness && keep > (1.0f - share) / std::max(1.0f - m_Hardness, 1e-3f)) continue;
            if (px < -halfWidth || px > halfWidth || pz < -halfDepth || pz > halfDepth) continue;

            float nx, ny, nz;
            ground.NormalAt(px, pz, nx, ny, nz);
            if (ny < flattest - 1e-4f || ground.HoleAt(px, pz)) continue;
            if (m_Avoid && m_Avoid(px, ground.HeightAt(px, pz), pz)) continue;
            if (map.HasNear(px, pz, m_Kind, m_Rule.spacing)) continue;

            changed |= map.Add(FoliageInstance{ px, pz, yaw, m_Rule.minScale + (m_Rule.maxScale - m_Rule.minScale) * size, m_Kind });
        }
        return changed;
    }

    // ---------------------------------------------------------------- what is drawn
    void FoliageCache::Update(const FoliageMap& map, const Heightfield& ground)
    {
        std::erase_if(cells, [&](const auto& cell) { return !map.GetTiles().count(cell.first); });
        for (const auto& [key, tile] : map.GetTiles())
        {
            Cell& cell = cells[key];
            if (cell.source == tile) continue;
            cell.source = tile;
            for (auto& list : cell.matrices) list.clear();
            bool first = true;
            for (const FoliageInstance& i : *tile)
            {
                if (ground.HoleAt(i.x, i.z)) continue;          // kept in the map: filling the hole brings it back
                const float y = ground.HeightAt(i.x, i.z);
                cell.minY = first ? y : std::min(cell.minY, y);
                cell.maxY = first ? y : std::max(cell.maxY, y);
                first = false;

                const uint32_t kind = static_cast<uint32_t>(i.kind) % kFoliageKinds;
                XMMATRIX m = XMMatrixScaling(i.scale, i.scale, i.scale) * XMMatrixRotationY(i.yaw);
                if (kLean[kind] > 0.0f)
                {
                    float nx, ny, nz;
                    ground.NormalAt(i.x, i.z, nx, ny, nz);
                    const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
                    const XMVECTOR leaned = XMVector3Normalize(XMVectorLerp(up, XMVectorSet(nx, ny, nz, 0.0f), kLean[kind]));
                    const XMVECTOR axis = XMVector3Cross(up, leaned);
                    if (XMVectorGetX(XMVector3LengthSq(axis)) > 1e-8f)
                        m = m * XMMatrixRotationAxis(axis, std::acos(std::clamp(XMVectorGetX(XMVector3Dot(up, leaned)), -1.0f, 1.0f)));
                }
                m = m * XMMatrixTranslation(i.x, y, i.z);
                XMFLOAT4X4 stored;
                XMStoreFloat4x4(&stored, m);
                cell.matrices[kind].push_back(stored);
            }
        }
    }

    void FoliageCache::Invalidate(float x0, float z0, float x1, float z1)
    {
        const FoliageMap::Key low = FoliageMap::KeyOf(x0, z0), high = FoliageMap::KeyOf(x1, z1);
        for (auto& [key, cell] : cells)
            if (key.first >= low.first && key.first <= high.first && key.second >= low.second && key.second <= high.second)
                cell.source.reset();
    }
}
