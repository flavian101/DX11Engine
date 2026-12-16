// ============================================================================
// The engine's own components: each registered ONCE, with how it is saved, loaded and copied (see ComponentRegistry.h).
//
// The ORDER is the order of the keys in a scene file and the order components are loaded and copied in. Where one component
// reads another while it is loaded, the one that is read comes first: the terrain (and its foliage) and the water before the
// mesh renderer that draws them, the renderer before the terrain's layers are matched to its material (Terrain's afterLoad).
//
// A new component: add it to Components.h (or its own header), register it at the end of RegisterBuiltinComponents with its
// save / load (and a copy of its own when a duplicate must differ from the original), and give it an Inspector editor.
// ============================================================================
#include "dxpch.h"
#include "ComponentRegistry.h"
#include "ComponentSerialization.h"
#include "ParticleSerialization.h"
#include "Scene.h"
#include "assets/model/ModelAsset.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/water/TerrainWater.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        // ---------------------------------------------------------------- names and ranges, each written once
        const EnumName<LightType> kLightTypes[] = { { LightType::Directional, "directional" }, { LightType::Point, "point" }, { LightType::Spot, "spot" } };
        const EnumName<TerrainSettings::Source> kTerrainSources[] = { { TerrainSettings::Source::Noise, "noise" }, { TerrainSettings::Source::Heightmap, "heightmap" }, { TerrainSettings::Source::Data, "data" } };
        const EnumName<PlaybackMode> kModes[] = { { PlaybackMode::Once, "once" }, { PlaybackMode::Loop, "loop" }, { PlaybackMode::PingPong, "pingpong" } };
        const EnumName<CameraProjection> kCameraProjections[] = { { CameraProjection::Perspective, "perspective" }, { CameraProjection::Orthographic, "orthographic" } };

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
            { "stoneSize", &RiverComponent::stoneSize, 0.1f, 6.0f } };

        const NumberField<CharacterControllerComponent> kCharacterFields[] = {
            { "walkSpeed", &CharacterControllerComponent::walkSpeed, 0.0f, 100.0f }, { "runSpeed", &CharacterControllerComponent::runSpeed, 0.0f, 200.0f },
            { "jumpSpeed", &CharacterControllerComponent::jumpSpeed, 0.0f, 100.0f }, { "gravity", &CharacterControllerComponent::gravity, 0.0f, 200.0f },
            { "lookSensitivity", &CharacterControllerComponent::lookSensitivity, 0.0f, 5.0f },
            { "maxPitch", &CharacterControllerComponent::maxPitch, 0.0f, 89.9f } };

        const NumberField<SpringArmComponent> kSpringArmFields[] = {
            { "length", &SpringArmComponent::length, 0.0f, 1000.0f }, { "lagSpeed", &SpringArmComponent::lagSpeed, 0.0f, 1000.0f },
            { "maxLag", &SpringArmComponent::maxLag, 0.0f, 1000.0f }, { "probeMargin", &SpringArmComponent::probeMargin, 0.0f, 10.0f } };

        // ---------------------------------------------------------------- river
        Value RiverToJson(const RiverComponent& r)
        {
            Value o = Value::MakeObject();
            Value points = Value::MakeArray();           // x, z, width of one point after another
            for (const RiverPoint& p : r.points) { points.Push(Value(p.x)); points.Push(Value(p.z)); points.Push(Value(p.width)); }
            o.Set("points", std::move(points));
            for (const auto& field : kRiverFields) o.Set(field.key, r.*field.field);
            o.Set("carve", r.carve).Set("seed", static_cast<double>(r.seed));
            if (r.bed && !r.bed->terrains.empty())
            {
                Value bed = Value::MakeObject();
                bed.Set("course", Hex(r.bed->course));
                Value terrains = Value::MakeArray();
                for (const RiverBed::Dug& d : r.bed->terrains)
                {
                    Value t = Value::MakeObject();
                    t.Set("terrain", Hex(d.terrain));
                    t.Set("samples", ToBase64(d.samples.data(), d.samples.size() * sizeof(uint32_t)));
                    t.Set("change", ToBase64(d.change.data(), d.change.size() * sizeof(float)));
                    terrains.Push(std::move(t));
                }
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
            r.seed = static_cast<uint32_t>(std::clamp(j["seed"].AsNumber(1.0), 0.0, 4294967295.0));
            if (const Value& b = j["bed"]; b.IsObject())
            {
                auto bed = std::make_shared<RiverBed>();
                bed->course = std::strtoull(b["course"].AsString().c_str(), nullptr, 16);
                const Value& terrains = b["terrains"];
                for (size_t i = 0; i < terrains.Size(); ++i)
                {
                    const Value& t = terrains.At(i);
                    RiverBed::Dug d;
                    d.terrain = std::strtoull(t["terrain"].AsString().c_str(), nullptr, 16);
                    d.samples = FromBase64<uint32_t>(t["samples"].AsString());
                    d.change = FromBase64<float>(t["change"].AsString());
                    if (d.samples.size() == d.change.size() && std::all_of(d.change.begin(), d.change.end(), [](float c) { return std::isfinite(c); }))
                        bed->terrains.push_back(std::move(d));
                }
                r.bed = std::move(bed);
            }
            return r;
        }

        // ---------------------------------------------------------------- terrain: its settings, layers and rules
        // A terrain is stored as its SETTINGS: the ground and the mesh are built from them when the scene is loaded. Everything is
        // written, whichever source is in use, so switching source in the editor and back does not lose the other one's numbers.
        Value TerrainToJson(const TerrainSettings& s)
        {
            Value o = Value::MakeObject();
            o.Set("source", NameOf(kTerrainSources, s.source));
            o.Set("columns", static_cast<double>(s.columns)).Set("rows", static_cast<double>(s.rows));
            o.Set("spacing", s.spacing).Set("uvRepeat", s.uvRepeat);
            o.Set("seed", static_cast<double>(s.seed)).Set("amplitude", s.amplitude).Set("featureSize", s.featureSize)
             .Set("octaves", static_cast<double>(s.octaves));
            o.Set("heightmap", s.heightmap).Set("baseHeight", s.baseHeight).Set("heightScale", s.heightScale);
            if (s.source == TerrainSettings::Source::Data)
                o.Set("dataId", Hex(s.dataId)).Set("revision", static_cast<double>(s.revision));   // 64 bits do not fit a JSON number: hex text
            if (s.chunkCells != TerrainSettings{}.chunkCells) o.Set("chunkCells", static_cast<double>(s.chunkCells));
            return o;
        }

        // A layer's rule, every value (a layer whose rule is the default writes none).
        Value RuleToJson(const TerrainLayerRule& r)
        {
            Value o = Value::MakeObject();
            o.Set("enabled", r.enabled);
            o.Set("minSlope", r.minSlope).Set("maxSlope", r.maxSlope).Set("slopeFade", r.slopeFade);
            o.Set("useMinHeight", r.useMinHeight).Set("minHeight", r.minHeight);
            o.Set("useMaxHeight", r.useMaxHeight).Set("maxHeight", r.maxHeight);
            o.Set("heightFade", r.heightFade).Set("ragged", r.ragged).Set("raggedSize", r.raggedSize);
            return o;
        }

        // A terrain's texture layers, in order: [ { "name": "Rock", "color": [r, g, b], "tile": 6, "albedo": "...", "rule": { ... } } ].
        Value TerrainLayersToJson(const std::vector<TerrainLayer>& layers, ComponentSaveContext& ctx)
        {
            Value list = Value::MakeArray();
            for (size_t i = 0; i < layers.size(); ++i)
            {
                const TerrainLayer& l = layers[i];
                Value o = Value::MakeObject();
                o.Set("name", l.name).Set("color", Floats(&l.color.x, 3)).Set("tile", l.tile);
                const auto image = [&](const char* key, const std::shared_ptr<RHI::ITexture>& texture, TextureSlot slot)
                {
                    if (!texture) return;
                    const std::string name = ctx.bridge.NameTexture(*texture, slot);
                    if (name.empty()) ctx.Warn("the " + std::string(key) + " image of terrain layer '" + l.name + "' of " + ctx.who + " has no file and was not saved");
                    else o.Set(key, name);
                };
                image("albedo", l.albedo, TerrainAlbedoSlot(static_cast<uint32_t>(i)));
                image("normal", l.normal, TerrainNormalSlot(static_cast<uint32_t>(i)));
                if (l.rule != TerrainLayerRule{}) o.Set("rule", RuleToJson(l.rule));
                list.Push(std::move(o));
            }
            return list;
        }

        // A value that is missing keeps the default; one that is out of range is repaired (TerrainSettings::Sanitize) with a warning.
        TerrainSettings TerrainFromJson(const Value& j, ComponentLoadContext& ctx)
        {
            TerrainSettings s;
            if (j.Has("source") && !ParseEnum(kTerrainSources, j["source"].AsString(), s.source))
                ctx.Warn(ctx.who + ": unknown terrain source '" + j["source"].AsString() + "', used noise");
            const auto count = [&](const char* key, uint32_t& field)
            {
                if (!j.Has(key)) return;
                const double v = j[key].AsNumber(static_cast<double>(field));
                field = v < 0.0 ? 0u : v > 4294967295.0 ? 4294967295u : static_cast<uint32_t>(v);
            };
            count("columns", s.columns); count("rows", s.rows); count("seed", s.seed); count("octaves", s.octaves);
            count("revision", s.revision); count("chunkCells", s.chunkCells);
            if (j.Has("dataId")) s.dataId = std::strtoull(j["dataId"].AsString().c_str(), nullptr, 16);
            s.spacing = j["spacing"].AsFloat(s.spacing);         s.uvRepeat = j["uvRepeat"].AsFloat(s.uvRepeat);
            s.amplitude = j["amplitude"].AsFloat(s.amplitude);   s.featureSize = j["featureSize"].AsFloat(s.featureSize);
            s.baseHeight = j["baseHeight"].AsFloat(s.baseHeight); s.heightScale = j["heightScale"].AsFloat(s.heightScale);
            if (j.Has("heightmap")) s.heightmap = j["heightmap"].AsString();
            if (s.Sanitize()) ctx.Warn(ctx.who + ": some terrain settings were out of range and were repaired");
            return s;
        }

        TerrainLayerRule RuleFromJson(const Value& j)
        {
            TerrainLayerRule r;
            r.enabled = j["enabled"].AsBool(r.enabled);
            r.minSlope = j["minSlope"].AsFloat(r.minSlope);          r.maxSlope = j["maxSlope"].AsFloat(r.maxSlope);
            r.slopeFade = j["slopeFade"].AsFloat(r.slopeFade);
            r.useMinHeight = j["useMinHeight"].AsBool(r.useMinHeight); r.minHeight = j["minHeight"].AsFloat(r.minHeight);
            r.useMaxHeight = j["useMaxHeight"].AsBool(r.useMaxHeight); r.maxHeight = j["maxHeight"].AsFloat(r.maxHeight);
            r.heightFade = j["heightFade"].AsFloat(r.heightFade);
            r.ragged = j["ragged"].AsFloat(r.ragged);                r.raggedSize = j["raggedSize"].AsFloat(r.raggedSize);
            r.Sanitize();
            return r;
        }

        // The older form: the rules as a list of { "layer": i, ... }, the rest of each layer in the terrain's material.
        void TerrainRulesFromJson(const Value& list, TerrainLayerRules& rules, ComponentLoadContext& ctx)
        {
            for (size_t i = 0; i < list.Size(); ++i)
            {
                const Value& j = list.At(i);
                const int layer = j["layer"].AsInt(-1);
                if (layer < 0 || layer >= static_cast<int>(rules.size()))
                {
                    ctx.Warn(ctx.who + ": a terrain layer rule names no layer, it was dropped");
                    continue;
                }
                rules[static_cast<size_t>(layer)] = RuleFromJson(j);
            }
        }

        std::vector<TerrainLayer> TerrainLayersFromJson(const Value& list, ComponentLoadContext& ctx)
        {
            std::vector<TerrainLayer> layers;
            for (size_t i = 0; i < list.Size(); ++i)
            {
                if (layers.size() == TerrainLayers::kMaxLayers) { ctx.Warn(ctx.who + ": the terrain has more texture layers than the " + std::to_string(TerrainLayers::kMaxLayers) + " it can draw, the rest were dropped"); break; }
                const Value& j = list.At(i);
                const uint32_t index = static_cast<uint32_t>(layers.size());
                TerrainLayer l = TerrainLayers::MakeDefault(index);
                if (j["name"].IsString()) l.name = j["name"].AsString();
                ReadFloats(j["color"], &l.color.x, 3);
                l.tile = j["tile"].AsFloat(l.tile);
                const auto image = [&](const char* key, TextureSlot slot)
                {
                    if (!j[key].IsString()) return std::shared_ptr<RHI::ITexture>();
                    auto texture = ctx.bridge.ResolveTexture(j[key].AsString(), slot);
                    if (!texture) ctx.Warn(ctx.who + ": the " + key + " image '" + j[key].AsString() + "' of terrain layer '" + l.name + "' could not be loaded");
                    return texture;
                };
                l.albedo = image("albedo", TerrainAlbedoSlot(index));
                l.normal = image("normal", TerrainNormalSlot(index));
                if (j["rule"].IsObject()) l.rule = RuleFromJson(j["rule"]);
                layers.push_back(std::move(l));
            }
            TerrainLayers::Sanitize(layers);
            return layers;
        }

        // ---------------------------------------------------------------- material lists
        // A list of material choices, one per slot (a mesh's submeshes, a foliage model's materials): null = the asset's own; a material the
        // bridge can name, by its name ({ "ref": ... }); anything else (an override, a material of the scene's own) by its index in the
        // scene's material table ({ "material": i }), which writes an override as "the model's material + what differs".
        Value MaterialListToJson(ComponentSaveContext& ctx, const std::vector<std::shared_ptr<Material>>& list)
        {
            Value materials = Value::MakeArray();
            for (const std::shared_ptr<Material>& m : list)
            {
                if (!m) { materials.Push(Value()); continue; }
                const std::string ref = ctx.bridge.NameMaterial(*m);
                Value entry = Value::MakeObject();
                if (!ref.empty()) entry.Set("ref", ref);
                else              entry.Set("material", ctx.InlineMaterial(m));
                materials.Push(entry);
            }
            return materials;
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
                    if (!m) ctx.Warn(ctx.who + ": the material '" + ref + "' could not be loaded, " + fallback + " own is used");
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
        // material stays shared (as Duplicate always kept them).
        std::vector<std::shared_ptr<Material>> OwnOverrides(std::vector<std::shared_ptr<Material>> list)
        {
            for (std::shared_ptr<Material>& material : list)
                if (material && material->IsOverride()) material = MaterialFactory::CreateOverride(material);
            return list;
        }

        // ---------------------------------------------------------------- foliage
        // A terrain's foliage: { "types": [ { "name": "Pine", "shape": "pine", "model": "...", "rule": { ... }, "materials": [ ... ] } ] }. The
        // rocks and plants themselves are the terrain's data (its .terrain file). "materials" only when a type draws with materials of its own.
        Value FoliageToJson(ComponentSaveContext& ctx, const FoliageComponent& foliage)
        {
            Value types = Value::MakeArray();
            for (const FoliageType& t : foliage.types)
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
                if (AnyMaterial(t.materials)) o.Set("materials", MaterialListToJson(ctx, t.materials));
                types.Push(std::move(o));
            }
            Value o = Value::MakeObject();
            o.Set("types", std::move(types));
            return o;
        }

        // The rule values a file has, over 'r' (what a key that is missing keeps).
        void ReadFoliageRule(const Value& j, FoliageRule& r)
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

        std::vector<FoliageType> FoliageTypesFromJson(const Value& list, ComponentLoadContext& ctx)
        {
            std::vector<FoliageType> types;
            for (size_t i = 0; i < list.Size(); ++i)
            {
                if (types.size() == FoliageTypes::kMaxTypes) { ctx.Warn(ctx.who + ": more foliage types than a terrain can have, the rest were dropped"); break; }
                const Value& j = list.At(i);
                const std::string shape = j["shape"].AsString();
                if (!shape.empty() && !FoliageTypes::IsShape(shape)) ctx.Warn(ctx.who + ": the foliage shape '" + shape + "' is not one, a bush is drawn");
                FoliageType t = FoliageTypes::Builtin(shape);        // the shape's own rule is what a missing key keeps
                if (j["name"].IsString()) t.name = j["name"].AsString();
                t.model = j["model"].AsString();
                ReadFoliageRule(j["rule"], t.rule);
                t.materials = MaterialListFromJson(ctx, j["materials"], "the model's");
                types.push_back(std::move(t));
            }
            FoliageTypes::Sanitize(types);
            return types;
        }

        // The older form, before foliage types were open: the four built-in kinds, and a list of { "kind": k, ... } for the ones whose rule
        // (or model) somebody changed. They become the four built-in types, in the same order, so the rocks and plants keep their type.
        std::vector<FoliageType> OlderFoliageTypes(const Value& list, ComponentLoadContext& ctx)
        {
            std::vector<FoliageType> types = FoliageTypes::Builtins();
            for (size_t i = 0; i < list.Size(); ++i)
            {
                const Value& j = list.At(i);
                const int kind = j["kind"].AsInt(-1);
                if (kind < 0 || kind >= static_cast<int>(types.size()))
                {
                    ctx.Warn(ctx.who + ": a foliage rule names no kind, it was dropped");
                    continue;
                }
                FoliageType& t = types[static_cast<size_t>(kind)];
                ReadFoliageRule(j, t.rule);
                t.model = j["model"].AsString();
            }
            return types;
        }

        // Each type's own model, loaded through the bridge (one that cannot be is drawn as its shape, and said so).
        void LoadFoliageModels(FoliageComponent& foliage, ComponentLoadContext& ctx)
        {
            foliage.runtime.models.assign(foliage.types.size(), nullptr);
            for (size_t i = 0; i < foliage.types.size(); ++i)
            {
                const std::string& path = foliage.types[i].model;
                if (path.empty()) continue;
                if (const std::shared_ptr<ModelAsset> asset = ctx.bridge.ResolveModel(path))
                    foliage.runtime.models[i] = FoliageModelFrom(*asset, foliage.types[i].shape);
                if (!foliage.runtime.models[i]) ctx.Warn(ctx.who + ": the model '" + path + "' could not be scattered, the built-in one is used");
            }
        }

        // ================================================================ one function per component and direction
        // ---- transform (every entity has one: loading changes the values it was created with)
        void SaveTransform(ComponentSaveContext&, Entity e, Value& o)
        {
            const TransformComponent& t = e.Get<TransformComponent>();
            Value tj = Value::MakeObject();
            tj.Set("position", Floats(&t.position.x, 3)).Set("rotation", Floats(&t.rotation.x, 4)).Set("scale", Floats(&t.scale.x, 3));
            o.Set("transform", tj);
        }

        void LoadTransform(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j.Has("transform")) return;
            const std::string& who = ctx.who;
            TransformComponent& t = e.Get<TransformComponent>();
            const Value& tj = j["transform"];
            if (tj.Has("position") && !ReadFloats(tj["position"], &t.position.x, 3)) ctx.Warn(who + ": position is not 3 numbers, kept the default");
            if (tj.Has("scale") && !ReadFloats(tj["scale"], &t.scale.x, 3)) ctx.Warn(who + ": scale is not 3 numbers, kept the default");
            if (tj.Has("rotation"))
            {
                float q[4];
                if (!ReadFloats(tj["rotation"], q, 4)) ctx.Warn(who + ": rotation is not 4 numbers, kept the default");
                else
                {
                    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
                    if (len < 1e-6f) ctx.Warn(who + ": rotation is a zero quaternion, kept the default");
                    else if (std::fabs(len - 1.0f) <= 1e-4f) t.rotation = { q[0], q[1], q[2], q[3] };      // already unit: stored bit for bit
                    else t.rotation = { q[0] / len, q[1] / len, q[2] / len, q[3] / len };                  // a hand-written one: made unit
                }
            }
        }

        // ---- light
        void SaveLight(ComponentSaveContext&, Entity e, Value& o)
        {
            const LightComponent& l = e.Get<LightComponent>();
            Value lj = Value::MakeObject();
            lj.Set("type", NameOf(kLightTypes, l.type)).Set("color", Floats(&l.color.x, 3)).Set("intensity", l.intensity).Set("range", l.range)
              .Set("innerCone", l.innerConeDegrees).Set("outerCone", l.outerConeDegrees).Set("castsShadows", l.castsShadows);
            o.Set("light", lj);
        }

        void LoadLight(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["light"].IsObject()) return;
            const std::string& who = ctx.who;
            const Value& lj = j["light"];
            LightComponent l;
            if (lj.Has("type") && !ParseEnum(kLightTypes, lj["type"].AsString(), l.type)) ctx.Warn(who + ": unknown light type '" + lj["type"].AsString() + "', used point");
            if (lj.Has("color") && !ReadFloats(lj["color"], &l.color.x, 3)) ctx.Warn(who + ": light color is not 3 numbers, kept the default");
            const auto num = [&](const char* key, float& dst) { if (lj.Has(key) && !ReadFloat(lj[key], dst)) ctx.Warn(who + ": light '" + key + "' is not a number, kept the default"); };
            num("intensity", l.intensity); num("range", l.range); num("innerCone", l.innerConeDegrees); num("outerCone", l.outerConeDegrees);
            l.castsShadows = lj["castsShadows"].AsBool(l.castsShadows);
            e.Add<LightComponent>(l);
        }

        // ---- particle emitter (its simulation is runtime state: a copy starts without particles, see ParticleEmitterRuntime)
        void SaveParticles(ComponentSaveContext&, Entity e, Value& o) { o.Set("particles", ParticleSerialization::ToJson(e.Get<ParticleEmitterComponent>())); }

        void LoadParticles(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["particles"].IsObject()) return;
            ParticleEmitterComponent emitter;
            ParticleSerialization::FromJson(j["particles"], emitter, ctx.warnings, ctx.who);
            e.Add<ParticleEmitterComponent>(std::move(emitter));
        }

        // ---- camera
        void SaveCamera(ComponentSaveContext&, Entity e, Value& o)
        {
            const CameraComponent& c = e.Get<CameraComponent>();
            Value cj = Value::MakeObject();
            cj.Set("fov", c.fieldOfView).Set("near", c.nearPlane).Set("far", c.farPlane).Set("primary", c.primary);
            const CameraComponent defaults;               // the newer settings only when they are not the default: older files stay as they were
            if (c.priority != defaults.priority) cj.Set("priority", c.priority);
            if (c.projection != defaults.projection) cj.Set("projection", NameOf(kCameraProjections, c.projection));
            if (c.orthoSize != defaults.orthoSize) cj.Set("orthoSize", c.orthoSize);
            if (c.blendSeconds != defaults.blendSeconds) cj.Set("blend", c.blendSeconds);
            o.Set("camera", std::move(cj));
        }

        void LoadCamera(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["camera"].IsObject()) return;
            const Value& cj = j["camera"];
            CameraComponent c;
            ReadClamped(ctx, cj, "camera", "fov", c.fieldOfView, 1.0f, 170.0f);
            ReadClamped(ctx, cj, "camera", "near", c.nearPlane, 0.001f, 1000.0f);
            ReadClamped(ctx, cj, "camera", "far", c.farPlane, 0.01f, 1.0e7f);
            if (c.farPlane <= c.nearPlane)
            {
                ctx.Warn(ctx.who + ": the camera's far plane is not beyond its near plane, moved out");
                c.farPlane = c.nearPlane * 1000.0f;
            }
            c.primary = cj["primary"].AsBool(c.primary);
            if (cj.Has("priority"))
            {
                float p = 0.0f;
                if (ReadFloat(cj["priority"], p)) c.priority = static_cast<int>(std::clamp(p, -1000000.0f, 1000000.0f));
                else ctx.Warn(ctx.who + ": camera 'priority' is not a number, kept the default");
            }
            if (cj.Has("projection") && !ParseEnum(kCameraProjections, cj["projection"].AsString(), c.projection))
                ctx.Warn(ctx.who + ": unknown camera projection '" + cj["projection"].AsString() + "', used perspective");
            ReadClamped(ctx, cj, "camera", "orthoSize", c.orthoSize, 0.01f, 1.0e6f);
            ReadClamped(ctx, cj, "camera", "blend", c.blendSeconds, 0.0f, 60.0f);
            e.Add<CameraComponent>(c);
        }

        // A copied camera is not primary: two primaries would leave which one the game looks through to creation order.
        void CopyCamera(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            CameraComponent c = fromScene.Registry().get<CameraComponent>(from);
            c.primary = false;
            toScene.Registry().emplace_or_replace<CameraComponent>(to, c);
        }

        // ---- spring arm (its runtime is never saved, and a copy starts its own)
        void SaveSpringArm(ComponentSaveContext&, Entity e, Value& o)
        {
            const SpringArmComponent& a = e.Get<SpringArmComponent>();
            Value aj = Value::MakeObject();
            for (const auto& field : kSpringArmFields) aj.Set(field.key, a.*field.field);
            aj.Set("offset", Floats(&a.offset.x, 3)).Set("collide", a.collide);
            o.Set("springArm", std::move(aj));
        }

        void LoadSpringArm(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["springArm"].IsObject()) return;
            const Value& aj = j["springArm"];
            SpringArmComponent a;
            for (const auto& field : kSpringArmFields) ReadClamped(ctx, aj, "spring arm", field.key, a.*field.field, field.lowest, field.highest);
            if (aj.Has("offset") && !ReadFloats(aj["offset"], &a.offset.x, 3)) ctx.Warn(ctx.who + ": spring arm offset is not 3 numbers, kept the default");
            a.collide = aj["collide"].AsBool(a.collide);
            e.Add<SpringArmComponent>(a);
        }

        void CopySpringArm(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            SpringArmComponent a = fromScene.Registry().get<SpringArmComponent>(from);
            a.runtime = {};
            toScene.Registry().emplace_or_replace<SpringArmComponent>(to, a);
        }

        // ---- the editor's marks: "editor": { "locked": true, "hidden": true }, only the ones that are on
        void SaveEditorFlags(ComponentSaveContext&, Entity e, Value& o)
        {
            const EditorFlagsComponent& flags = e.Get<EditorFlagsComponent>();
            if (!flags.locked && !flags.hiddenInEditor) return;
            Value fj = Value::MakeObject();
            if (flags.locked) fj.Set("locked", true);
            if (flags.hiddenInEditor) fj.Set("hidden", true);
            o.Set("editor", std::move(fj));
        }

        void LoadEditorFlags(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (!j["editor"].IsObject()) return;
            EditorFlagsComponent flags;
            flags.locked = j["editor"]["locked"].AsBool(false);
            flags.hiddenInEditor = j["editor"]["hidden"].AsBool(false);
            if (flags.locked || flags.hiddenInEditor) e.Add<EditorFlagsComponent>(flags);
        }

        // ---- the built-in gameplay (their runtime state is never saved; a copy starts its own, see the runtimes' copy operators)
        void SaveCharacter(ComponentSaveContext&, Entity e, Value& o)
        {
            const CharacterControllerComponent& c = e.Get<CharacterControllerComponent>();
            Value cj = Value::MakeObject();
            for (const auto& field : kCharacterFields) cj.Set(field.key, c.*field.field);
            o.Set("character", std::move(cj));
        }

        void LoadCharacter(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["character"].IsObject()) return;
            CharacterControllerComponent c;
            for (const auto& field : kCharacterFields) ReadClamped(ctx, j["character"], "character", field.key, c.*field.field, field.lowest, field.highest);
            e.Add<CharacterControllerComponent>(c);
        }

        void SaveRotator(ComponentSaveContext&, Entity e, Value& o)
        {
            const RotatorComponent& r = e.Get<RotatorComponent>();
            Value rj = Value::MakeObject();
            rj.Set("axis", Floats(&r.axis.x, 3)).Set("degreesPerSecond", r.degreesPerSecond).Set("localAxis", r.localAxis);
            o.Set("rotator", std::move(rj));
        }

        void LoadRotator(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["rotator"].IsObject()) return;
            const Value& rj = j["rotator"];
            RotatorComponent r;
            if (rj.Has("axis") && !ReadFloats(rj["axis"], &r.axis.x, 3)) ctx.Warn(ctx.who + ": rotator axis is not 3 numbers, kept the default");
            ReadClamped(ctx, rj, "rotator", "degreesPerSecond", r.degreesPerSecond, -36000.0f, 36000.0f);
            r.localAxis = rj["localAxis"].AsBool(r.localAxis);
            e.Add<RotatorComponent>(r);
        }

        void SaveMover(ComponentSaveContext&, Entity e, Value& o)
        {
            const MoverComponent& m = e.Get<MoverComponent>();
            Value mj = Value::MakeObject();
            mj.Set("offset", Floats(&m.offset.x, 3)).Set("duration", m.duration).Set("pingPong", m.pingPong).Set("smooth", m.smooth);
            o.Set("mover", std::move(mj));
        }

        void LoadMover(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["mover"].IsObject()) return;
            const Value& mj = j["mover"];
            MoverComponent m;
            if (mj.Has("offset") && !ReadFloats(mj["offset"], &m.offset.x, 3)) ctx.Warn(ctx.who + ": mover offset is not 3 numbers, kept the default");
            ReadClamped(ctx, mj, "mover", "duration", m.duration, 0.0f, 3600.0f);
            m.pingPong = mj["pingPong"].AsBool(m.pingPong);
            m.smooth = mj["smooth"].AsBool(m.smooth);
            e.Add<MoverComponent>(m);
        }

        // ---- tags
        template<typename Tag>
        void RegisterTag(ComponentRegistry& registry, const char* name, const char* key, uint32_t flags)
        {
            ComponentType& t = registry.Register<Tag>(name, key, flags);
            const std::string k = key;
            t.save = [k](ComponentSaveContext&, Entity, Value& o) { o.Set(k, true); };
            t.load = [k](ComponentLoadContext&, Entity e, const Value& j) { if (j[k].AsBool()) e.Add<Tag>(); };
        }

        // ---- terrain: the settings are in the file, the ground and its mesh are built when it is loaded
        void SaveTerrain(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            const TerrainComponent& terrain = e.Get<TerrainComponent>();
            Value t = TerrainToJson(terrain.settings);
            if (!terrain.layers.empty()) t.Set("layers", TerrainLayersToJson(terrain.layers, ctx));
            if (terrain.paintFromRules) t.Set("paintFromRules", true);
            if (!terrain.biome.empty()) t.Set("biome", terrain.biome);
            o.Set("terrain", std::move(t));
        }

        void LoadTerrain(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["terrain"].IsObject()) return;
            TerrainComponent t;
            t.settings = TerrainFromJson(j["terrain"], ctx);
            if (j["terrain"]["layers"].IsArray()) t.layers = TerrainLayersFromJson(j["terrain"]["layers"], ctx);
            t.paintFromRules = j["terrain"]["paintFromRules"].AsBool();
            t.biome = j["terrain"]["biome"].AsString();
            const TerrainBuild built = ctx.bridge.BuildTerrain(t.settings);
            if (!built.ok())
            {
                ctx.Warn(ctx.who + ": the terrain could not be built (" + (built.error.empty() ? std::string("unknown reason") : built.error) + "), it has no terrain");
                return;
            }
            t.heightfield = built.heightfield;
            t.chunks = built.chunks;
            t.splat = built.splat;
            t.splatTextures = built.splatTextures;
            t.foliage = built.foliage;
            e.Add<TerrainComponent>(std::move(t));
        }

        // A terrain's texture layers and the material derived from them, once its mesh renderer is loaded. A file from before layers were
        // data kept them in the material (colours, tile sizes, images) and a list of rules: they are read from there, and saved as layers
        // from now on.
        void AfterLoadTerrain(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            TerrainComponent* t = e.TryGet<TerrainComponent>();
            if (!t) return;
            const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
            Material* look = r && !r->materials.empty() && r->materials[0] && r->materials[0]->GetShadingModel() == ShadingModel::Terrain
                           ? r->materials[0].get() : nullptr;
            if (!j["terrain"]["layers"].IsArray())
            {
                TerrainLayerRules olderRules{};
                TerrainRulesFromJson(j["terrain"]["rules"], olderRules, ctx);
                if (look) t->layers = TerrainLayers::FromMaterial(*look, olderRules, t->biome);
                else if (TerrainRules::Any(olderRules)) { TerrainLayers::Grow(t->layers, 1); TerrainLayers::SetRules(t->layers, olderRules); }
            }
            if (look && !t->layers.empty()) TerrainLayers::SyncMaterial(t->layers, *look);
        }

        // ---- foliage: on a terrain only; the rocks and plants came with the ground, the file holds the types
        void SaveFoliage(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            if (e.Has<TerrainComponent>()) o.Set("foliage", FoliageToJson(ctx, e.Get<FoliageComponent>()));
        }

        // A file from before types were open had the four built-in kinds on every terrain: one with plants, or with a kind's rule changed,
        // gets them as types.
        void LoadFoliage(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            const TerrainComponent* terrain = e.TryGet<TerrainComponent>();     // (loaded before: a terrain that could not be built has none)
            if (!terrain) return;
            const bool plants = terrain->foliage && !terrain->foliage->Empty();
            std::optional<FoliageComponent> foliage;
            if (j["foliage"].IsObject())
                foliage.emplace().types = FoliageTypesFromJson(j["foliage"]["types"], ctx);
            else if (plants || j["terrain"]["foliage"].Size() > 0)
                foliage.emplace().types = OlderFoliageTypes(j["terrain"]["foliage"], ctx);
            if (!foliage) return;
            LoadFoliageModels(*foliage, ctx);
            e.Add<FoliageComponent>(std::move(*foliage));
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
            o.Set("lake", std::move(l));
        }

        void LoadLake(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (j["lake"].IsObject()) e.Add<LakeComponent>(LakeComponent{ std::clamp(j["lake"]["reach"].AsFloat(LakeComponent{}.reach), 0.0f, 100000.0f) });
            else if (j["lake"].AsBool()) e.Add<LakeComponent>(LakeComponent{ 0.0f });     // "lake": true, before it had a reach: no limit
        }

        void SaveSea(ComponentSaveContext&, Entity e, Value& o)
        {
            Value s = Value::MakeObject();
            s.Set("reach", e.Get<SeaComponent>().reach);
            o.Set("sea", std::move(s));
        }

        void LoadSea(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (j["sea"].IsObject()) e.Add<SeaComponent>(SeaComponent{ std::clamp(j["sea"]["reach"].AsFloat(), 0.0f, 100000.0f) });
        }

        // ---- mesh renderer: a named mesh, or the mesh a terrain or a body of water above builds; one material per submesh
        void SaveMeshRenderer(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            const MeshRendererComponent& r = e.Get<MeshRendererComponent>();
            const TerrainComponent* terrain = e.TryGet<TerrainComponent>();
            const bool terrainMesh = terrain && !r.mesh;           // a terrain's renderer has no mesh: its chunks are drawn
            const bool waterMesh = e.Has<WaterComponent>();        // built from the "water"
            const std::string meshName = r.mesh && !terrainMesh && !waterMesh ? ctx.bridge.NameMesh(*r.mesh) : std::string();
            if (meshName.empty() && !terrainMesh && !waterMesh)
            {
                ctx.Warn(std::string(r.mesh ? "the mesh of " : "the mesh renderer of ") + ctx.who + (r.mesh ? " has no name a file can use" : " has no mesh") + ": it was not saved");
                return;
            }
            Value rj = Value::MakeObject();
            if (terrainMesh)    rj.Set("terrainMesh", true);     // the mesh the terrain builds, not one with a name
            else if (waterMesh) rj.Set("waterMesh", true);       // (and its materials are generated)
            else                rj.Set("mesh", meshName);
            if (terrainMesh && !terrain->layers.empty() && !r.materials.empty() && r.materials[0]
                && r.materials[0]->GetShadingModel() == ShadingModel::Terrain)
                ctx.fromLayers.insert(r.materials[0].get());
            rj.Set("materials", waterMesh ? Value::MakeArray() : MaterialListToJson(ctx, r.materials));
            rj.Set("visible", r.visible).Set("castsShadows", r.castsShadows).Set("receivesShadows", r.receivesShadows);
            if (r.lodBias != 0) rj.Set("lodBias", r.lodBias);          // only when set: files without it read the same
            o.Set("meshRenderer", rj);
        }

        void LoadMeshRenderer(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["meshRenderer"].IsObject()) return;
            const std::string& who = ctx.who;
            const Value& rj = j["meshRenderer"];
            const bool drawsTerrain = rj["terrainMesh"].AsBool();
            const bool drawsWater = rj["waterMesh"].AsBool() && j["water"].IsObject();
            const std::string meshName = rj["mesh"].AsString();
            std::shared_ptr<Mesh> mesh = drawsTerrain || drawsWater ? nullptr : ctx.ResolveMesh(meshName);   // (water's is built by WaterBodies)
            if (drawsTerrain && !e.Has<TerrainComponent>()) { ctx.Warn(who + ": the terrain it draws is not there, it has no mesh renderer"); return; }
            if (!drawsTerrain && !drawsWater && !mesh) { ctx.Warn(who + ": the mesh '" + meshName + "' could not be loaded, it has no mesh renderer"); return; }

            MeshRendererComponent r;
            r.mesh = mesh;
            r.materials = MaterialListFromJson(ctx, rj["materials"], "the mesh's");
            r.visible = rj["visible"].AsBool(true);
            r.castsShadows = rj["castsShadows"].AsBool(true);
            r.receivesShadows = rj["receivesShadows"].AsBool(true);
            r.lodBias = std::clamp(rj["lodBias"].AsInt(0), -8, 8);
            e.Add<MeshRendererComponent>(std::move(r));
        }

        // A duplicated terrain's foliage types get overrides of their own, as a mesh renderer's materials do (CopyMeshRenderer).
        void CopyFoliage(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            FoliageComponent foliage = fromScene.Registry().get<FoliageComponent>(from);
            for (FoliageType& type : foliage.types) type.materials = OwnOverrides(std::move(type.materials));
            toScene.Registry().emplace_or_replace<FoliageComponent>(to, std::move(foliage));
        }

        // A material override belongs to ONE object (Material::GetParent): the copy gets an override of its own, or recolouring the copy
        // would recolour the original too. Materials that are not overrides stay shared. A body of water's mesh and materials are built
        // for the copy (WaterBodies).
        void CopyMeshRenderer(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            MeshRendererComponent r = fromScene.Registry().get<MeshRendererComponent>(from);
            r.materials = OwnOverrides(std::move(r.materials));
            if (fromScene.Registry().all_of<WaterComponent>(from)) { r.mesh = nullptr; r.materials.clear(); }
            toScene.Registry().emplace_or_replace<MeshRendererComponent>(to, std::move(r));
        }

        // ---- animator: its model (the skeleton and clips come from it) and its settings; the controller is a cache
        void SaveAnimator(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            const AnimatorComponent& a = e.Get<AnimatorComponent>();
            const std::string model = a.skeleton ? ctx.bridge.NameModelOfSkeleton(*a.skeleton) : std::string();
            if (model.empty())
            {
                ctx.Warn("the animator of " + ctx.who + " belongs to no model a file can name: it was not saved");
                return;
            }
            Value aj = Value::MakeObject();
            aj.Set("model", model).Set("clip", a.clip).Set("speed", a.speed).Set("mode", NameOf(kModes, a.mode))
              .Set("playing", a.playing).Set("time", a.time);
            if (a.blendTime != AnimatorComponent().blendTime) aj.Set("blendTime", a.blendTime);
            o.Set("animator", aj);
        }

        void LoadAnimator(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["animator"].IsObject()) return;
            const std::string& who = ctx.who;
            const Value& aj = j["animator"];
            const std::string modelName = aj["model"].AsString();
            const std::shared_ptr<ModelAsset> model = ctx.ResolveModel(modelName);
            if (!model || !model->skeleton) { ctx.Warn(who + ": the model '" + modelName + "' could not be loaded (or has no skeleton), it has no animator"); return; }
            AnimatorComponent a;
            a.skeleton = model->skeleton;
            a.clips = model->clips;
            a.clip = aj["clip"].AsInt(0);
            const auto num = [&](const char* key, float& dst) { if (aj.Has(key) && !ReadFloat(aj[key], dst)) ctx.Warn(who + ": animator '" + key + "' is not a number, kept the default"); };
            num("speed", a.speed); num("time", a.time); num("blendTime", a.blendTime);
            a.blendTime = std::clamp(a.blendTime, 0.0f, 10.0f);
            if (aj.Has("mode") && !ParseEnum(kModes, aj["mode"].AsString(), a.mode)) ctx.Warn(who + ": unknown playback mode '" + aj["mode"].AsString() + "', used loop");
            a.playing = aj["playing"].AsBool(true);
            e.Add<AnimatorComponent>(std::move(a));
        }
    }

    void RegisterBuiltinComponents(ComponentRegistry& registry)
    {
        using namespace ComponentFlag;

        // ---- Scene's own: identity, name and the hierarchy's links (the serializer writes them as the entity's "id", "name", "parent")
        registry.Register<IdComponent>("Id", "", Internal | Required);
        registry.Register<NameComponent>("Name", "", Internal | Required);
        registry.Register<RelationshipComponent>("Relationship", "", Internal);
        registry.Register<RootLinkComponent>("Root link", "", Internal);

        // ---- in file order. Where a component reads another while it loads, the one it reads is registered first.
        ComponentType* t = &registry.Register<TransformComponent>("Transform", "transform", Required);
        t->save = SaveTransform; t->load = LoadTransform;

        t = &registry.Register<LightComponent>("Light", "light");
        t->save = SaveLight; t->load = LoadLight;

        t = &registry.Register<ParticleEmitterComponent>("Particle emitter", "particles");
        t->save = SaveParticles; t->load = LoadParticles;

        t = &registry.Register<CameraComponent>("Camera", "camera");
        t->save = SaveCamera; t->load = LoadCamera; t->copy = CopyCamera;

        t = &registry.Register<SpringArmComponent>("Spring arm", "springArm");
        t->save = SaveSpringArm; t->load = LoadSpringArm; t->copy = CopySpringArm;

        t = &registry.Register<EditorFlagsComponent>("Editor flags", "editor", EditorOnly | NotDuplicated);
        t->save = SaveEditorFlags; t->load = LoadEditorFlags;

        t = &registry.Register<CharacterControllerComponent>("Character controller", "character");
        t->save = SaveCharacter; t->load = LoadCharacter;

        t = &registry.Register<RotatorComponent>("Rotator", "rotator");
        t->save = SaveRotator; t->load = LoadRotator;

        t = &registry.Register<MoverComponent>("Mover", "mover");
        t->save = SaveMover; t->load = LoadMover;

        RegisterTag<SkyboxComponent>(registry, "Skybox", "skybox", NotDuplicated);     // there is one sky
        RegisterTag<SkinnedMeshComponent>(registry, "Skinned mesh", "skinned", None);

        t = &registry.Register<TerrainComponent>("Terrain", "terrain");
        t->save = SaveTerrain; t->load = LoadTerrain; t->afterLoad = AfterLoadTerrain;

        t = &registry.Register<FoliageComponent>("Foliage", "foliage");
        t->save = SaveFoliage; t->load = LoadFoliage; t->copy = CopyFoliage;

        t = &registry.Register<WaterComponent>("Water", "water");
        t->save = SaveWater; t->load = LoadWater;

        t = &registry.Register<RiverComponent>("River", "river");
        t->save = SaveRiver; t->load = LoadRiver; t->copy = CopyRiver;

        t = &registry.Register<LakeComponent>("Lake", "lake");
        t->save = SaveLake; t->load = LoadLake;

        t = &registry.Register<SeaComponent>("Sea", "sea");
        t->save = SaveSea; t->load = LoadSea;

        t = &registry.Register<MeshRendererComponent>("Mesh renderer", "meshRenderer");
        t->save = SaveMeshRenderer; t->load = LoadMeshRenderer; t->copy = CopyMeshRenderer;

        t = &registry.Register<AnimatorComponent>("Animator", "animator");
        t->save = SaveAnimator; t->load = LoadAnimator;
    }
}
