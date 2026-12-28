#include "dxpch.h"
#include "scene/path/PathJson.h"
#include "scene/ComponentSerialization.h"
#include "scene/terrain/Splatmap.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const EnumName<PathEnd> kEnds[] = { { PathEnd::Again, "again" }, { PathEnd::Back, "back" }, { PathEnd::Stop, "stop" } };
        const EnumName<GroundSide> kSides[] = { { GroundSide::Soft, "soft" }, { GroundSide::Straight, "straight" }, { GroundSide::Ledges, "ledges" } };
        const EnumName<GroundMove> kMoves[] = { { GroundMove::Both, "both" }, { GroundMove::OnlyUp, "up" }, { GroundMove::OnlyDown, "down" } };

        const NumberField<PathFollowerComponent> kFollowerFields[] = {
            { "speed", &PathFollowerComponent::speed, 0.0f, 1000.0f }, { "start", &PathFollowerComponent::start, 0.0f, 1.0e6f },
            { "ease", &PathFollowerComponent::ease, 0.0f, 600.0f }, { "side", &PathFollowerComponent::side, -1000.0f, 1000.0f },
            { "up", &PathFollowerComponent::up, -1000.0f, 1000.0f }, { "turnSpeed", &PathFollowerComponent::turnSpeed, 0.0f, 36000.0f },
            { "yaw", &PathFollowerComponent::yaw, -360.0f, 360.0f }, { "stay", &PathFollowerComponent::stay, 0.0f, 3600.0f } };
        const NumberField<GroundShapeComponent> kShapeFields[] = {
            { "height", &GroundShapeComponent::height, -1000.0f, 1000.0f }, { "sideWidth", &GroundShapeComponent::sideWidth, 0.0f, 1000.0f },
            { "ragged", &GroundShapeComponent::ragged, 0.0f, 1.0f }, { "raggedSize", &GroundShapeComponent::raggedSize, 0.1f, 1000.0f } };
        const NumberField<GroundPaintComponent> kPaintFields[] = {
            { "strength", &GroundPaintComponent::strength, 0.0f, 1.0f }, { "wider", &GroundPaintComponent::wider, -500.0f, 500.0f },
            { "fade", &GroundPaintComponent::fade, 0.0f, 500.0f }, { "ragged", &GroundPaintComponent::ragged, 0.0f, 1.0f },
            { "raggedSize", &GroundPaintComponent::raggedSize, 0.1f, 1000.0f } };

        uint32_t Seed(const Value& j) { return static_cast<uint32_t>(std::clamp(j.AsNumber(1.0), 0.0, 4294967295.0)); }
        void ReadId(ComponentLoadContext& ctx, const Value& j, const char* key, const char* what, Uuid& id)
        {
            if (j.Has(key) && !Uuid::Parse(j[key].AsString(), id)) ctx.Warn(ctx.who + ": " + what + " is not an id, left out");
        }
        std::string Bytes(const std::vector<uint8_t>& v) { return ToBase64(v.data(), v.size()); }
    }

    // ---------------------------------------------------------------- the path
    Value PathJson::ToJson(const PathComponent& path)
    {
        Value o = Value::MakeObject();
        o.Set("width", path.width).Set("closed", path.closed);
        Value points = Value::MakeArray(), corners = Value::MakeArray();
        for (size_t i = 0; i < path.points.size(); ++i)
        {
            const PathPoint& p = path.points[i];
            points.Push(Value(p.at.x)); points.Push(Value(p.at.y)); points.Push(Value(p.at.z)); points.Push(Value(p.width));
            if (p.corner) corners.Push(Value(static_cast<double>(i)));
        }
        o.Set("points", std::move(points));
        if (corners.Size()) o.Set("corners", std::move(corners));
        return o;
    }

    PathComponent PathJson::PathFromJson(ComponentLoadContext& ctx, const Value& j)
    {
        PathComponent path;
        ReadClamped(ctx, j, "path", "width", path.width, 0.0f, PathComponent::kWidest);
        path.closed = j["closed"].AsBool(false);
        const Value& points = j["points"];
        for (size_t i = 0; i + 3 < points.Size() && path.points.size() < PathComponent::kMostPoints; i += 4)
        {
            float v[4];
            bool good = true;
            for (size_t k = 0; k < 4; ++k) good = good && ReadFloat(points.At(i + k), v[k]);
            if (!good) { ctx.Warn(ctx.who + ": a point of the path is not 4 numbers, left out"); continue; }
            path.points.push_back({ { v[0], v[1], v[2] }, std::clamp(v[3], 0.0f, 100.0f), false });
        }
        const Value& corners = j["corners"];
        for (size_t i = 0; i < corners.Size(); ++i)
        {
            const double at = corners.At(i).AsNumber(-1.0);
            if (at >= 0.0 && at < static_cast<double>(path.points.size())) path.points[static_cast<size_t>(at)].corner = true;
        }
        return path;
    }

    // ---------------------------------------------------------------- what goes along it
    Value PathJson::ToJson(const PathFollowerComponent& f)
    {
        Value o = Value::MakeObject();
        if (f.path) o.Set("path", f.path.ToString());
        for (const auto& field : kFollowerFields) o.Set(field.key, f.*field.field);
        o.Set("backwards", f.backwards).Set("atEnd", NameOf(kEnds, f.atEnd)).Set("onGround", f.onGround).Set("turns", f.turns).Set("level", f.level);
        if (f.trigger) o.Set("trigger", f.trigger.ToString());
        return o;
    }

    PathFollowerComponent PathJson::FollowerFromJson(ComponentLoadContext& ctx, const Value& j)
    {
        PathFollowerComponent f;
        ReadId(ctx, j, "path", "the path it follows", f.path);
        ReadId(ctx, j, "trigger", "the trigger it waits for", f.trigger);
        for (const auto& field : kFollowerFields) ReadClamped(ctx, j, "follow path", field.key, f.*field.field, field.lowest, field.highest);
        if (j.Has("atEnd") && !ParseEnum(kEnds, j["atEnd"].AsString(), f.atEnd)) ctx.Warn(ctx.who + ": unknown 'atEnd' of what follows a path, kept the default");
        f.backwards = j["backwards"].AsBool(f.backwards);
        f.onGround = j["onGround"].AsBool(f.onGround);
        f.turns = j["turns"].AsBool(f.turns);
        f.level = j["level"].AsBool(f.level);
        return f;
    }

    // ---------------------------------------------------------------- the shape of the ground
    Value PathJson::ToJson(const GroundShapeComponent& s)
    {
        Value o = Value::MakeObject();
        for (const auto& field : kShapeFields) o.Set(field.key, s.*field.field);
        o.Set("on", s.on).Set("area", s.area).Set("move", NameOf(kMoves, s.move)).Set("side", NameOf(kSides, s.side));
        o.Set("ledges", static_cast<double>(s.ledges)).Set("seed", static_cast<double>(s.seed));
        if (s.record)
        {
            Value terrains = Value::MakeArray();
            for (const GroundRecord::Dug& d : s.record->terrains) terrains.Push(DugToJson(d));
            Value record = Value::MakeObject();
            record.Set("of", s.recordOf.ToString()).Set("course", Hex(s.record->course)).Set("terrains", std::move(terrains));
            o.Set("record", std::move(record));
        }
        return o;
    }

    GroundShapeComponent PathJson::ShapeFromJson(ComponentLoadContext& ctx, const Value& j)
    {
        GroundShapeComponent s;
        for (const auto& field : kShapeFields) ReadClamped(ctx, j, "ground shape", field.key, s.*field.field, field.lowest, field.highest);
        s.on = j["on"].AsBool(true);
        s.area = j["area"].AsBool(false);
        if (j.Has("move") && !ParseEnum(kMoves, j["move"].AsString(), s.move)) ctx.Warn(ctx.who + ": unknown 'move' of the ground shape, kept the default");
        if (j.Has("side") && !ParseEnum(kSides, j["side"].AsString(), s.side)) ctx.Warn(ctx.who + ": unknown 'side' of the ground shape, kept the default");
        s.ledges = std::clamp(static_cast<int>(j["ledges"].AsNumber(s.ledges)), 1, 20);
        s.seed = Seed(j["seed"]);
        if (const Value& r = j["record"]; r.IsObject() && Uuid::Parse(r["of"].AsString(), s.recordOf))
        {
            auto record = std::make_shared<GroundRecord>();
            record->course = std::strtoull(r["course"].AsString().c_str(), nullptr, 16);
            for (size_t i = 0; i < r["terrains"].Size(); ++i)
                if (GroundRecord::Dug d; DugFromJson(r["terrains"].At(i), d)) record->terrains.push_back(std::move(d));
            s.record = std::move(record);
        }
        return s;
    }

    // ---------------------------------------------------------------- the paint on it
    Value PathJson::ToJson(const GroundPaintComponent& p)
    {
        Value o = Value::MakeObject();
        for (const auto& field : kPaintFields) o.Set(field.key, p.*field.field);
        o.Set("on", p.on).Set("area", p.area).Set("layer", static_cast<double>(p.layer)).Set("seed", static_cast<double>(p.seed));
        if (p.record)
        {
            Value terrains = Value::MakeArray();
            for (const GroundPaintRecord::Painted& t : p.record->terrains)
            {
                Value one = Value::MakeObject();
                one.Set("terrain", Hex(t.terrain)).Set("layer", static_cast<double>(t.layer));
                one.Set("samples", ToBase64(t.samples.data(), t.samples.size() * sizeof(uint32_t))).Set("cover", Bytes(t.cover));
                if (!t.was.empty()) one.Set("was", Bytes(t.was));
                terrains.Push(std::move(one));
            }
            Value record = Value::MakeObject();
            record.Set("of", p.recordOf.ToString()).Set("madeFor", Hex(p.record->madeFor)).Set("terrains", std::move(terrains));
            o.Set("record", std::move(record));
        }
        return o;
    }

    GroundPaintComponent PathJson::PaintFromJson(ComponentLoadContext& ctx, const Value& j)
    {
        GroundPaintComponent p;
        for (const auto& field : kPaintFields) ReadClamped(ctx, j, "ground paint", field.key, p.*field.field, field.lowest, field.highest);
        p.on = j["on"].AsBool(true);
        p.area = j["area"].AsBool(false);
        p.layer = std::clamp(static_cast<int>(j["layer"].AsNumber(p.layer)), 0, static_cast<int>(Splatmap::kLayers) - 1);
        p.seed = Seed(j["seed"]);
        if (const Value& r = j["record"]; r.IsObject() && Uuid::Parse(r["of"].AsString(), p.recordOf))
        {
            auto record = std::make_shared<GroundPaintRecord>();
            record->madeFor = std::strtoull(r["madeFor"].AsString().c_str(), nullptr, 16);
            for (size_t i = 0; i < r["terrains"].Size(); ++i)
            {
                const Value& t = r["terrains"].At(i);
                GroundPaintRecord::Painted one;
                one.terrain = std::strtoull(t["terrain"].AsString().c_str(), nullptr, 16);
                one.layer = static_cast<uint32_t>(std::clamp(t["layer"].AsNumber(0.0), 0.0, static_cast<double>(Splatmap::kLayers - 1)));
                one.samples = FromBase64<uint32_t>(t["samples"].AsString());
                one.cover = FromBase64<uint8_t>(t["cover"].AsString());
                one.was = FromBase64<uint8_t>(t["was"].AsString());
                if (one.samples.size() == one.cover.size() && (one.was.empty() || one.was.size() == one.samples.size() * Splatmap::kLayers)) record->terrains.push_back(std::move(one));
            }
            p.record = std::move(record);
        }
        return p;
    }
}
