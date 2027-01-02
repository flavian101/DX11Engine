#include "dxpch.h"
#include "WaterDescriptions.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/Scene.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const NumberField<WaterComponent> kWaterFields[] = {
            { "clarity", &WaterComponent::clarity, 0.05f, 200.0f }, { "opacity", &WaterComponent::opacity, 0.0f, 1.0f },
            { "roughness", &WaterComponent::roughness, 0.0f, 1.0f }, { "ripples", &WaterComponent::rippleStrength, 0.0f, 8.0f },
            { "rippleSize", &WaterComponent::rippleSize, 0.1f, 500.0f }, { "rippleSpeed", &WaterComponent::rippleSpeed, 0.0f, 20.0f },
            { "flow", &WaterComponent::flowSpeed, 0.0f, 4.0f }, { "shoreFoam", &WaterComponent::shoreFoam, 0.0f, 1.0f },
            { "whiteWater", &WaterComponent::whiteWater, 0.0f, 2.0f } };

        const NumberField<RiverComponent> kRiverFields[] = {
            { "width", &RiverComponent::width, 0.5f, 200.0f }, { "widthVariation", &RiverComponent::widthVariation, 0.0f, 1.0f },
            { "widening", &RiverComponent::widening, 0.0f, 2.0f }, { "meander", &RiverComponent::meander, 0.0f, 1.0f },
            { "meanderLength", &RiverComponent::meanderLength, 5.0f, 1000.0f }, { "depth", &RiverComponent::depth, 0.2f, 30.0f },
            { "bendDepth", &RiverComponent::bendDepth, 0.0f, 1.0f }, { "bankHeight", &RiverComponent::bankHeight, 0.0f, 5.0f },
            { "bankWidth", &RiverComponent::bankWidth, 0.0f, 6.0f }, { "stones", &RiverComponent::stones, 0.0f, 1.0f },
            { "stoneSize", &RiverComponent::stoneSize, 0.1f, 6.0f },
            { "relief", &RiverComponent::relief, 0.0f, 2.0f } };

        // ---------------------------------------------------------------- river
        // the stones at the water: a shore without any is written as it always was
        void SaveStoneLook(Value& o, const StoneSettings& s)
        {
            const StoneSettings d;
            if (s.stoneColor.x != d.stoneColor.x || s.stoneColor.y != d.stoneColor.y || s.stoneColor.z != d.stoneColor.z) o.Set("stoneColor", Floats(&s.stoneColor.x, 3));
            if (s.stoneMoss != d.stoneMoss) o.Set("stoneMoss", s.stoneMoss);
            if (s.stonesSolid) o.Set("stonesSolid", true);
        }
        void SaveStones(Value& o, const StoneSettings& s)
        {
            if (s.stones > 0.0f) o.Set("stones", s.stones);
            if (s.stoneSize != StoneSettings().stoneSize) o.Set("stoneSize", s.stoneSize);
            SaveStoneLook(o, s);
        }
        void LoadStoneLook(const Value& j, StoneSettings& s)
        {
            ReadFloats(j["stoneColor"], &s.stoneColor.x, 3);
            for (float* c : { &s.stoneColor.x, &s.stoneColor.y, &s.stoneColor.z }) *c = std::clamp(*c, 0.0f, 1.0f);
            s.stoneMoss = std::clamp(j["stoneMoss"].AsFloat(s.stoneMoss), 0.0f, 1.0f);
            s.stonesSolid = j["stonesSolid"].AsBool();
        }
        void LoadStones(const Value& j, StoneSettings& s)
        {
            s.stones = std::clamp(j["stones"].AsFloat(s.stones), 0.0f, 1.0f);
            s.stoneSize = std::clamp(j["stoneSize"].AsFloat(s.stoneSize), 0.1f, 6.0f);
            LoadStoneLook(j, s);
        }

        Value RiverToJson(const RiverComponent& r)
        {
            Value o = Value::MakeObject();
            Value points = Value::MakeArray();           // x, z, width of one point after another
            for (const RiverPoint& p : r.points) { points.Push(Value(p.x)); points.Push(Value(p.z)); points.Push(Value(p.width)); }
            o.Set("points", std::move(points));
            for (const auto& field : kRiverFields) o.Set(field.key, r.*field.field);
            o.Set("carve", r.carve).Set("seed", static_cast<double>(r.seed));
            SaveStoneLook(o, r);
            if (r.bed && !r.bed->terrains.empty())
            {
                Value bed = Value::MakeObject();
                bed.Set("course", Hex(r.bed->course));
                Value terrains = Value::MakeArray();
                for (const RiverBed::Dug& d : r.bed->terrains) terrains.Push(DugToJson(d));
                bed.Set("terrains", std::move(terrains));
                o.Set("bed", std::move(bed));
            }
            return o;
        }

        RiverComponent RiverFromJson(const Value& j)
        {
            RiverComponent r;
            const auto number = [](const Value& v, float fallback, float lowest, float highest)
            {
                const float f = v.AsFloat(fallback);
                return std::isfinite(f) ? std::clamp(f, lowest, highest) : fallback;
            };
            const Value& points = j["points"];
            for (size_t i = 0; i + 2 < points.Size() && r.points.size() < 1000; i += 3)
                r.points.push_back({ number(points.At(i), 0.0f, -1e6f, 1e6f), number(points.At(i + 1), 0.0f, -1e6f, 1e6f), number(points.At(i + 2), 1.0f, 0.1f, 10.0f) });
            for (const auto& field : kRiverFields) r.*field.field = number(j[field.key], r.*field.field, field.lowest, field.highest);
            r.carve = j["carve"].AsBool(true);
            LoadStoneLook(j, r);
            r.seed = static_cast<uint32_t>(std::clamp(j["seed"].AsNumber(1.0), 0.0, 4294967295.0));
            if (const Value& b = j["bed"]; b.IsObject())
            {
                auto bed = std::make_shared<RiverBed>();
                bed->course = std::strtoull(b["course"].AsString().c_str(), nullptr, 16);
                const Value& terrains = b["terrains"];
                for (size_t i = 0; i < terrains.Size(); ++i)
                    if (RiverBed::Dug d; DugFromJson(terrains.At(i), d)) bed->terrains.push_back(std::move(d));
                r.bed = std::move(bed);
            }
            return r;
        }

        // ---- water: its look; the shape is one of River / Lake / Sea, the mesh and materials are built from them and the ground
        void SaveWater(ComponentSaveContext&, Entity e, Value& o)
        {
            const WaterComponent& water = e.Get<WaterComponent>();
            Value w = Value::MakeObject();
            w.Set("deep", Floats(&water.deepColor.x, 3)).Set("shallow", Floats(&water.shallowColor.x, 3));
            for (const auto& field : kWaterFields) w.Set(field.key, water.*field.field);
            o.Set("water", std::move(w));
        }

        void LoadWater(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (!j["water"].IsObject()) return;
            const Value& w = j["water"];
            const std::string old = w["kind"].AsString();           // the earlier form: the kind and its numbers in one
            WaterComponent body = TerrainWater::LookNamed(old == "river" ? "River" : old == "lake" ? "Lake" : "Sea");
            ReadFloats(w["deep"], &body.deepColor.x, 3);
            ReadFloats(w["shallow"], &body.shallowColor.x, 3);
            for (const auto& field : kWaterFields)
                if (float v = 0.0f; ReadFloat(w[field.key], v)) body.*field.field = std::clamp(v, field.lowest, field.highest);
            e.Add<WaterComponent>(std::move(body));
            if (old == "sea") e.Add<SeaComponent>(SeaComponent{ std::clamp(w["reach"].AsFloat(), 0.0f, 100000.0f) });
            else if (old == "lake") e.Add<LakeComponent>(LakeComponent{ 0.0f });          // it had no limit
            else if (old == "river")
            {
                RiverComponent river;
                river.width = std::clamp(w["width"].AsFloat(8.0f), 1.0f, 200.0f);
                river.meander = 0.0f;
                river.carve = false;                                // its bed is dug already
                const Value& path = w["path"];                      // x, y, z of one point after another
                const size_t n = path.Size() / 3, every = std::max<size_t>(1, n / 24);
                for (size_t i = 0; i < n; i += every)
                    river.points.push_back({ path.At(i * 3).AsFloat(), path.At(i * 3 + 2).AsFloat(), 1.0f });
                if (n > 1 && (n - 1) % every != 0) river.points.push_back({ path.At(n * 3 - 3).AsFloat(), path.At(n * 3 - 1).AsFloat(), 1.0f });
                e.Add<RiverComponent>(std::move(river));
            }
        }

        void SaveRiver(ComponentSaveContext&, Entity e, Value& o) { o.Set("river", RiverToJson(e.Get<RiverComponent>())); }
        void LoadRiver(ComponentLoadContext&, Entity e, const Value& j) { if (j["river"].IsObject()) e.Add<RiverComponent>(RiverFromJson(j["river"])); }

        // The original dug its bed; the copy digs its own where it is moved to.
        void CopyRiver(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            RiverComponent river = fromScene.Registry().get<RiverComponent>(from);
            river.bed.reset();
            toScene.Registry().emplace_or_replace<RiverComponent>(to, std::move(river));
        }

        void SaveLake(ComponentSaveContext&, Entity e, Value& o)
        {
            Value l = Value::MakeObject();
            l.Set("reach", e.Get<LakeComponent>().reach);
            SaveStones(l, e.Get<LakeComponent>());
            o.Set("lake", std::move(l));
        }

        void LoadLake(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (j["lake"].IsObject()) LoadStones(j["lake"], e.Add<LakeComponent>(LakeComponent{ std::clamp(j["lake"]["reach"].AsFloat(LakeComponent{}.reach), 0.0f, 100000.0f) }));
            else if (j["lake"].AsBool()) e.Add<LakeComponent>(LakeComponent{ 0.0f });     // "lake": true, before it had a reach: no limit
        }

        void SaveSea(ComponentSaveContext&, Entity e, Value& o)
        {
            Value s = Value::MakeObject();
            s.Set("reach", e.Get<SeaComponent>().reach);
            SaveStones(s, e.Get<SeaComponent>());
            o.Set("sea", std::move(s));
        }

        void LoadSea(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (j["sea"].IsObject()) LoadStones(j["sea"], e.Add<SeaComponent>(SeaComponent{ std::clamp(j["sea"]["reach"].AsFloat(), 0.0f, 100000.0f) }));
        }

        void DescribeWaterRipples(ComponentRegistry& registry)
        {
            using R = WaterRipplesComponent;
            Describe<R>(registry, "Water ripples", "waterRipples")
                .Number("strength", &R::strength, "Strength", 0.0, 4.0).Usual(0.0, 4.0)
                .Number("fade", &R::fade, "Fade", 0.5, 20.0).Usual(0.5, 20.0).Unit("%.1f s")
                .Number("rain", &R::rain, "Rain", 0.0, 10.0).Usual(0.0, 10.0).Unit("%.1f drops")
                .Choice("detail", &R::detail, "Detail", { { RippleDetail::Fine, "fine", "Fine: 20 m around" }, { RippleDetail::Normal, "normal", "Normal: 32 m around" }, { RippleDetail::Coarse, "coarse", "Coarse: 64 m around" } });
        }

        void DescribeWaterWaves(ComponentRegistry& registry)
        {
            Describe<WaterWavesComponent>(registry, "Water waves", "waterWaves").Inside(&WaterWavesComponent::settings)
                .Number("height", &WaveSettings::height, "Height", 0.0, 100.0).Step(0.01).Unit("%.2f m").Hint("From trough to crest, of the higher ones.")
                .Number("length", &WaveSettings::length, "Length", 0.5, 1000.0).Step(0.1).Unit("%.1f m").Hint("From one crest to the next, of the longest.")
                .Number("direction", &WaveSettings::direction, "Direction", -360.0, 360.0).Usual(0.0, 360.0).Unit("%.0f deg")
                .Number("spread", &WaveSettings::spread, "Spread", 0.0, 1.0).Usual(0.0, 1.0)
                .Number("choppiness", &WaveSettings::choppiness, "Choppiness", 0.0, 1.0).Usual(0.0, 1.0);
        }

        void DescribeWaterDisturber(ComponentRegistry& registry)
        {
            Describe<WaterDisturberComponent>(registry, "Water disturber", "waterDisturber")
                .Number("radius", &WaterDisturberComponent::radius, "Radius", 0.01f, 100.0).Step(0.01).Unit("%.2f m")
                .Number("strength", &WaterDisturberComponent::strength, "Strength", 0.0, 10.0).Usual(0.0, 10.0);
        }
    }

    void DescribeWater(ComponentRegistry& registry)
    {
        ComponentType* t = &registry.Register<WaterComponent>("Water", "water");
        t->save = SaveWater; t->load = LoadWater;

        t = &registry.Register<RiverComponent>("River", "river");
        t->save = SaveRiver; t->load = LoadRiver; t->copy = CopyRiver;

        t = &registry.Register<LakeComponent>("Lake", "lake");
        t->save = SaveLake; t->load = LoadLake;

        t = &registry.Register<SeaComponent>("Sea", "sea");
        t->save = SaveSea; t->load = LoadSea;

        DescribeWaterRipples(registry);
        DescribeWaterWaves(registry);
        DescribeWaterDisturber(registry);
    }
}
