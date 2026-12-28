#include "dxpch.h"
#include "ScatterRules.h"
#include "ScatterPoints.h"
#include "scene/path/PathLine.h"
#include "scene/terrain/Splatmap.h"
#include "scene/water/WaterSheets.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>

namespace DXEngine
{
    float ScatterBox::Distance(const DirectX::XMFLOAT3& world, bool area, float most) const
    {
        using namespace DirectX;
        if (line) return line->Distance(world.x, world.z, area, most);
        const XMVECTOR p = XMVector3TransformCoord(XMLoadFloat3(&world), XMLoadFloat4x4(&toBox));
        return XMVectorGetX(XMVector3Length(XMVectorMax(XMVectorAbs(p - XMLoadFloat3(&centre)) - XMLoadFloat3(&extents), XMVectorZero())));
    }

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

        // Between two distances of something 'd' away: { keep away?, at least, only near?, up to, fade }
        float Between(const float* v, float d) { return (v[0] > 0.5f && v[1] > 0.0f ? UpTo(-d, -v[1], v[4]) : 1.0f) * (v[2] > 0.5f ? UpTo(d, v[3], v[4]) : 1.0f); }

        // ---- noise: patches. A smooth random number for every point of space, the same on every machine.
        float Lattice(int32_t x, int32_t y, int32_t z, uint32_t pattern)
        {
            uint32_t h = static_cast<uint32_t>(x) * 0x8DA6B343u ^ static_cast<uint32_t>(y) * 0xD8163841u ^ static_cast<uint32_t>(z) * 0xCB1AB31Fu ^ pattern * 0x9E3779B1u;
            h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
            return static_cast<float>(h >> 8) / 16777216.0f;
        }
        float Smooth(float x, float y, float z, uint32_t pattern)
        {
            const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
            const auto ease = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
            const float tx = ease(x - fx), ty = ease(y - fy), tz = ease(z - fz);
            const int32_t ix = static_cast<int32_t>(fx), iy = static_cast<int32_t>(fy), iz = static_cast<int32_t>(fz);
            float v = 0.0f;
            for (int k = 0; k < 8; ++k)
                v += Lattice(ix + (k & 1), iy + (k >> 1 & 1), iz + (k >> 2), pattern) * (k & 1 ? tx : 1.0f - tx) * (k & 2 ? ty : 1.0f - ty) * (k & 4 ? tz : 1.0f - tz);
            return v;
        }
        float Patches(float x, float y, float z, uint32_t pattern)
        {
            return Smooth(x, y, z, pattern) * 0.7f + Smooth(x * 2.17f + 31.4f, y * 2.17f + 7.7f, z * 2.17f + 53.1f, pattern + 0x5bd1u) * 0.3f;
        }
        // Which share of space has less than this, so that "covers half" is half of it (the numbers themselves crowd round the middle).
        float ShareBelow(float v)
        {
            static const std::vector<float> table = []
            {
                std::vector<float> all;
                all.reserve(32768);
                for (int i = 0; i < 32768; ++i) all.push_back(Patches(i * 0.7131f, i * 0.3719f + 0.5f, i * 0.5477f + 0.25f, 0));
                std::sort(all.begin(), all.end());
                std::vector<float> t;
                for (size_t i = 0; i <= 256; ++i) t.push_back(all[std::min<size_t>(i * 128, all.size() - 1)]);
                return t;
            }();
            const auto next = std::upper_bound(table.begin(), table.end(), v);
            if (next == table.begin()) return 0.0f;
            if (next == table.end()) return 1.0f;
            const float below = *(next - 1);
            return (static_cast<float>(next - 1 - table.begin()) + (v - below) / std::max(*next - below, 1e-9f)) / 256.0f;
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
                t.push_back({ "noise", "Patches", "In patches of no particular shape, with bare ground between them.",
                    { Field{ "size", "Size", "About how large a patch is.", Field::Kind::Number, 15.0f, 0.1f, 5000.0f, 0.1f, "%.1f m" },
                      Field{ "cover", "Covers", "How much of the ground the patches cover.", Field::Kind::Number, 0.5f, 0.0f, 1.0f, 0.005f, "%.2f" },
                      Field{ "soft", "Soft edge", "0: a patch ends at a line. More: it thins out towards its edge.", Field::Kind::Number, 0.2f, 0.0f, 1.0f, 0.005f, "%.2f" },
                      Field{ "pattern", "Pattern", "Another number puts the patches elsewhere. Two items with the same size and pattern share their patches.", Field::Kind::Number, 1.0f, 0.0f, 9999.0f, 0.1f, "%.0f" } },
                    [](const float* v, const ScatterPlace& p)
                    {
                        const float scale = 0.5f / v[0];             // (a patch is a hill of the noise and half of what lies round it)
                        const float share = ShareBelow(Patches(p.position.x * scale, p.position.y * scale, p.position.z * scale, static_cast<uint32_t>(v[3] + 0.5f)));
                        const float cover = v[1], soft = v[2];
                        if (cover <= 0.0f) return 0.0f;
                        if (cover >= 1.0f) return 1.0f;
                        if (soft < 1e-4f) return share < cover ? 1.0f : 0.0f;
                        // where the middle of the fading edge has to be for 'cover' to be covered altogether, also when a part of it falls off either end
                        const float edge = cover < soft * 0.5f ? std::sqrt(2.0f * soft * cover) - soft * 0.5f
                                         : cover > 1.0f - soft * 0.5f ? 1.0f + soft * 0.5f - std::sqrt(2.0f * soft * (1.0f - cover)) : cover;
                        return std::clamp((edge - share) / soft + 0.5f, 0.0f, 1.0f);
                    } });
                t.push_back({ "distance", "Distance to objects", "Not too close to some objects, or only near them: a clearing round a house, stones along a wall, a road without trees. Measured from the box round each mesh, and from the edge of a path.",
                    { Field{ "useLeast", "Keep away", "", Field::Kind::Check, 1.0f },
                      Field{ "least", "At least", "Closer than this there are none.", Field::Kind::Number, 3.0f, 0.0f, 10000.0f, 0.05f, "%.1f m", 0 },
                      Field{ "useMost", "Only near them", "", Field::Kind::Check, 0.0f },
                      Field{ "most", "Up to", "Further away there are none.", Field::Kind::Number, 20.0f, 0.0f, 10000.0f, 0.05f, "%.1f m", 2 },
                      Field{ "fade", "Fade", "Thins out over this many metres before the limits.", Field::Kind::Number, 1.0f, 0.0f, 1000.0f, 0.05f, "%.1f m" },
                      Field{ "area", "Inside a closed path", "The area a closed path goes round counts as the path: keep away from it, or keep to it.", Field::Kind::Check, 1.0f } },
                    [](const float* v, const ScatterPlace& p)
                    {
                        if (!p.objects || p.objects->empty()) return 1.0f;           // (none chosen yet: nothing to say)
                        float d = std::max(v[0] > 0.5f ? v[1] : 0.0f, v[2] > 0.5f ? v[3] : 0.0f) + v[4] + 1.0f;          // (further than this makes no difference)
                        for (const ScatterBox& b : *p.objects) d = std::min(d, b.Distance(p.position, v[5] > 0.5f, d));
                        return Between(v, d);
                    }, false, false, true });
                t.push_back({ "follow", "Near other items", "Round the things of other items of this Scatter, or away from them: mushrooms round trees, no bushes under them. Where nothing of those items stands, there is nothing to be near.",
                    { Field{ "useLeast", "Keep away", "", Field::Kind::Check, 1.0f },
                      Field{ "least", "At least", "Closer than this to one of them there are none. From foot to foot.", Field::Kind::Number, 0.5f, 0.0f, 1000.0f, 0.02f, "%.2f m", 0 },
                      Field{ "useMost", "Only near them", "", Field::Kind::Check, 1.0f },
                      Field{ "most", "Up to", "Further from all of them there are none.", Field::Kind::Number, 3.0f, 0.0f, 1000.0f, 0.02f, "%.2f m", 2 },
                      Field{ "fade", "Fade", "Thins out over this many metres before the limits.", Field::Kind::Number, 1.0f, 0.0f, 1000.0f, 0.02f, "%.2f m" } },
                    [](const float* v, const ScatterPlace& p)
                    {
                        if (!p.others || p.others->empty()) return 1.0f;             // (none chosen yet: nothing to say)
                        float d = std::max(v[0] > 0.5f ? v[1] + v[4] : 0.0f, v[2] > 0.5f ? v[3] : 0.0f) + 0.001f;
                        const float most = d;
                        for (const ScatterPoints* o : *p.others) d = std::min(d, o->Nearest(p.position, d));
                        return Between(v, d < most ? d : FLT_MAX);
                    }, false, false, false, true, [](const float* v) { return std::max(v[0] > 0.5f ? v[1] + v[4] : 0.0f, v[2] > 0.5f ? v[3] : 0.0f) + 0.001f; } });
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
        if (!type || !type->readsObjects) objects.clear();
        std::erase_if(objects, [](Uuid id) { return !id; });
        if (objects.size() > kMaxObjects) objects.resize(kMaxObjects);
        if (!type || !type->readsItems) items.clear();
        std::sort(items.begin(), items.end());
        items.erase(std::unique(items.begin(), items.end()), items.end());
        std::erase(items, 0u);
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
