#include "dxpch.h"
#include "scene/foliage/TerrainFoliage.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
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
        else if (tile.use_count() > 1) tile = std::make_shared<Tile>(*tile);     // another version still reads it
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

    bool FoliageMap::SameAs(const FoliageMap& other) const
    {
        if (m_Count != other.m_Count || m_Tiles.size() != other.m_Tiles.size()) return false;
        return std::equal(m_Tiles.begin(), m_Tiles.end(), other.m_Tiles.begin(),
                          [](const auto& a, const auto& b) { return a.first == b.first && (a.second == b.second || *a.second == *b.second); });
    }
}
