// ============================================================================
// The engine's own components: each registered ONCE, with how it is saved, loaded and copied (see ComponentRegistry.h).
//
// The ORDER is the order of the keys in a scene file and the order components are loaded and copied in. Where one component
// reads another while it is loaded, the one that is read comes first: the terrain and the water before the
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
#include "LinkedCopies.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "renderer/Core/ColorTemperature.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include "physics/ColliderComponent.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "input/InputActionsJson.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/SceneDoorComponent.h"
#include "audio/SoundJson.h"
#include "scene/animation/AnimationEventsJson.h"
#include "scene/animation/AnimationStatesJson.h"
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
#include "ui/ScreenJson.h"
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
        const EnumName<LightFalloff> kLightFalloffs[] = { { LightFalloff::Smooth, "smooth" }, { LightFalloff::InverseSquare, "inverseSquare" } };
        const EnumName<TerrainSettings::Source> kTerrainSources[] = { { TerrainSettings::Source::Noise, "noise" }, { TerrainSettings::Source::Heightmap, "heightmap" }, { TerrainSettings::Source::Data, "data" } };
        const EnumName<PlaybackMode> kModes[] = { { PlaybackMode::Once, "once" }, { PlaybackMode::Loop, "loop" }, { PlaybackMode::PingPong, "pingpong" } };
        const EnumName<CameraProjection> kCameraProjections[] = { { CameraProjection::Perspective, "perspective" }, { CameraProjection::Orthographic, "orthographic" } };

        const EnumName<ColliderShape> kColliderShapes[] = { { ColliderShape::Automatic, "automatic" }, { ColliderShape::Box, "box" }, { ColliderShape::Sphere, "sphere" },
            { ColliderShape::Capsule, "capsule" }, { ColliderShape::Hull, "hull" }, { ColliderShape::Pieces, "pieces" }, { ColliderShape::Triangles, "triangles" } };

        const EnumName<ColliderShape> kTriggerShapes[] = { { ColliderShape::Box, "box" }, { ColliderShape::Sphere, "sphere" }, { ColliderShape::Capsule, "capsule" } };

        const NumberField<ColliderComponent> kColliderFields[] = {
            { "radius", &ColliderComponent::radius, 0.0f, 10000.0f }, { "height", &ColliderComponent::height, 0.0f, 10000.0f },
            { "friction", &ColliderComponent::friction, 0.0f, 10.0f }, { "bounce", &ColliderComponent::bounce, 0.0f, 1.0f },
            { "tolerance", &ColliderComponent::tolerance, 0.0f, 1.0f } };

        const EnumName<RippleDetail> kRippleDetails[] = { { RippleDetail::Fine, "fine" }, { RippleDetail::Normal, "normal" }, { RippleDetail::Coarse, "coarse" } };

        const NumberField<WaterRipplesComponent> kWaterRipplesFields[] = {
            { "strength", &WaterRipplesComponent::strength, 0.0f, 4.0f }, { "fade", &WaterRipplesComponent::fade, 0.5f, 20.0f }, { "rain", &WaterRipplesComponent::rain, 0.0f, 10.0f } };

        const NumberField<CliffSettings> kCliffFields[] = {
            { "steep", &CliffSettings::steep, 15.0f, 85.0f }, { "soft", &CliffSettings::soft, 1.0f, 40.0f }, { "reach", &CliffSettings::reach, 0.0f, 20.0f },
            { "depth", &CliffSettings::depth, 0.1f, 12.0f }, { "blockWidth", &CliffSettings::blockWidth, 0.5f, 60.0f }, { "blockHeight", &CliffSettings::blockHeight, 0.5f, 200.0f },
            { "blocks", &CliffSettings::blocks, 0.0f, 1.0f }, { "strata", &CliffSettings::strata, 0.0f, 1.0f }, { "strataHeight", &CliffSettings::strataHeight, 0.4f, 40.0f },
            { "strataTilt", &CliffSettings::strataTilt, -60.0f, 60.0f }, { "cracks", &CliffSettings::cracks, 0.0f, 1.0f }, { "roughness", &CliffSettings::roughness, 0.0f, 1.0f },
            { "detail", &CliffSettings::detail, 0.2f, 4.0f }, { "cover", &CliffSettings::cover, 0.0f, 1.0f }, { "variation", &CliffSettings::variation, 0.0f, 1.0f },
            { "cavity", &CliffSettings::cavity, 0.0f, 1.0f } };

        const EnumName<ProbeUpdate> kProbeUpdates[] = { { ProbeUpdate::WhenChanged, "whenChanged" }, { ProbeUpdate::Always, "always" } };

        const NumberField<RigidBodyComponent> kRigidBodyFields[] = {
            { "mass", &RigidBodyComponent::mass, 0.0f, 10000000.0f }, { "gravity", &RigidBodyComponent::gravity, -100.0f, 100.0f },
            { "damping", &RigidBodyComponent::damping, 0.0f, 100.0f }, { "turnDamping", &RigidBodyComponent::turnDamping, 0.0f, 100.0f } };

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

        const NumberField<CharacterControllerComponent> kCharacterFields[] = {
            { "walkSpeed", &CharacterControllerComponent::walkSpeed, 0.0f, 100.0f }, { "runSpeed", &CharacterControllerComponent::runSpeed, 0.0f, 200.0f },
            { "jumpSpeed", &CharacterControllerComponent::jumpSpeed, 0.0f, 100.0f }, { "gravity", &CharacterControllerComponent::gravity, 0.0f, 200.0f },
            { "lookSensitivity", &CharacterControllerComponent::lookSensitivity, 0.0f, 5.0f },
            { "maxPitch", &CharacterControllerComponent::maxPitch, 0.0f, 89.9f },
            { "radius", &CharacterControllerComponent::radius, 0.05f, 10.0f }, { "height", &CharacterControllerComponent::height, 0.1f, 50.0f },
            { "stepHeight", &CharacterControllerComponent::stepHeight, 0.0f, 10.0f }, { "maxSlope", &CharacterControllerComponent::maxSlope, 0.0f, 89.0f },
            { "strength", &CharacterControllerComponent::strength, 0.0f, 1000000.0f } };
        // how it turns and gets going: only what differs from a character that does both at once is written
        const NumberField<CharacterControllerComponent> kCharacterGoingFields[] = {
            { "turnSpeed", &CharacterControllerComponent::turnSpeed, 0.0f, 36000.0f }, { "runTurnSpeed", &CharacterControllerComponent::runTurnSpeed, 0.0f, 36000.0f },
            { "acceleration", &CharacterControllerComponent::acceleration, 0.0f, 10000.0f }, { "braking", &CharacterControllerComponent::braking, 0.0f, 10000.0f },
            { "airControl", &CharacterControllerComponent::airControl, 0.0f, 1.0f }, { "jumpGrace", &CharacterControllerComponent::jumpGrace, 0.0f, 1.0f } };
        const EnumName<CharacterFacing> kCharacterFacings[] = {
            { CharacterFacing::Camera, "camera" }, { CharacterFacing::Movement, "movement" }, { CharacterFacing::Steered, "steered" } };
        const EnumName<CharacterDriver> kCharacterDrivers[] = { { CharacterDriver::Player, "player" }, { CharacterDriver::Nobody, "nobody" } };

        const NumberField<SpringArmComponent> kSpringArmFields[] = {
            { "length", &SpringArmComponent::length, 0.0f, 1000.0f }, { "lagSpeed", &SpringArmComponent::lagSpeed, 0.0f, 1000.0f },
            { "maxLag", &SpringArmComponent::maxLag, 0.0f, 1000.0f }, { "probeMargin", &SpringArmComponent::probeMargin, 0.0f, 10.0f } };
        const NumberField<SpringArmComponent> kSpringArmLookFields[] = {              // (written when they are not 0)
            { "nearest", &SpringArmComponent::nearest, 0.0f, 1000.0f }, { "farthest", &SpringArmComponent::farthest, 0.0f, 1000.0f },
            { "followAfter", &SpringArmComponent::followAfter, 0.0f, 3600.0f } };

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
            // the look: only what differs from the defaults, so a scene saved before these existed reads the same
            const LightComponent d;
            if (l.useTemperature)                           lj.Set("useTemperature", true);
            if (l.temperatureK != d.temperatureK)           lj.Set("temperature", l.temperatureK);
            if (l.sourceRadius != d.sourceRadius)           lj.Set("sourceRadius", l.sourceRadius);
            if (l.sourceAngleDegrees != d.sourceAngleDegrees) lj.Set("sourceAngle", l.sourceAngleDegrees);
            if (l.specularScale != d.specularScale)         lj.Set("specular", l.specularScale);
            if (l.shadowStrength != d.shadowStrength)       lj.Set("shadowStrength", l.shadowStrength);
            if (l.falloff != d.falloff)                     lj.Set("falloff", NameOf(kLightFalloffs, l.falloff));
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
            l.useTemperature = lj["useTemperature"].AsBool(l.useTemperature);
            num("temperature", l.temperatureK); num("sourceRadius", l.sourceRadius); num("sourceAngle", l.sourceAngleDegrees);
            num("specular", l.specularScale); num("shadowStrength", l.shadowStrength);
            if (lj.Has("falloff") && !ParseEnum(kLightFalloffs, lj["falloff"].AsString(), l.falloff))
                ctx.Warn(who + ": unknown light falloff '" + lj["falloff"].AsString() + "', used smooth");
            // a hand-edited file must not be able to break the shading
            const auto clampTo = [](float& v, float lo, float hi, float fallback) { v = (v == v) ? std::min(std::max(v, lo), hi) : fallback; };
            clampTo(l.temperatureK, kMinTemperature, kMaxTemperature, 6500.0f);
            clampTo(l.sourceRadius, 0.0f, 100.0f, 0.0f);
            clampTo(l.sourceAngleDegrees, 0.0f, 45.0f, 0.53f);
            clampTo(l.specularScale, 0.0f, 10.0f, 1.0f);
            clampTo(l.shadowStrength, 0.0f, 1.0f, 1.0f);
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
        // ---- linked copies (LinkedCopies): the same settings, but what runs belongs to each copy
        template<typename T>
        void ShareKeepingRuntime(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            T value = fromScene.Registry().get<T>(from);
            if (const T* own = toScene.Registry().try_get<T>(to)) value.runtime = own->runtime;
            else                                                   value.runtime = {};
            toScene.Registry().emplace_or_replace<T>(to, std::move(value));
        }

        // the same effect; what lives of it is each copy's own, and so is which Trigger it waits for
        void ShareParticles(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const ParticleEmitterComponent* own = toScene.Registry().try_get<ParticleEmitterComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ShareKeepingRuntime<ParticleEmitterComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<ParticleEmitterComponent>(to).trigger = trigger;
        }

        // which Trigger a Mover waits for is about where it is: each linked copy keeps its own
        void ShareMover(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const MoverComponent* own = toScene.Registry().try_get<MoverComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ShareKeepingRuntime<MoverComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<MoverComponent>(to).trigger = trigger;
        }

        void ShareSceneDoor(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const SceneDoorComponent* own = toScene.Registry().try_get<SceneDoorComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ShareKeepingRuntime<SceneDoorComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<SceneDoorComponent>(to).trigger = trigger;
        }

        // which Trigger a sound or a sound space is about is each copy's own
        template<class T>
        void ShareSound(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const T* own = toScene.Registry().try_get<T>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            if constexpr (requires(T t) { t.runtime; }) ShareKeepingRuntime<T>(fromScene, from, toScene, to);
            else toScene.Registry().emplace_or_replace<T>(to, fromScene.Registry().get<T>(from));
            if (had) toScene.Registry().get<T>(to).trigger = trigger;
        }

        // ---- what is on the screen: which Trigger one waits for, and which menu a button opens, are each copy's own
        void ShareScreenRect(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const ScreenRectComponent* own = toScene.Registry().try_get<ScreenRectComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ShareKeepingRuntime<ScreenRectComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<ScreenRectComponent>(to).trigger = trigger;
        }

        void ShareScreenButton(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const ScreenButtonComponent* own = toScene.Registry().try_get<ScreenButtonComponent>(to);
            const bool had = own != nullptr;
            const Uuid menu = had ? own->menu : Uuid();
            ShareKeepingRuntime<ScreenButtonComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<ScreenButtonComponent>(to).menu = menu;
        }

        // A copy of what the Timeline shows at some other moment has its own values again: those of time 0
        void CopyKeyframes(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const bool previewed = fromScene.Registry().get<KeyframesComponent>(from).runtime.previewed;
            ComponentRegistry::CopyValue<KeyframesComponent>(fromScene, from, toScene, to);
            if (previewed) Keyframes::Rest(toScene.Wrap(to));
        }

        // the keys of one, but which Trigger it waits for is about where it is. (Its own place counts: its keys are moved there, Keyframes::FollowEdits.)
        void ShareKeyframes(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const KeyframesComponent* own = toScene.Registry().try_get<KeyframesComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ShareKeepingRuntime<KeyframesComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<KeyframesComponent>(to).trigger = trigger;
        }

        // the same states; what plays is each copy's own, and so is which Trigger a value looks at
        void ShareAnimationStates(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            std::vector<AnimationValue> own;
            if (const AnimationStatesComponent* had = toScene.Registry().try_get<AnimationStatesComponent>(to)) own = had->values;
            AnimationStatesRuntime runtime;
            if (AnimationStatesComponent* had = toScene.Registry().try_get<AnimationStatesComponent>(to)) runtime = std::move(had->runtime);
            AnimationStatesComponent value = fromScene.Registry().get<AnimationStatesComponent>(from);
            value.runtime = std::move(runtime);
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
        void ShareAnimationEvents(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            std::vector<AnimationEvent> own;
            if (const AnimationEventsComponent* had = toScene.Registry().try_get<AnimationEventsComponent>(to)) own = had->events;
            ShareKeepingRuntime<AnimationEventsComponent>(fromScene, from, toScene, to);
            std::vector<AnimationEvent>& events = toScene.Registry().get<AnimationEventsComponent>(to).events;
            if (own.size() == events.size())
                for (size_t i = 0; i < own.size(); ++i) if (own[i].does == events[i].does) events[i].target = own[i].target;
        }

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

        // ---- spring arm (its runtime is never saved, and a copy starts its own)
        void SaveSpringArm(ComponentSaveContext&, Entity e, Value& o)
        {
            const SpringArmComponent& a = e.Get<SpringArmComponent>();
            Value aj = Value::MakeObject();
            for (const auto& field : kSpringArmFields) aj.Set(field.key, a.*field.field);
            for (const auto& field : kSpringArmLookFields) if (a.*field.field != 0.0f) aj.Set(field.key, a.*field.field);
            aj.Set("offset", Floats(&a.offset.x, 3)).Set("collide", a.collide);
            o.Set("springArm", std::move(aj));
        }

        void LoadSpringArm(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["springArm"].IsObject()) return;
            const Value& aj = j["springArm"];
            SpringArmComponent a;
            for (const auto& field : kSpringArmFields) ReadClamped(ctx, aj, "spring arm", field.key, a.*field.field, field.lowest, field.highest);
            for (const auto& field : kSpringArmLookFields) ReadClamped(ctx, aj, "spring arm", field.key, a.*field.field, field.lowest, field.highest);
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
            if (c.driver != CharacterDriver::Player) cj.Set("driver", NameOf(kCharacterDrivers, c.driver));
            if (c.facing != CharacterFacing::Camera) cj.Set("facing", NameOf(kCharacterFacings, c.facing));
            const CharacterControllerComponent usual;
            for (const auto& field : kCharacterGoingFields) if (c.*field.field != usual.*field.field) cj.Set(field.key, c.*field.field);
            o.Set("character", std::move(cj));
        }

        void LoadCharacter(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["character"].IsObject()) return;
            CharacterControllerComponent c;
            const Value& cj = j["character"];
            for (const auto& field : kCharacterFields) ReadClamped(ctx, cj, "character", field.key, c.*field.field, field.lowest, field.highest);
            for (const auto& field : kCharacterGoingFields) ReadClamped(ctx, cj, "character", field.key, c.*field.field, field.lowest, field.highest);
            if (cj.Has("facing") && !ParseEnum(kCharacterFacings, cj["facing"].AsString(), c.facing)) ctx.Warn(ctx.who + ": unknown character facing, it looks where the camera looks");
            if (cj.Has("driver") && !ParseEnum(kCharacterDrivers, cj["driver"].AsString(), c.driver)) ctx.Warn(ctx.who + ": unknown driver of the character, it is the player's");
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

        void SaveViewRange(ComponentSaveContext&, Entity e, Value& o)
        {
            const ViewRangeComponent& r = e.Get<ViewRangeComponent>();
            Value rj = Value::MakeObject();
            rj.Set("distance", r.distance).Set("centre", Floats(&r.centre.x, 3));
            o.Set("viewRange", std::move(rj));
        }

        void LoadViewRange(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["viewRange"].IsObject()) return;
            const Value& rj = j["viewRange"];
            ViewRangeComponent r;
            ReadClamped(ctx, rj, "view range", "distance", r.distance, 0.0f, 100000.0f);
            if (rj.Has("centre") && !ReadFloats(rj["centre"], &r.centre.x, 3)) ctx.Warn(ctx.who + ": the view range's centre is not 3 numbers, kept the default");
            e.Add<ViewRangeComponent>(r);
        }

        void SaveMover(ComponentSaveContext&, Entity e, Value& o)
        {
            const MoverComponent& m = e.Get<MoverComponent>();
            Value mj = Value::MakeObject();
            mj.Set("offset", Floats(&m.offset.x, 3)).Set("duration", m.duration).Set("pingPong", m.pingPong).Set("smooth", m.smooth);
            if (m.trigger) mj.Set("trigger", m.trigger.ToString()).Set("stay", m.stay);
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
            if (mj.Has("trigger") && !Uuid::Parse(mj["trigger"].AsString(), m.trigger)) ctx.Warn(ctx.who + ": the trigger the mover waits for is not an id, it moves by itself");
            ReadClamped(ctx, mj, "mover", "stay", m.stay, 0.0f, 3600.0f);
            e.Add<MoverComponent>(m);
        }

        void SaveKeyframes(ComponentSaveContext&, Entity e, Value& o) { o.Set("keyframes", KeyframesJson::Write(e.Get<KeyframesComponent>())); }
        void LoadKeyframes(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["keyframes"].IsObject()) e.Add<KeyframesComponent>(KeyframesJson::Read(ctx, j["keyframes"]));
        }

        void SaveCollider(ComponentSaveContext&, Entity e, Value& o)
        {
            const ColliderComponent& c = e.Get<ColliderComponent>();
            Value cj = Value::MakeObject();
            cj.Set("shape", NameOf(kColliderShapes, c.shape)).Set("offset", Floats(&c.offset.x, 3)).Set("size", Floats(&c.size.x, 3));
            for (const auto& field : kColliderFields) cj.Set(field.key, c.*field.field);
            if (c.mostPieces != 16) cj.Set("pieces", static_cast<double>(c.mostPieces));
            if (c.axis != 1) cj.Set("axis", c.axis == 0 ? "x" : "z");
            o.Set("collider", std::move(cj));
        }

        void LoadCollider(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["collider"].IsObject()) return;
            const Value& cj = j["collider"];
            ColliderComponent c;
            c.tolerance = 0.0f;                          // (a scene from before there was one: its triangles stay exact)
            if (cj.Has("pieces")) c.mostPieces = static_cast<uint8_t>(std::clamp(cj["pieces"].AsNumber(16.0), 1.0, 64.0));
            if (cj.Has("shape") && !ParseEnum(kColliderShapes, cj["shape"].AsString(), c.shape)) ctx.Warn(ctx.who + ": unknown collider shape, kept automatic");
            if (cj.Has("offset") && !ReadFloats(cj["offset"], &c.offset.x, 3)) ctx.Warn(ctx.who + ": collider offset is not 3 numbers, kept the default");
            if (cj.Has("size") && !ReadFloats(cj["size"], &c.size.x, 3)) ctx.Warn(ctx.who + ": collider size is not 3 numbers, kept the default");
            for (const auto& field : kColliderFields) ReadClamped(ctx, cj, "collider", field.key, c.*field.field, field.lowest, field.highest);
            if (cj.Has("axis"))
            {
                const std::string axis = cj["axis"].AsString();
                if (axis == "x" || axis == "y" || axis == "z") c.axis = static_cast<uint8_t>(axis[0] - 'x');
                else ctx.Warn(ctx.who + ": unknown collider axis, kept y");
            }
            e.Add<ColliderComponent>(c);
        }

        void SaveTrigger(ComponentSaveContext&, Entity e, Value& o)
        {
            const TriggerComponent& t = e.Get<TriggerComponent>();
            Value tj = Value::MakeObject();
            tj.Set("shape", NameOf(kTriggerShapes, t.shape)).Set("offset", Floats(&t.offset.x, 3)).Set("size", Floats(&t.size.x, 3)).Set("radius", t.radius).Set("height", t.height);
            if (!t.characters || t.things) tj.Set("characters", t.characters).Set("things", t.things);
            o.Set("trigger", std::move(tj));
        }

        void LoadTrigger(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["trigger"].IsObject()) return;
            const Value& tj = j["trigger"];
            TriggerComponent t;
            if (tj.Has("shape") && !ParseEnum(kTriggerShapes, tj["shape"].AsString(), t.shape)) ctx.Warn(ctx.who + ": unknown trigger shape, used a box");
            if (tj.Has("offset") && !ReadFloats(tj["offset"], &t.offset.x, 3)) ctx.Warn(ctx.who + ": trigger offset is not 3 numbers, kept the default");
            if (tj.Has("size") && !ReadFloats(tj["size"], &t.size.x, 3)) ctx.Warn(ctx.who + ": trigger size is not 3 numbers, kept the default");
            ReadClamped(ctx, tj, "trigger", "radius", t.radius, 0.0f, 10000.0f);
            ReadClamped(ctx, tj, "trigger", "height", t.height, 0.0f, 10000.0f);
            t.characters = tj["characters"].AsBool(t.characters);
            t.things = tj["things"].AsBool(t.things);
            e.Add<TriggerComponent>(std::move(t));
        }

        void SaveSceneDoor(ComponentSaveContext&, Entity e, Value& o)
        {
            const SceneDoorComponent& d = e.Get<SceneDoorComponent>();
            Value dj = Value::MakeObject();
            dj.Set("scene", d.scene).Set("arriveAt", d.arriveAt).Set("fade", d.fade).Set("colour", Floats(&d.colour.x, 3));
            if (d.trigger) dj.Set("trigger", d.trigger.ToString());
            o.Set("sceneDoor", std::move(dj));
        }

        void LoadSceneDoor(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["sceneDoor"].IsObject()) return;
            const Value& dj = j["sceneDoor"];
            SceneDoorComponent d;
            d.scene = dj["scene"].AsString();
            d.arriveAt = dj["arriveAt"].AsString();
            ReadClamped(ctx, dj, "scene door", "fade", d.fade, 0.0f, 60.0f);
            if (dj.Has("colour") && !ReadFloats(dj["colour"], &d.colour.x, 3)) ctx.Warn(ctx.who + ": the scene door's colour is not 3 numbers, kept black");
            if (dj.Has("trigger") && !Uuid::Parse(dj["trigger"].AsString(), d.trigger)) ctx.Warn(ctx.who + ": the trigger of the scene door is not an id, it uses its own");
            e.Add<SceneDoorComponent>(std::move(d));
        }

        void SaveWaterRipples(ComponentSaveContext&, Entity e, Value& o)
        {
            const WaterRipplesComponent& r = e.Get<WaterRipplesComponent>();
            Value rj = Value::MakeObject();
            for (const auto& field : kWaterRipplesFields) rj.Set(field.key, r.*field.field);
            rj.Set("detail", NameOf(kRippleDetails, r.detail));
            o.Set("waterRipples", std::move(rj));
        }

        void LoadWaterRipples(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["waterRipples"].IsObject()) return;
            const Value& rj = j["waterRipples"];
            WaterRipplesComponent r;
            for (const auto& field : kWaterRipplesFields) ReadClamped(ctx, rj, "water ripples", field.key, r.*field.field, field.lowest, field.highest);
            if (rj.Has("detail") && !ParseEnum(kRippleDetails, rj["detail"].AsString(), r.detail)) ctx.Warn(ctx.who + ": unknown detail of the water ripples, used normal");
            e.Add<WaterRipplesComponent>(std::move(r));
        }

        void SaveCliffs(ComponentSaveContext&, Entity e, Value& o)
        {
            const CliffSettings& c = e.Get<CliffsComponent>().settings;
            Value cj = Value::MakeObject();
            for (const auto& field : kCliffFields) cj.Set(field.key, c.*field.field);
            cj.Set("seed", static_cast<double>(c.seed));
            if (c.onlyPainted) cj.Set("onlyPainted", true);
            if (c.rockLayer >= 0) cj.Set("rockLayer", static_cast<double>(c.rockLayer));
            if (c.ledgeLayer >= 0) cj.Set("ledgeLayer", static_cast<double>(c.ledgeLayer));
            o.Set("cliffs", std::move(cj));
        }

        void LoadCliffs(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["cliffs"].IsObject()) return;
            const Value& cj = j["cliffs"];
            CliffsComponent c;
            for (const auto& field : kCliffFields) ReadClamped(ctx, cj, "cliffs", field.key, c.settings.*field.field, field.lowest, field.highest);
            if (cj.Has("seed")) c.settings.seed = static_cast<uint32_t>(std::clamp(cj["seed"].AsNumber(1.0), 0.0, 4294967295.0));
            c.settings.onlyPainted = cj["onlyPainted"].AsBool(false);
            if (cj.Has("rockLayer")) c.settings.rockLayer = static_cast<int>(std::clamp(cj["rockLayer"].AsNumber(-1.0), -1.0, 7.0));
            if (cj.Has("ledgeLayer")) c.settings.ledgeLayer = static_cast<int>(std::clamp(cj["ledgeLayer"].AsNumber(-1.0), -1.0, 7.0));
            c.settings.Sanitize();
            e.Add<CliffsComponent>(std::move(c));
        }

        const NumberField<WaveSettings> kWaveFields[] = {
            { "height", &WaveSettings::height, 0.0f, 100.0f }, { "length", &WaveSettings::length, 0.5f, 1000.0f }, { "direction", &WaveSettings::direction, -360.0f, 360.0f },
            { "spread", &WaveSettings::spread, 0.0f, 1.0f }, { "choppiness", &WaveSettings::choppiness, 0.0f, 1.0f } };

        void SaveWaterWaves(ComponentSaveContext&, Entity e, Value& o)
        {
            const WaveSettings& s = e.Get<WaterWavesComponent>().settings;
            Value wj = Value::MakeObject();
            for (const auto& field : kWaveFields) wj.Set(field.key, s.*field.field);
            o.Set("waterWaves", std::move(wj));
        }

        void LoadWaterWaves(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["waterWaves"].IsObject()) return;
            WaterWavesComponent w;
            for (const auto& field : kWaveFields) ReadClamped(ctx, j["waterWaves"], "water waves", field.key, w.settings.*field.field, field.lowest, field.highest);
            e.Add<WaterWavesComponent>(std::move(w));
        }

        void SaveWaterDisturber(ComponentSaveContext&, Entity e, Value& o)
        {
            const WaterDisturberComponent& d = e.Get<WaterDisturberComponent>();
            Value dj = Value::MakeObject();
            dj.Set("radius", d.radius).Set("strength", d.strength);
            o.Set("waterDisturber", std::move(dj));
        }

        void LoadWaterDisturber(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["waterDisturber"].IsObject()) return;
            WaterDisturberComponent d;
            ReadClamped(ctx, j["waterDisturber"], "water disturber", "radius", d.radius, 0.01f, 100.0f);
            ReadClamped(ctx, j["waterDisturber"], "water disturber", "strength", d.strength, 0.0f, 10.0f);
            e.Add<WaterDisturberComponent>(d);
        }

        void SaveReflectionProbe(ComponentSaveContext&, Entity e, Value& o)
        {
            const ReflectionProbeComponent& p = e.Get<ReflectionProbeComponent>();
            Value pj = Value::MakeObject();
            pj.Set("offset", Floats(&p.offset.x, 3)).Set("size", Floats(&p.size.x, 3)).Set("blend", p.blendDistance).Set("intensity", p.intensity)
              .Set("boxProjection", p.boxProjection).Set("lightsPlace", p.lightsPlace).Set("priority", p.priority).Set("update", NameOf(kProbeUpdates, p.update));
            o.Set("reflectionProbe", std::move(pj));
        }

        void LoadReflectionProbe(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["reflectionProbe"].IsObject()) return;
            const Value& pj = j["reflectionProbe"];
            ReflectionProbeComponent p;
            if (pj.Has("offset") && !ReadFloats(pj["offset"], &p.offset.x, 3)) ctx.Warn(ctx.who + ": reflection probe offset is not 3 numbers, kept the default");
            if (pj.Has("size") && !ReadFloats(pj["size"], &p.size.x, 3)) ctx.Warn(ctx.who + ": reflection probe size is not 3 numbers, kept the default");
            ReadClamped(ctx, pj, "reflection probe", "blend", p.blendDistance, 0.0f, 10000.0f);
            ReadClamped(ctx, pj, "reflection probe", "intensity", p.intensity, 0.0f, 100.0f);
            p.boxProjection = pj["boxProjection"].AsBool(p.boxProjection);
            p.lightsPlace = pj["lightsPlace"].AsBool(p.lightsPlace);
            float priority = 0.0f;
            ReadClamped(ctx, pj, "reflection probe", "priority", priority, -1000.0f, 1000.0f);
            p.priority = static_cast<int>(priority);
            if (pj.Has("update") && !ParseEnum(kProbeUpdates, pj["update"].AsString(), p.update)) ctx.Warn(ctx.who + ": unknown reflection probe update, used when changed");
            e.Add<ReflectionProbeComponent>(p);
        }

        void SaveRigidBody(ComponentSaveContext&, Entity e, Value& o)
        {
            const RigidBodyComponent& b = e.Get<RigidBodyComponent>();
            Value bj = Value::MakeObject();
            for (const auto& field : kRigidBodyFields) bj.Set(field.key, b.*field.field);
            std::string locks;                               // "xz": does not move along these
            for (const auto& [name, on] : { std::pair("x", b.lockX), std::pair("y", b.lockY), std::pair("z", b.lockZ) }) if (on) locks += name;
            if (!locks.empty()) bj.Set("lock", locks);
            locks.clear();
            for (const auto& [name, on] : { std::pair("x", b.lockTurnX), std::pair("y", b.lockTurnY), std::pair("z", b.lockTurnZ) }) if (on) locks += name;
            if (!locks.empty()) bj.Set("lockTurn", locks);
            if (b.fast) bj.Set("fast", true);
            o.Set("rigidBody", std::move(bj));
        }

        void LoadRigidBody(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["rigidBody"].IsObject()) return;
            const Value& bj = j["rigidBody"];
            RigidBodyComponent b;
            for (const auto& field : kRigidBodyFields) ReadClamped(ctx, bj, "rigid body", field.key, b.*field.field, field.lowest, field.highest);
            const std::string along = bj["lock"].AsString(), about = bj["lockTurn"].AsString();
            const auto has = [](const std::string& s, char axis) { return s.find(axis) != std::string::npos; };
            b.lockX = has(along, 'x'); b.lockY = has(along, 'y'); b.lockZ = has(along, 'z');
            b.lockTurnX = has(about, 'x'); b.lockTurnY = has(about, 'y'); b.lockTurnZ = has(about, 'z');
            b.fast = bj["fast"].AsBool(b.fast);
            e.Add<RigidBodyComponent>(std::move(b));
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
            t.splatTextures = built.splatTextures;
            t.foliage = built.foliage;
            t.mix = built.mix;
            t.mixTexture = built.mixTexture;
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
        void SaveFollower(ComponentSaveContext&, Entity e, Value& o) { o.Set("followPath", PathJson::ToJson(e.Get<PathFollowerComponent>())); }
        void LoadFollower(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["followPath"].IsObject()) e.Add<PathFollowerComponent>(PathJson::FollowerFromJson(ctx, j["followPath"]));
        }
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
        // which path it follows and which Trigger it waits for is about where it is: each linked copy keeps its own
        void ShareFollower(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const PathFollowerComponent* own = toScene.Registry().try_get<PathFollowerComponent>(to);
            const bool had = own != nullptr;
            const Uuid path = had ? own->path : Uuid(), trigger = had ? own->trigger : Uuid();
            const float start = had ? own->start : 0.0f;
            ShareKeepingRuntime<PathFollowerComponent>(fromScene, from, toScene, to);
            if (!had) return;
            PathFollowerComponent& now = toScene.Registry().get<PathFollowerComponent>(to);
            now.path = path;
            now.trigger = trigger;
            now.start = start;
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
            const std::string meshName = r.mesh && !terrainMesh && !waterMesh && !rockMesh ? ctx.bridge.NameMesh(*r.mesh) : std::string();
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
        t->save = SaveTransform; t->load = LoadTransform;

        t = &registry.Register<LightComponent>("Light", "light");
        t->save = SaveLight; t->load = LoadLight;

        t = &registry.Register<ParticleEmitterComponent>("Particle emitter", "particles");
        t->save = SaveParticles; t->load = LoadParticles; t->share = ShareParticles;

        t = &registry.Register<CameraComponent>("Camera", "camera");
        t->save = SaveCamera; t->load = LoadCamera; t->copy = CopyCamera; t->share = ShareCamera;

        t = &registry.Register<SpringArmComponent>("Spring arm", "springArm");
        t->save = SaveSpringArm; t->load = LoadSpringArm; t->copy = CopySpringArm; t->share = ShareKeepingRuntime<SpringArmComponent>;

        t = &registry.Register<EditorFlagsComponent>("Editor flags", "editor", EditorOnly | NotDuplicated);
        t->save = SaveEditorFlags; t->load = LoadEditorFlags;

        // which linked copies are one object (LinkedCopies). Duplicate leaves it behind: a plain copy is an object of its own.
        t = &registry.Register<PrefabComponent>("Prefab", "instance");
        t->save = SavePrefab; t->load = LoadPrefab; t->share = nullptr;          // each linked copy is a copy of its own prefab

        t = &registry.Register<LinkComponent>("Link", "link", NotDuplicated);
        t->save = SaveLink; t->load = LoadLink; t->share = nullptr;

        t = &registry.Register<CharacterControllerComponent>("Character controller", "character");
        t->save = SaveCharacter; t->load = LoadCharacter; t->share = ShareKeepingRuntime<CharacterControllerComponent>;

        t = &registry.Register<RotatorComponent>("Rotator", "rotator");
        t->save = SaveRotator; t->load = LoadRotator;

        t = &registry.Register<ViewRangeComponent>("View range", "viewRange");
        t->save = SaveViewRange; t->load = LoadViewRange;

        t = &registry.Register<MoverComponent>("Mover", "mover");
        t->save = SaveMover; t->load = LoadMover; t->share = ShareMover;

        t = &registry.Register<ColliderComponent>("Collider", "collider");
        t->save = SaveCollider; t->load = LoadCollider;

        t = &registry.Register<RigidBodyComponent>("Rigid body", "rigidBody");
        t->save = SaveRigidBody; t->load = LoadRigidBody; t->share = ShareKeepingRuntime<RigidBodyComponent>;

        t = &registry.Register<TriggerComponent>("Trigger", "trigger");
        t->save = SaveTrigger; t->load = LoadTrigger; t->share = ShareKeepingRuntime<TriggerComponent>;

        t = &registry.Register<SceneDoorComponent>("Scene door", "sceneDoor");
        t->save = SaveSceneDoor; t->load = LoadSceneDoor; t->share = ShareSceneDoor;

        t = &registry.Register<ReflectionProbeComponent>("Reflection probe", "reflectionProbe");
        t->save = SaveReflectionProbe; t->load = LoadReflectionProbe;

        RegisterTag<SkyboxComponent>(registry, "Skybox", "skybox", NotDuplicated);     // there is one sky
        RegisterTag<SkinnedMeshComponent>(registry, "Skinned mesh", "skinned", None);

        t = &registry.Register<TerrainComponent>("Terrain", "terrain");
        t->save = SaveTerrain; t->load = LoadTerrain; t->afterLoad = AfterLoadTerrain;

        t = &registry.Register<CliffsComponent>("Cliffs", "cliffs");
        t->save = SaveCliffs; t->load = LoadCliffs; t->share = ShareKeepingRuntime<CliffsComponent>;

        t = &registry.Register<WaterComponent>("Water", "water");
        t->save = SaveWater; t->load = LoadWater;

        t = &registry.Register<RiverComponent>("River", "river");
        t->save = SaveRiver; t->load = LoadRiver; t->copy = CopyRiver;

        t = &registry.Register<LakeComponent>("Lake", "lake");
        t->save = SaveLake; t->load = LoadLake;

        t = &registry.Register<SeaComponent>("Sea", "sea");
        t->save = SaveSea; t->load = LoadSea;

        t = &registry.Register<WaterRipplesComponent>("Water ripples", "waterRipples");
        t->save = SaveWaterRipples; t->load = LoadWaterRipples; t->share = ShareKeepingRuntime<WaterRipplesComponent>;

        t = &registry.Register<WaterWavesComponent>("Water waves", "waterWaves");
        t->save = SaveWaterWaves; t->load = LoadWaterWaves; t->share = ShareKeepingRuntime<WaterWavesComponent>;

        t = &registry.Register<WaterDisturberComponent>("Water disturber", "waterDisturber");
        t->save = SaveWaterDisturber; t->load = LoadWaterDisturber;

        t = &registry.Register<PathComponent>("Path", "path");
        t->save = SavePath; t->load = LoadPath;

        t = &registry.Register<GroundShapeComponent>("Ground shape", "groundShape");
        t->save = SaveGroundShape; t->load = LoadGroundShape; t->copy = CopyWithoutRecord<GroundShapeComponent>;

        t = &registry.Register<GroundPaintComponent>("Ground paint", "groundPaint");
        t->save = SaveGroundPaint; t->load = LoadGroundPaint; t->copy = CopyWithoutRecord<GroundPaintComponent>;

        t = &registry.Register<PathFollowerComponent>("Follow path", "followPath");
        t->save = SaveFollower; t->load = LoadFollower; t->share = ShareFollower;

        t = &registry.Register<RockComponent>("Rock", "rock");
        t->save = SaveRock; t->load = LoadRock;

        t = &registry.Register<ScatterComponent>("Scatter", "scatter");
        t->save = SaveScatter; t->load = LoadScatter; t->copy = CopyScatter; t->share = ShareKeepingRuntime<ScatterComponent>;

        t = &registry.Register<MeshRendererComponent>("Mesh renderer", "meshRenderer");
        t->save = SaveMeshRenderer; t->load = LoadMeshRenderer; t->copy = CopyMeshRenderer; t->share = ShareMeshRenderer;

        t = &registry.Register<AnimatorComponent>("Animator", "animator");
        t->save = SaveAnimator; t->load = LoadAnimator; t->share = nullptr;      // each linked copy plays on its own

        t = &registry.Register<AnimationStatesComponent>("Animation states", "animationStates");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("animationStates", AnimationStatesJson::Write(e.Get<AnimationStatesComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["animationStates"].IsObject()) e.Add<AnimationStatesComponent>(AnimationStatesJson::Read(ctx, j["animationStates"])); };
        t->share = ShareAnimationStates;

        t = &registry.Register<AnimationEventsComponent>("Animation events", "animationEvents");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("animationEvents", AnimationEventsJson::Write(e.Get<AnimationEventsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["animationEvents"].IsObject()) e.Add<AnimationEventsComponent>(AnimationEventsJson::Read(ctx, j["animationEvents"])); };
        t->share = ShareAnimationEvents;

        t = &registry.Register<RootMotionComponent>("Root motion", "rootMotion");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("rootMotion", RootMotionJson::Write(e.Get<RootMotionComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["rootMotion"].IsObject()) e.Add<RootMotionComponent>(RootMotionJson::Read(ctx, j["rootMotion"])); };
        t->share = ShareKeepingRuntime<RootMotionComponent>;

        t = &registry.Register<InputActionsComponent>("Input actions", "inputActions");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("inputActions", InputActionsJson::Write(e.Get<InputActionsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["inputActions"].IsObject()) e.Add<InputActionsComponent>(InputActionsJson::Read(ctx, j["inputActions"])); };

        t = &registry.Register<SoundComponent>("Sound", "sound");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("sound", SoundJson::Write(e.Get<SoundComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["sound"].IsObject()) e.Add<SoundComponent>(SoundJson::ReadSound(ctx, j["sound"])); };
        t->share = ShareSound<SoundComponent>;

        t = &registry.Register<SoundSpaceComponent>("Sound space", "soundSpace");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("soundSpace", SoundJson::Write(e.Get<SoundSpaceComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["soundSpace"].IsObject()) e.Add<SoundSpaceComponent>(SoundJson::ReadSpace(ctx, j["soundSpace"])); };
        t->share = ShareSound<SoundSpaceComponent>;

        t = &registry.Register<ScreenRectComponent>("Screen rect", "screenRect");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("screenRect", ScreenJson::Write(e.Get<ScreenRectComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["screenRect"].IsObject()) e.Add<ScreenRectComponent>(ScreenJson::ReadRect(ctx, j["screenRect"])); };
        t->share = ShareScreenRect;

        t = &registry.Register<ScreenTextComponent>("Screen text", "screenText");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("screenText", ScreenJson::Write(e.Get<ScreenTextComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["screenText"].IsObject()) e.Add<ScreenTextComponent>(ScreenJson::ReadText(ctx, j["screenText"])); };

        t = &registry.Register<ScreenImageComponent>("Screen image", "screenImage");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("screenImage", ScreenJson::Write(e.Get<ScreenImageComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["screenImage"].IsObject()) e.Add<ScreenImageComponent>(ScreenJson::ReadImage(ctx, j["screenImage"])); };

        t = &registry.Register<ScreenButtonComponent>("Screen button", "screenButton");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("screenButton", ScreenJson::Write(e.Get<ScreenButtonComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["screenButton"].IsObject()) e.Add<ScreenButtonComponent>(ScreenJson::ReadButton(ctx, j["screenButton"])); };
        t->share = ShareScreenButton;

        t = &registry.Register<ScreenMenuComponent>("Screen menu", "screenMenu");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("screenMenu", ScreenJson::Write(e.Get<ScreenMenuComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["screenMenu"].IsObject()) e.Add<ScreenMenuComponent>(ScreenJson::ReadMenu(ctx, j["screenMenu"])); };
        t->share = ShareKeepingRuntime<ScreenMenuComponent>;

        // the last of all: its keys are about values of the ones before
        t = &registry.Register<KeyframesComponent>("Keyframes", "keyframes");
        t->save = SaveKeyframes; t->load = LoadKeyframes; t->copy = CopyKeyframes; t->share = ShareKeyframes;
    }
}
