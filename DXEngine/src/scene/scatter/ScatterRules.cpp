#include "dxpch.h"
#include "ScatterRules.h"
#include "scene/terrain/Splatmap.h"
#include "scene/water/WaterSheets.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>

namespace DXEngine
{
    float ScatterPlace::LayerShare(uint32_t layer) const
    {
        if (!onTerrain) return 1.0f;
        if (!paint) return layer == 0 ? 1.0f : 0.0f;
        return layer < Splatmap::kLayers ? static_cast<float>(paint->Weight(column, row, layer)) / static_cast<float>(Splatmap::kOne) : 0.0f;
    }

    namespace
    {
        // 1 up to 'most', fading to 0 over the last 'fade' before it.
        float UpTo(float v, float most, float fade)
        {
            if (v > most) return 0.0f;
            return fade > 1e-4f ? std::clamp((most - v) / fade, 0.0f, 1.0f) : 1.0f;
        }

        using Field = ScatterRuleField;

        std::deque<ScatterRuleType>& Types()              // (a deque: a kind stays where it is while more are added)
        {
            static std::deque<ScatterRuleType> types = []
            {
                std::deque<ScatterRuleType> t;
                t.push_back({ "slope", "Slope", "Only where the surface is this steep. 0 is flat, 90 a wall, 180 the underside of something.",
                    { Field{ "least", "Least", "Flatter places get none.", Field::Kind::Number, 0.0f, 0.0f, 180.0f, 0.25f, "%.0f deg" },
                      Field{ "most", "Most", "Steeper places get none.", Field::Kind::Number, 35.0f, 0.0f, 180.0f, 0.25f, "%.0f deg" },
                      Field{ "fade", "Fade", "Thins out over this many degrees before the limits, for an edge that is not a line.", Field::Kind::Number, 5.0f, 0.0f, 90.0f, 0.25f, "%.0f deg" } },
                    [](const float* v, const ScatterPlace& p)
                    {
                        // (a hair of slack: flat ground's slope is not exactly 0)
                        const float low = v[0] > 0.0f ? UpTo(-p.slope - 0.02f, -v[0], v[2]) : 1.0f;
                        const float high = v[1] < 180.0f ? UpTo(p.slope - 0.02f, v[1], v[2]) : 1.0f;
                        return low * high;
                    } });
                t.push_back({ "height", "Height", "Only between two heights of the world.",
                    { Field{ "useLowest", "From a height", "", Field::Kind::Check, 0.0f },
                      Field{ "lowest", "Lowest", "Metres, in the world.", Field::Kind::Number, 0.0f, -10000.0f, 10000.0f, 0.1f, "%.1f m", 0 },
                      Field{ "useHighest", "Up to a height", "", Field::Kind::Check, 0.0f },
                      Field{ "highest", "Highest", "Metres, in the world.", Field::Kind::Number, 50.0f, -10000.0f, 10000.0f, 0.1f, "%.1f m", 2 },
                      Field{ "fade", "Fade", "Thins out over this many metres before the limits.", Field::Kind::Number, 2.0f, 0.0f, 1000.0f, 0.05f, "%.1f m" } },
                    [](const float* v, const ScatterPlace& p)
                    {
                        return (v[0] > 0.5f ? UpTo(-p.position.y, -v[1], v[4]) : 1.0f) * (v[2] > 0.5f ? UpTo(p.position.y, v[3], v[4]) : 1.0f);
                    } });
                t.push_back({ "layer", "Paint layer", "Only where one texture layer of the terrain is painted. Says nothing about things that are not terrain.",
                    { Field{ "layer", "Layer", "The terrain's texture layer.", Field::Kind::Layer, 0.0f, 0.0f, static_cast<float>(Splatmap::kLayers - 1), 1.0f, "%.0f" },
                      Field{ "least", "At least", "How much of the paint has to be that layer.", Field::Kind::Number, 0.5f, 0.01f, 1.0f, 0.005f, "%.2f" } },
                    [](const float* v, const ScatterPlace& p) { return p.LayerShare(static_cast<uint32_t>(v[0] + 0.5f)) >= v[1] - 1e-4f ? 1.0f : 0.0f; }, true });
                t.push_back({ "water", "Keep out of water", "None under a lake, a river or the sea.",
                    { Field{ "above", "Above it by", "How far above the water's level it starts (below 0: how deep it may still stand).", Field::Kind::Number, 0.0f, -100.0f, 100.0f, 0.02f, "%.2f m" } },
                    [](const float* v, const ScatterPlace& p)
                    {
                        float level;
                        return p.water && p.water->LevelAt(p.position.x, p.position.z, level) && p.position.y < level + v[0] ? 0.0f : 1.0f;
                    }, false, true });
                return t;
            }();
            return types;
        }
    }

    std::vector<const ScatterRuleType*> ScatterRules::All()
    {
        std::vector<const ScatterRuleType*> all;
        for (const ScatterRuleType& t : Types()) all.push_back(&t);
        return all;
    }

    const ScatterRuleType* ScatterRules::Find(std::string_view key)
    {
        for (const ScatterRuleType& t : Types()) if (key == t.key) return &t;
        return nullptr;
    }

    bool ScatterRules::Register(ScatterRuleType type)
    {
        if (!type.key || !type.likely || Find(type.key)) return false;
        Types().push_back(std::move(type));
        return true;
    }

    ScatterRule::ScatterRule(const ScatterRuleType& t) : type(&t)
    {
        for (const ScatterRuleField& f : t.fields) values.push_back(f.start);
    }

    ScatterRule ScatterRule::Make(std::string_view key, std::initializer_list<Setting> settings)
    {
        const ScatterRuleType* t = ScatterRules::Find(key);
        ScatterRule rule = t ? ScatterRule(*t) : ScatterRule();
        for (const Setting& s : settings) rule.Set(s.key, s.value);
        rule.Sanitize();
        return rule;
    }

    float ScatterRule::Get(std::string_view field, float fallback) const
    {
        for (size_t i = 0; type && i < type->fields.size() && i < values.size(); ++i)
            if (field == type->fields[i].key) return values[i];
        return fallback;
    }

    bool ScatterRule::Set(std::string_view field, float value)
    {
        for (size_t i = 0; type && i < type->fields.size() && i < values.size(); ++i)
            if (field == type->fields[i].key) { values[i] = value; return true; }
        return false;
    }

    void ScatterRule::Sanitize()
    {
        if (!type) { values.clear(); return; }
        const size_t had = values.size();
        values.resize(type->fields.size());
        for (size_t i = 0; i < values.size(); ++i)
        {
            const ScatterRuleField& f = type->fields[i];
            if (i >= had || !std::isfinite(values[i])) values[i] = f.start;
            values[i] = std::clamp(values[i], f.lowest, f.highest);
        }
    }
}
