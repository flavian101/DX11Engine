#include "dxpch.h"
#include "scene/foliage/FoliageEdit.h"
#include "scene/foliage/FoliageComponent.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cstring>

namespace DXEngine::FoliageEdit
{
    namespace
    {
        constexpr float kPi = 3.14159265f;

        uint32_t Bits(float f)
        {
            if (f == 0.0f) f = 0.0f;                         // -0 and 0 are the same instance
            uint32_t u;
            std::memcpy(&u, &f, sizeof(u));
            return u;
        }

        uint32_t Mix(uint32_t h)
        {
            h ^= h >> 16; h *= 0x7feb352du;
            h ^= h >> 15; h *= 0x846ca68bu;
            return h ^ (h >> 16);
        }

        bool OfType(const std::vector<uint16_t>& types, uint16_t type)
        {
            return types.empty() || std::find(types.begin(), types.end(), type) != types.end();
        }

        // Each instance of the tiles that (x, z, radius) touches.
        template<class F> void ForEachNear(const FoliageMap& map, float x, float z, float radius, F&& each)
        {
            const FoliageMap::Key low = FoliageMap::KeyOf(x - radius, z - radius), high = FoliageMap::KeyOf(x + radius, z + radius);
            for (int32_t row = low.first; row <= high.first; ++row)
                for (int32_t column = low.second; column <= high.second; ++column)
                {
                    const auto found = map.GetTiles().find({ row, column });
                    if (found == map.GetTiles().end()) continue;
                    for (const FoliageInstance& i : *found->second) each(i);
                }
        }
    }

    size_t Hash::operator()(const FoliageInstance& i) const
    {
        uint32_t h = Mix(Bits(i.x) ^ 0x9e3779b9u);
        h = Mix(h ^ Bits(i.z));
        h = Mix(h ^ Bits(i.yaw));
        h = Mix(h ^ Bits(i.scale));
        return Mix(h ^ i.type);
    }

    std::vector<float> Reach(const FoliageComponent& foliage)
    {
        std::vector<float> reach(foliage.types.size(), 0.3f);
        for (size_t t = 0; t < foliage.types.size(); ++t)
            if (const FoliageModel* model = foliage.ModelOf(t)) reach[t] = std::max(0.3f, 0.5f * model->radius);
        return reach;
    }

    bool Pick(const FoliageMap& map, float x, float z, const std::vector<float>& reach, const std::vector<uint16_t>& types,
              FoliageInstance& picked)
    {
        float widest = 0.3f;
        for (const float r : reach) widest = std::max(widest, r);
        float best = 0.0f;
        bool any = false;
        ForEachNear(map, x, z, widest * 4.0f, [&](const FoliageInstance& i)       // (4: as big as a type grows, near enough)
        {
            if (!OfType(types, i.type)) return;
            const float r = (i.type < reach.size() ? reach[i.type] : 0.3f) * std::max(i.scale, 0.25f);
            const float d2 = (i.x - x) * (i.x - x) + (i.z - z) * (i.z - z);
            if (d2 > r * r || (any && d2 >= best)) return;
            best = d2;
            picked = i;
            any = true;
        });
        return any;
    }

    std::vector<FoliageInstance> Within(const FoliageMap& map, float x, float z, float radius, const std::vector<uint16_t>& types)
    {
        std::vector<FoliageInstance> inside;
        ForEachNear(map, x, z, radius, [&](const FoliageInstance& i)
        {
            if (OfType(types, i.type) && (i.x - x) * (i.x - x) + (i.z - z) * (i.z - z) <= radius * radius) inside.push_back(i);
        });
        return inside;
    }

    std::vector<FoliageInstance> OfTypes(const FoliageMap& map, const std::vector<uint16_t>& types)
    {
        std::vector<FoliageInstance> all;
        for (const auto& [key, tile] : map.GetTiles())
            for (const FoliageInstance& i : *tile)
                if (OfType(types, i.type)) all.push_back(i);
        return all;
    }

    Set StillThere(const FoliageMap& map, const Set& which)
    {
        Set there;
        if (which.empty()) return there;
        std::vector<FoliageMap::Key> keys;
        for (const FoliageInstance& i : which) keys.push_back(FoliageMap::KeyOf(i.x, i.z));
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        for (const FoliageMap::Key& key : keys)
            if (const auto tile = map.GetTiles().find(key); tile != map.GetTiles().end())
                for (const FoliageInstance& i : *tile->second)
                    if (which.count(i)) there.insert(i);
        return there;
    }

    float Roll(const FoliageInstance& i, uint32_t seed, uint32_t salt)
    {
        const uint32_t h = Mix(Mix(Mix(Bits(i.x) ^ seed) ^ Bits(i.z)) ^ (salt * 0x27d4eb2fu));
        return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
    }

    bool ReapplyOne(FoliageInstance& i, const FoliageRule& rule, const Reapply& what, const Heightfield& ground, const Splatmap* paint,
                    const std::function<bool(float, float, float)>& avoid, uint32_t seed)
    {
        if (what.ground)
        {
            if (!FoliageFits(rule, ground, paint, i.x, i.z)) return false;
            if (!rule.underWater && avoid && avoid(i.x, ground.HeightAt(i.x, i.z), i.z)) return false;
        }
        const FoliageInstance was = i;
        if (what.size) i.scale = rule.minScale + (rule.maxScale - rule.minScale) * Roll(was, seed, 1);
        if (what.turn) i.yaw = Roll(was, seed, 2) * 2.0f * kPi;
        return true;
    }

    void ReplaceOne(FoliageInstance& i, uint16_t to, const FoliageRule& toRule, uint32_t seed)
    {
        const FoliageInstance was = i;
        i.type = to;
        i.scale = toRule.minScale + (toRule.maxScale - toRule.minScale) * Roll(was, seed, 3);
    }
}
