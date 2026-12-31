#include "dxpch.h"
#include "ScatterJson.h"
#include "assets/model/ModelAsset.h"
#include "scene/ComponentSerialization.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockAsset.h"
#include "scene/scatter/ScatterSystem.h"
#include <algorithm>
#include <cstdlib>

namespace DXEngine::ScatterJson
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const EnumName<ScatterItem::On> kOn[] = { { ScatterItem::On::Anything, "anything" }, { ScatterItem::On::Terrain, "terrain" }, { ScatterItem::On::Models, "models" } };

        const EnumName<ScatterItem::Solid> kSolid[] = { { ScatterItem::Solid::No, "no" }, { ScatterItem::Solid::Trunk, "trunk" }, { ScatterItem::Solid::Hull, "hull" },
            { ScatterItem::Solid::Exact, "exact" } };

        const NumberField<ScatterItem> kFields[] = {
            { "spacing", &ScatterItem::spacing, 0.1f, 1000.0f }, { "density", &ScatterItem::density, 0.0f, 1.0f },
            { "minScale", &ScatterItem::minScale, 0.01f, 100.0f }, { "maxScale", &ScatterItem::maxScale, 0.01f, 100.0f },
            { "turn", &ScatterItem::turn, 0.0f, 1.0f }, { "lean", &ScatterItem::lean, 0.0f, 1.0f }, { "sink", &ScatterItem::sink, -100.0f, 100.0f },
            { "viewDistance", &ScatterItem::viewDistance, 1.0f, 10000.0f } };

        // Edits are many: each is an array, [number, item, what, surface, id, from x y z] and, unless it is a removal, [on, variant, at x y z,
        // turn x y z w, scale x y z]. The id has 64 bits, more than a number in a file keeps: it is written as an entity's id is.
        Value EditToJson(const ScatterEdit& e)
        {
            Value v = Value::MakeArray();
            v.Reserve(e.removed ? 8 : 20);
            v.Push(e.number); v.Push(e.item); v.Push(e.removed ? "removed" : e.added ? "added" : "changed");
            v.Push(e.surface.ToString()); v.Push(Uuid{ e.id }.ToString());
            for (const float f : { e.from.x, e.from.y, e.from.z }) v.Push(f);
            if (e.removed) return v;
            v.Push(e.on.ToString()); v.Push(e.variant);
            for (const float f : { e.at.x, e.at.y, e.at.z, e.turn.x, e.turn.y, e.turn.z, e.turn.w, e.scale.x, e.scale.y, e.scale.z }) v.Push(f);
            return v;
        }
        uint32_t Whole(const Value& v, uint32_t fallback);
        bool EditFromJson(const Value& v, ScatterEdit& e)
        {
            if (v.Size() < 8) return false;
            e.number = Whole(v.At(0), 0);
            e.item = Whole(v.At(1), 0);
            const std::string what = v.At(2).AsString();
            e.removed = what == "removed";
            e.added = what == "added";
            Uuid id;
            if (!(e.removed || e.added || what == "changed") || !Uuid::Parse(v.At(3).AsString(), e.surface) || !Uuid::Parse(v.At(4).AsString(), id)) return false;
            e.id = id.value;
            const auto read = [&](size_t first, std::initializer_list<float*> to)
            {
                for (float* f : to) { if (!v.At(first).IsNumber()) return false; *f = v.At(first++).AsFloat(0.0f); }
                return true;
            };
            if (!read(5, { &e.from.x, &e.from.y, &e.from.z })) return false;
            if (e.removed) return true;
            if (v.Size() < 20 || !Uuid::Parse(v.At(8).AsString(), e.on)) return false;
            e.variant = Whole(v.At(9), 0);
            return read(10, { &e.at.x, &e.at.y, &e.at.z, &e.turn.x, &e.turn.y, &e.turn.z, &e.turn.w, &e.scale.x, &e.scale.y, &e.scale.z });
        }

        // A mask: { item, surface, flat, cell, tiles: ScatterMask::Pack as base64 }.
        Value MaskToJson(const ScatterMask& m)
        {
            const std::vector<uint32_t> tiles = m.Pack();
            Value o = Value::MakeObject();
            o.Set("item", m.item).Set("surface", m.surface.ToString()).Set("flat", m.Flat()).Set("cell", Floats(&m.Cell().x, 3));
            o.Set("tiles", ToBase64(tiles.data(), tiles.size() * sizeof(uint32_t)));
            return o;
        }
        // What can be read is kept; 'broken' counts the masks something was missing from.
        bool MaskFromJson(const Value& j, ScatterMask& out, size_t& broken)
        {
            Uuid surface;
            DirectX::XMFLOAT3 cell{};
            if (!Uuid::Parse(j["surface"].AsString(), surface) || !ReadFloats(j["cell"], &cell.x, 3)) return false;
            out = ScatterMask(Whole(j["item"], 0), surface, j["flat"].AsBool(true), cell);
            if (!out.Valid()) return false;
            if (!out.Unpack(FromBase64<uint32_t>(j["tiles"].AsString()))) ++broken;
            return true;
        }

        // What was planted: { item, surface, things: ScatterPlanted::Pack as base64 }, or in an undo step only which version of it: { ..., kept }.
        Value PlantedToJson(const ComponentSaveContext& ctx, const ScatterPlanted& p)
        {
            Value o = Value::MakeObject();
            o.Set("item", p.item).Set("surface", p.surface.ToString());
            if (ctx.snapshot) { o.Set("kept", static_cast<double>(p.Keep())); return o; }
            const std::vector<uint32_t> things = p.Pack();
            o.Set("things", ToBase64(things.data(), things.size() * sizeof(uint32_t)));
            return o;
        }
        bool PlantedFromJson(const Value& j, ScatterPlanted& out)
        {
            Uuid surface;
            if (!Uuid::Parse(j["surface"].AsString(), surface)) return false;
            const uint32_t item = Whole(j["item"], 0);
            bool whole;
            if (j.Has("kept")) whole = ScatterPlanted::Kept(static_cast<uint64_t>(std::max(j["kept"].AsNumber(0.0), 0.0)), out);
            else whole = out.Unpack(FromBase64<uint32_t>(j["things"].AsString()));
            out.item = item;
            out.surface = surface;
            return whole;
        }

        // (32 bits do not all fit an int)
        uint32_t Whole(const Value& v, uint32_t fallback)
        {
            const double n = v.AsNumber(-1.0);
            return n >= 0.0 && n <= 4294967295.0 ? static_cast<uint32_t>(n) : fallback;
        }
    }

    Value ItemToJson(ComponentSaveContext& ctx, const ScatterItem& item)
    {
        Value i = Value::MakeObject();
        i.Set("id", item.id).Set("name", item.name);
        if (!item.enabled) i.Set("off", true);
        if (item.on != ScatterItem::On::Anything) i.Set("on", NameOf(kOn, item.on));
        for (const auto& f : kFields) i.Set(f.key, item.*f.field);
        i.Set("castsShadows", item.castsShadows);
        if (!item.impostor) i.Set("farPictures", false);
        if (item.impostorFrom > 0.0f) i.Set("farPicturesFrom", item.impostorFrom);
        if (item.solid != ScatterItem::Solid::No) i.Set("solid", NameOf(kSolid, item.solid));
        if (item.trunkWidth > 0.0f) i.Set("trunkWidth", item.trunkWidth);
        if (item.trunkHeight > 0.0f) i.Set("trunkHeight", item.trunkHeight);
        if (!item.layer.empty()) i.Set("layer", item.layer);
        Value variants = Value::MakeArray();
        for (const ScatterVariant& v : item.variants)
        {
            Value o = Value::MakeObject();
            o.Set("shape", v.shape);
            if (v.object) o.Set("object", v.object.ToString());
            else if (!v.model.empty()) o.Set("model", v.model);
            o.Set("weight", v.weight);
            if (AnyMaterial(v.materials)) o.Set("materials", MaterialListToJson(ctx, v.materials));
            variants.Push(std::move(o));
        }
        i.Set("variants", std::move(variants));
        Value rules = Value::MakeArray();
        for (const ScatterRule& r : item.rules)
        {
            if (!r.type) continue;
            Value o = Value::MakeObject();
            o.Set("type", r.type->key);
            if (!r.on) o.Set("off", true);
            for (size_t k = 0; k < r.type->fields.size() && k < r.values.size(); ++k)
                if (r.type->fields[k].kind == ScatterRuleField::Kind::Check) o.Set(r.type->fields[k].key, r.values[k] > 0.5f);
                else o.Set(r.type->fields[k].key, r.values[k]);
            if (r.type->readsObjects)
            {
                Value objects = Value::MakeArray();
                for (const Uuid id : r.objects) objects.Push(id.ToString());
                o.Set("objects", std::move(objects));
            }
            if (r.type->readsItems)
            {
                Value others = Value::MakeArray();
                for (const uint32_t id : r.items) others.Push(id);
                o.Set("items", std::move(others));
            }
            rules.Push(std::move(o));
        }
        i.Set("rules", std::move(rules));
        return i;
    }

    ScatterItem ItemFromJson(ComponentLoadContext& ctx, const Value& i)
    {
        ScatterItem item;
        item.id = Whole(i["id"], 0);
        if (i["name"].IsString()) item.name = i["name"].AsString();
        item.enabled = !i["off"].AsBool(false);
        if (i.Has("on") && !ParseEnum(kOn, i["on"].AsString(), item.on)) ctx.Warn(ctx.who + ": '" + item.name + "' stands on '" + i["on"].AsString() + "', which is nothing known: used anything");
        for (const auto& f : kFields) ReadClamped(ctx, i, "scatter", f.key, item.*f.field, f.lowest, f.highest);
        item.castsShadows = i["castsShadows"].AsBool(true);
        item.impostor = i["farPictures"].AsBool(true);
        item.impostorFrom = i["farPicturesFrom"].AsFloat(0.0f);
        if (i.Has("solid") && !ParseEnum(kSolid, i["solid"].AsString(), item.solid)) ctx.Warn(ctx.who + ": '" + item.name + "' is solid as '" + i["solid"].AsString() + "', which is nothing known: it is not solid");
        ReadClamped(ctx, i, "scatter", "trunkWidth", item.trunkWidth, 0.0f, 100.0f);
        ReadClamped(ctx, i, "scatter", "trunkHeight", item.trunkHeight, 0.0f, 1000.0f);
        item.layer = i["layer"].AsString();
        item.variants.clear();
        for (size_t k = 0; k < i["variants"].Size(); ++k)
        {
            const Value& v = i["variants"].At(k);
            ScatterVariant variant;
            if (v["shape"].IsString()) variant.shape = v["shape"].AsString();
            variant.model = v["model"].AsString();
            if (v.Has("object") && !Uuid::Parse(v["object"].AsString(), variant.object)) ctx.Warn(ctx.who + ": the object a variant of '" + item.name + "' is drawn as is not an id, it was left out");
            variant.weight = v["weight"].AsFloat(1.0f);
            variant.materials = MaterialListFromJson(ctx, v["materials"], "the model's");
            item.variants.push_back(std::move(variant));
        }
        for (size_t k = 0; k < i["rules"].Size(); ++k)
        {
            const Value& r = i["rules"].At(k);
            const ScatterRuleType* type = ScatterRules::Find(r["type"].AsString());
            if (!type) { ctx.Warn(ctx.who + ": '" + item.name + "' has a rule of the unknown kind '" + r["type"].AsString() + "', it was left out"); continue; }
            ScatterRule rule(*type);
            rule.on = !r["off"].AsBool(false);
            for (size_t f = 0; f < type->fields.size(); ++f)
            {
                const Value& v = r[type->fields[f].key];
                rule.values[f] = v.IsBool() ? (v.AsBool() ? 1.0f : 0.0f) : v.AsFloat(rule.values[f]);
            }
            for (size_t n2 = 0; type->readsObjects && n2 < r["objects"].Size(); ++n2)
                if (Uuid id; Uuid::Parse(r["objects"].At(n2).AsString(), id)) rule.objects.push_back(id);
                else ctx.Warn(ctx.who + ": an object of '" + item.name + "'s rule '" + type->name + "' is not an id, it was left out");
            for (size_t n2 = 0; type->readsItems && n2 < r["items"].Size(); ++n2) rule.items.push_back(Whole(r["items"].At(n2), 0));
            item.rules.push_back(std::move(rule));
        }
        return item;
    }

    Value ToJson(ComponentSaveContext& ctx, const ScatterComponent& s)
    {
        Value surfaces = Value::MakeArray();
        for (const Uuid id : s.surfaces) surfaces.Push(id.ToString());
        Value items = Value::MakeArray();
        for (const ScatterItem& item : s.items) items.Push(ItemToJson(ctx, item));
        Value o = Value::MakeObject();
        o.Set("seed", s.seed).Set("surfaces", std::move(surfaces));
        o.Set("useArea", s.useArea).Set("area", Floats(&s.area.x, 2));
        o.Set("nextItem", s.nextItem).Set("items", std::move(items));
        if (!s.edits.empty())
        {
            Value edits = Value::MakeArray();
            edits.Reserve(s.edits.size());
            for (const ScatterEdit& e : s.edits) edits.Push(EditToJson(e));
            o.Set("edits", std::move(edits));
        }
        if (s.nextEdit > 1) o.Set("nextEdit", s.nextEdit);
        if (!s.masks.empty())
        {
            Value masks = Value::MakeArray();
            for (const ScatterMask& m : s.masks) if (!m.Empty()) masks.Push(MaskToJson(m));
            o.Set("painted", std::move(masks));
        }
        if (!s.planted.empty())
        {
            Value planted = Value::MakeArray();
            for (const ScatterPlanted& p : s.planted) if (!p.Empty()) planted.Push(PlantedToJson(ctx, p));
            o.Set("planted", std::move(planted));
        }
        return o;
    }

    ScatterComponent FromJson(ComponentLoadContext& ctx, const Value& j)
    {
        ScatterComponent s;
        s.seed = Whole(j["seed"], 1);
        s.nextItem = std::max(Whole(j["nextItem"], 1), 1u);
        for (size_t i = 0; i < j["surfaces"].Size(); ++i)
        {
            Uuid id;
            if (Uuid::Parse(j["surfaces"].At(i).AsString(), id)) s.surfaces.push_back(id);
            else ctx.Warn(ctx.who + ": a surface of the scatter is not an id, it was left out");
        }
        s.useArea = j["useArea"].AsBool(false);
        if (j.Has("area") && !ReadFloats(j["area"], &s.area.x, 2)) ctx.Warn(ctx.who + ": the scatter's area is not 2 numbers, kept the default");
        for (size_t n = 0; n < j["items"].Size(); ++n)
        {
            if (s.items.size() == ScatterComponent::kMaxItems) { ctx.Warn(ctx.who + ": more items than a scatter can have, the rest were dropped"); break; }
            s.items.push_back(ItemFromJson(ctx, j["items"].At(n)));
        }
        s.nextEdit = std::max(Whole(j["nextEdit"], 1), 1u);
        size_t broken = 0;
        for (size_t n = 0; n < j["edits"].Size(); ++n)
        {
            ScatterEdit e;
            if (EditFromJson(j["edits"].At(n), e)) s.edits.push_back(e);
            else ++broken;
        }
        if (broken) ctx.Warn(ctx.who + ": " + std::to_string(broken) + " change(s) made by hand in the scatter could not be read, they were left out");
        broken = 0;
        for (size_t n = 0; n < j["painted"].Size(); ++n)
        {
            ScatterMask mask;
            if (MaskFromJson(j["painted"].At(n), mask, broken)) s.masks.push_back(std::move(mask));
            else ++broken;
        }
        if (broken) ctx.Warn(ctx.who + ": " + std::to_string(broken) + " part(s) of what was painted for the scatter could not be read, they were left out");
        broken = 0;
        for (size_t n = 0; n < j["planted"].Size(); ++n)
        {
            ScatterPlanted planted;
            broken += !PlantedFromJson(j["planted"].At(n), planted);
            s.planted.push_back(std::move(planted));
        }
        if (broken) ctx.Warn(ctx.who + ": some of what was planted in " + std::to_string(broken) + " part(s) of the scatter could not be read, it was left out");
        s.Sanitize();
        return s;
    }

    void LoadModels(ComponentLoadContext& ctx, ScatterComponent& s)
    {
        for (ScatterItem& item : s.items)
            for (ScatterVariant& v : item.variants)
            {
                if (v.model.empty()) continue;
                if (ctx.snapshot) v.loaded = ScatterSystem::KeptModel(v.model, v.shape);        // an undo: the one it had
                const auto dress = [&] { DressStandIns(v.materials, [&](size_t i) { return i < v.loaded->materials.size() ? v.loaded->materials[i] : nullptr; }); };
                if (v.loaded) { dress(); continue; }
                std::string error;
                v.unfit = false;
                if (RockAsset::IsRockFile(v.model))
                {
                    v.loaded = RockAsset::ResolveFoliageModel(ctx, v.model, error);
                    std::string text;
                    v.unfit = !v.loaded && ctx.bridge.ReadProjectFile(v.model, text);
                }
                else if (const std::shared_ptr<ModelAsset> asset = ctx.ResolveModel(v.model))
                {
                    v.loaded = FoliageModelFrom(*asset, v.shape);
                    v.unfit = !v.loaded;
                }
                if (v.loaded) dress();
                else ctx.Missing(ctx.who + ": " + (error.empty() ? "the model '" + v.model + "' could not be scattered" : error) + ", the built-in " + v.shape + " is used");
            }
    }
}
