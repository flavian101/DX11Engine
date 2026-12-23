#include "dxpch.h"
#include "ScatterPreset.h"
#include "ScatterJson.h"
#include "scene/ComponentSerialization.h"
#include "scene/SceneSerializer.h"
#include "serialization/Json.h"
#include <algorithm>
#include <map>

namespace DXEngine::ScatterPreset
{
    using Json::Value;

    Written ToText(const ScatterComponent& s, IAssetBridge& bridge)
    {
        Written out;
        std::vector<ScatterItem> items = s.items;
        const auto name = [](const ScatterItem& i) { return "'" + (i.name.empty() ? std::string("(no name)") : i.name) + "'"; };
        std::erase_if(items, [&](ScatterItem& i)
        {
            const size_t had = i.variants.size();
            std::erase_if(i.variants, [](const ScatterVariant& v) { return static_cast<bool>(v.object); });
            if (i.variants.empty()) { out.leftOut.push_back(name(i) + ": it is an object of this scene"); return true; }
            if (i.variants.size() != had) out.leftOut.push_back("the variants of " + name(i) + " that are objects of this scene");
            return false;
        });
        for (ScatterItem& i : items)
            for (ScatterRule& r : i.rules)
            {
                if (!r.objects.empty()) { r.objects.clear(); out.leftOut.push_back("the objects of " + name(i) + "'s rule '" + r.type->name + "'"); }
                if (std::erase_if(r.items, [&](uint32_t id) { return std::none_of(items.begin(), items.end(), [id](const ScatterItem& o) { return o.id == id; }); }))
                    out.leftOut.push_back("an item that " + name(i) + "'s rule '" + r.type->name + "' names");
            }
        out.items = items.size();
        Value list = Value::MakeArray();
        ComponentSaveContext ctx(bridge, out.warnings);
        ctx.who = "the scatter preset";
        for (const ScatterItem& i : items) list.Push(ScatterJson::ItemToJson(ctx, i));
        const Value materials = SceneSerializer::MaterialTableToJson(ctx);     // after the items: they fill the table
        Value doc = Value::MakeObject();
        doc.Set("format", kFormat).Set("version", kVersion).Set("items", std::move(list));
        if (materials.Size() > 0) doc.Set("materials", materials);
        out.text = doc.Dump(2) + "\n";
        return out;
    }

    Read FromText(IAssetBridge& bridge, const std::string& text, const std::string& fileName)
    {
        Read in;
        const std::string what = fileName.empty() ? std::string("the scatter preset") : "'" + fileName + "'";
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok) { in.error = what + " is not valid: " + parsed.error; return in; }
        const Value& root = parsed.value;
        if (!root.IsObject() || root["format"].AsString() != kFormat) { in.error = what + " is not a scatter preset"; return in; }
        const int version = root["version"].AsInt(0);
        if (version < 1 || version > kVersion)
        {
            in.error = what + (version < 1 ? std::string(" has no valid version") : " was made by a newer version of the engine");
            return in;
        }
        if (!root["items"].IsArray() || root["items"].Size() == 0) { in.error = what + " has no items"; return in; }

        ComponentLoadContext ctx(bridge, in.warnings);
        ctx.who = what;
        SceneSerializer::MaterialTableFromJson(root["materials"], ctx);
        ScatterComponent s;
        for (size_t n = 0; n < root["items"].Size() && n < ScatterComponent::kMaxItems; ++n) s.items.push_back(ScatterJson::ItemFromJson(ctx, root["items"].At(n)));
        if (root["items"].Size() > ScatterComponent::kMaxItems) ctx.Warn(what + ": more items than a scatter can have, the rest were dropped");
        for (ScatterItem& i : s.items)
        {
            for (ScatterVariant& v : i.variants) v.object = {};
            for (ScatterRule& r : i.rules) r.objects.clear();
        }
        s.Sanitize();
        ScatterJson::LoadModels(ctx, s);
        in.items = std::move(s.items);
        in.ok = true;
        return in;
    }

    Read Load(IAssetBridge& bridge, const std::string& name)
    {
        std::string text;
        if (bridge.ReadProjectFile(name, text)) return FromText(bridge, text, name);
        Read none;
        none.error = "the scatter preset '" + name + "' was not found";
        return none;
    }

    size_t Use(ScatterComponent& s, const std::vector<ScatterItem>& items, bool replace)
    {
        if (replace) while (!s.items.empty()) s.RemoveItem(s.items.size() - 1);
        const size_t first = s.items.size();
        std::map<uint32_t, uint32_t> ids;                // the file's -> the Scatter's
        for (const ScatterItem& i : items)
        {
            ScatterItem* added = s.AddItem(i);
            if (added) for (ScatterVariant& v : added->variants) v.materials = SceneJson::OwnOverrides(v.materials);       // (edited apart from the others)
            if (!added) break;
            ids[i.id] = added->id;
        }
        for (size_t n = first; n < s.items.size(); ++n)
            for (ScatterRule& r : s.items[n].rules)
            {
                std::vector<uint32_t> now;
                for (const uint32_t id : r.items) if (const auto it = ids.find(id); it != ids.end()) now.push_back(it->second);
                r.items = std::move(now);
            }
        return s.items.size() - first;
    }
}
