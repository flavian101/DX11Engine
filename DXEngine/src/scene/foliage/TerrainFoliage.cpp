#include "dxpch.h"
#include "scene/foliage/TerrainFoliage.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainSculpt.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kPi = 3.14159265f;
    }

    void FoliageRule::Sanitize()
    {
        const auto clean = [](float v, float lowest, float highest, float fallback) { return std::isfinite(v) ? std::clamp(v, lowest, highest) : fallback; };
        spacing = clean(spacing, 0.25f, 100.0f, 4.0f);
        minScale = clean(minScale, 0.05f, 20.0f, 1.0f);
        maxScale = clean(maxScale, minScale, 20.0f, minScale);
        maxSlope = clean(maxSlope, 0.0f, 90.0f, 35.0f);
        lean = clean(lean, 0.0f, 1.0f, 0.0f);
        minHeight = clean(minHeight, -100000.0f, 100000.0f, 0.0f);
        maxHeight = clean(maxHeight, -100000.0f, 100000.0f, 0.0f);
        layer = std::clamp(layer, -1, 7);
        viewDistance = clean(viewDistance, 5.0f, 10000.0f, 300.0f);
    }

    // ---------------------------------------------------------------- the types
    namespace FoliageTypes
    {
        const std::vector<FoliageType>& Builtins()
        {
            static const std::vector<FoliageType> kBuiltins = []
            {
                const auto make = [](const char* name, const char* shape, float spacing, float smallest, float biggest, float slope, float lean,
                                     bool underWater, float distance, bool shadows)
                {
                    FoliageType t;
                    t.name = name; t.shape = shape;
                    t.rule.spacing = spacing; t.rule.minScale = smallest; t.rule.maxScale = biggest; t.rule.maxSlope = slope;
                    t.rule.lean = lean; t.rule.underWater = underWater; t.rule.viewDistance = distance; t.rule.castsShadows = shadows;
                    return t;
                };
                return std::vector<FoliageType>{
                    //    name     shape    spacing smallest biggest slope  lean  under water  drawn up to  shadows
                    make("Rock",  "rock",  5.0f,   0.5f,    1.6f,   45.0f, 0.8f, true,        400.0f,      true),     // lies on the slope
                    make("Pine",  "pine",  5.0f,   0.7f,    1.4f,   30.0f, 0.0f, false,       600.0f,      true),     // grows straight up
                    make("Bush",  "bush",  2.5f,   0.7f,    1.3f,   35.0f, 0.4f, false,       250.0f,      true),
                    make("Grass", "grass", 0.7f,   0.7f,    1.3f,   35.0f, 0.6f, false,       80.0f,       false),    // too many and too thin for shadows to pay
                };
            }();
            return kBuiltins;
        }

        bool IsShape(std::string_view shape)
        {
            return std::find(std::begin(kShapes), std::end(kShapes), shape) != std::end(kShapes);
        }

        FoliageType Builtin(std::string_view shape)
        {
            for (const FoliageType& t : Builtins())
                if (t.shape == shape) return t;
            return Builtins()[2];
        }

        float UsualHeight(std::string_view shape)
        {
            if (shape == "rock")  return 0.75f;
            if (shape == "pine")  return 5.0f;
            if (shape == "grass") return 0.5f;
            return 0.85f;                            // bush
        }

        void Sanitize(std::vector<FoliageType>& types)
        {
            if (types.size() > kMaxTypes) types.resize(kMaxTypes);
            for (FoliageType& t : types)
            {
                if (!IsShape(t.shape)) t.shape = "bush";
                if (t.name.empty()) t.name = Builtin(t.shape).name;
                t.rule.Sanitize();
            }
        }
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

    size_t FoliageMap::Count(uint16_t type) const
    {
        size_t n = 0;
        for (const auto& [key, tile] : m_Tiles)
            n += static_cast<size_t>(std::count_if(tile->begin(), tile->end(), [type](const FoliageInstance& i) { return i.type == type; }));
        return n;
    }

    bool FoliageMap::Add(const FoliageInstance& instance)
    {
        if (m_Count >= kMaxInstances) return false;
        Writable(KeyOf(instance.x, instance.z)).push_back(instance);
        ++m_Count;
        return true;
    }

    bool FoliageMap::HasNear(float x, float z, uint16_t type, float distance) const
    {
        const Key low = KeyOf(x - distance, z - distance), high = KeyOf(x + distance, z + distance);
        for (int32_t row = low.first; row <= high.first; ++row)
            for (int32_t column = low.second; column <= high.second; ++column)
            {
                const auto found = m_Tiles.find({ row, column });
                if (found == m_Tiles.end()) continue;
                for (const FoliageInstance& i : *found->second)
                    if (i.type == type && (i.x - x) * (i.x - x) + (i.z - z) * (i.z - z) < distance * distance) return true;
            }
        return false;
    }

    size_t FoliageMap::Erase(float x, float z, float radius, uint16_t type)
    {
        const auto inside = [&](const FoliageInstance& i) { return i.type == type && (i.x - x) * (i.x - x) + (i.z - z) * (i.z - z) <= radius * radius; };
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

    size_t FoliageMap::EraseType(uint16_t type)
    {
        const auto ofType = [type](const FoliageInstance& i) { return i.type == type; };
        size_t removed = 0;
        std::vector<Key> keys;
        for (const auto& [key, tile] : m_Tiles)
            if (std::any_of(tile->begin(), tile->end(), ofType)) keys.push_back(key);
        for (const Key& key : keys)
        {
            Tile& tile = Writable(key);
            const size_t before = tile.size();
            std::erase_if(tile, ofType);
            removed += before - tile.size();
            if (tile.empty()) m_Tiles.erase(key);
        }
        m_Count -= removed;
        return removed;
    }

    void FoliageMap::RemoveType(uint16_t type)
    {
        EraseType(type);
        std::vector<Key> keys;
        for (const auto& [key, tile] : m_Tiles)
            if (std::any_of(tile->begin(), tile->end(), [type](const FoliageInstance& i) { return i.type > type; })) keys.push_back(key);
        for (const Key& key : keys)
            for (FoliageInstance& i : Writable(key))
                if (i.type > type) --i.type;
    }

    std::vector<FoliageInstance> FoliageMap::Change(const std::vector<FoliageInstance>& which,
                                                    const std::function<bool(size_t, FoliageInstance&)>& edit, size_t* found)
    {
        std::map<Key, std::vector<size_t>> byTile;
        for (size_t i = 0; i < which.size(); ++i) byTile[KeyOf(which[i].x, which[i].z)].push_back(i);

        std::vector<std::optional<FoliageInstance>> after(which.size());
        std::vector<FoliageInstance> moving;                 // kept, but now in another tile: added once every tile is done
        size_t there = 0;
        for (const auto& [key, wanted] : byTile)
        {
            const auto tile = m_Tiles.find(key);
            if (tile == m_Tiles.end()) continue;
            // where each one is (looked up before the tile is written: one that is not there costs no copy)
            std::vector<bool> taken(tile->second->size(), false);
            std::vector<std::pair<size_t, size_t>> places;   // (index in 'which', place in the tile)
            for (const size_t i : wanted)
                for (size_t p = 0; p < tile->second->size(); ++p)
                    if (!taken[p] && (*tile->second)[p] == which[i]) { taken[p] = true; places.emplace_back(i, p); break; }
            if (places.empty()) continue;
            there += places.size();

            Tile& t = Writable(key);
            std::vector<bool> goes(t.size(), false);
            for (const auto& [i, p] : places)
            {
                FoliageInstance v = t[p];
                if (!edit(i, v)) { goes[p] = true; continue; }
                after[i] = v;
                if (KeyOf(v.x, v.z) == key) t[p] = v;
                else { goes[p] = true; moving.push_back(v); }
            }
            size_t kept = 0;
            for (size_t p = 0; p < t.size(); ++p)
                if (!goes[p]) t[kept++] = t[p];
            m_Count -= t.size() - kept;
            t.resize(kept);
            if (t.empty()) m_Tiles.erase(key);
        }
        for (const FoliageInstance& v : moving) Add(v);      // (as many as left: there is room)
        if (found) *found = there;
        std::vector<FoliageInstance> kept;
        for (const std::optional<FoliageInstance>& v : after) if (v) kept.push_back(*v);
        return kept;
    }

    bool FoliageMap::SameAs(const FoliageMap& other) const
    {
        if (m_Count != other.m_Count || m_Tiles.size() != other.m_Tiles.size()) return false;
        return std::equal(m_Tiles.begin(), m_Tiles.end(), other.m_Tiles.begin(),
                          [](const auto& a, const auto& b) { return a.first == b.first && (a.second == b.second || *a.second == *b.second); });
    }

    // ---------------------------------------------------------------- where a type may stand
    bool FoliageFits(const FoliageRule& rule, const Heightfield& ground, const Splatmap* paint, float x, float z)
    {
        const float halfWidth = ground.Width() * 0.5f, halfDepth = ground.Depth() * 0.5f;
        if (x < -halfWidth || x > halfWidth || z < -halfDepth || z > halfDepth || ground.HoleAt(x, z)) return false;

        float nx, ny, nz;
        ground.NormalAt(x, z, nx, ny, nz);
        if (ny < std::cos(rule.maxSlope * kPi / 180.0f) - 1e-4f) return false;       // flat ground has normal.y = 1

        if (rule.useMinHeight || rule.useMaxHeight)
        {
            const float y = ground.HeightAt(x, z);
            if ((rule.useMinHeight && y < rule.minHeight) || (rule.useMaxHeight && y > rule.maxHeight)) return false;
        }

        if (rule.layer >= 0)
        {
            uint32_t weight = rule.layer == 0 ? Splatmap::kOne : 0u;             // never painted: layer 0 everywhere
            if (paint && paint->Columns() == ground.Columns() && paint->Rows() == ground.Rows())
            {
                const float spacing = paint->Spacing();
                const uint32_t column = static_cast<uint32_t>(std::clamp(std::lround((x + halfWidth) / spacing), 0l, static_cast<long>(paint->Columns() - 1)));
                const uint32_t row = static_cast<uint32_t>(std::clamp(std::lround((z + halfDepth) / spacing), 0l, static_cast<long>(paint->Rows() - 1)));
                weight = paint->Weight(column, row, static_cast<uint32_t>(rule.layer));
            }
            if (weight * 2 < Splatmap::kOne) return false;
        }
        return true;
    }

    // ---------------------------------------------------------------- the brush
    FoliageStroke::FoliageStroke(uint16_t type, const FoliageRule& rule, const TerrainBrush& brush, bool erase, uint32_t seed)
        : m_Type(type), m_Rule(rule), m_Radius(brush.radius), m_Strength(brush.strength), m_Hardness(brush.hardness), m_Erase(erase), m_Random(seed)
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
        if (m_Erase) return map.Erase(x, z, m_Radius, m_Type) > 0;

        // as many tries a second as fill the brush a few times over, at the strength asked for
        const float room = kPi * m_Radius * m_Radius / (m_Rule.spacing * m_Rule.spacing);
        m_Owed = std::min(m_Owed + room * m_Strength * std::max(dt, 0.0f) * 8.0f, 2000.0f);

        bool changed = false;
        for (; m_Owed >= 1.0f; m_Owed -= 1.0f)
        {
            const float angle = Unit() * 2.0f * kPi, share = std::sqrt(Unit());   // even over the disc, not bunched at its middle
            const float keep = Unit(), yaw = Unit() * 2.0f * kPi, size = Unit();
            const float px = x + std::cos(angle) * share * m_Radius, pz = z + std::sin(angle) * share * m_Radius;

            // beyond the hard part of the brush fewer and fewer stay: a soft edge
            if (share > m_Hardness && keep > (1.0f - share) / std::max(1.0f - m_Hardness, 1e-3f)) continue;
            if (!FoliageFits(m_Rule, ground, m_Paint, px, pz)) continue;
            if (m_Avoid && m_Avoid(px, ground.HeightAt(px, pz), pz)) continue;
            if (map.HasNear(px, pz, m_Type, m_Rule.spacing)) continue;

            changed |= map.Add(FoliageInstance{ px, pz, yaw, m_Rule.minScale + (m_Rule.maxScale - m_Rule.minScale) * size, m_Type });
        }
        return changed;
    }

    // ---------------------------------------------------------------- fill
    size_t FoliageFill::Fill(FoliageMap& map, const Heightfield& ground, uint16_t type, const FoliageRule& rawRule, const Options& options, const Area* area)
    {
        FoliageRule rule = rawRule;
        rule.Sanitize();
        const float margin = std::max(options.edgeMargin, 0.0f);
        const float halfWidth = ground.Width() * 0.5f - margin, halfDepth = ground.Depth() * 0.5f - margin;
        float x0 = -halfWidth, z0 = -halfDepth, x1 = halfWidth, z1 = halfDepth;
        if (area) { x0 = std::max(x0, std::min(area->x0, area->x1)); x1 = std::min(x1, std::max(area->x0, area->x1));
                    z0 = std::max(z0, std::min(area->z0, area->z1)); z1 = std::min(z1, std::max(area->z0, area->z1)); }
        if (x1 <= x0 || z1 <= z0) return 0;

        // as many tries as would fill the area about twice at the spacing asked for: bounded, and close to full
        const float density = std::clamp(std::isfinite(options.density) ? options.density : 1.0f, 0.0f, 1.0f);
        const double room = static_cast<double>(x1 - x0) * (z1 - z0) / (rule.spacing * rule.spacing);
        const size_t tries = static_cast<size_t>(std::min(room * 2.5 * density, static_cast<double>(FoliageMap::kMaxInstances) * 4.0));

        std::mt19937 random(options.seed);
        const auto unit = [&random] { return static_cast<float>(random() & 0xFFFFFFu) / 16777216.0f; };
        size_t added = 0;
        for (size_t i = 0; i < tries; ++i)
        {
            const float px = x0 + unit() * (x1 - x0), pz = z0 + unit() * (z1 - z0);
            const float yaw = unit() * 2.0f * kPi, size = unit();
            if (!FoliageFits(rule, ground, options.paint, px, pz)) continue;
            if (options.avoid && options.avoid(px, ground.HeightAt(px, pz), pz)) continue;
            if (map.HasNear(px, pz, type, rule.spacing)) continue;
            if (!map.Add(FoliageInstance{ px, pz, yaw, rule.minScale + (rule.maxScale - rule.minScale) * size, type })) break;      // full
            ++added;
        }
        return added;
    }

    // ---------------------------------------------------------------- what is drawn
    void FoliageCache::Update(const FoliageMap& map, const Heightfield& ground, const std::vector<FoliageType>& types)
    {
        std::vector<float> lean(types.size());
        for (size_t t = 0; t < types.size(); ++t) lean[t] = std::clamp(types[t].rule.lean, 0.0f, 1.0f);
        if (lean != m_Lean)                                  // how a type stands changed (or the list did): every tile again
        {
            for (auto& [key, cell] : cells) cell.source.reset();
            m_Lean = lean;
        }

        std::erase_if(cells, [&](const auto& cell) { return !map.GetTiles().count(cell.first); });
        for (const auto& [key, tile] : map.GetTiles())
        {
            Cell& cell = cells[key];
            if (cell.source == tile) continue;
            cell.source = tile;
            cell.matrices.assign(types.size(), {});
            bool first = true;
            for (const FoliageInstance& i : *tile)
            {
                if (i.type >= types.size() || ground.HoleAt(i.x, i.z)) continue;     // kept in the map: filling the hole brings it back
                const float y = ground.HeightAt(i.x, i.z);
                cell.minY = first ? y : std::min(cell.minY, y);
                cell.maxY = first ? y : std::max(cell.maxY, y);
                first = false;

                XMMATRIX m = XMMatrixScaling(i.scale, i.scale, i.scale) * XMMatrixRotationY(i.yaw);
                if (lean[i.type] > 0.0f)
                {
                    float nx, ny, nz;
                    ground.NormalAt(i.x, i.z, nx, ny, nz);
                    const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
                    const XMVECTOR leaned = XMVector3Normalize(XMVectorLerp(up, XMVectorSet(nx, ny, nz, 0.0f), lean[i.type]));
                    const XMVECTOR axis = XMVector3Cross(up, leaned);
                    if (XMVectorGetX(XMVector3LengthSq(axis)) > 1e-8f)
                        m = m * XMMatrixRotationAxis(axis, std::acos(std::clamp(XMVectorGetX(XMVector3Dot(up, leaned)), -1.0f, 1.0f)));
                }
                m = m * XMMatrixTranslation(i.x, y, i.z);
                XMFLOAT4X4 stored;
                XMStoreFloat4x4(&stored, m);
                cell.matrices[i.type].push_back(stored);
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
