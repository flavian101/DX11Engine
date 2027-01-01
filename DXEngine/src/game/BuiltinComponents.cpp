// ============================================================================
// The engine's own components: each registered ONCE, with how it is saved, loaded and copied (see ComponentRegistry.h).
//
// The ORDER is the order of the keys in a scene file and the order components are loaded and copied in. Where one component
// reads another while it is loaded, the one that is read comes first: the terrain and the water before the
// mesh renderer that draws them, the renderer before the terrain's layers are matched to its material (Terrain's afterLoad).
//
// A new component: add it to Components.h (or its own header) and describe it, a line for each setting (ComponentFields.h), at its place in
// RegisterBuiltinComponents. One of lists, files or built things gets a save and a load of its own instead, and
// names the other entities it is about (ComponentType::entities). A copy of its own when a
// duplicate must differ from the original, and an Inspector editor.
// ============================================================================
#include "dxpch.h"
#include "BuiltinComponents.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentSerialization.h"
#include "particles/ParticleSerialization.h"
#include "scene/Scene.h"
#include "scene/LinkedCopies.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "core/ColorTemperature.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include "scene/ColliderComponent.h"
#include "physics/RigidBodyComponent.h"
#include "physics/ContactEvents.h"
#include "physics/TriggerComponent.h"
#include "input/InputActionsJson.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/SceneDoorComponent.h"
#include "audio/SoundDescriptions.h"
#include "scene/AnimationEventsJson.h"
#include "scene/AnimationStatesJson.h"
#include "scene/path/PathJson.h"
#include "scene/keyframes/Keyframes.h"
#include "scene/keyframes/KeyframesJson.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockJson.h"
#include "scene/rock/RockAsset.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/scatter/ScatterJson.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include "ui/ScreenDescriptions.h"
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
        const EnumName<TerrainSettings::Source> kTerrainSources[] = { { TerrainSettings::Source::Noise, "noise" }, { TerrainSettings::Source::Heightmap, "heightmap" }, { TerrainSettings::Source::Data, "data" } };
        const EnumName<PlaybackMode> kModes[] = { { PlaybackMode::Once, "once" }, { PlaybackMode::Loop, "loop" }, { PlaybackMode::PingPong, "pingpong" } };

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
                    if (!texture)
                    {
                        if (const auto missing = l.missing.find(key); missing != l.missing.end()) o.Set(key, missing->second);
                        return;
                    }
                    const std::string name = ctx.bridge.NameTexture(*texture, slot);
                    if (name.empty()) ctx.Warn("the " + std::string(key) + " image of terrain layer '" + l.name + "' of " + ctx.who + " has no file and was not saved");
                    else o.Set(key, name);
                };
                image("albedo", l.albedo, TerrainAlbedoSlot(static_cast<uint32_t>(i)));
                image("normal", l.normal, TerrainNormalSlot(static_cast<uint32_t>(i)));
                image("roughnessMap", l.roughnessMap, TextureSlot::Roughness);           // (data maps: read as plain numbers, like a material's)
                image("occlusion", l.occlusionMap, TextureSlot::AmbientOcclusion);
                image("height", l.heightMap, TextureSlot::Height);
                if (l.roughness != TerrainLayer{}.roughness) o.Set("roughness", l.roughness);
                if (l.displacement != TerrainLayer{}.displacement) o.Set("displacement", l.displacement);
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
            count("revision", s.revision);           // (a "chunkCells" of an older file sized meshes that are no longer made)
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
                const auto image = [&](const char* key, TextureSlot slot, const char* olderKey = nullptr)
                {
                    const Value& file = olderKey && !j[key].IsString() ? j[olderKey] : j[key];
                    if (!file.IsString()) return std::shared_ptr<RHI::ITexture>();
                    auto texture = ctx.bridge.ResolveTexture(file.AsString(), slot);
                    if (!texture)
                    {
                        ctx.Missing(ctx.who + ": the " + key + " image '" + file.AsString() + "' of terrain layer '" + l.name + "' could not be loaded");
                        l.missing[key] = file.AsString();
                    }
                    return texture;
                };
                l.albedo = image("albedo", TerrainAlbedoSlot(index));
                l.normal = image("normal", TerrainNormalSlot(index));
                l.roughnessMap = image("roughnessMap", TextureSlot::Roughness, "roughness");      // (the older key is also the number's)
                l.occlusionMap = image("occlusion", TextureSlot::AmbientOcclusion);
                l.heightMap = image("height", TextureSlot::Height);
                l.roughness = j["roughness"].AsFloat(l.roughness);
                l.displacement = j["displacement"].AsFloat(l.displacement);
                if (j["rule"].IsObject()) l.rule = RuleFromJson(j["rule"]);
                layers.push_back(std::move(l));
            }
            TerrainLayers::Sanitize(layers);
            return layers;
        }

        // ================================================================ one function per component and direction
        // ---- transform (every entity has one: loading changes the values it was created with)
        void SaveTransform(ComponentSaveContext&, Entity e, Value& o)
        {
            const TransformComponent& t = e.Get<TransformComponent>();
            Value tj = Value::MakeObject();
            tj.Set("position", Floats(&t.position.x, 3)).Set("rotation", Floats(&t.rotation.x, 4)).Set("scale", Floats(&t.scale.x, 3));
            o.Set("transform", std::move(tj));
        }

        bool MarkTransform(ComponentSaveContext&, Entity e, ComponentMark& mark)
        {
            const TransformComponent& t = e.Get<TransformComponent>();
            mark.Bytes(&t.position, sizeof t.position); mark.Bytes(&t.rotation, sizeof t.rotation); mark.Bytes(&t.scale, sizeof t.scale);
            return true;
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

        // ---- particle emitter
        void SaveParticles(ComponentSaveContext&, Entity e, Value& o) { o.Set("particles", ParticleSerialization::ToJson(e.Get<ParticleEmitterComponent>())); }

        void LoadParticles(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["particles"].IsObject()) return;
            ParticleEmitterComponent emitter;
            ParticleSerialization::FromJson(j["particles"], emitter, ctx.warnings, ctx.who);
            e.Add<ParticleEmitterComponent>(std::move(emitter));
        }

        // A copied camera is not primary: two primaries would leave which one the game looks through to creation order.
        // ---- linked copies (LinkedCopies): the same settings; what runs belongs to each copy
        // the same effect; what lives of it is each copy's own, and so is which Trigger it waits for
        void ShareParticles(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const ParticleEmitterComponent* own = toScene.Registry().try_get<ParticleEmitterComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ComponentRegistry::ShareValue<ParticleEmitterComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<ParticleEmitterComponent>(to).trigger = trigger;
        }

        // A copy of what the Timeline shows at some other moment has its own values again: those of time 0
        void CopyKeyframes(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const bool previewed = RuntimeOf<KeyframesComponent>(std::as_const(fromScene.Registry()), from).previewed;
            ComponentRegistry::CopyValue<KeyframesComponent>(fromScene, from, toScene, to);
            if (previewed) Keyframes::Rest(toScene.Wrap(to));
        }

        // the keys of one, but which Trigger it waits for is about where it is. (Its own place counts: its keys are moved there, Keyframes::FollowEdits.)
        void ShareKeyframes(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const KeyframesComponent* own = toScene.Registry().try_get<KeyframesComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ComponentRegistry::ShareValue<KeyframesComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<KeyframesComponent>(to).trigger = trigger;
        }

        // the same states; what plays is each copy's own, and so is which Trigger a value looks at
        void ShareAnimationStates(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            std::vector<AnimationValue> own;
            if (const AnimationStatesComponent* had = toScene.Registry().try_get<AnimationStatesComponent>(to)) own = had->values;
            AnimationStatesComponent value = fromScene.Registry().get<AnimationStatesComponent>(from);
            const auto named = [](const std::vector<AnimationValue>& list, const std::string& name)
            {
                return std::find_if(list.begin(), list.end(), [&](const AnimationValue& v) { return v.name == name; });
            };
            for (size_t i = 0; i < value.values.size(); ++i)
            {
                AnimationValue& v = value.values[i];
                auto o = named(own, v.name);
                // (renamed over there: it is the one in the same place, whose name nobody has any more)
                if (o == own.end() && own.size() == value.values.size() && named(value.values, own[i].name) == value.values.end()) o = own.begin() + static_cast<ptrdiff_t>(i);
                if (o != own.end() && o->source == AnimationSource::InTrigger) v.trigger = o->trigger;
            }
            toScene.Registry().emplace_or_replace<AnimationStatesComponent>(to, std::move(value));
        }

        // the same events; what one that names somebody is about is each copy's own
        template<class T>
        void ShareEvents(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            decltype(T::events) own;
            if (const T* had = toScene.Registry().try_get<T>(to)) own = had->events;
            ComponentRegistry::ShareValue<T>(fromScene, from, toScene, to);
            auto& events = toScene.Registry().get<T>(to).events;
            if (own.size() == events.size())
                for (size_t i = 0; i < own.size(); ++i) if (own[i].does == events[i].does) events[i].target = own[i].target;
        }

        // whom its events name
        template<class T>
        void VisitEvents(Scene& s, entt::entity e, const EntityLinkVisitor& visit) { for (EventAction& happens : s.Registry().get<T>(e).events) visit({ happens.target }); }

        // one primary camera: a linked copy keeps whether it is the one
        void ShareCamera(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            CameraComponent c = fromScene.Registry().get<CameraComponent>(from);
            const CameraComponent* own = toScene.Registry().try_get<CameraComponent>(to);
            c.primary = own && own->primary;
            toScene.Registry().emplace_or_replace<CameraComponent>(to, c);
        }

        // the same mesh and the same materials (the overrides too: the copies are one object); shown or not is each copy's own
        void ShareMeshRenderer(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            MeshRendererComponent r = fromScene.Registry().get<MeshRendererComponent>(from);
            if (const MeshRendererComponent* own = toScene.Registry().try_get<MeshRendererComponent>(to)) r.visible = own->visible;
            toScene.Registry().emplace_or_replace<MeshRendererComponent>(to, std::move(r));
        }

        // "link": "<group>" (LinkedCopies)
        void SaveLink(ComponentSaveContext&, Entity e, Value& o)
        {
            o.Set("link", e.Get<LinkComponent>().group.ToString());
        }

        bool MarkLink(ComponentSaveContext&, Entity e, ComponentMark& mark) { mark.Add(e.Get<LinkComponent>().group); return true; }

        void LoadLink(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j.Has("link")) return;
            Uuid group;
            if (j["link"].IsString() && Uuid::Parse(j["link"].AsString(), group) && !group.IsNull()) e.Add<LinkComponent>(LinkComponent{ group });
            else ctx.Warn(ctx.who + ": \"link\" is not a group id; it is not a linked copy");
        }

        // "instance": which prefab an entity is a copy of, or a part of (scene/prefab/Prefab.h). Only in the program's own texts (undo): a
        // file has "prefab", which the serializer writes and reads.
        void SavePrefab(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            if (!ctx.snapshot) return;
            const PrefabComponent& p = e.Get<PrefabComponent>();
            Value marks = Value::MakeObject();
            if (!p.file.empty())    marks.Set("file", p.file);
            if (!p.part.IsNull())   marks.Set("part", p.part.ToString());
            if (p.up > 0)           marks.Set("up", p.up);
            if (!p.missing.empty()) marks.Set("missing", p.missing);
            if (!p.waiting.empty()) marks.Set("waiting", p.waiting);
            o.Set("instance", std::move(marks));
        }

        bool MarkPrefab(ComponentSaveContext&, Entity e, ComponentMark& mark)
        {
            const PrefabComponent& p = e.Get<PrefabComponent>();
            mark.Add(p.file); mark.Add(p.part); mark.Add(p.up); mark.Add(p.missing); mark.Add(p.waiting);
            return true;
        }

        void LoadPrefab(ComponentLoadContext&, Entity e, const Value& j)
        {
            const Value& marks = j["instance"];
            if (!marks.IsObject()) return;
            PrefabComponent p;
            p.file = marks["file"].AsString();
            Uuid::Parse(marks["part"].AsString(), p.part);
            p.up = std::max(0, marks["up"].AsInt(0));
            p.missing = marks["missing"].AsString();
            p.waiting = marks["waiting"].AsString();
            if (!p.file.empty() || !p.part.IsNull()) e.Add<PrefabComponent>(std::move(p));
        }

        void CopyCamera(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            CameraComponent c = fromScene.Registry().get<CameraComponent>(from);
            c.primary = false;
            toScene.Registry().emplace_or_replace<CameraComponent>(to, c);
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

        bool MarkEditorFlags(ComponentSaveContext&, Entity e, ComponentMark& mark)
        {
            const EditorFlagsComponent& flags = e.Get<EditorFlagsComponent>();
            mark.Add(flags.locked); mark.Add(flags.hiddenInEditor);
            return true;
        }

        void LoadEditorFlags(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (!j["editor"].IsObject()) return;
            EditorFlagsComponent flags;
            flags.locked = j["editor"]["locked"].AsBool(false);
            flags.hiddenInEditor = j["editor"]["hidden"].AsBool(false);
            if (flags.locked || flags.hiddenInEditor) e.Add<EditorFlagsComponent>(flags);
        }

        // ---------------------------------------------------------------- described: what they are made of is all there is to say (ComponentFields.h)
        void DescribeLight(ComponentRegistry& registry)
        {
            // (its look is written only where it differs: a scene from before it had one reads the same)
            Describe<LightComponent>(registry, "Light", "light")
                .Choice("type", &LightComponent::type, "Type", { { LightType::Point, "point", "Point" }, { LightType::Spot, "spot", "Spot" }, { LightType::Directional, "directional", "Directional" } })
                .Colour("color", &LightComponent::color, "Colour").Keyed("light.color", "Light: colour")
                .Number("intensity", &LightComponent::intensity, "Intensity", 0.0, 100000.0).Step(0.05).Keyed("light.intensity", "Light: brightness")
                .Number("range", &LightComponent::range, "Range", 0.01, 100000.0).Step(0.1).Unit("%.1f m").Keyed("light.range", "Light: range")
                .Number("innerCone", &LightComponent::innerConeDegrees, "Inner cone").Usual(0.0, 89.0).Unit("%.0f deg")
                .Number("outerCone", &LightComponent::outerConeDegrees, "Outer cone").Usual(1.0, 89.0).Unit("%.0f deg")
                .YesNo("castsShadows", &LightComponent::castsShadows, "Casts shadows")
                .YesNo("useTemperature", &LightComponent::useTemperature, "Use temperature").IfChanged()
                    .Hint("Tint the colour by the colour of a black body at a temperature, keeping the brightness.")
                .Number("temperature", &LightComponent::temperatureK, "Temperature", kMinTemperature, kMaxTemperature).IfChanged().Usual(kMinTemperature, kMaxTemperature).Unit("%.0f K")
                    .Hint("6500 K is white. A candle is about 1900 K, a household bulb 2700 K, daylight 5500-6500 K, an overcast sky 7000 K, blue sky 10000 K and above.")
                .Number("sourceRadius", &LightComponent::sourceRadius, "Source radius", 0.0, 100.0).IfChanged().Step(0.005).Unit("%.3f m")
                    .Hint("The size of the bulb. Larger makes highlights on smooth surfaces wider and softer, as a real lamp's are.")
                .Number("sourceAngle", &LightComponent::sourceAngleDegrees, "Source angle", 0.0, 45.0).IfChanged().Step(0.02).Unit("%.2f deg")
                    .Hint("How big the source looks in the sky. The sun and the moon: about 0.5. Larger makes highlights on smooth surfaces softer.")
                .Number("specular", &LightComponent::specularScale, "Specular", 0.0, 10.0).IfChanged().Step(0.01)
                    .Hint("How much the light shows in reflections and highlights. 1 = physical, 0 = it lights surfaces without any shine.")
                .Number("shadowStrength", &LightComponent::shadowStrength, "Shadow strength", 0.0, 1.0).IfChanged().Usual(0.0, 1.0)
                .Choice("falloff", &LightComponent::falloff, "Falloff", { { LightFalloff::Smooth, "smooth", "Smooth" }, { LightFalloff::InverseSquare, "inverseSquare", "Inverse square (physical)" } }).IfChanged();
        }

        void DescribeCamera(ComponentRegistry& registry)
        {
            ComponentType& type = Describe<CameraComponent>(registry, "Camera", "camera")
                .Number("fov", &CameraComponent::fieldOfView, "Field of view", 1.0, 170.0).Usual(10.0, 150.0).Unit("%.0f deg").Keyed("camera.fov", "Camera: field of view")
                .Number("near", &CameraComponent::nearPlane, "Near", 0.001, 1000.0).Step(0.01).Unit("%.2f m")
                .Number("far", &CameraComponent::farPlane, "Far", 0.01, 1.0e7).Step(1.0).Unit("%.0f m")
                .YesNo("primary", &CameraComponent::primary, "Primary").OwnPerCopy().Hint("The camera the game starts with (worth 1000 of priority). One per scene.")
                .Whole("priority", &CameraComponent::priority, "Priority", -1000000, 1000000).IfChanged().Step(0.2)
                    .Hint("Of the scene's cameras the game looks through the highest (primary adds 1000)")
                    .Keyed("camera.priority", "Camera: priority", "The game looks through the camera with the highest one, and Primary counts as 1000: a key of 2000 takes the view, one of 0 gives it back. "
                                                                  "The view moves over in the Blend time of the camera it goes to.")
                .Choice("projection", &CameraComponent::projection, "Projection", { { CameraProjection::Perspective, "perspective", "Perspective" }, { CameraProjection::Orthographic, "orthographic", "Orthographic" } }).IfChanged()
                .Number("orthoSize", &CameraComponent::orthoSize, "Size", 0.01, 1.0e6).IfChanged().Step(0.1).Unit("%.1f m").Hint("The height of the picture")
                .Number("blend", &CameraComponent::blendSeconds, "Blend in", 0.0, 60.0).IfChanged().Step(0.01).Unit("%.2f s").Hint("When this camera takes over, the view moves here in this time (0: a cut)")
                .Repair([](ComponentLoadContext& ctx, CameraComponent& c)
                {
                    if (c.farPlane > c.nearPlane) return;
                    ctx.Warn(ctx.who + ": the camera's far plane is not beyond its near plane, moved out");
                    c.farPlane = c.nearPlane * 1000.0f;
                })
                .Type();
            type.copy = CopyCamera;
            type.share = ShareCamera;
        }

        void DescribeSpringArm(ComponentRegistry& registry)
        {
            Describe<SpringArmComponent>(registry, "Spring arm", "springArm")
                .Number("length", &SpringArmComponent::length, "Length", 0.0, 1000.0).Step(0.05).Unit("%.2f m").Hint("How far behind the arm the camera is")
                .Number("lagSpeed", &SpringArmComponent::lagSpeed, "Lag", 0.0, 1000.0).Step(0.1).Unit("%.1f /s").Hint("How fast the camera catches up (0: it does not trail)")
                .Number("maxLag", &SpringArmComponent::maxLag, "Most lag", 0.0, 1000.0).Step(0.05).Unit("%.2f m")
                .Number("probeMargin", &SpringArmComponent::probeMargin, "Margin", 0.0, 10.0).Step(0.01).Unit("%.2f m").Hint("How far the camera keeps from what is solid")
                .Number("nearest", &SpringArmComponent::nearest, "Nearest", 0.0, 1000.0).IfChanged().Step(0.05).Unit("%.2f m")
                    .Hint("The mouse wheel changes the length of a character's arm between Nearest and Farthest (both 0: it does not)")
                .Number("farthest", &SpringArmComponent::farthest, "Farthest", 0.0, 1000.0).IfChanged().Step(0.05).Unit("%.2f m")
                .Number("followAfter", &SpringArmComponent::followAfter, "Follow after", 0.0, 3600.0).IfChanged().Step(0.05).Unit("%.1f s")
                    .Hint("The camera comes behind a character that goes on, when the mouse has been still for so long (0: never)")
                .Vector("offset", &SpringArmComponent::offset, "Offset").Step(0.02)
                .YesNo("collide", &SpringArmComponent::collide, "Collide").Hint("Pull in where something solid is between the arm and the camera");
        }

        void DescribeCharacter(ComponentRegistry& registry)
        {
            using C = CharacterControllerComponent;
            Describe<C>(registry, "Character controller", "character")
                .Number("walkSpeed", &C::walkSpeed, "Walk speed", 0.0, 100.0).Step(0.05).Unit("%.1f m/s")
                .Number("runSpeed", &C::runSpeed, "Run speed", 0.0, 200.0).Step(0.05).Unit("%.1f m/s")
                .Number("jumpSpeed", &C::jumpSpeed, "Jump speed", 0.0, 100.0).Step(0.05).Unit("%.1f m/s").Hint("The speed it leaves the ground with")
                .Number("gravity", &C::gravity, "Gravity", 0.0, 200.0).Step(0.1).Unit("%.1f m/s2")
                .Number("lookSensitivity", &C::lookSensitivity, "Look sensitivity", 0.0, 5.0).Step(0.005).Unit("%.3f deg/px")
                .Number("maxPitch", &C::maxPitch, "Look up / down", 0.0, 89.9f).Usual(0.0, 89.0).Unit("%.0f deg")
                .Number("radius", &C::radius, "Radius", 0.05f, 10.0).Step(0.005).Unit("%.2f m").Hint("Of the body that bumps into things")
                .Number("height", &C::height, "Height", 0.1f, 50.0).Step(0.01).Unit("%.2f m").Hint("Of the body that bumps into things, from the feet up")
                .Number("stepHeight", &C::stepHeight, "Step height", 0.0, 10.0).Step(0.01).Unit("%.2f m").Hint("A step no higher is walked up")
                .Number("maxSlope", &C::maxSlope, "Steepest slope", 0.0, 89.0).Usual(0.0, 89.0).Unit("%.0f deg")
                .Number("strength", &C::strength, "Strength", 0.0, 1000000.0).Step(5.0).Unit("%.0f N").Hint("How hard it pushes what has a Rigid Body: 500 moves a crate of about 100 kg")
                .Layer("layer", &C::layer, "Layer", "characters").IfChanged().Hint("What stops it. The project says which layers meet.")
                .Choice("driver", &C::driver, "Driven by", { { CharacterDriver::Player, "player", "The player" }, { CharacterDriver::Nobody, "nobody", "Nobody" } }).IfChanged()
                .Choice("facing", &C::facing, "Looks", { { CharacterFacing::Camera, "camera", "With the camera" }, { CharacterFacing::Movement, "movement", "Where it goes" },
                    { CharacterFacing::Steered, "steered", "Where it goes, in a bend" } }).IfChanged()
                // how it turns and gets going: only what differs from a character that does both at once is written
                .Number("turnSpeed", &C::turnSpeed, "Turn speed", 0.0, 36000.0).IfChanged().Step(2.0).Unit("%.0f deg/s").Hint("Walking and standing (0: at once)")
                .Number("runTurnSpeed", &C::runTurnSpeed, "Turn speed, running", 0.0, 36000.0).IfChanged().Step(2.0).Unit("%.0f deg/s").Hint("At running speed: less makes a wide bend, like a horse at a gallop")
                .Number("acceleration", &C::acceleration, "Acceleration", 0.0, 10000.0).IfChanged().Step(0.1).Unit("%.1f m/s2").Hint("How quickly it gets going (0: at once)")
                .Number("braking", &C::braking, "Braking", 0.0, 10000.0).IfChanged().Step(0.1).Unit("%.1f m/s2").Hint("How quickly it slows down (0: at once)")
                .Number("airControl", &C::airControl, "Control in the air", 0.0, 1.0).IfChanged().Usual(0.0, 1.0)
                .Number("jumpGrace", &C::jumpGrace, "Jump grace", 0.0, 1.0).IfChanged().Step(0.005).Unit("%.2f s").Hint("A jump still works so long after an edge, and when pressed so long before landing");
        }

        void DescribeRotator(ComponentRegistry& registry)
        {
            Describe<RotatorComponent>(registry, "Rotator", "rotator")
                .Vector("axis", &RotatorComponent::axis, "Axis").Step(0.01)
                .Number("degreesPerSecond", &RotatorComponent::degreesPerSecond, "Speed", -36000.0, 36000.0).Step(0.5).Unit("%.1f deg/s")
                .YesNo("localAxis", &RotatorComponent::localAxis, "Own axis").Hint("On: the axis turns with the object. Off: a world axis.");
        }

        void DescribeViewRange(ComponentRegistry& registry)
        {
            Describe<ViewRangeComponent>(registry, "View range", "viewRange")
                .Number("distance", &ViewRangeComponent::distance, "Distance", 0.0, 100000.0).Step(1.0).Unit("%.0f m")
                    .Hint("The game draws this object, and everything below it, only while the camera is this near. For a place that mountains or walls hide from further away.")
                .Vector("centre", &ViewRangeComponent::centre, "Centre").Step(0.1);
        }

        void DescribeMover(ComponentRegistry& registry)
        {
            Describe<MoverComponent>(registry, "Mover", "mover")
                .Vector("offset", &MoverComponent::offset, "Offset").Step(0.05)
                .Number("duration", &MoverComponent::duration, "Duration", 0.0, 3600.0).Step(0.05).Unit("%.2f s").Hint("Seconds for one way")
                .YesNo("pingPong", &MoverComponent::pingPong, "Back and forth").Hint("Off: it goes once and stays at the end")
                .YesNo("smooth", &MoverComponent::smooth, "Ease").Hint("Slows down at the ends")
                // (which one it waits for is about where it is)
                .Entity("trigger", &MoverComponent::trigger, "Waits for", LinkTo::Trigger).OwnPerCopy().Hint("A Trigger: it moves while somebody is in there. Nothing: it moves all the time.")
                .Number("stay", &MoverComponent::stay, "Stays", 0.0, 3600.0).Step(0.05).Unit("%.2f s").Hint("How long it waits at the end, once the last one has left")
                    .WrittenIf([](const MoverComponent& m) { return !m.trigger.IsNull(); });
        }

        void DescribeCollider(ComponentRegistry& registry)
        {
            Describe<ColliderComponent>(registry, "Collider", "collider")
                .Choice("shape", &ColliderComponent::shape, "Shape", { { ColliderShape::Automatic, "automatic", "Automatic" }, { ColliderShape::Box, "box", "Box" }, { ColliderShape::Sphere, "sphere", "Sphere" },
                    { ColliderShape::Capsule, "capsule", "Capsule" }, { ColliderShape::Hull, "hull", "Hull" }, { ColliderShape::Pieces, "pieces", "Pieces" }, { ColliderShape::Triangles, "triangles", "Triangles" } })
                .Vector("offset", &ColliderComponent::offset, "Middle").Step(0.02)
                .Vector("size", &ColliderComponent::size, "Size").Step(0.02)
                .Number("radius", &ColliderComponent::radius, "Radius", 0.0, 10000.0).Step(0.01).Unit("%.2f m")
                .Number("height", &ColliderComponent::height, "Height", 0.0, 10000.0).Step(0.02).Unit("%.2f m").Hint("From end to end")
                .Number("friction", &ColliderComponent::friction, "Friction", 0.0, 10.0).Step(0.01).Hint("0 is ice")
                .Number("bounce", &ColliderComponent::bounce, "Bounce", 0.0, 1.0).Step(0.01).Hint("0 is none, 1 is all of it")
                // (a scene from before there was one: its triangles stay exact)
                .Number("tolerance", &ColliderComponent::tolerance, "Within", 0.0, 1.0).IfMissing(0.0).Step(0.0002).Unit("%.3f m")
                    .Hint("How far its triangles may lie from the drawn ones. 1 cm: nobody notices, and of a dense model few are left.\n0: exactly the drawn ones. From about 3 cm on thin things (a plank, a railing) may get holes.")
                .Whole("pieces", &ColliderComponent::mostPieces, "At most", 1, 64).IfChanged().Step(0.1).Unit("%.0f wraps").Hint("More follow the model more closely, take longer to make when the game starts, and cost a little more")
                .Choice("axis", &ColliderComponent::axis, "Along", { { 0, "x", "Its X" }, { 1, "y", "Its Y" }, { 2, "z", "Its Z" } }).IfChanged()
                .Layer("layer", &ColliderComponent::layer, "Layer").IfChanged().Hint("Who meets it. The project says which layers meet.");
        }

        // "xz": along (or about) these it does not go
        void SaveAxes(Value& o, const char* key, bool x, bool y, bool z)
        {
            std::string axes;
            if (x) axes += 'x';
            if (y) axes += 'y';
            if (z) axes += 'z';
            if (!axes.empty()) o.Set(key, axes);
        }
        void LoadAxes(const Value& j, const char* key, bool& x, bool& y, bool& z)
        {
            const std::string& axes = j[key].AsString();
            x = axes.find('x') != std::string::npos; y = axes.find('y') != std::string::npos; z = axes.find('z') != std::string::npos;
        }

        void DescribeRigidBody(ComponentRegistry& registry)
        {
            using B = RigidBodyComponent;
            Describe<B>(registry, "Rigid body", "rigidBody")
                .Number("mass", &B::mass, "Mass", 0.0, 10000000.0).Step(0.5).Unit("%.1f kg").Hint("0: from its size, as if it were of light wood (a cubic metre has 300 kg)")
                .Number("gravity", &B::gravity, "Gravity", -100.0, 100.0).Step(0.01).Unit("x %.2f").Hint("1: as usual, 0: it floats, below 0: it rises")
                .Number("damping", &B::damping, "Slows down", 0.0, 100.0).Step(0.005).Hint("By itself, without touching anything, as in water")
                .Number("turnDamping", &B::turnDamping, "Turns slower", 0.0, 100.0).Step(0.005).Hint("The same for turning: more, and round things come to rest sooner")
                .Own("lock", "Not along", [](const B& b, Value& o) { SaveAxes(o, "lock", b.lockX, b.lockY, b.lockZ); },
                     [](ComponentLoadContext&, B& b, const Value& j) { LoadAxes(j, "lock", b.lockX, b.lockY, b.lockZ); }).Hint("It does not move along these axes of the world")
                .Own("lockTurn", "Not about", [](const B& b, Value& o) { SaveAxes(o, "lockTurn", b.lockTurnX, b.lockTurnY, b.lockTurnZ); },
                     [](ComponentLoadContext&, B& b, const Value& j) { LoadAxes(j, "lockTurn", b.lockTurnX, b.lockTurnY, b.lockTurnZ); })
                    .Hint("It does not turn about these axes of the world: X and Z, and it stays upright")
                .YesNo("fast", &B::fast, "Fast").IfChanged().Hint("Never goes through a thin wall, however fast it is. Costs more.");
        }

        void DescribeTrigger(ComponentRegistry& registry)
        {
            using T = TriggerComponent;
            // (whom it notices is said once it is another than the characters alone)
            constexpr auto others = [](const T& t) { return !t.characters || t.things; };
            Describe<T>(registry, "Trigger", "trigger")
                .Choice("shape", &T::shape, "Shape", { { ColliderShape::Box, "box", "Box" }, { ColliderShape::Sphere, "sphere", "Sphere" }, { ColliderShape::Capsule, "capsule", "Capsule" } })
                .Vector("offset", &T::offset, "Middle").Step(0.02)
                .Vector("size", &T::size, "Size").Step(0.02)
                .Number("radius", &T::radius, "Radius", 0.0, 10000.0).Step(0.01).Unit("%.2f m")
                .Number("height", &T::height, "Height", 0.0, 10000.0).Step(0.02).Unit("%.2f m").Hint("From end to end")
                .YesNo("characters", &T::characters, "Characters").WrittenIf(others).Hint("Notices who walks in and out")
                .YesNo("things", &T::things, "Things that fall").WrittenIf(others).Hint("Notices what has a Rigid Body: a plate that a crate holds down")
                .Layers("only", &T::only, "Only").IfChanged().Hint("Of those, only who is on one of these physics layers: the player, but not the animals");
        }

        void DescribeSceneDoor(ComponentRegistry& registry)
        {
            Describe<SceneDoorComponent>(registry, "Scene door", "sceneDoor")
                .File("scene", &SceneDoorComponent::scene, "Leads to", FieldFile::Scene).Hint("The scene it leads to. Build Game takes it along.")
                .Text("arriveAt", &SceneDoorComponent::arriveAt, "Arrives at").Hint("The name of an object there. Nothing: where that scene's character stands.")
                .Number("fade", &SceneDoorComponent::fade, "Fade", 0.0, 60.0).Step(0.01).Unit("%.2f s").Hint("Seconds to fade out, and to fade in again")
                .Colour("colour", &SceneDoorComponent::colour, "Colour")
                .Entity("trigger", &SceneDoorComponent::trigger, "Waits for", LinkTo::Trigger).OrItsOwn().OwnPerCopy().Hint("The Trigger one has to go into. Nothing: its own.");
        }

        void DescribeReflectionProbe(ComponentRegistry& registry)
        {
            using P = ReflectionProbeComponent;
            Describe<P>(registry, "Reflection probe", "reflectionProbe")
                .Vector("offset", &P::offset, "Middle").Step(0.02)
                .Vector("size", &P::size, "Size").Step(0.02)
                .Number("blend", &P::blendDistance, "Fades over", 0.0, 10000.0).Step(0.01).Unit("%.2f m")
                    .Hint("Outside of the box, until it is the sky's turn (or another probe's). For a room: no more than its walls are thick.")
                .Number("intensity", &P::intensity, "Intensity", 0.0, 100.0).Step(0.01)
                .YesNo("boxProjection", &P::boxProjection, "Box is the room")
                    .Hint("The reflections lie on the sides of the box, where the walls are. Off: as if everything were far away, for a place that is no room.")
                .YesNo("lightsPlace", &P::lightsPlace, "Lights the place")
                    .Hint("The light from all around comes from here too, not from the sky: a cellar is dark, and a red wall shines red on the floor.")
                .Whole("priority", &P::priority, "Priority", -1000, 1000).Step(0.1).Hint("Where two overlap the higher one counts; with the same, the smaller box")
                .Choice("update", &P::update, "Taken", { { ProbeUpdate::WhenChanged, "whenChanged", "When something changed" }, { ProbeUpdate::Always, "always", "Always" } });
        }

        void DescribeCliffs(ComponentRegistry& registry)
        {
            using S = CliffSettings;
            Describe<CliffsComponent>(registry, "Cliffs", "cliffs").Inside(&CliffsComponent::settings)
                .Number("steep", &S::steep, "Steeper than", 15.0, 85.0).Usual(20.0, 80.0).Unit("%.0f deg").Hint("Ground steeper than this becomes rock.")
                .Number("soft", &S::soft, "Soft edge", 1.0, 40.0).Usual(1.0, 40.0).Unit("%.0f deg").Hint("Over how many degrees the ground turns to rock.")
                .Number("reach", &S::reach, "Reaches past", 0.0, 20.0).Usual(0.0, 12.0).Unit("%.1f m").Hint("How far the rock goes on past the steep ground, sinking into it.")
                .Number("depth", &S::depth, "Stands out", 0.1f, 12.0).Usual(0.1, 8.0).Unit("%.1f m").Hint("How far the rock comes out of the ground, at most.")
                .Number("blockWidth", &S::blockWidth, "Block width", 0.5, 60.0).Step(0.05).Unit("%.1f m")
                .Number("blockHeight", &S::blockHeight, "Block height", 0.5, 200.0).Step(0.05).Unit("%.1f m")
                .Number("blocks", &S::blocks, "Blocks", 0.0, 1.0).Usual(0.0, 1.0).Hint("How much one block stands out further than the next.")
                .Number("strata", &S::strata, "Layers", 0.0, 1.0).Usual(0.0, 1.0).Hint("Beds lying on each other, each ending in a ledge.")
                .Number("strataHeight", &S::strataHeight, "Layer height", 0.4f, 40.0).Step(0.02).Unit("%.1f m")
                .Number("strataTilt", &S::strataTilt, "Layers lean", -60.0, 60.0).Usual(0.0, 60.0).Unit("%.0f deg")
                .Number("cracks", &S::cracks, "Cracks", 0.0, 1.0).Usual(0.0, 1.0)
                .Number("roughness", &S::roughness, "Roughness", 0.0, 1.0).Usual(0.0, 1.0)
                .Number("detail", &S::detail, "Detail", 0.2f, 4.0).Usual(0.3, 2.0).Unit("%.2f m").Hint("Metres between the points of the rock. Smaller is finer, and takes longer to make and more memory.")
                .Number("cover", &S::cover, "Grown over", 0.0, 1.0).Usual(0.0, 1.0).Hint("How much of its ledges the ground layer lies on.")
                .Number("variation", &S::variation, "Shades", 0.0, 1.0).Usual(0.0, 1.0).Hint("How much blocks and layers differ in brightness.")
                .Number("cavity", &S::cavity, "Dark cracks", 0.0, 1.0).Usual(0.0, 1.0)
                .Whole("seed", &S::seed, "Seed", 0, 4294967295.0)
                .YesNo("onlyPainted", &S::onlyPainted, "Only where painted").IfChanged().Hint("Rock only where the rock layer is painted: paint another layer over a cliff and it goes.")
                .Whole("rockLayer", &S::rockLayer, "Rock layer", -1, 7).IfChanged()
                .Whole("ledgeLayer", &S::ledgeLayer, "On its ledges", -1, 7).IfChanged();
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

        // (which path it follows, from where, and which Trigger it waits for is about where it is: each linked copy keeps its own)
        void DescribeFollower(ComponentRegistry& registry)
        {
            using F = PathFollowerComponent;
            Describe<F>(registry, "Follow path", "followPath")
                .Entity("path", &F::path, "Path", LinkTo::Path).OwnPerCopy().Hint("Choose it here, or drop it from the Hierarchy")
                .Number("speed", &F::speed, "Speed", 0.0, 1000.0).Step(0.05).Unit("%.2f m/s")
                .Number("start", &F::start, "Starts at", 0.0, 1.0e6).OwnPerCopy().Step(0.1).Unit("%.1f m").Hint("Metres from the beginning of the path")
                .Number("ease", &F::ease, "Ease", 0.0, 600.0).Step(0.02).Unit("%.2f s").Hint("Seconds to get up to its speed, and to come to rest")
                .Number("side", &F::side, "Beside", -1000.0, 1000.0).Step(0.02).Unit("%.2f m").Hint("To the right of the line, looking along the path (left: less than 0). So several go side by side.")
                .Number("up", &F::up, "Above", -1000.0, 1000.0).Step(0.02).Unit("%.2f m")
                .Number("turnSpeed", &F::turnSpeed, "Turn speed", 0.0, 36000.0).Step(1.0).Unit("%.0f deg/s")
                .Number("yaw", &F::yaw, "Turned by", -360.0, 360.0).Step(1.0).Unit("%.0f deg").Hint("For a model that does not look along its +Z")
                .Number("stay", &F::stay, "Stays", 0.0, 3600.0).Step(0.05).Unit("%.2f s").Hint("How long it waits, once the last one has left, before it goes back")
                .YesNo("backwards", &F::backwards, "Backwards").Hint("From the end of the path to its beginning")
                .Choice("atEnd", &F::atEnd, "At the end", { { PathEnd::Stop, "stop", "Stops" }, { PathEnd::Back, "back", "Goes back" }, { PathEnd::Again, "again", "Starts again" } })
                .YesNo("onGround", &F::onGround, "On the ground").Hint("It keeps to the height of the terrain under it instead of the path's own")
                .YesNo("turns", &F::turns, "Turns").Hint("It looks where it goes (its +Z)")
                .YesNo("level", &F::level, "Stays level").Hint("Off: it tips up and down with the path, as a wagon on rails does")
                .Entity("trigger", &F::trigger, "Waits for", LinkTo::Trigger).OwnPerCopy().Hint("A Trigger: it goes while somebody is in there. Nothing: it goes all the time.");
        }

        void SaveKeyframes(ComponentSaveContext&, Entity e, Value& o) { o.Set("keyframes", KeyframesJson::Write(e.Get<KeyframesComponent>())); }
        void LoadKeyframes(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["keyframes"].IsObject()) e.Add<KeyframesComponent>(KeyframesJson::Read(ctx, j["keyframes"]));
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
            if (terrain.heightBlend != TerrainComponent{}.heightBlend) t.Set("heightBlend", terrain.heightBlend);
            if (terrain.variation > 0.0f) t.Set("variation", terrain.variation);
            if (!terrain.solid) t.Set("solid", false);
            if (!terrain.biome.empty()) t.Set("biome", terrain.biome);
            if (!terrain.blends.empty())
            {
                Value list = Value::MakeArray();
                for (const TerrainBlendSet& set : terrain.blends)
                {
                    Value b = Value::MakeObject();
                    if (!set.biome.empty()) b.Set("biome", set.biome);
                    b.Set("layers", TerrainLayersToJson(set.layers, ctx));
                    list.Push(std::move(b));
                }
                t.Set("blends", std::move(list));
            }
            o.Set("terrain", std::move(t));
        }

        void LoadTerrain(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["terrain"].IsObject()) return;
            TerrainComponent t;
            t.settings = TerrainFromJson(j["terrain"], ctx);
            if (j["terrain"]["layers"].IsArray()) t.layers = TerrainLayersFromJson(j["terrain"]["layers"], ctx);
            t.paintFromRules = j["terrain"]["paintFromRules"].AsBool();
            t.heightBlend = std::clamp(j["terrain"]["heightBlend"].AsFloat(t.heightBlend), 0.0f, 1.0f);
            t.variation = std::clamp(j["terrain"]["variation"].AsFloat(), 0.0f, 1.0f);
            if (j["terrain"].Has("solid")) t.solid = j["terrain"]["solid"].AsBool();
            t.biome = j["terrain"]["biome"].AsString();
            if (j["terrain"]["blends"].IsArray())
            {
                const Value& list = j["terrain"]["blends"];
                for (size_t i = 0; i < list.Size(); ++i)
                {
                    if (t.blends.size() == TerrainBlend::kMaxSets) { ctx.Warn(ctx.who + ": the terrain blends more biomes than it can draw, the rest were dropped"); break; }
                    TerrainBlendSet set;
                    set.biome = list.At(i)["biome"].AsString();
                    if (list.At(i)["layers"].IsArray()) set.layers = TerrainLayersFromJson(list.At(i)["layers"], ctx);
                    t.blends.push_back(std::move(set));
                }
            }
            const TerrainBuild built = ctx.bridge.BuildTerrain(t.settings);
            if (!built.ok())
            {
                ctx.Missing(ctx.who + ": the terrain could not be built (" + (built.error.empty() ? std::string("unknown reason") : built.error) + "): it is kept as it was, and not there");
                KeepUnloaded(ctx, e, "terrain", j["terrain"]);
                return;
            }
            t.heightfield = built.heightfield;
            t.splat = built.splat;
            t.foliage = built.foliage;
            t.mix = built.mix;
            e.Add<TerrainComponent>(std::move(t));
            TerrainRuntime& images = e.Runtime<TerrainComponent>();
            images.splatTextures = built.splatTextures;
            images.mixTexture = built.mixTexture;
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

        // ---------------------------------------------------------------- paths, and what uses them
        void SavePath(ComponentSaveContext&, Entity e, Value& o) { o.Set("path", PathJson::ToJson(e.Get<PathComponent>())); }
        void LoadPath(ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["path"].IsObject()) e.Add<PathComponent>(PathJson::PathFromJson(ctx, j["path"])); }
        void SaveGroundShape(ComponentSaveContext&, Entity e, Value& o) { o.Set("groundShape", PathJson::ToJson(e.Get<GroundShapeComponent>())); }
        void LoadGroundShape(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["groundShape"].IsObject()) e.Add<GroundShapeComponent>(PathJson::ShapeFromJson(ctx, j["groundShape"]));
        }
        void SaveGroundPaint(ComponentSaveContext&, Entity e, Value& o) { o.Set("groundPaint", PathJson::ToJson(e.Get<GroundPaintComponent>())); }
        void LoadGroundPaint(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["groundPaint"].IsObject()) e.Add<GroundPaintComponent>(PathJson::PaintFromJson(ctx, j["groundPaint"]));
        }
        // The original changed the ground; the copy does so itself, where it is moved to.
        template<class T> void CopyWithoutRecord(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            T copy = fromScene.Registry().get<T>(from);
            copy.record.reset();
            copy.recordOf = {};
            toScene.Registry().emplace_or_replace<T>(to, std::move(copy));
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

        // ---- rock: its settings and sculpting; its mesh is built from them (RockSystem), its materials are the mesh renderer's
        // ---- rock: its settings and sculpting (RockJson); a rock linked to a file also names it, and the file is what loads
        void SaveRock(ComponentSaveContext&, Entity e, Value& o)
        {
            const RockComponent& rock = e.Get<RockComponent>();
            Value j = RockJson::ToJson(rock);
            if (!rock.asset.empty()) j.Set("asset", rock.asset);     // (the copy above is what loads when the file is gone)
            if (rock.assetMissing) j.Set("assetMissing", true);
            o.Set("rock", std::move(j));
        }

        void LoadRock(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["rock"].IsObject()) return;
            std::string warning;
            RockComponent rock = RockJson::FromJson(j["rock"], &warning);
            if (!warning.empty()) ctx.Warn(ctx.who + ": " + warning);
            rock.asset = j["rock"]["asset"].AsString();
            // An undo step puts back the rock as it was, not as the file is now, unless that is asked for (Prefabs::RenameFiles).
            if (!rock.asset.empty() && ctx.snapshot && (!ctx.rocksAsTheyAre || ctx.rocksAsTheyAre->count(rock.asset))) rock.assetMissing = j["rock"]["assetMissing"].AsBool();
            else if (!rock.asset.empty())
            {
                std::string error;
                if (const std::shared_ptr<const RockComponent> file = RockAsset::Resolve(ctx, rock.asset, error))
                {
                    rock.shape = file->shape;
                    rock.look = file->look;
                    rock.sculpt = file->sculpt;
                    rock.preset = file->preset;
                }
                else
                {
                    ctx.Missing(ctx.who + ": " + error + ", the copy in the scene is used");
                    rock.assetMissing = true;
                }
            }
            e.Add<RockComponent>(std::move(rock));
        }

        // ---- mesh renderer: a named mesh, or the mesh a terrain, a body of water or a rock above builds; one material per submesh
        void SaveMeshRenderer(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            const MeshRendererComponent& r = e.Get<MeshRendererComponent>();
            const TerrainComponent* terrain = e.TryGet<TerrainComponent>();
            const bool terrainMesh = terrain && !r.mesh;           // a terrain's renderer has no mesh: its chunks are drawn
            const bool waterMesh = e.Has<WaterComponent>();        // built from the "water"
            const bool rockMesh = e.Has<RockComponent>();          // built from the "rock"
            const std::string meshName = r.mesh && !terrainMesh && !waterMesh && !rockMesh ? ctx.NameMesh(*r.mesh) : std::string();
            if (meshName.empty() && !terrainMesh && !waterMesh && !rockMesh)
            {
                ctx.Warn(std::string(r.mesh ? "the mesh of " : "the mesh renderer of ") + ctx.who + (r.mesh ? " has no name a file can use" : " has no mesh") + ": it was not saved");
                return;
            }
            Value rj = Value::MakeObject();
            if (terrainMesh)    rj.Set("terrainMesh", true);     // the mesh the terrain builds, not one with a name
            else if (waterMesh) rj.Set("waterMesh", true);       // (and its materials are generated)
            else if (rockMesh)  rj.Set("rockMesh", true);        // (its materials are its own, below)
            else                rj.Set("mesh", meshName);
            if (terrainMesh && !terrain->layers.empty() && !r.materials.empty() && r.materials[0]
                && r.materials[0]->GetShadingModel() == ShadingModel::Terrain)
                ctx.fromLayers.insert(r.materials[0].get());
            rj.Set("materials", waterMesh ? Value::MakeArray() : MaterialListToJson(ctx, r.materials));
            rj.Set("visible", r.visible).Set("castsShadows", r.castsShadows).Set("receivesShadows", r.receivesShadows);
            if (r.lodBias != 0) rj.Set("lodBias", r.lodBias);          // only when set: files without it read the same
            o.Set("meshRenderer", std::move(rj));
        }

        // What other components draw with it is theirs to say, and they have no mark.
        bool MarkMeshRenderer(ComponentSaveContext& ctx, Entity e, ComponentMark& mark)
        {
            const MeshRendererComponent& r = e.Get<MeshRendererComponent>();
            if (!r.mesh || e.Has<TerrainComponent>() || e.Has<WaterComponent>() || e.Has<RockComponent>()) return false;
            mark.Add(ctx.NameMesh(*r.mesh));
            mark.Add(r.visible); mark.Add(r.castsShadows); mark.Add(r.receivesShadows); mark.Add(r.lodBias);
            return MarkMaterialList(ctx, r.materials, mark);
        }

        void LoadMeshRenderer(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["meshRenderer"].IsObject()) return;
            const std::string& who = ctx.who;
            const Value& rj = j["meshRenderer"];
            const bool drawsTerrain = rj["terrainMesh"].AsBool();
            const bool drawsWater = rj["waterMesh"].AsBool() && j["water"].IsObject();
            const bool drawsRock = rj["rockMesh"].AsBool() && e.Has<RockComponent>();
            const std::string meshName = rj["mesh"].AsString();
            std::shared_ptr<Mesh> mesh = drawsTerrain || drawsWater || drawsRock ? nullptr : ctx.ResolveMesh(meshName);   // (water's is built by WaterBodies, a rock's by RockSystem)
            if (drawsTerrain && !e.Has<TerrainComponent>())
            {
                const UnloadedComponent* unloaded = e.TryGet<UnloadedComponent>();
                if (unloaded && unloaded->Find("terrain")) KeepUnloaded(ctx, e, "meshRenderer", rj);      // (said by the terrain)
                else ctx.Warn(who + ": the terrain it draws is not there, it has no mesh renderer");
                return;
            }
            if (!drawsTerrain && !drawsWater && !drawsRock && !mesh)
            {
                if (meshName.empty() || meshName.rfind("primitive/", 0) == 0)       // (no missing file)
                {
                    ctx.Warn(who + ": the mesh '" + meshName + "' could not be loaded, it has no mesh renderer");
                    return;
                }
                const bool lacks = ctx.ModelIsThere(meshName);
                ctx.Missing(who + ": the mesh '" + meshName + "' " + (lacks ? "is not in its model" : "could not be loaded") + ": it is kept as it was, and not drawn");
                KeepUnloaded(ctx, e, "meshRenderer", rj, lacks);
                return;
            }

            MeshRendererComponent r;
            r.mesh = mesh;
            r.materials = MaterialListFromJson(ctx, rj["materials"], "the mesh's");
            if (mesh) DressStandIns(r.materials, [&](size_t i) { return i < mesh->GetDrawnSubmeshCount() ? mesh->GetMaterial(i) : nullptr; });
            r.visible = rj["visible"].AsBool(true);
            r.castsShadows = rj["castsShadows"].AsBool(true);
            r.receivesShadows = rj["receivesShadows"].AsBool(true);
            r.lodBias = std::clamp(rj["lodBias"].AsInt(0), -8, 8);
            e.Add<MeshRendererComponent>(std::move(r));
        }

        // ---- scatter: its settings; what it places is worked out from them
        void SaveScatter(ComponentSaveContext& ctx, Entity e, Value& o) { o.Set("scatter", ScatterJson::ToJson(ctx, e.Get<ScatterComponent>())); }

        // A copy's items get material overrides of their own, as a mesh renderer's do (CopyMeshRenderer).
        void CopyScatter(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            ScatterComponent scatter = fromScene.Registry().get<ScatterComponent>(from);
            for (ScatterItem& item : scatter.items) for (ScatterVariant& v : item.variants) v.materials = OwnOverrides(std::move(v.materials));
            toScene.Registry().emplace_or_replace<ScatterComponent>(to, std::move(scatter));
            ComponentRegistry::CopyRuntime<ScatterComponent>(fromScene, from, toScene, to);
        }

        void LoadScatter(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["scatter"].IsObject()) return;
            ScatterComponent scatter = ScatterJson::FromJson(ctx, j["scatter"]);
            ScatterJson::LoadModels(ctx, scatter);
            e.Add<ScatterComponent>(std::move(scatter));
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
            if (!model || !model->skeleton)
            {
                if (modelName.empty()) { ctx.Warn(who + ": its animator names no model, it has none"); return; }
                ctx.Missing(who + ": the model '" + modelName + "' " + (model ? "has no skeleton" : "could not be loaded") + ": its animator is kept as it was, and does nothing");
                KeepUnloaded(ctx, e, "animator", aj, model != nullptr);
                return;
            }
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

    void UseBuiltinComponents() { ComponentRegistry::FilledBy(&RegisterBuiltinComponents); }

    void RegisterBuiltinComponents(ComponentRegistry& registry)
    {
        using namespace ComponentFlag;

        // ---- Scene's own: identity, name and the hierarchy's links (the serializer writes them as the entity's "id", "name", "parent")
        registry.Register<IdComponent>("Id", "", Internal | Required);
        registry.Register<NameComponent>("Name", "", Internal | Required);
        registry.Register<RelationshipComponent>("Relationship", "", Internal);
        registry.Register<RootLinkComponent>("Root link", "", Internal);

        // What could not be loaded: the serializer writes each part where the component it belongs to would be. A copy has it too.
        // Linked copies share the parts whose components are shared (LinkedCopies.cpp).
        ComponentType* t = &registry.Register<UnloadedComponent>("Not loaded", "");
        t->copy = CopyUnloaded; t->share = nullptr;

        // ---- in file order. Where a component reads another while it loads, the one it reads is registered first.
        t = &registry.Register<TransformComponent>("Transform", "transform", Required);
        t->save = SaveTransform; t->mark = MarkTransform; t->load = LoadTransform; t->byItself = true;

        DescribeLight(registry);

        t = &registry.Register<ParticleEmitterComponent>("Particle emitter", "particles");
        t->save = SaveParticles; t->load = LoadParticles; t->share = ShareParticles; t->byItself = true;
        t->entities = [](Scene& s, entt::entity e, const EntityLinkVisitor& visit) { visit({ s.Registry().get<ParticleEmitterComponent>(e).trigger, LinkTo::Trigger }); };

        DescribeCamera(registry);
        DescribeSpringArm(registry);

        t = &registry.Register<EditorFlagsComponent>("Editor flags", "editor", EditorOnly | NotDuplicated);
        t->save = SaveEditorFlags; t->mark = MarkEditorFlags; t->load = LoadEditorFlags; t->byItself = true;

        // which linked copies are one object (LinkedCopies). Duplicate leaves it behind: a plain copy is an object of its own.
        t = &registry.Register<PrefabComponent>("Prefab", "instance");
        t->save = SavePrefab; t->mark = MarkPrefab; t->load = LoadPrefab; t->share = nullptr; t->byItself = true;          // each linked copy is a copy of its own prefab

        t = &registry.Register<LinkComponent>("Link", "link", NotDuplicated);
        t->save = SaveLink; t->mark = MarkLink; t->load = LoadLink; t->share = nullptr; t->byItself = true;

        DescribeCharacter(registry);
        DescribeRotator(registry);
        DescribeViewRange(registry);
        DescribeMover(registry);
        DescribeCollider(registry);
        DescribeRigidBody(registry);
        DescribeTrigger(registry);

        t = &registry.Register<ContactEventsComponent>("Contact events", "contactEvents");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("contactEvents", ContactEventsJson::Write(e.Get<ContactEventsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["contactEvents"].IsObject()) e.Add<ContactEventsComponent>(ContactEventsJson::Read(ctx, j["contactEvents"])); };
        t->share = ShareEvents<ContactEventsComponent>; t->byItself = true;
        t->entities = VisitEvents<ContactEventsComponent>;

        DescribeSceneDoor(registry);
        DescribeReflectionProbe(registry);

        RegisterTag<SkyboxComponent>(registry, "Skybox", "skybox", NotDuplicated);     // there is one sky
        RegisterTag<SkinnedMeshComponent>(registry, "Skinned mesh", "skinned", None);

        t = &registry.Register<TerrainComponent>("Terrain", "terrain");
        t->save = SaveTerrain; t->load = LoadTerrain; t->afterLoad = AfterLoadTerrain;

        DescribeCliffs(registry);

        t = &registry.Register<WaterComponent>("Water", "water");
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

        t = &registry.Register<PathComponent>("Path", "path");
        t->save = SavePath; t->load = LoadPath; t->byItself = true;

        t = &registry.Register<GroundShapeComponent>("Ground shape", "groundShape");
        t->save = SaveGroundShape; t->load = LoadGroundShape; t->copy = CopyWithoutRecord<GroundShapeComponent>; t->byItself = true;

        t = &registry.Register<GroundPaintComponent>("Ground paint", "groundPaint");
        t->save = SaveGroundPaint; t->load = LoadGroundPaint; t->copy = CopyWithoutRecord<GroundPaintComponent>; t->byItself = true;

        DescribeFollower(registry);

        t = &registry.Register<RockComponent>("Rock", "rock");
        t->save = SaveRock; t->load = LoadRock;

        t = &registry.Register<ScatterComponent>("Scatter", "scatter");
        t->save = SaveScatter; t->load = LoadScatter; t->copy = CopyScatter; t->share = ComponentRegistry::ShareValue<ScatterComponent>;

        t = &registry.Register<MeshRendererComponent>("Mesh renderer", "meshRenderer");
        t->save = SaveMeshRenderer; t->mark = MarkMeshRenderer; t->load = LoadMeshRenderer; t->copy = CopyMeshRenderer; t->share = ShareMeshRenderer;

        t = &registry.Register<AnimatorComponent>("Animator", "animator");
        t->save = SaveAnimator; t->load = LoadAnimator; t->share = nullptr;      // each linked copy plays on its own

        t = &registry.Register<AnimationStatesComponent>("Animation states", "animationStates");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("animationStates", AnimationStatesJson::Write(e.Get<AnimationStatesComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["animationStates"].IsObject()) e.Add<AnimationStatesComponent>(AnimationStatesJson::Read(ctx, j["animationStates"])); };
        t->share = ShareAnimationStates; t->byItself = true;
        t->entities = [](Scene& s, entt::entity e, const EntityLinkVisitor& visit)
        { for (AnimationValue& v : s.Registry().get<AnimationStatesComponent>(e).values) visit({ v.trigger, LinkTo::Trigger, false, v.source == AnimationSource::InTrigger }); };

        t = &registry.Register<AnimationEventsComponent>("Animation events", "animationEvents");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("animationEvents", AnimationEventsJson::Write(e.Get<AnimationEventsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["animationEvents"].IsObject()) e.Add<AnimationEventsComponent>(AnimationEventsJson::Read(ctx, j["animationEvents"])); };
        t->share = ShareEvents<AnimationEventsComponent>; t->byItself = true;
        t->entities = VisitEvents<AnimationEventsComponent>;

        t = &registry.Register<RootMotionComponent>("Root motion", "rootMotion");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("rootMotion", RootMotionJson::Write(e.Get<RootMotionComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["rootMotion"].IsObject()) e.Add<RootMotionComponent>(RootMotionJson::Read(ctx, j["rootMotion"])); };
        t->share = ComponentRegistry::ShareValue<RootMotionComponent>; t->byItself = true;

        t = &registry.Register<InputActionsComponent>("Input actions", "inputActions");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("inputActions", InputActionsJson::Write(e.Get<InputActionsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["inputActions"].IsObject()) e.Add<InputActionsComponent>(InputActionsJson::Read(ctx, j["inputActions"])); };
        t->byItself = true;

        DescribeSounds(registry);           // sound, sound space (audio/SoundDescriptions.cpp)

        DescribeScreen(registry);           // rect, text, image, button, menu (ui/ScreenDescriptions.cpp)

        // the last of all: its keys are about values of the ones before
        t = &registry.Register<KeyframesComponent>("Keyframes", "keyframes");
        t->save = SaveKeyframes; t->load = LoadKeyframes; t->copy = CopyKeyframes; t->share = ShareKeyframes; t->byItself = true;
        t->entities = [](Scene& s, entt::entity e, const EntityLinkVisitor& visit) { visit({ s.Registry().get<KeyframesComponent>(e).trigger, LinkTo::Trigger }); };
    }
}
