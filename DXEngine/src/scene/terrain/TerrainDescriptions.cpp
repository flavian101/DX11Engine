#include "dxpch.h"
#include "TerrainDescriptions.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/TerrainRules.h"
#include <algorithm>
#include <cstdlib>

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const EnumName<TerrainSettings::Source> kTerrainSources[] = { { TerrainSettings::Source::Noise, "noise" }, { TerrainSettings::Source::Heightmap, "heightmap" }, { TerrainSettings::Source::Data, "data" } };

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
    }

    void DescribeTerrain(ComponentRegistry& registry)
    {
        ComponentType* t = &registry.Register<TerrainComponent>("Terrain", "terrain");
        t->save = SaveTerrain; t->load = LoadTerrain; t->afterLoad = AfterLoadTerrain;

        DescribeCliffs(registry);
    }
}
