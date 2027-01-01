#include "dxpch.h"
#include "SceneSerializer.h"
#include "ComponentRegistry.h"
#include "ComponentSerialization.h"
#include "Scene.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetNames.h"
#include "scene/prefab/Prefab.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/prefab/PrefabLibrary.h"
#include "scene/scatter/ScatterFromFoliage.h"
#include "serialization/Json.h"
#include "core/LoadProgress.h"
#include "core/ColorTemperature.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialFields.h"
#include "resources/material/MaterialSlots.h"
#include "resources/material/MaterialTypes.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <optional>

namespace DXEngine
{
    PrefabLibrary& IAssetBridge::Prefabs()
    {
        if (!m_Prefabs) m_Prefabs = std::make_shared<PrefabLibrary>();
        return *m_Prefabs;
    }

    namespace SceneSerializer
    {
        using Json::Value;
        using namespace SceneJson;

        namespace
        {
            using SaveContext = ComponentSaveContext;
            using LoadContext = ComponentLoadContext;

            const EnumName<RHI::BlendMode> kBlend[] = {
                { RHI::BlendMode::Opaque, "Opaque" }, { RHI::BlendMode::AlphaBlend, "AlphaBlend" }, { RHI::BlendMode::Additive, "Additive" },
                { RHI::BlendMode::Multiply, "Multiply" }, { RHI::BlendMode::Premultiplied, "Premultiplied" } };
            const EnumName<RHI::CullMode> kCull[] = { { RHI::CullMode::None, "None" }, { RHI::CullMode::Front, "Front" }, { RHI::CullMode::Back, "Back" } };
            const EnumName<RHI::DepthTestMode> kDepthTest[] = {
                { RHI::DepthTestMode::None, "None" }, { RHI::DepthTestMode::Less, "Less" }, { RHI::DepthTestMode::LessEqual, "LessEqual" },
                { RHI::DepthTestMode::Greater, "Greater" }, { RHI::DepthTestMode::GreaterEqual, "GreaterEqual" }, { RHI::DepthTestMode::Equal, "Equal" },
                { RHI::DepthTestMode::NotEqual, "NotEqual" }, { RHI::DepthTestMode::Always, "Always" } };
            const EnumName<DepthWriteMode> kDepthWrite[] = { { DepthWriteMode::Auto, "Auto" }, { DepthWriteMode::On, "On" }, { DepthWriteMode::Off, "Off" } };
            const EnumName<RenderQueue> kQueue[] = {
                { RenderQueue::Auto, "Auto" }, { RenderQueue::Background, "Background" }, { RenderQueue::Opaque, "Opaque" },
                { RenderQueue::Transparent, "Transparent" }, { RenderQueue::UI, "UI" }, { RenderQueue::Overlay, "Overlay" } };

            // "alphaTest" is written when it is on, so a scene that never uses cut-outs keeps the text it always had. An override
            // that TURNS IT OFF must say so ('base' is its parent's): a key that is missing there would keep the parent's true. So with "fades".
            Value RenderStateToJson(const RenderState& s, const RenderState* base = nullptr)
            {
                Value o = Value::MakeObject();
                o.Set("blend", NameOf(kBlend, s.blend)).Set("cull", NameOf(kCull, s.cull)).Set("depthTest", NameOf(kDepthTest, s.depthTest))
                 .Set("depthWrite", NameOf(kDepthWrite, s.depthWrite)).Set("queue", NameOf(kQueue, s.queue));
                if (s.alphaTest || base) o.Set("alphaTest", s.alphaTest);
                if (s.fades || (base && base->fades)) o.Set("fades", s.fades);
                return o;
            }

            // "graph": { "file": ..., "values": [ { "id": 4, "value": [1, 0.4, 0, 1] } ] }: the effect a material draws with,
            // and which of its values are the material's own (by the number of the node, so another name for it changes no material). An override ("base") says the file only when
            // it is another one (null: it has none), and only the values that differ (null: the graph's again).
            Value GraphToJson(const Material& m, const Material* base)
            {
                const std::string& file = m.GetGraphFile();
                const bool another = !base || file != base->GetGraphFile();
                if (another && file.empty()) return Value();
                Value o = Value::MakeObject();
                if (another) o.Set("file", file);
                std::map<uint32_t, Value> values;
                for (const auto& [node, v] : m.GetGraphValues())
                {
                    if (!another)
                        if (const auto theirs = base->GetGraphValues().find(node); theirs != base->GetGraphValues().end() && std::memcmp(&theirs->second, &v, sizeof(v)) == 0) continue;
                    values[node] = v.y == 0.0f && v.z == 0.0f && v.w == 0.0f ? Value(v.x) : Floats(&v.x, 4);
                }
                if (!another)
                    for (const auto& [node, v] : base->GetGraphValues()) if (!m.GetGraphValues().contains(node)) values[node] = Value();
                Value list = Value::MakeArray();
                for (auto& [node, value] : values)
                {
                    Value entry = Value::MakeObject();
                    entry.Set("id", node);
                    list.Push(entry.Set("value", std::move(value)));
                }
                if (list.Size() > 0) o.Set("values", std::move(list));
                return o;
            }

            void GraphFromJson(const Value& j, Material& m, LoadContext& ctx, const std::string& owner)
            {
                if (!j.IsObject()) { m.SetGraph(nullptr); return; }
                if (const std::string file = j["file"].AsString(); !file.empty())
                {
                    std::string why;
                    std::shared_ptr<MaterialGraphAsset> graph = ctx.bridge.Materials().Graphs().Get(file, ctx, &why);
                    m.SetGraph(graph);
                    if (!graph)
                    {
                        ctx.Missing("material " + owner + ": its graph '" + file + "' could not be loaded: " + why);
                        m.SetMissingGraph(file);
                    }
                }
                const Value& values = j["values"];
                for (size_t i = 0; i < values.Size(); ++i)
                {
                    const int node = values.At(i)["id"].AsInt();
                    const Value& value = values.At(i)["value"];
                    if (node <= 0 || node > static_cast<int>(MaterialGraph::kMostId)) continue;
                    DirectX::XMFLOAT4 v{};
                    if (value.IsNull()) m.ResetGraphValue(static_cast<uint32_t>(node));
                    else if (value.IsArray() ? ReadFloats(value, &v.x, 4) : ReadFloat(value, v.x)) m.SetGraphValue(static_cast<uint32_t>(node), v);
                    else ctx.warnings.push_back("material " + owner + ": the graph's value #" + std::to_string(node) + " is not a number or a colour, kept the graph's");
                }
            }

            // A material OVERRIDE (Material::GetParent) of a material the bridge can name is written as that name and only what
            // differs from it: { "ref": "model/horse.fbx#material/0", "roughness": 0.9, "textures": { "Normal": null } }.
            // Everything not written follows the model's material when the file is loaded again. A value is "different" when
            // its bits differ; a texture is different when it is another object (null = taken away).
            Value OverrideToJson(const Material& m, const std::string& parentName, SaveContext& ctx, const std::string& owner)
            {
                const Material& base = *m.GetParent();
                Value o = Value::MakeObject();
                o.Set("ref", parentName);
                if (m.GetName() != base.GetName()) o.Set("name", m.GetName());
                if (m.GetShadingModel() != base.GetShadingModel()) o.Set("shading", ShadingModels::Name(m.GetShadingModel()));

                for (const MaterialFieldInfo& field : MaterialFields::All())
                {
                    if (std::strcmp(field.name, "dataChannels") == 0 || std::strcmp(field.name, "packedChannels") == 0) continue;      // (below)
                    if (!MaterialFields::Differs(field, base.GetProperties(), m.GetProperties())) continue;
                    float values[4] = {};
                    MaterialFields::Read(field, m.GetProperties(), values);
                    if (field.count == 1) o.Set(field.name, values[0]);
                    else                  o.Set(field.name, Floats(values, field.count));
                }
                if (m.GetRenderState() != base.GetRenderState()) o.Set("state", RenderStateToJson(m.GetRenderState(), &base.GetRenderState()));

                Value textures = Value::MakeObject();
                const auto& mine = m.GetTextures();
                const auto& theirs = base.GetTextures();
                for (const SlotInfo& info : MaterialSlots::All())
                {
                    if (!info.saved) continue;                // made by the engine (a terrain's paint weights), not a file of the project
                    const size_t i = static_cast<size_t>(info.slot);
                    const RHI::ITexture* a = i < mine.size() ? mine[i].get() : nullptr;
                    const RHI::ITexture* b = i < theirs.size() ? theirs[i].get() : nullptr;
                    if (const std::string& missing = m.GetMissingTexture(info.slot); !missing.empty())
                    {
                        if (missing != base.GetMissingTexture(info.slot)) textures.Set(info.name, missing);
                        continue;
                    }
                    if (a == b) continue;
                    if (!a) { textures.Set(info.name, Value()); continue; }          // taken away: null
                    const std::string name = ctx.bridge.NameTexture(*a, info.slot);
                    if (name.empty())
                        ctx.warnings.push_back("the " + std::string(info.name) + " texture of material '" + m.GetName() + "' (" + owner + ") has no file and was not saved");
                    else
                        textures.Set(info.name, name);
                }
                // How an image is read belongs to it: said with every image of its own (a file without it is older, see MaterialFromJson), and
                // where it differs. The rest (null) follows, as the image does.
                const auto channels = [&](const char* key, const DirectX::XMFLOAT4& mine, const DirectX::XMFLOAT4& theirs, std::initializer_list<const char*> images)
                {
                    Value list = Value::MakeArray();
                    bool any = false;
                    size_t i = 0;
                    for (const char* image : images)
                    {
                        const float a = (&mine.x)[i], b = (&theirs.x)[i];
                        const bool said = image && (textures[image].IsString() || a != b);
                        list.Push(said ? Value(a) : Value());
                        any = any || said;
                        ++i;
                    }
                    if (any) o.Set(key, std::move(list));
                };
                channels("dataChannels", m.GetProperties().dataChannels, base.GetProperties().dataChannels, { "Roughness", "Metallic", "AmbientOcclusion", "Normal" });
                channels("packedChannels", m.GetProperties().packedChannels, base.GetProperties().packedChannels, { "Specular", "Specular", "Specular", nullptr });
                Value smoothness = Value::MakeObject();
                for (const auto& [slot, image] : { std::pair{ TextureSlot::Roughness, "Roughness" }, std::pair{ TextureSlot::Specular, "Specular" } })
                    if (textures[image].IsString() || m.IsSmoothness(slot) != base.IsSmoothness(slot)) smoothness.Set(image, m.IsSmoothness(slot));
                if (smoothness.Size() > 0) o.Set("smoothness", std::move(smoothness));
                if (textures.Size() > 0) o.Set("textures", textures);
                if (Value graph = GraphToJson(m, &base); graph.Size() > 0 || m.GetGraphFile() != base.GetGraphFile()) o.Set("graph", std::move(graph));
                return o;
            }

            Value MaterialToJson(const Material& m, SaveContext& ctx, const std::string& owner)
            {
                if (!m.GetStandsFor().empty()) return Json::Parse(m.GetStandsFor()).value["material"];      // its model is not there: as it was
                if (m.IsOverride())
                {
                    const std::string parentName = ctx.NameMaterial(*m.GetParent());
                    if (!parentName.empty()) return OverrideToJson(m, parentName, ctx, owner);
                    // the material it overrides has no name a file can use: nothing to refer to, so the values are written in full
                }
                const MaterialProperties& p = m.GetProperties();
                Value o = Value::MakeObject();
                o.Set("name", m.GetName());
                o.Set("shading", ShadingModels::Name(m.GetShadingModel()));
                o.Set("diffuse", Floats(&p.diffuseColor.x, 4)).Set("specular", Floats(&p.specularColor.x, 4)).Set("emissive", Floats(&p.emissiveColor.x, 4));
                o.Set("shininess", p.shininess).Set("metallic", p.metallic).Set("roughness", p.roughness).Set("alpha", p.alpha);
                o.Set("normalScale", p.normalScale).Set("heightScale", p.heightScale).Set("occlusionStrength", p.occlusionStrength).Set("emissiveIntensity", p.emissiveIntensity);
                o.Set("textureScale", Floats(&p.textureScale.x, 2)).Set("textureOffset", Floats(&p.textureOffset.x, 2));
                o.Set("detailScale", Floats(&p.detailScale.x, 2)).Set("detailOffset", Floats(&p.detailOffset.x, 2));
                o.Set("dataChannels", Floats(&p.dataChannels.x, 4));
                const MaterialProperties usually;                          // the surface's layers: only what somebody set
                for (const char* key : { "specularLevel", "clearCoat", "clearCoatRoughness", "lightThrough", "throughColor",
                                         "transmission", "refraction", "thickness", "absorbDistance", "absorbColor", "packedChannels", "flipbook" })
                    for (const MaterialFieldInfo& field : MaterialFields::All())
                    {
                        if (std::strcmp(field.name, key) != 0 || !MaterialFields::Differs(field, usually, p)) continue;
                        float values[4] = {};
                        MaterialFields::Read(field, p, values);
                        if (field.count == 1) o.Set(key, values[0]); else o.Set(key, Floats(values, field.count));
                    }
                const bool fromLayers = ctx.fromLayers.count(&m) > 0;      // (the terrain's "layers" hold these)
                if (m.GetShadingModel() == ShadingModel::Terrain && !fromLayers)
                    o.Set("terrainTileA", Floats(&p.terrainTileA.x, 4)).Set("terrainTileB", Floats(&p.terrainTileB.x, 4));
                if (m.GetShadingModel() == ShadingModel::Terrain && !fromLayers)   // layer colours: only the ones somebody changed
                    for (uint32_t i = 0; i < kTerrainLayers; ++i)
                    {
                        const DirectX::XMFLOAT4 usual = DefaultTerrainColor(i);
                        if (std::memcmp(&p.terrainColor[i], &usual, sizeof(usual)) != 0)
                            o.Set("terrainColor" + std::to_string(i), Floats(&p.terrainColor[i].x, 4));
                    }
                o.Set("state", RenderStateToJson(m.GetRenderState()));

                Value textures = Value::MakeObject();
                const auto& bound = m.GetTextures();
                for (const SlotInfo& info : MaterialSlots::All())
                {
                    if (!info.saved) continue;                // made by the engine (a terrain's paint weights), not a file of the project
                    if (fromLayers && info.slot >= TerrainAlbedoSlot(0) && info.slot <= TerrainNormalSlot(kTerrainLayers - 1)) continue;
                    const size_t i = static_cast<size_t>(info.slot);
                    if (const std::string& missing = m.GetMissingTexture(info.slot); !missing.empty()) { textures.Set(info.name, missing); continue; }
                    if (i >= bound.size() || !bound[i]) continue;
                    const std::string name = ctx.bridge.NameTexture(*bound[i], info.slot);
                    if (name.empty())
                        ctx.warnings.push_back("the " + std::string(info.name) + " texture of material '" + m.GetName() + "' (" + owner + ") has no file and was not saved");
                    else
                        textures.Set(info.name, name);
                }
                if (textures.Size() > 0) o.Set("textures", textures);
                if (Value graph = GraphToJson(m, nullptr); graph.Size() > 0) o.Set("graph", std::move(graph));
                return o;
            }


            // Every registered component, in registration order. One no type describes is not lost silently: it is named in a warning, which
            // also keeps Play and Undo from taking a state they could not put back.
            void WriteComponents(Scene& scene, Entity e, SaveContext& ctx, Value& o)
            {
                const ComponentRegistry& types = ComponentRegistry::Get();
                const UnloadedComponent* unloaded = e.TryGet<UnloadedComponent>();
                for (const ComponentType& type : types.All())
                    if (!type.save) continue;
                    else if (type.has(scene, e.Id())) type.save(ctx, e, o);
                    else if (const UnloadedComponent::Part* part = unloaded ? unloaded->Find(type.key) : nullptr)
                        o.Set(type.key, Json::Parse(part->text).value);          // (it could not be made: what the file said stays)
                if (unloaded)                                                    // what is no component's here: the parent it waits for, older foliage, a component this build does not have
                    for (const UnloadedComponent::Part& part : unloaded->parts)
                        if (!types.FindByKey(part.key) && IsStillMeant(e, part)) o.Set(part.key, Json::Parse(part.text).value);
                for (const std::string& unknown : types.Unregistered(scene, e.Id()))
                    ctx.warnings.push_back(ctx.who + " has a component of type " + unknown + " that is not registered (ComponentRegistry): it was not saved");
            }

            // One entity and then its subtree: its id, name and parent, then every registered component it has, in registration order
            // (ComponentRegistry; the order of the keys in the file). A copy of a prefab is written as that prefab and what is different here,
            // except in a snapshot, which has every entity in full: undoing needs no file, and is quick.
            void WriteEntity(Scene& scene, Entity e, SaveContext& ctx, Value& entities)
            {
                if (ctx.instead)
                    if (const auto it = ctx.instead->of.find(e.Id()); it != ctx.instead->of.end())
                    {
                        for (const Value& entry : it->second) entities.Push(entry);
                        return;
                    }
                if (!ctx.snapshot && Prefabs::IsCopy(e))
                {
                    for (Value& entry : Prefabs::EntriesOf(scene, e, ctx)) entities.Push(std::move(entry));
                    return;
                }

                entities.Push(SceneSerializer::EntryToJson(scene, e, ctx));

                // children in their order, so loading appends them in the same order
                for (Entity c = scene.FirstChild(e); c.IsValid(); )
                {
                    const Entity next = scene.NextSibling(c);
                    WriteEntity(scene, c, ctx, entities);
                    c = next;
                }
            }

            void ReadRenderState(const Value& v, RenderState& s, LoadContext& ctx, const std::string& owner)
            {
                if (!v.IsObject()) return;
                const auto read = [&](const char* key, auto& table, auto& field)
                {
                    if (!v.Has(key)) return;
                    if (!ParseEnum(table, v[key].AsString(), field))
                        ctx.warnings.push_back("material " + owner + ": unknown " + key + " '" + v[key].AsString() + "', kept the default");
                };
                read("blend", kBlend, s.blend);
                read("cull", kCull, s.cull);
                read("depthTest", kDepthTest, s.depthTest);
                read("depthWrite", kDepthWrite, s.depthWrite);
                read("queue", kQueue, s.queue);
                if (v.Has("alphaTest")) s.alphaTest = v["alphaTest"].AsBool(s.alphaTest);
                if (v.Has("fades")) s.fades = v["fades"].AsBool(s.fades);
            }

            // A material of the file's table is either written in full or an OVERRIDE of a model's material: { "ref": ..., + only what
            // differs } (see OverrideToJson). An override starts as a copy of the material it names, so a key that is not in the
            // file keeps following that material; only the keys that are there are applied. When its parent could not be loaded it is a
            // stand-in (Material::GetStandsFor), which looks like the mesh's own material and is written again as it was.
            std::shared_ptr<Material> MaterialFromJson(const Value& j, LoadContext& ctx, size_t index)
            {
                std::shared_ptr<Material> parent;
                if (j.Has("ref"))
                {
                    const std::string ref = j["ref"].AsString();
                    parent = ctx.ResolveMaterial(ref);
                    if (!parent)
                    {
                        ctx.Missing("material #" + std::to_string(index) + ": the material '" + ref + "' it changes could not be loaded, the mesh's own is used");
                        Value entry = Value::MakeObject();
                        entry.Set("material", j);
                        return MakeStandIn(entry, ctx.ModelIsThere(ref));
                    }
                }

                const std::string name = j["name"].IsString() ? j["name"].AsString() : (parent ? parent->GetName() : "Material");
                const std::string owner = "'" + name + "' (#" + std::to_string(index) + ")";

                ShadingModel model = ShadingModel::Lit;
                if (parent) model = parent->GetShadingModel();
                if (j.Has("shading") && !ShadingModels::Parse(j["shading"].AsString(), model))
                {
                    ctx.warnings.push_back("material " + owner + ": unknown shading model '" + j["shading"].AsString() + "', used " + (parent ? "its model's" : "Lit"));
                    model = parent ? parent->GetShadingModel() : ShadingModel::Lit;
                }
                std::shared_ptr<Material> m = parent ? MaterialFactory::CreateOverride(parent) : std::make_shared<Material>(name, model);
                if (parent) { m->SetName(name); m->SetShadingModel(model); }
                const MaterialProperties defaults = m->GetProperties();      // an override's defaults are its parent's values
                const auto want = [&](const char* key) { return !parent || j.Has(key); };   // an override applies only what the file says
                MaterialProperties p = defaults;

                const auto vec = [&](const char* key, float* dst, size_t n)
                {
                    if (j.Has(key) && !ReadFloats(j[key], dst, n))
                        ctx.warnings.push_back("material " + owner + ": '" + key + "' is not " + std::to_string(n) + " numbers, kept the default");
                };
                const auto num = [&](const char* key, float& dst)
                {
                    if (j.Has(key) && !ReadFloat(j[key], dst))
                        ctx.warnings.push_back("material " + owner + ": '" + key + "' is not a number, kept the default");
                };
                vec("diffuse", &p.diffuseColor.x, 4); vec("specular", &p.specularColor.x, 4); vec("emissive", &p.emissiveColor.x, 4);
                num("shininess", p.shininess); num("metallic", p.metallic); num("roughness", p.roughness); num("alpha", p.alpha);
                num("normalScale", p.normalScale); num("heightScale", p.heightScale); num("occlusionStrength", p.occlusionStrength); num("emissiveIntensity", p.emissiveIntensity);
                vec("textureScale", &p.textureScale.x, 2); vec("textureOffset", &p.textureOffset.x, 2);
                vec("detailScale", &p.detailScale.x, 2); vec("detailOffset", &p.detailOffset.x, 2);
                const auto parts = [&](const char* key, float* dst)                    // null: that one follows
                {
                    const Value& list = j[key];
                    if (!parent || !list.IsArray() || list.Size() != 4) { vec(key, dst, 4); return; }
                    for (size_t i = 0; i < 4; ++i)
                        if (!list.At(i).IsNull() && !ReadFloat(list.At(i), dst[i])) ctx.warnings.push_back("material " + owner + ": '" + key + "' is not 4 numbers, kept the default");
                };
                parts("dataChannels", &p.dataChannels.x);
                num("specularLevel", p.specularLevel); num("clearCoat", p.clearCoat); num("clearCoatRoughness", p.clearCoatRoughness);
                num("lightThrough", p.lightThrough); vec("throughColor", &p.throughColor.x, 4);
                num("transmission", p.transmission); num("refraction", p.refraction); num("thickness", p.thickness);
                num("absorbDistance", p.absorbDistance); vec("absorbColor", &p.absorbColor.x, 4);
                parts("packedChannels", &p.packedChannels.x);
                vec("flipbook", &p.flipbook.x, 4);
                vec("terrainTileA", &p.terrainTileA.x, 4); vec("terrainTileB", &p.terrainTileB.x, 4);
                for (uint32_t i = 0; i < kTerrainLayers; ++i)
                {
                    const std::string key = "terrainColor" + std::to_string(i);
                    vec(key.c_str(), &p.terrainColor[i].x, 4);
                    if (j.Has(key)) m->SetTerrainColor(i, { p.terrainColor[i].x, p.terrainColor[i].y, p.terrainColor[i].z });
                }

                // through the setters: they clamp and tell the material its buffer is stale
                // (for an override only the keys of the file: a setter that clamps must not touch a value the file did not name)
                if (want("diffuse"))   m->SetDiffuseColor(p.diffuseColor);
                if (want("specular"))  m->SetSpecularColor(p.specularColor);
                if (want("emissive"))  m->SetEmissiveColor(p.emissiveColor);
                if (want("shininess")) m->SetShininess(p.shininess);
                if (want("metallic"))  m->SetMetallic(p.metallic);
                if (want("roughness")) m->SetRoughness(p.roughness);
                if (want("alpha"))     m->SetAlpha(p.alpha);
                if (want("normalScale"))       m->SetNormalScale(p.normalScale);
                if (want("heightScale"))       m->SetHeightScale(p.heightScale);
                if (want("occlusionStrength")) m->SetOcculsionStrength(p.occlusionStrength);
                if (want("emissiveIntensity")) m->SetEmissiveIntensity(p.emissiveIntensity);
                if (want("specularLevel")) m->SetSpecularLevel(p.specularLevel);
                if (want("clearCoat") || want("clearCoatRoughness")) m->SetClearCoat(p.clearCoat, p.clearCoatRoughness);
                if (want("lightThrough") || want("throughColor")) m->SetLightThrough(p.lightThrough, { p.throughColor.x, p.throughColor.y, p.throughColor.z });
                if (want("transmission")) m->SetTransmission(p.transmission);
                if (want("refraction") || want("thickness")) m->SetRefraction(p.refraction, p.thickness);
                if (want("absorbDistance") || want("absorbColor")) m->SetAbsorption(p.absorbDistance, { p.absorbColor.x, p.absorbColor.y, p.absorbColor.z });
                if (want("packedChannels"))
                {
                    m->SetPackedChannels(static_cast<int>(p.packedChannels.x), static_cast<int>(p.packedChannels.y), static_cast<int>(p.packedChannels.z));
                    const int smooth = static_cast<int>(p.packedChannels.w);       // (1: the roughness map, 2: the packed one)
                    m->SetSmoothness(TextureSlot::Roughness, (smooth & 1) != 0);
                    m->SetSmoothness(TextureSlot::Specular, (smooth & 2) != 0);
                }
                // an image of its own, from before these were written: as it was read then, whatever the model's own image is
                const Value& smoothness = j["smoothness"];
                const bool all = j["packedChannels"].At(3).IsNumber();
                if (parent && j["textures"]["Specular"].IsString() && !j.Has("packedChannels")) m->SetPackedChannels(0, 1, 2);
                for (const auto& [slot, image] : { std::pair{ TextureSlot::Roughness, "Roughness" }, std::pair{ TextureSlot::Specular, "Specular" } })
                    if (smoothness[image].IsBool()) m->SetSmoothness(slot, smoothness[image].AsBool());
                    else if (parent && !all && j["textures"][image].IsString()) m->SetSmoothness(slot, false);
                if (want("textureScale"))  m->SetTextureScale(p.textureScale);
                if (want("textureOffset")) m->SetTextureOffset(p.textureOffset);
                if (want("flipbook")) m->SetFlipbook(static_cast<int>(p.flipbook.x), static_cast<int>(p.flipbook.y), static_cast<int>(p.flipbook.z), p.flipbook.w);
                if (want("detailScale"))   m->SetDetailTextureScale(p.detailScale);
                if (want("detailOffset"))  m->SetDetailTextureOffset(p.detailOffset);
                if (want("terrainTileA") || want("terrainTileB"))
                {
                    DirectX::XMFLOAT4 a = m->GetProperties().terrainTileA, b = m->GetProperties().terrainTileB;
                    if (want("terrainTileA")) a = p.terrainTileA;
                    if (want("terrainTileB")) b = p.terrainTileB;
                    m->SetTerrainTiling(a, b);
                }
                if (want("dataChannels"))
                {
                    m->SetDataChannel(TextureSlot::Roughness, static_cast<int>(p.dataChannels.x));
                    m->SetDataChannel(TextureSlot::Metallic, static_cast<int>(p.dataChannels.y));
                    m->SetDataChannel(TextureSlot::AmbientOcclusion, static_cast<int>(p.dataChannels.z));
                    m->SetNormalFlipY(p.dataChannels.w > 0.5f);
                }
                else if (j["textures"]["Roughness"].IsString() && m->GetDataChannel(TextureSlot::Roughness) == 3)      // (older as well: alpha was no model's then)
                    m->SetDataChannel(TextureSlot::Roughness, 0);

                RenderState state = m->GetRenderState();
                ReadRenderState(j["state"], state, ctx, owner);
                m->SetRenderState(state);

                const Value& textures = j["textures"];
                for (const std::string& key : textures.Keys())
                {
                    TextureSlot slot = TextureSlot::Count;
                    for (const SlotInfo& info : MaterialSlots::All()) if (key == info.name) slot = info.slot;
                    if (slot == TextureSlot::Count) { ctx.warnings.push_back("material " + owner + ": unknown texture slot '" + key + "'"); continue; }
                    if (textures[key].IsNull()) { m->SetTexture(slot, nullptr); continue; }          // an override that took the texture away
                    auto texture = ctx.bridge.ResolveTexture(textures[key].AsString(), slot);
                    if (!texture)
                    {
                        ctx.Missing("material " + owner + ": the " + key + " texture '" + textures[key].AsString() + "' could not be loaded");
                        m->SetMissingTexture(slot, textures[key].AsString());
                    }
                    else m->SetTexture(slot, texture);
                }
                if (j.Has("graph")) GraphFromJson(j["graph"], *m, ctx, owner);
                return m;
            }


            // The parent, then every registered type's load (each reads its own key, or an older form of the file), then the afterLoad
            // hooks of the types that need what was loaded after them.
            void ApplyEntity(Scene& scene, Entity e, const Value& j, LoadContext& ctx)
            {
                ctx.who = Describe(scene.Registry().get<NameComponent>(e.Id()).name, scene.GetUuid(e).ToString());
                const std::string& who = ctx.who;

                // ---- parent (it may be listed later in a hand-edited file: every entity exists by now)
                if (j.Has("parent"))
                {
                    Uuid pid;
                    if (!Uuid::Parse(j["parent"].AsString(), pid)) ctx.warnings.push_back(who + ": the parent id is not valid, it is a root");
                    else
                    {
                        const Entity parent = scene.FindByUuid(pid);
                        if (!parent.IsValid() && ctx.incomplete)
                        {
                            ctx.Missing(who + ": what it is below is part of a prefab that could not be read: until it is, it is a root");
                            KeepUnloaded(ctx, e, "parent", j["parent"]);
                        }
                        else if (!parent.IsValid()) ctx.warnings.push_back(who + ": its parent " + pid.ToString() + " is not in the file, it is a root");
                        else if (!scene.SetParent(e, parent)) ctx.warnings.push_back(who + ": its parent would make a cycle, it is a root");
                    }
                }

                const ComponentRegistry& types = ComponentRegistry::Get();
                for (const ComponentType& type : types.All())
                    if (type.load) type.load(ctx, e, j);
                for (const ComponentType& type : types.All())
                    if (type.afterLoad) type.afterLoad(ctx, e, j);
                if (j["riverBeds"].IsArray()) KeepUnloaded(ctx, e, "riverBeds", j["riverBeds"]);

                // ---- a component this build does not have stays as it was written: saving does not take it from the build that has it
                for (const std::string& key : j.Keys())
                    if (IsUnknownComponent(key))
                    {
                        ctx.Missing(who + ": this build has no component '" + key + "', it is kept as it is");
                        KeepUnloaded(ctx, e, key.c_str(), j[key]);
                    }
            }
        }

        // ==================================================================== public
        Value EntryToJson(Scene& scene, Entity e, ComponentSaveContext& ctx)
        {
            const NameComponent* nameComponent = e.TryGet<NameComponent>();
            const std::string name = nameComponent ? nameComponent->name : "Entity";
            const std::string id = scene.GetUuid(e).ToString();
            ctx.who = Describe(name, id);

            Value o = Value::MakeObject();
            o.Set("id", id).Set("name", name);
            if (Entity parent = scene.GetParent(e); parent.IsValid() && !scene.GetUuid(parent).IsNull())
                o.Set("parent", scene.GetUuid(parent).ToString());
            WriteComponents(scene, e, ctx, o);
            return o;
        }

        void ApplyEntry(Scene& scene, Entity entity, const Value& entry, ComponentLoadContext& ctx) { ApplyEntity(scene, entity, entry, ctx); }

        // ---------------------------------------------------------------- the environment
        namespace
        {
        const char* SkyName(SceneEnvironment::Sky sky)
        {
            switch (sky)
            {
            case SceneEnvironment::Sky::Procedural: return "procedural";
            case SceneEnvironment::Sky::Image:      return "image";
            case SceneEnvironment::Sky::Cube:       return "cube";
            default:                                return "none";
            }
        }
        }

        // Only what differs from the defaults is written, so a scene that never touched its environment saves exactly what it
        // did before this existed (and older builds, which ignore unknown keys, read newer files as far as they can).
        Value EnvironmentToJson(const SceneEnvironment& e)
        {
            const SceneEnvironment d;
            Value j = Value::MakeObject();
            Value sky = Value::MakeObject();
            sky.Set("type", SkyName(e.sky));
            if (e.sky == SceneEnvironment::Sky::Procedural)
                sky.Set("sunElevation", e.sunElevation).Set("sunAzimuth", e.sunAzimuth)
                   .Set("sunRadiance", e.sunRadiance).Set("brightness", e.skyBrightness);
            else if (e.sky == SceneEnvironment::Sky::Image)
                sky.Set("path", e.imagePath);
            else if (e.sky == SceneEnvironment::Sky::Cube)
            {
                Value faces = Value::MakeArray();
                for (const std::string& face : e.cubeFaces) faces.Push(face);
                sky.Set("faces", faces);
            }
            if ((e.sky == SceneEnvironment::Sky::Image || e.sky == SceneEnvironment::Sky::Cube) && e.ldrHighlightBoost != d.ldrHighlightBoost)
                sky.Set("ldrBoost", e.ldrHighlightBoost);
            if (e.sky != SceneEnvironment::Sky::None) j.Set("sky", sky);

            auto value = [&](const char* key, float v, float fallback) { if (v != fallback) j.Set(key, v); };
            auto color = [&](const char* key, const DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback)
            {
                if (!SceneEnvironment::Same(v, fallback)) j.Set(key, Floats(&v.x, 3));
            };
            if (e.dayNight) j.Set("dayNight", 1.0f);
            value("timeOfDay", e.timeOfDay, d.timeOfDay);          value("sunHeading", e.sunHeading, d.sunHeading);
            value("sunStrength", e.sunStrength, d.sunStrength);    value("moonStrength", e.moonStrength, d.moonStrength);
            value("sunSize", e.sunSize, d.sunSize);                value("moonSize", e.moonSize, d.moonSize);
            value("starBrightness", e.starBrightness, d.starBrightness);
            value("milkyWay", e.milkyWay, d.milkyWay);             value("moonPhase", e.moonPhase, d.moonPhase);
            value("cloudCover", e.cloudCover, d.cloudCover);       value("cloudThickness", e.cloudThickness, d.cloudThickness);
            value("cloudSize", e.cloudSize, d.cloudSize);          value("cloudWisps", e.cloudWisps, d.cloudWisps);
            value("cloudSpeed", e.cloudSpeed, d.cloudSpeed);       value("cloudHeight", e.cloudHeight, d.cloudHeight);
            value("cloudDetail", e.cloudDetail, d.cloudDetail);    value("cloudShadows", e.cloudShadows, d.cloudShadows);
            value("cloudScale", float(e.cloudScale), float(d.cloudScale));
            value("skyResolution", float(e.skyResolution), float(d.skyResolution));
            value("reflectionResolution", float(e.reflectionResolution), float(d.reflectionResolution));
            value("skyRotation", e.skyRotation, d.skyRotation);
            color("zenithColor", e.zenithColor, d.zenithColor);    color("horizonColor", e.horizonColor, d.horizonColor);
            color("groundColor", e.groundColor, d.groundColor);    color("skyTint", e.skyTint, d.skyTint);

            if (e.ambientColor.x != d.ambientColor.x || e.ambientColor.y != d.ambientColor.y || e.ambientColor.z != d.ambientColor.z)
                j.Set("ambientColor", Floats(&e.ambientColor.x, 3));
            if (e.ambientIntensity != d.ambientIntensity) j.Set("ambientIntensity", e.ambientIntensity);
            if (e.iblIntensity != d.iblIntensity)         j.Set("iblIntensity", e.iblIntensity);
            if (e.reflectionIntensity != d.reflectionIntensity) j.Set("reflectionIntensity", e.reflectionIntensity);
            if (e.skyIntensity != d.skyIntensity)         j.Set("skyIntensity", e.skyIntensity);
            if (e.exposureEV != d.exposureEV)             j.Set("exposureEV", e.exposureEV);
            if (e.autoExposure != d.autoExposure)
            {
                const SceneAutoExposure& a = e.autoExposure;
                Value exposure = Value::MakeObject();
                exposure.Set("enabled", a.enabled).Set("middle", a.middle).Set("strength", a.strength).Set("brighten", a.brighten).Set("darken", a.darken)
                        .Set("speedToBright", a.speedToBright).Set("speedToDark", a.speedToDark)
                        .Set("ignoreDarkest", a.ignoreDarkest).Set("ignoreBrightest", a.ignoreBrightest);
                j.Set("autoExposure", std::move(exposure));
            }
            if (e.toneMapper != d.toneMapper)             j.Set("toneMapper", e.toneMapper);
            value("windSpeed", e.windSpeed, d.windSpeed);          value("windHeading", e.windHeading, d.windHeading);
            if (e.fog != d.fog)
            {
                Value fog = Value::MakeObject();
                fog.Set("enabled", e.fog.enabled).Set("density", e.fog.density).Set("heightFalloff", e.fog.heightFalloff)
                   .Set("baseHeight", e.fog.baseHeight).Set("start", e.fog.start).Set("sunGlow", e.fog.sunGlow)
                   .Set("skyColor", e.fog.skyColor).Set("color", Floats(&e.fog.color.x, 3));
                j.Set("fog", std::move(fog));
            }
            if (e.ambientOcclusion != d.ambientOcclusion)
            {
                Value occlusion = Value::MakeObject();
                occlusion.Set("enabled", e.ambientOcclusion.enabled).Set("strength", e.ambientOcclusion.strength).Set("radius", e.ambientOcclusion.radius);
                j.Set("ambientOcclusion", std::move(occlusion));
            }
            if (e.bloom != d.bloom)
            {
                Value bloom = Value::MakeObject();
                bloom.Set("enabled", e.bloom.enabled).Set("intensity", e.bloom.intensity).Set("threshold", e.bloom.threshold)
                     .Set("scatter", e.bloom.scatter).Set("tint", Floats(&e.bloom.tint.x, 3));
                j.Set("bloom", std::move(bloom));
            }
            if (e.grading != d.grading)
            {
                const SceneColorGrading& g = e.grading;
                Value grading = Value::MakeObject();
                grading.Set("temperature", g.temperature).Set("tint", g.tint).Set("contrast", g.contrast).Set("saturation", g.saturation)
                       .Set("filter", Floats(&g.filter.x, 3)).Set("vignette", g.vignette).Set("vignetteSmoothness", g.vignetteSmoothness)
                       .Set("grain", g.grain);
                j.Set("grading", std::move(grading));
            }
            return j;
        }

        // Lenient like the rest of the loader: a wrong type keeps the default and says so; values are kept in a sane range
        // (a hand-edited file must not be able to blind the renderer with NaN or an enormous exposure).
        SceneEnvironment EnvironmentFromJson(const Value& j, std::vector<std::string>& warnings)
        {
            SceneEnvironment e;
            if (!j.IsObject()) { warnings.push_back("the environment is not an object, defaults used"); return e; }

            auto number = [&](const char* key, float& out, float lo, float hi)
            {
                if (!j.Has(key)) return;
                if (!j[key].IsNumber()) { warnings.push_back(std::string("environment.") + key + " is not a number, kept the default"); return; }
                const float v = j[key].AsFloat();
                out = (v != v) ? out : std::min(std::max(v, lo), hi);
            };
            number("ambientIntensity", e.ambientIntensity, 0.0f, 100.0f);
            number("iblIntensity", e.iblIntensity, 0.0f, 100.0f);
            number("reflectionIntensity", e.reflectionIntensity, 0.0f, 1.0f);     // only ever dims
            number("skyIntensity", e.skyIntensity, 0.0f, 100.0f);
            number("exposureEV", e.exposureEV, -20.0f, 20.0f);
            float dayNight = 0.0f;
            number("dayNight", dayNight, 0.0f, 1.0f);
            e.dayNight = dayNight > 0.5f;
            number("timeOfDay", e.timeOfDay, 0.0f, 24.0f);         number("sunHeading", e.sunHeading, -6.2832f, 6.2832f);
            number("sunStrength", e.sunStrength, 0.0f, 100.0f);    number("moonStrength", e.moonStrength, 0.0f, 100.0f);
            number("sunSize", e.sunSize, 0.005f, 0.3f);            number("moonSize", e.moonSize, 0.005f, 0.3f);
            number("starBrightness", e.starBrightness, 0.0f, 10.0f);
            number("milkyWay", e.milkyWay, 0.0f, 10.0f);           number("moonPhase", e.moonPhase, 0.0f, 1.0f);
            number("cloudCover", e.cloudCover, 0.0f, 1.0f);        number("cloudThickness", e.cloudThickness, 0.0f, 5.0f);
            number("cloudSize", e.cloudSize, 0.1f, 10.0f);         number("cloudWisps", e.cloudWisps, 0.0f, 1.0f);
            number("cloudSpeed", e.cloudSpeed, 0.0f, 200.0f);      number("cloudHeight", e.cloudHeight, 0.1f, 5.0f);
            number("cloudDetail", e.cloudDetail, 0.0f, 3.0f);      number("cloudShadows", e.cloudShadows, 0.0f, 1.0f);
            // sizes: powers of two (0 = automatic)
            const auto size = [&](const char* key, int& out, int lo, int hi)
            {
                float v = static_cast<float>(out);
                number(key, v, 0.0f, 65536.0f);
                if (v < 1.0f) { out = lo == 1 ? 1 : 0; return; }
                out = lo;
                while (out < hi && static_cast<float>(out) < v) out *= 2;
            };
            size("cloudScale", e.cloudScale, 1, 4);
            size("skyResolution", e.skyResolution, 128, 2048);     size("reflectionResolution", e.reflectionResolution, 64, 512);
            number("skyRotation", e.skyRotation, -6.2832f, 6.2832f);
            number("windSpeed", e.windSpeed, 0.0f, SceneEnvironment::kWindSpeedMax);   number("windHeading", e.windHeading, -6.2832f, 6.2832f);
            auto color = [&](const char* key, DirectX::XMFLOAT3& out)
            {
                if (!j.Has(key)) return;
                float c[3] = { out.x, out.y, out.z };
                if (ReadFloats(j[key], c, 3)) out = { c[0], c[1], c[2] };
                else warnings.push_back(std::string("environment.") + key + " is not 3 numbers, kept the default");
            };
            color("zenithColor", e.zenithColor);                   color("horizonColor", e.horizonColor);
            color("groundColor", e.groundColor);                   color("skyTint", e.skyTint);
            if (j.Has("ambientColor"))
            {
                float c[3] = { e.ambientColor.x, e.ambientColor.y, e.ambientColor.z };
                if (ReadFloats(j["ambientColor"], c, 3)) { e.ambientColor = { c[0], c[1], c[2] }; }
                else warnings.push_back("environment.ambientColor is not 3 numbers, kept the default");
            }
            if (j.Has("toneMapper"))
            {
                if (j["toneMapper"].IsString()) e.toneMapper = j["toneMapper"].AsString();
                else warnings.push_back("environment.toneMapper is not a string, kept the default");
            }

            if (j.Has("fog"))
            {
                const Value& f = j["fog"];
                if (!f.IsObject()) warnings.push_back("environment.fog is not an object, kept the default");
                else
                {
                    auto fogNumber = [&](const char* key, float& out, float lo, float hi)
                    {
                        if (!f.Has(key) || !f[key].IsNumber()) return;
                        const float v = f[key].AsFloat();
                        out = (v != v) ? out : std::min(std::max(v, lo), hi);
                    };
                    e.fog.enabled = f["enabled"].AsBool(e.fog.enabled);
                    e.fog.skyColor = f["skyColor"].AsBool(e.fog.skyColor);
                    fogNumber("density", e.fog.density, 0.0f, 10.0f);
                    fogNumber("heightFalloff", e.fog.heightFalloff, 0.0f, 10.0f);
                    fogNumber("baseHeight", e.fog.baseHeight, -100000.0f, 100000.0f);
                    fogNumber("start", e.fog.start, 0.0f, 100000.0f);
                    fogNumber("sunGlow", e.fog.sunGlow, 0.0f, 10.0f);
                    float c[3] = { e.fog.color.x, e.fog.color.y, e.fog.color.z };
                    if (f.Has("color") && ReadFloats(f["color"], c, 3)) e.fog.color = { c[0], c[1], c[2] };
                }
            }

            // a number inside one of the nested objects below, kept in range; anything else keeps the default
            auto nested = [](const Value& o, const char* key, float& out, float lo, float hi)
            {
                if (!o.Has(key) || !o[key].IsNumber()) return;
                const float v = o[key].AsFloat();
                if (v == v) out = std::min(std::max(v, lo), hi);
            };
            auto nestedColor = [](const Value& o, const char* key, DirectX::XMFLOAT3& out, float hi)
            {
                float c[3] = { out.x, out.y, out.z };
                if (!o.Has(key) || !ReadFloats(o[key], c, 3)) return;
                for (float& v : c) v = (v == v) ? std::min(std::max(v, 0.0f), hi) : 1.0f;
                out = { c[0], c[1], c[2] };
            };
            if (j.Has("ambientOcclusion"))
            {
                const Value& a = j["ambientOcclusion"];
                if (!a.IsObject()) warnings.push_back("environment.ambientOcclusion is not an object, kept the default");
                else
                {
                    e.ambientOcclusion.enabled = a["enabled"].AsBool(e.ambientOcclusion.enabled);
                    nested(a, "strength", e.ambientOcclusion.strength, 0.0f, 4.0f);
                    nested(a, "radius", e.ambientOcclusion.radius, 0.01f, 100.0f);
                }
            }
            if (j.Has("autoExposure"))
            {
                const Value& a = j["autoExposure"];
                if (!a.IsObject()) warnings.push_back("environment.autoExposure is not an object, kept the default");
                else
                {
                    SceneAutoExposure& x = e.autoExposure;
                    x.enabled = a["enabled"].AsBool(x.enabled);
                    x.middle = a["middle"].AsBool(x.middle);
                    nested(a, "strength", x.strength, 0.0f, 1.0f);
                    nested(a, "brighten", x.brighten, 0.0f, 16.0f);
                    nested(a, "darken", x.darken, 0.0f, 16.0f);
                    nested(a, "speedToBright", x.speedToBright, 0.0f, 100.0f);
                    nested(a, "speedToDark", x.speedToDark, 0.0f, 100.0f);
                    nested(a, "ignoreDarkest", x.ignoreDarkest, 0.0f, 0.9f);
                    nested(a, "ignoreBrightest", x.ignoreBrightest, 0.0f, 0.9f);
                }
            }
            if (j.Has("bloom"))
            {
                const Value& b = j["bloom"];
                if (!b.IsObject()) warnings.push_back("environment.bloom is not an object, kept the default");
                else
                {
                    e.bloom.enabled = b["enabled"].AsBool(e.bloom.enabled);
                    nested(b, "intensity", e.bloom.intensity, 0.0f, 1.0f);
                    nested(b, "threshold", e.bloom.threshold, 0.0f, 100.0f);
                    nested(b, "scatter", e.bloom.scatter, 0.0f, 1.0f);
                    nestedColor(b, "tint", e.bloom.tint, 10.0f);
                }
            }
            if (j.Has("grading"))
            {
                const Value& g = j["grading"];
                if (!g.IsObject()) warnings.push_back("environment.grading is not an object, kept the default");
                else
                {
                    nested(g, "temperature", e.grading.temperature, kMinTemperature, kMaxTemperature);
                    nested(g, "tint", e.grading.tint, -1.0f, 1.0f);
                    nested(g, "contrast", e.grading.contrast, 0.0f, 3.0f);
                    nested(g, "saturation", e.grading.saturation, 0.0f, 3.0f);
                    nestedColor(g, "filter", e.grading.filter, 10.0f);
                    nested(g, "vignette", e.grading.vignette, 0.0f, 1.0f);
                    nested(g, "vignetteSmoothness", e.grading.vignetteSmoothness, 0.0f, 1.0f);
                    nested(g, "grain", e.grading.grain, 0.0f, 1.0f);
                }
            }

            if (j.Has("sky"))
            {
                const Value& sky = j["sky"];
                const std::string type = sky.IsObject() ? sky["type"].AsString() : std::string();
                if (type == "procedural")
                {
                    e.sky = SceneEnvironment::Sky::Procedural;
                    auto skyNumber = [&](const char* key, float& out, float lo, float hi)
                    {
                        if (!sky.Has(key) || !sky[key].IsNumber()) return;
                        const float v = sky[key].AsFloat();
                        if (v == v) out = std::min(std::max(v, lo), hi);
                    };
                    skyNumber("sunElevation", e.sunElevation, -1.5707f, 1.5707f);      // negative: night
                    skyNumber("sunAzimuth", e.sunAzimuth, -6.2832f, 6.2832f);
                    skyNumber("sunRadiance", e.sunRadiance, 0.0f, 10000.0f);
                    skyNumber("brightness", e.skyBrightness, 0.0f, 100.0f);
                }
                else if (type == "image")
                {
                    if (sky["path"].IsString() && !sky["path"].AsString().empty())
                    {
                        e.sky = SceneEnvironment::Sky::Image;
                        e.imagePath = sky["path"].AsString();
                    }
                    else warnings.push_back("environment.sky is an image without a path, no sky");
                }
                else if (type == "cube")
                {
                    const Value& faces = sky["faces"];
                    bool valid = faces.IsArray() && faces.Size() == 6;
                    for (size_t i = 0; valid && i < 6; ++i) valid = faces.At(i).IsString() && !faces.At(i).AsString().empty();
                    if (valid)
                    {
                        e.sky = SceneEnvironment::Sky::Cube;
                        for (size_t i = 0; i < 6; ++i) e.cubeFaces[i] = faces.At(i).AsString();
                    }
                    else warnings.push_back("environment.sky is a cube map without six face paths, no sky");
                }
                else if (type != "none")
                    warnings.push_back("environment.sky has an unknown type '" + type + "', no sky");
                if (sky.IsObject() && sky.Has("ldrBoost"))
                {
                    if (!sky["ldrBoost"].IsNumber()) warnings.push_back("environment.sky.ldrBoost is not a number, kept the default");
                    else { const float v = sky["ldrBoost"].AsFloat(); if (v == v) e.ldrHighlightBoost = std::min(std::max(v, 1.0f), 64.0f); }
                }
            }
            return e;
        }

        Value PrefabVersionsToJson(Scene& scene, IAssetBridge& bridge)
        {
            std::set<std::string> prefabs, all;
            for (const auto [id, copy] : scene.Registry().view<PrefabComponent>().each())
                if (!copy.file.empty()) prefabs.insert(copy.file);
            all = prefabs;
            for (const std::string& file : prefabs) { const std::set<std::string> inside = bridge.Prefabs().Inside(file); all.insert(inside.begin(), inside.end()); }
            Value texts = Value::MakeObject();
            for (const std::string& file : all)
                if (const std::string version = bridge.Prefabs().Version(file); !version.empty()) texts.Set(file, version);
            return texts;
        }

        Value MaterialTableToJson(ComponentSaveContext& ctx)
        {
            Value materials = Value::MakeArray();
            for (size_t i = 0; i < ctx.inlineMaterials.size(); ++i)      // (the table can grow while earlier ones are written: textures only)
                materials.Push(MaterialToJson(*ctx.inlineMaterials[i], ctx, "#" + std::to_string(i)));
            return materials;
        }

        void MaterialTableFromJson(const Value& table, ComponentLoadContext& ctx)
        {
            for (size_t i = 0; i < table.Size(); ++i)
            {
                if (!table.At(i).IsObject()) { ctx.Warn("material #" + std::to_string(i) + " is not an object, replaced by a default one"); ctx.materials.push_back(std::make_shared<Material>()); continue; }
                ctx.materials.push_back(MaterialFromJson(table.At(i), ctx, i));
            }
        }

        Value MaterialValueToJson(const Material& material, ComponentSaveContext& ctx)
        {
            return MaterialToJson(material, ctx, ctx.who);
        }

        std::shared_ptr<Material> MaterialValueFromJson(const Value& value, ComponentLoadContext& ctx)
        {
            return MaterialFromJson(value, ctx, 0);
        }

        Value ComponentsToJson(Scene& scene, Entity entity, ComponentSaveContext& ctx)
        {
            ctx.who = Describe(entity.Has<NameComponent>() ? entity.Get<NameComponent>().name : "Entity", scene.GetUuid(entity).ToString());
            Value o = Value::MakeObject();
            WriteComponents(scene, entity, ctx, o);
            return o;
        }

        std::vector<Entity> AddEntities(Scene& into, const std::vector<const Value*>& entries, ComponentLoadContext& ctx, const std::string& progress)
        {
            std::vector<Entity> created(entries.size());
            for (const Value* entry : entries)
                if (const Value& marks = (*entry)["instance"]; marks.IsObject() && !marks["missing"].AsString().empty()) ctx.incomplete = true;

            // pass 1: every entity exists, so a parent listed after its child can still be found
            for (size_t i = 0; i < entries.size(); ++i)
            {
                const Value& j = *entries[i];
                if (!j.IsObject()) { ctx.Warn("entity #" + std::to_string(i) + " is not an object, skipped"); continue; }
                const std::string name = j["name"].IsString() ? j["name"].AsString() : "Entity";
                Uuid id;
                const bool hasId = Uuid::Parse(j["id"].AsString(), id) && !id.IsNull();
                Entity e = hasId ? into.CreateEntityWithUuid(name, id) : Entity();
                if (!e.IsValid())
                {
                    ctx.Warn(hasId ? "entity '" + name + "' repeats the id " + id.ToString() + ", it got a new one"
                                   : "entity '" + name + "' has no valid id, it got a new one");
                    e = into.CreateEntity(name);
                }
                created[i] = e;
            }

            // pass 2: parents, transforms, components
            for (size_t i = 0; i < entries.size(); ++i)
            {
                if (i % 64 == 0 && !progress.empty()) LoadProgress::Report(progress, i, entries.size());
                if (created[i].IsValid()) ApplyEntity(into, created[i], *entries[i], ctx);
            }

            // the order of children where it is not the order of the entries (a copy of a prefab with things added among its parts)
            for (size_t i = 0; i < entries.size(); ++i)
            {
                const Value& order = (*entries[i])["children"];
                for (size_t k = 0; k < order.Size(); ++k)
                {
                    Uuid id;
                    if (!Uuid::Parse(order.At(k).AsString(), id)) continue;
                    const Entity child = into.FindByUuid(id);
                    if (child.IsValid() && into.GetParent(child) == created[i]) into.MoveSibling(child, Entity());
                }
            }
            return created;
        }

        SaveResult Save(Scene& scene, IAssetBridge& bridge, const SaveOptions& options)
        {
            SaveResult result;
            SaveContext ctx(bridge, result.warnings);
            ctx.snapshot = options.snapshot;
            ctx.instead = options.instead;

            bool prefabs = false;
            for (const auto [id, copy] : scene.Registry().view<PrefabComponent>().each()) prefabs = prefabs || !copy.file.empty();

            // The roots in their order (the hierarchy's), each followed by its subtree. Loading creates entities in file order and
            // a new entity goes last, so a saved-then-loaded scene has the same order and saves the same text again.
            Value entities = Value::MakeArray();
            for (Entity root = scene.FirstRoot(); root.IsValid(); root = scene.NextRoot(root))
                WriteEntity(scene, root, ctx, entities);

            const Value materials = MaterialTableToJson(ctx);

            Value doc = Value::MakeObject();
            doc.Set("format", kFormat).Set("version", prefabs ? kVersion : 2);
            if (materials.Size() > 0) doc.Set("materials", materials);
            doc.Set("entities", entities);
            const Value environment = EnvironmentToJson(scene.GetEnvironment());
            if (environment.Size() > 0) doc.Set("environment", environment);
            if (options.snapshot)
            {
                // Which text each prefab file had: undoing "Update prefab" takes that back too.
                if (Value texts = PrefabVersionsToJson(scene, bridge); texts.Size() > 0) doc.Set("prefabs", std::move(texts));
                // ... and the values of the material files: undoing a change to one takes it back
                if (Value graphs = bridge.Materials().Graphs().ToSnapshot(); graphs.Size() > 0) doc.Set("materialGraphs", std::move(graphs));
                if (Value files = MaterialLibrary::ToSnapshot(ctx); files.Size() > 0) doc.Set("materialFiles", std::move(files));
            }
            result.text = doc.Dump(2);
            return result;
        }

        // The model files a value names, each once, in their order: the parts of models ("model/a.fbx#mesh/3") and what stands under "model".
        static void CollectModels(const Value& value, const std::string& key, std::vector<std::string>& out)
        {
            if (value.IsArray()) { for (size_t i = 0; i < value.Size(); ++i) CollectModels(value.At(i), key, out); return; }
            if (value.IsObject()) { for (const std::string& k : value.Keys()) CollectModels(value[k], k, out); return; }
            if (!value.IsString()) return;
            const std::string name = value.AsString();
            std::string path; AssetNames::ModelPart part; size_t index;
            if (!AssetNames::ParseModelPart(name, path, part, index))
            {
                const size_t dot = name.rfind('.');
                if (key != "model" || dot == std::string::npos || !Assets::IsModelExtension(name.substr(dot))) return;
                path = name;
            }
            if (std::find(out.begin(), out.end(), path) == out.end()) out.push_back(path);
        }

        LoadResult Load(const std::string& text, Scene& into, IAssetBridge& bridge, const LoadOptions& options)
        {
            LoadResult result;
            const LoadProgress::Scope loading(options.label);
            const Json::ParseResult parsed = Json::Parse(text);
            if (!parsed.ok) { result.error = "not a valid scene file: " + parsed.error; return result; }

            const Value& root = parsed.value;
            if (!root.IsObject() || root["format"].AsString() != kFormat) { result.error = "not a DXEngine scene file (the 'format' key is missing or different)"; return result; }
            const int version = root["version"].AsInt(0);
            if (version < 1) { result.error = "the scene file has no valid version"; return result; }
            if (version > kVersion) { result.error = "the scene file is version " + std::to_string(version) + ", this build reads up to version " + std::to_string(kVersion) + ": update the engine"; return result; }
            if (!root["entities"].IsArray()) { result.error = "the scene file has no 'entities' list"; return result; }

            LoadContext ctx(bridge, result.warnings);
            ctx.missing = &result.missing;
            ctx.snapshot = options.snapshot;
            ctx.rocksAsTheyAre = options.rocksAsTheyAre;
            // (a state of undo has numbers for its materials; anywhere else a number is the place in the table: SceneParts)
            std::unordered_map<int, size_t> places;
            for (size_t i = 0; i < root["materialNumbers"].Size(); ++i) places.emplace(root["materialNumbers"].At(i).AsInt(-1), i);
            ctx.materialValues = [&](int index) -> const Value*
            {
                if (places.empty()) return index < 0 ? nullptr : &root["materials"].At(static_cast<size_t>(index));
                const auto place = places.find(index);
                return place == places.end() ? nullptr : &root["materials"].At(place->second);
            };

            // A file being opened: the prefabs are read again (they may have changed since). A snapshot: they are as they were then.
            if (!options.snapshot) bridge.Prefabs().Forget();
            else
            {
                std::map<std::string, std::string> versions;
                for (const std::string& file : root["prefabs"].Keys()) versions[file] = root["prefabs"][file].AsString();
                bridge.Prefabs().GoBack(versions, bridge, result.warnings);
            }

            std::vector<std::string> models;
            if (!options.snapshot)
            {
                CollectModels(root["materials"], {}, models);
                CollectModels(root["entities"], {}, models);
                bridge.Expect(models);
            }
            if (options.snapshot)
            {
                bridge.Materials().Graphs().FromSnapshot(root["materialGraphs"], ctx);      // (the materials draw with them)
                bridge.Materials().FromSnapshot(root["materialFiles"], ctx);
            }
            MaterialTableFromJson(root["materials"], ctx);
            if (!places.empty())
            {
                const std::vector<std::shared_ptr<Material>> made = std::move(ctx.materials);
                ctx.materials.clear();
                for (const auto& [number, place] : places)
                {
                    if (number < 0 || place >= made.size()) continue;
                    if (ctx.materials.size() <= static_cast<size_t>(number)) ctx.materials.resize(static_cast<size_t>(number) + 1);
                    ctx.materials[static_cast<size_t>(number)] = made[place];
                }
            }
            for (size_t i = 0; i < ctx.materials.size(); ++i) if (ctx.materials[i]) result.materials.push_back({ static_cast<int>(i), ctx.materials[i] });

            Scene fresh;                                   // built on the side: a failure half way leaves the caller's scene alone
            const Value& entities = root["entities"];
            // the copies of prefabs become the entities they stand for
            std::vector<const Value*> entries;
            std::deque<Value> expanded;
            for (size_t i = 0; i < entities.Size(); ++i)
            {
                const Value& j = entities.At(i);
                if (!j["prefab"].IsObject()) { entries.push_back(&j); continue; }
                for (const PrefabNode& node : Prefabs::Expanded(j, bridge, result.warnings, &result.missing))
                {
                    expanded.push_back(PrefabText::ToValue(node));
                    entries.push_back(&expanded.back());
                }
            }
            if (!options.snapshot && !expanded.empty())
            {
                models.clear();                            // (the prefabs' own: what is there or on its way already is not read twice)
                for (const Value& node : expanded) CollectModels(node, {}, models);
                bridge.Expect(models);
            }
            const std::vector<Entity> created = AddEntities(fresh, entries, ctx, options.label);

            // The foliage an older scene's terrains had. It stays as it was while the ground or a file it names is not there (in a newer scene, too).
            std::vector<std::pair<Entity, const Value*>> terrains;
            for (size_t i = 0; i < created.size(); ++i)
            {
                const Value& j = *entries[i];
                if (!created[i].IsValid() || !j["terrain"].IsObject()) continue;
                if (version >= 2 && !j["foliage"].IsObject() && !j["terrain"]["foliage"].IsArray()) continue;
                ctx.who = Describe(fresh.Registry().get<NameComponent>(created[i].Id()).name, fresh.GetUuid(created[i]).ToString());
                if (created[i].Has<TerrainComponent>() && ScatterFromFoliage::FilesAreThere(ctx, j)) terrains.push_back({ created[i], &j });
                else if (j["foliage"].IsObject()) KeepUnloaded(ctx, created[i], "foliage", j["foliage"]);
            }
            if (!terrains.empty()) ScatterFromFoliage::Convert(ctx, fresh, root["materials"], terrains);

            // a file without an environment has the default one: loading a scene replaces the whole picture, not just the entities
            fresh.SetEnvironment(root.Has("environment") ? EnvironmentFromJson(root["environment"], result.warnings) : SceneEnvironment());

            result.entities = fresh.EntityCount();
            into = std::move(fresh);
            result.ok = true;
            return result;
        }
    }
}
