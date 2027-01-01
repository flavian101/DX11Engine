#include "dxpch.h"
#include "ComponentSerialization.h"
#include "scene/SceneParts.h"
#include "scene/material/MaterialLibrary.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "resources/material/Material.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        // The scene's material table is made anew with every save, and does not count what is only kept: the values themselves are kept.
        // "same" is a name for them: what shared a material shares it again (MaterialListFromJson). It is the first user's id and the place in
        // the table, so that it is no other material's in a later session either.
        void ByValue(ComponentLoadContext& ctx, Entity entity, Json::Value& v)
        {
            if (v.IsArray()) { for (size_t i = 0; i < v.Size(); ++i) ByValue(ctx, entity, *v.Element(i)); return; }
            if (!v.IsObject()) return;
            for (const std::string& key : v.Keys())
            {
                Json::Value& inside = *v.Find(key);
                if (key != "materials" || !inside.IsArray()) { ByValue(ctx, entity, inside); continue; }
                for (size_t i = 0; i < inside.Size(); ++i)
                {
                    const Json::Value index = inside.At(i)["material"];
                    if (!index.IsNumber() || index.AsInt(-1) < 0) continue;
                    const Json::Value* values = ctx.materialValues(index.AsInt());
                    if (!values || !values->IsObject()) continue;
                    std::string& name = ctx.sameNames[index.AsInt()];
                    if (name.empty()) name = entity.GetScene()->GetUuid(entity).ToString() + "/" + std::to_string(index.AsInt());
                    inside.Element(i)->Set("material", *values).Set("same", name);
                }
            }
        }
    }

    std::string ComponentSaveContext::NameMaterial(const Material& material)
    {
        if (material.GetFile().empty())
        {
            if (!numbers) return bridge.NameMaterial(material);
            const auto [it, isNew] = m_MaterialNames.try_emplace(&material);
            if (isNew) it->second = bridge.NameMaterial(material);
            return it->second;
        }
        fileMaterials.emplace(material.GetFile(), &material);
        return material.GetFile();
    }

    std::string ComponentSaveContext::NameMesh(const Mesh& mesh)
    {
        if (!numbers) return bridge.NameMesh(mesh);
        const auto [it, isNew] = m_MeshNames.try_emplace(&mesh);
        if (isNew) it->second = bridge.NameMesh(mesh);
        return it->second;
    }

    ComponentMark::Number ComponentMark::Sum() const
    {
        // Two sums of 64 bits that go through the bytes in different ways (FNV-1a's step, eight at a time, each mixed well): that two different entities
        // have the same ones does not happen by chance.
        const auto mixed = [](uint64_t v) { v ^= v >> 32; v *= 0xd6e8feb86659fd93ull; v ^= v >> 32; v *= 0xd6e8feb86659fd93ull; return v ^ v >> 32; };
        Number n{ 0xcbf29ce484222325ull, 0x9e3779b97f4a7c15ull ^ m_Bytes.size() };
        for (size_t i = 0; i < m_Bytes.size(); i += 8)
        {
            uint64_t eight = 0;
            std::memcpy(&eight, m_Bytes.data() + i, std::min<size_t>(8, m_Bytes.size() - i));
            n.a = (n.a ^ mixed(eight)) * 0x100000001b3ull;
            n.b = mixed(n.b + eight) + 0x9e3779b97f4a7c15ull;
        }
        n.a = mixed(n.a) | 1;                            // (never 0, 0)
        return n;
    }

    int ComponentSaveContext::InlineMaterial(const std::shared_ptr<Material>& m)
    {
        const auto it = inlineIndex.find(m.get());
        if (it != inlineIndex.end()) return it->second;
        const int index = numbers ? numbers->Of(m) : static_cast<int>(inlineMaterials.size());
        inlineMaterials.push_back(m);
        inlineIndex.emplace(m.get(), index);
        return index;
    }

    std::shared_ptr<Material> ComponentLoadContext::ResolveMaterial(const std::string& name)
    {
        return Cached(m_Materials, name, [&](const std::string& n) -> std::shared_ptr<Material>
        {
            if (!MaterialLibrary::IsFile(n)) return bridge.ResolveMaterial(n);
            if (const auto known = fileMaterials.find(n); known != fileMaterials.end()) return known->second;
            std::string why;
            const std::shared_ptr<Material> m = bridge.Materials().Get(n, *this, &why);
            if (!m) Missing(why);
            return m;
        });
    }

    bool ComponentLoadContext::ModelIsThere(const std::string& partName)
    {
        std::string path; AssetNames::ModelPart part; size_t index;
        return AssetNames::ParseModelPart(partName, path, part, index) && ResolveModel(path) != nullptr;
    }

    bool IsStillMeant(Entity entity, const UnloadedComponent::Part& part)
    {
        Scene& scene = *entity.GetScene();
        if (part.key == "parent") return !scene.GetParent(entity).IsValid();
        const ComponentType* type = ComponentRegistry::Get().FindByKey(part.key);
        return !type || !type->has(scene, entity.Id());
    }

    bool IsUnknownComponent(const std::string& key)
    {
        for (const char* own : { "id", "name", "parent", "children", "prefab", "foliage", "riverBeds" }) if (key == own) return false;
        return !ComponentRegistry::Get().FindByKey(key);
    }

    void CopyUnloaded(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
    {
        UnloadedComponent unloaded = fromScene.Registry().get<UnloadedComponent>(from);
        const std::string own = "/" + toScene.GetUuid(toScene.Wrap(to)).ToString();
        const std::function<void(Json::Value&)> rename = [&](Json::Value& v)
        {
            if (v.IsArray()) { for (size_t i = 0; i < v.Size(); ++i) rename(*v.Element(i)); return; }
            if (!v.IsObject()) return;
            for (const std::string& key : v.Keys())
                if (key == "same") *v.Find(key) = Json::Value((v[key].IsString() ? v[key].AsString() : v[key].Dump(0)) + own);
                else rename(*v.Find(key));
        };
        for (UnloadedComponent::Part& part : unloaded.parts)
        {
            if (part.text.find("\"material\"") == std::string::npos) continue;
            Json::Value entry = Json::Parse(part.text).value;
            // (a material by value without a name is one with every other of the same values: a copy's needs one)
            if (Json::Value* materials = entry.Find("materials"))
                for (size_t i = 0; i < materials->Size(); ++i)
                    if (materials->At(i)["material"].IsObject() && !materials->At(i).Has("same")) materials->Element(i)->Set("same", std::to_string(i));
            rename(entry);
            part.text = entry.Dump(0);
        }
        toScene.Registry().emplace_or_replace<UnloadedComponent>(to, std::move(unloaded));
    }

    void KeepUnloaded(ComponentLoadContext& ctx, Entity entity, const char* key, const Json::Value& entry, bool lacks)
    {
        Json::Value kept = entry;
        if (ctx.materialValues) ByValue(ctx, entity, kept);
        UnloadedComponent::Part part{ key, kept.Dump(0) };
        part.lacks = lacks;
        AssetReferences::ForEach(kept, [&](const AssetReferences::Reference& r)
        {
            if (AssetReferences::IsFile(r) && std::find(part.files.begin(), part.files.end(), r.file) == part.files.end()) part.files.push_back(r.file);
        });
        UnloadedComponent unloaded;
        if (const UnloadedComponent* before = entity.TryGet<UnloadedComponent>()) unloaded = *before;
        std::erase_if(unloaded.parts, [&](const UnloadedComponent::Part& p) { return p.key == key; });
        unloaded.parts.push_back(std::move(part));
        if (UnloadedComponent* there = entity.TryGet<UnloadedComponent>()) *there = std::move(unloaded);
        else entity.Add<UnloadedComponent>(std::move(unloaded));
    }
}

// The material lists components and asset files share (see ComponentSerialization.h).
namespace DXEngine::SceneJson
{
    // A list of material choices, one per slot (a mesh's submeshes, a scattered model's materials): null = the asset's own; a material the
    // bridge can name, by its name ({ "ref": ... }); anything else (an override, a material of the scene's own) by its index in the
    // scene's material table ({ "material": i }), which writes an override as "the model's material + what differs".
    Value MaterialListToJson(ComponentSaveContext& ctx, const std::vector<std::shared_ptr<Material>>& list)
    {
        Value materials = Value::MakeArray();
        for (const std::shared_ptr<Material>& m : list)
        {
            if (!m) { materials.Push(Value()); continue; }
            if (!m->GetStandsFor().empty())                    // its model is not there: as it was
            {
                Value entry = Json::Parse(m->GetStandsFor()).value;
                if (entry.Has("material") && !ctx.materialsByValue) entry.Set("material", ctx.InlineMaterial(m));
                materials.Push(std::move(entry));
                continue;
            }
            const std::string ref = ctx.NameMaterial(*m);
            Value entry = Value::MakeObject();
            if (!ref.empty())             entry.Set("ref", ref);
            else if (ctx.materialsByValue) entry.Set("material", SceneSerializer::MaterialValueToJson(*m, ctx));
            else                           entry.Set("material", ctx.InlineMaterial(m));
            materials.Push(entry);
        }
        return materials;
    }

    bool MarkMaterialList(ComponentSaveContext& ctx, const std::vector<std::shared_ptr<Material>>& list, ComponentMark& mark)
    {
        mark.Add(list.size());
        for (const std::shared_ptr<Material>& m : list)
        {
            if (!m) { mark.Add('0'); continue; }
            if (!m->GetStandsFor().empty() || ctx.materialsByValue) return false;
            if (const std::string ref = ctx.NameMaterial(*m); !ref.empty()) { mark.Add('r'); mark.Add(ref); }
            else { mark.Add('m'); mark.Add(ctx.InlineMaterial(m)); }
        }
        return true;
    }

    // The other way. An entry that cannot be loaded is null (the asset's own is drawn) and said so: 'fallback' names what is used.
    std::vector<std::shared_ptr<Material>> MaterialListFromJson(ComponentLoadContext& ctx, const Value& materials, const char* fallback)
    {
        std::vector<std::shared_ptr<Material>> list;
        for (size_t i = 0; i < materials.Size(); ++i)
        {
            const Value& entry = materials.At(i);
            std::shared_ptr<Material> m;
            if (entry.IsObject() && entry.Has("ref"))
            {
                const std::string ref = entry["ref"].AsString();
                m = ctx.ResolveMaterial(ref);
                if (!m)
                {
                    ctx.Missing(ctx.who + ": the material '" + ref + "' could not be loaded, " + fallback + " own is used");
                    m = MakeStandIn(entry, ctx.ModelIsThere(ref));
                }
            }
            else if (entry.IsObject() && entry["material"].IsObject())
            {
                const std::string text = entry["material"].Dump(0) + (entry.Has("same") ? "#" + entry["same"].Dump(0) : std::string());
                const auto known = ctx.valueMaterials.find(text);
                m = known != ctx.valueMaterials.end() ? known->second : ctx.valueMaterials.emplace(text, SceneSerializer::MaterialValueFromJson(entry["material"], ctx)).first->second;
            }
            else if (entry.IsObject() && entry.Has("material"))
            {
                const int index = entry["material"].AsInt(-1);
                if (index >= 0 && static_cast<size_t>(index) < ctx.materials.size()) m = ctx.materials[static_cast<size_t>(index)];
                else ctx.Warn(ctx.who + ": material #" + std::to_string(index) + " is not in the file, " + fallback + " own is used");
            }
            list.push_back(m);
        }
        return list;
    }

    // A list whose every entry is null says nothing: such lists are not written, so a type nobody recoloured saves as it always did.
    bool AnyMaterial(const std::vector<std::shared_ptr<Material>>& list)
    {
        return std::any_of(list.begin(), list.end(), [](const std::shared_ptr<Material>& m) { return m != nullptr; });
    }

    // A copy that may be edited apart from the original: an override gets an override of its own (one object, one override), any other
    // material stays shared (as Duplicate always kept them). So does a material file's, which may be based on a model's material itself.
    std::vector<std::shared_ptr<Material>> OwnOverrides(std::vector<std::shared_ptr<Material>> list)
    {
        for (std::shared_ptr<Material>& material : list)
            if (material && material->IsOverride() && material->GetFile().empty()) material = MaterialFactory::CreateOverride(material);
            else if (material && !material->GetStandsFor().empty())
            {
                const std::shared_ptr<Material> copy = MakeStandIn(Json::Parse(material->GetStandsFor()).value, material->ModelLacksIt());
                copy->CopyValuesFrom(*material);
                material = copy;
            }
        return list;
    }

    Value DugToJson(const RiverBed::Dug& dug)
    {
        Value t = Value::MakeObject();
        t.Set("terrain", Hex(dug.terrain));
        t.Set("samples", ToBase64(dug.samples.data(), dug.samples.size() * sizeof(uint32_t)));
        t.Set("change", ToBase64(dug.change.data(), dug.change.size() * sizeof(float)));
        if (dug.stale) t.Set("stale", true);
        return t;
    }

    bool DugFromJson(const Value& j, RiverBed::Dug& out)
    {
        out.terrain = std::strtoull(j["terrain"].AsString().c_str(), nullptr, 16);
        out.samples = FromBase64<uint32_t>(j["samples"].AsString());
        out.change = FromBase64<float>(j["change"].AsString());
        out.stale = j["stale"].AsBool();
        return out.samples.size() == out.change.size() && std::all_of(out.change.begin(), out.change.end(), [](float c) { return std::isfinite(c); });
    }

    std::shared_ptr<Material> MakeStandIn(const Value& entry, bool lacks)
    {
        std::shared_ptr<Material> m = MaterialFactory::CreateLitMaterial(entry["material"]["name"].IsString() ? entry["material"]["name"].AsString() : "Missing material");
        m->SetStandsFor(entry.Dump(0), lacks);
        return m;
    }

    void DressStandIns(const std::vector<std::shared_ptr<Material>>& list, const std::function<std::shared_ptr<Material>(size_t)>& own)
    {
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i] && !list[i]->GetStandsFor().empty())
                if (const std::shared_ptr<Material> looks = own(i); looks && looks != list[i]) list[i]->CopyValuesFrom(*looks);
    }

}
