#include "dxpch.h"
#include "FoliageAsset.h"
#include "scene/ComponentSerialization.h"
#include "scene/SceneSerializer.h"
#include "serialization/Json.h"
#include <memory>

namespace DXEngine::FoliageAsset
{
    using Json::Value;
    using namespace SceneJson;

    Value TypeToJson(ComponentSaveContext& ctx, const FoliageType& t)
    {
        const FoliageRule& r = t.rule;
        Value rule = Value::MakeObject();
        rule.Set("spacing", r.spacing).Set("minScale", r.minScale).Set("maxScale", r.maxScale).Set("maxSlope", r.maxSlope)
            .Set("lean", r.lean).Set("underWater", r.underWater);
        if (r.useMinHeight) rule.Set("minHeight", r.minHeight);
        if (r.useMaxHeight) rule.Set("maxHeight", r.maxHeight);
        if (r.layer >= 0) rule.Set("layer", static_cast<double>(r.layer));
        rule.Set("viewDistance", r.viewDistance).Set("castsShadows", r.castsShadows);
        Value o = Value::MakeObject();
        o.Set("name", t.name).Set("shape", t.shape);
        if (!t.model.empty()) o.Set("model", t.model);
        o.Set("rule", std::move(rule));
        if (AnyMaterial(t.materials)) o.Set("materials", MaterialListToJson(ctx, t.materials));    // only when it has any: older files read the same
        return o;
    }

    void ReadRule(const Value& j, FoliageRule& r)
    {
        r.spacing = j["spacing"].AsFloat(r.spacing);
        r.minScale = j["minScale"].AsFloat(r.minScale);             r.maxScale = j["maxScale"].AsFloat(r.maxScale);
        r.maxSlope = j["maxSlope"].AsFloat(r.maxSlope);             r.lean = j["lean"].AsFloat(r.lean);
        r.underWater = j["underWater"].AsBool(r.underWater);
        r.useMinHeight = j.Has("minHeight");                        r.minHeight = j["minHeight"].AsFloat(r.minHeight);
        r.useMaxHeight = j.Has("maxHeight");                        r.maxHeight = j["maxHeight"].AsFloat(r.maxHeight);
        r.layer = j["layer"].AsInt(r.layer);
        r.viewDistance = j["viewDistance"].AsFloat(r.viewDistance);
        r.castsShadows = j["castsShadows"].AsBool(r.castsShadows);
        r.Sanitize();
    }

    FoliageType TypeFromJson(ComponentLoadContext& ctx, const Value& j)
    {
        const std::string shape = j["shape"].AsString();
        if (!shape.empty() && !FoliageTypes::IsShape(shape)) ctx.Warn(ctx.who + ": the foliage shape '" + shape + "' is not one, a bush is drawn");
        FoliageType t = FoliageTypes::Builtin(shape);        // the shape's own rule is what a missing key keeps
        if (j["name"].IsString()) t.name = j["name"].AsString();
        t.model = j["model"].AsString();
        ReadRule(j["rule"], t.rule);
        t.materials = MaterialListFromJson(ctx, j["materials"], "the model's");
        return t;
    }

    Written ToText(const FoliageType& type, IAssetBridge& bridge)
    {
        Written out;
        ComponentSaveContext ctx(bridge, out.warnings);
        ctx.who = "foliage '" + type.name + "'";
        const Value t = TypeToJson(ctx, type);
        const Value materials = SceneSerializer::MaterialTableToJson(ctx);     // after the type: it fills the table
        Value doc = Value::MakeObject();
        doc.Set("format", kFormat).Set("version", kVersion).Set("type", t);
        if (materials.Size() > 0) doc.Set("materials", materials);
        out.text = doc.Dump(2) + "\n";
        return out;
    }

    Read FromText(const std::string& text, IAssetBridge& bridge, const std::string& fileName)
    {
        Read in;
        const Json::ParseResult parsed = Json::Parse(text);
        const std::string what = fileName.empty() ? std::string("the foliage asset") : "'" + fileName + "'";
        if (!parsed.ok) { in.error = what + " is not valid: " + parsed.error; return in; }
        const Value& root = parsed.value;
        if (!root.IsObject() || root["format"].AsString() != kFormat) { in.error = what + " is not a foliage asset"; return in; }
        const int version = root["version"].AsInt(0);
        if (version < 1 || version > kVersion)
        {
            in.error = what + (version < 1 ? std::string(" has no valid version") : " was made by a newer version of the engine");
            return in;
        }
        if (!root["type"].IsObject()) { in.error = what + " has no type"; return in; }

        ComponentLoadContext ctx(bridge, in.warnings);
        ctx.who = what;
        SceneSerializer::MaterialTableFromJson(root["materials"], ctx);
        in.type = TypeFromJson(ctx, root["type"]);
        in.ok = true;
        return in;
    }

    namespace
    {
        // What one file gave, kept for the rest of the load.
        struct Resolved
        {
            FoliageType type;
            bool found = false;           // false: the file was missing or not a foliage asset, 'type' is the stand-in
        };
    }

    FoliageType Resolve(ComponentLoadContext& ctx, const std::string& name, const std::string& fallbackName)
    {
        std::shared_ptr<const void>& cached = ctx.assets[std::string(kExtension) + ":" + name];
        if (!cached)
        {
            auto resolved = std::make_shared<Resolved>();
            std::string text;
            if (!ctx.bridge.ReadProjectFile(name, text))
                ctx.Warn(ctx.who + ": the foliage asset '" + name + "' was not found, a bush stands in for it");
            else if (Read read = FromText(text, ctx.bridge, name); !read.ok)
                ctx.Warn(ctx.who + ": " + read.error + ", a bush stands in for it");
            else
            {
                for (const std::string& w : read.warnings) ctx.Warn(ctx.who + ": " + w);
                resolved->type = std::move(read.type);
                resolved->found = true;
            }
            if (!resolved->found) resolved->type = FoliageTypes::Builtin("bush");
            resolved->type.asset = name;
            cached = std::move(resolved);
        }
        const Resolved& resolved = *static_cast<const Resolved*>(cached.get());
        FoliageType type = resolved.type;                    // a copy that shares the asset's materials with every other user
        if (!resolved.found && !fallbackName.empty()) type.name = fallbackName;   // the stand-in keeps the name the scene knew it by
        return type;
    }
}
