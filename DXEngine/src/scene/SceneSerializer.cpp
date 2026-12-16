#include "dxpch.h"
#include "SceneSerializer.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/water/TerrainWater.h"
#include "Scene.h"
#include "ParticleSerialization.h"
#include "assets/model/ModelAsset.h"
#include "serialization/Json.h"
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
#include <unordered_map>
#include <unordered_set>
#include <optional>

namespace DXEngine
{
    namespace SceneSerializer
    {
        using Json::Value;

        namespace
        {
            constexpr const char* kFormat = "dxengine.scene";

            // ---------------------------------------------------------------- names of enumerators
            template<class E> struct EnumName { E value; const char* name; };

            template<class E, size_t N>
            const char* NameOf(const EnumName<E> (&table)[N], E value)
            {
                for (const auto& row : table) if (row.value == value) return row.name;
                return table[0].name;
            }
            template<class E, size_t N>
            bool ParseEnum(const EnumName<E> (&table)[N], const std::string& text, E& out)
            {
                for (const auto& row : table) if (text == row.name) { out = row.value; return true; }
                return false;
            }

            const EnumName<LightType> kLightTypes[] = { { LightType::Directional, "directional" }, { LightType::Point, "point" }, { LightType::Spot, "spot" } };
            const EnumName<TerrainSettings::Source> kTerrainSources[] = { { TerrainSettings::Source::Noise, "noise" }, { TerrainSettings::Source::Heightmap, "heightmap" }, { TerrainSettings::Source::Data, "data" } };
            const EnumName<PlaybackMode> kModes[] = { { PlaybackMode::Once, "once" }, { PlaybackMode::Loop, "loop" }, { PlaybackMode::PingPong, "pingpong" } };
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

            // ---------------------------------------------------------------- small JSON helpers
            Value Floats(const float* v, size_t n)
            {
                Value a = Value::MakeArray();
                for (size_t i = 0; i < n; ++i) a.Push(v[i]);
                return a;
            }

            // Reads exactly n finite numbers. False (and 'out' untouched) for anything else: a repaired value is a decision
            // the caller makes, a half-read vector is never handed out.
            bool ReadFloats(const Value& v, float* out, size_t n)
            {
                if (!v.IsArray() || v.Size() != n) return false;
                float tmp[16];
                for (size_t i = 0; i < n; ++i)
                {
                    if (!v.At(i).IsNumber() || !std::isfinite(v.At(i).AsNumber())) return false;
                    tmp[i] = v.At(i).AsFloat();
                }
                for (size_t i = 0; i < n; ++i) out[i] = tmp[i];
                return true;
            }

            bool ReadFloat(const Value& v, float& out)
            {
                if (!v.IsNumber() || !std::isfinite(v.AsNumber())) return false;
                out = v.AsFloat();
                return true;
            }

            // ---- water: each number once, for saving and loading
            template<class T> struct NumberField { const char* key; float T::* field; float lowest, highest; };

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

            const EnumName<CameraProjection> kCameraProjections[] = { { CameraProjection::Perspective, "perspective" }, { CameraProjection::Orthographic, "orthographic" } };

            constexpr const char* kBase64 ="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

            std::string ToBase64(const void* data, size_t bytes)
            {
                const unsigned char* p = static_cast<const unsigned char*>(data);
                std::string out;
                out.reserve((bytes + 2) / 3 * 4);
                for (size_t i = 0; i < bytes; i += 3)
                {
                    const uint32_t three = static_cast<uint32_t>(p[i]) << 16 | (i + 1 < bytes ? static_cast<uint32_t>(p[i + 1]) << 8 : 0u)
                                         | (i + 2 < bytes ? static_cast<uint32_t>(p[i + 2]) : 0u);
                    out += kBase64[three >> 18 & 63];
                    out += kBase64[three >> 12 & 63];
                    out += i + 1 < bytes ? kBase64[three >> 6 & 63] : '=';
                    out += i + 2 < bytes ? kBase64[three & 63] : '=';
                }
                return out;
            }

            // The 4-byte values of a base64 text; empty when it is not one.
            template<class T> std::vector<T> FromBase64(const std::string& text)
            {
                static_assert(sizeof(T) == 4);
                std::vector<unsigned char> bytes;
                bytes.reserve(text.size() / 4 * 3);
                uint32_t held = 0;
                int bits = 0;
                for (const char c : text)
                {
                    if (c == '=') break;
                    const char* at = std::strchr(kBase64, c);
                    if (!at || !c) return {};
                    held = held << 6 | static_cast<uint32_t>(at - kBase64);
                    if ((bits += 6) >= 8) bytes.push_back(static_cast<unsigned char>(held >> (bits -= 8)));
                }
                std::vector<T> out(bytes.size() / 4);
                if (!out.empty()) std::memcpy(out.data(), bytes.data(), out.size() * 4);
                return out;
            }

            std::string Hex(uint64_t v)
            {
                char text[24];
                std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(v));
                return text;
            }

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

            std::string Describe(const std::string& name, Uuid id) { return "'" + name + "' (" + id.ToString() + ")"; }

            // ================================================================ saving
            struct SaveContext
            {
                IAssetBridge& bridge;
                std::vector<std::string>& warnings;
                std::vector<std::shared_ptr<Material>> inlineMaterials;      // written once each, entities point at them
                std::unordered_map<const Material*, int> inlineIndex;
                // Terrain materials derived from a terrain's layers (TerrainLayers::SyncMaterial): their layer colours, tile sizes and
                // layer images are in the terrain's "layers", so they are not written a second time.
                std::unordered_set<const Material*> fromLayers;
            };

            // "alphaTest" is written when it is on, so a scene that never uses cut-outs keeps the text it always had. An override
            // that TURNS IT OFF must say so (explicitAlphaTest): a key that is missing there would keep the parent's true.
            Value RenderStateToJson(const RenderState& s, bool explicitAlphaTest = false)
            {
                Value o = Value::MakeObject();
                o.Set("blend", NameOf(kBlend, s.blend)).Set("cull", NameOf(kCull, s.cull)).Set("depthTest", NameOf(kDepthTest, s.depthTest))
                 .Set("depthWrite", NameOf(kDepthWrite, s.depthWrite)).Set("queue", NameOf(kQueue, s.queue));
                if (s.alphaTest || explicitAlphaTest) o.Set("alphaTest", s.alphaTest);
                return o;
            }

            // A terrain is stored as its SETTINGS: the ground and the mesh are built from them when the scene is loaded. Everything is
            // written, whichever source is in use, so switching source in the editor and back does not lose the other one's numbers.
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
            Value TerrainLayersToJson(const std::vector<TerrainLayer>& layers, SaveContext& ctx, const std::string& who)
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
                        if (name.empty()) ctx.warnings.push_back("the " + std::string(key) + " image of terrain layer '" + l.name + "' of " + who + " has no file and was not saved");
                        else o.Set(key, name);
                    };
                    image("albedo", l.albedo, TerrainAlbedoSlot(static_cast<uint32_t>(i)));
                    image("normal", l.normal, TerrainNormalSlot(static_cast<uint32_t>(i)));
                    if (l.rule != TerrainLayerRule{}) o.Set("rule", RuleToJson(l.rule));
                    list.Push(std::move(o));
                }
                return list;
            }

            // A terrain's foliage: { "types": [ { "name": "Pine", "shape": "pine", "model": "...", "rule": { ... } } ] }. The rocks and plants
            // themselves are the terrain's data (its .terrain file).
            Value FoliageToJson(const FoliageComponent& foliage)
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
                    types.Push(std::move(o));
                }
                Value o = Value::MakeObject();
                o.Set("types", std::move(types));
                return o;
            }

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
                {
                    // 64 bits do not fit a JSON number (a double keeps 53): the id is written as hex text
                    char id[32];
                    std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(s.dataId));
                    o.Set("dataId", std::string(id)).Set("revision", static_cast<double>(s.revision));
                }
                if (s.chunkCells != TerrainSettings{}.chunkCells) o.Set("chunkCells", static_cast<double>(s.chunkCells));
                return o;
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

                for (const MaterialFieldInfo& field : MaterialFields::All())
                {
                    if (!MaterialFields::Differs(field, base.GetProperties(), m.GetProperties())) continue;
                    float values[4] = {};
                    MaterialFields::Read(field, m.GetProperties(), values);
                    if (field.count == 1) o.Set(field.name, values[0]);
                    else                  o.Set(field.name, Floats(values, field.count));
                }
                if (m.GetRenderState() != base.GetRenderState()) o.Set("state", RenderStateToJson(m.GetRenderState(), true));

                Value textures = Value::MakeObject();
                const auto& mine = m.GetTextures();
                const auto& theirs = base.GetTextures();
                for (const SlotInfo& info : MaterialSlots::All())
                {
                    if (!info.saved) continue;                // made by the engine (a terrain's paint weights), not a file of the project
                    const size_t i = static_cast<size_t>(info.slot);
                    const RHI::ITexture* a = i < mine.size() ? mine[i].get() : nullptr;
                    const RHI::ITexture* b = i < theirs.size() ? theirs[i].get() : nullptr;
                    if (a == b) continue;
                    if (!a) { textures.Set(info.name, Value()); continue; }          // taken away: null
                    const std::string name = ctx.bridge.NameTexture(*a, info.slot);
                    if (name.empty())
                        ctx.warnings.push_back("the " + std::string(info.name) + " texture of material '" + m.GetName() + "' (" + owner + ") has no file and was not saved");
                    else
                        textures.Set(info.name, name);
                }
                if (textures.Size() > 0) o.Set("textures", textures);
                return o;
            }

            Value MaterialToJson(const Material& m, SaveContext& ctx, const std::string& owner)
            {
                if (m.IsOverride())
                {
                    const std::string parentName = ctx.bridge.NameMaterial(*m.GetParent());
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
                    if (i >= bound.size() || !bound[i]) continue;
                    const std::string name = ctx.bridge.NameTexture(*bound[i], info.slot);
                    if (name.empty())
                        ctx.warnings.push_back("the " + std::string(info.name) + " texture of material '" + m.GetName() + "' (" + owner + ") has no file and was not saved");
                    else
                        textures.Set(info.name, name);
                }
                if (textures.Size() > 0) o.Set("textures", textures);
                return o;
            }

            // The index of the material in the scene's material table (a material used twice is written once).
            int InlineIndex(const std::shared_ptr<Material>& m, SaveContext& ctx)
            {
                const auto it = ctx.inlineIndex.find(m.get());
                if (it != ctx.inlineIndex.end()) return it->second;
                const int index = static_cast<int>(ctx.inlineMaterials.size());
                ctx.inlineMaterials.push_back(m);
                ctx.inlineIndex.emplace(m.get(), index);
                return index;
            }

            void WriteEntity(Scene& scene, Entity e, SaveContext& ctx, Value& entities)
            {
                const NameComponent* nameComponent = e.TryGet<NameComponent>();
                const std::string name = nameComponent ? nameComponent->name : "Entity";
                const Uuid id = scene.GetUuid(e);
                const std::string who = Describe(name, id);

                Value o = Value::MakeObject();
                o.Set("id", id.ToString()).Set("name", name);
                if (Entity parent = scene.GetParent(e); parent.IsValid() && !scene.GetUuid(parent).IsNull())
                    o.Set("parent", scene.GetUuid(parent).ToString());

                if (const TransformComponent* t = e.TryGet<TransformComponent>())
                {
                    Value tj = Value::MakeObject();
                    tj.Set("position", Floats(&t->position.x, 3)).Set("rotation", Floats(&t->rotation.x, 4)).Set("scale", Floats(&t->scale.x, 3));
                    o.Set("transform", tj);
                }

                if (const LightComponent* l = e.TryGet<LightComponent>())
                {
                    Value lj = Value::MakeObject();
                    lj.Set("type", NameOf(kLightTypes, l->type)).Set("color", Floats(&l->color.x, 3)).Set("intensity", l->intensity).Set("range", l->range)
                      .Set("innerCone", l->innerConeDegrees).Set("outerCone", l->outerConeDegrees).Set("castsShadows", l->castsShadows);
                    o.Set("light", lj);
                }

                if (const ParticleEmitterComponent* p = e.TryGet<ParticleEmitterComponent>())
                    o.Set("particles", ParticleSerialization::ToJson(*p));

                // ---- a camera and the built-in gameplay (their runtime state is never saved)
                if (const CameraComponent* c = e.TryGet<CameraComponent>())
                {
                    Value cj = Value::MakeObject();
                    cj.Set("fov", c->fieldOfView).Set("near", c->nearPlane).Set("far", c->farPlane).Set("primary", c->primary);
                    const CameraComponent defaults;               // the newer settings only when they are not the default: older files stay as they were
                    if (c->priority != defaults.priority) cj.Set("priority", c->priority);
                    if (c->projection != defaults.projection) cj.Set("projection", NameOf(kCameraProjections, c->projection));
                    if (c->orthoSize != defaults.orthoSize) cj.Set("orthoSize", c->orthoSize);
                    if (c->blendSeconds != defaults.blendSeconds) cj.Set("blend", c->blendSeconds);
                    o.Set("camera", std::move(cj));
                }
                if (const SpringArmComponent* a = e.TryGet<SpringArmComponent>())
                {
                    Value aj = Value::MakeObject();
                    for (const auto& field : kSpringArmFields) aj.Set(field.key, a->*field.field);
                    aj.Set("offset", Floats(&a->offset.x, 3)).Set("collide", a->collide);
                    o.Set("springArm", std::move(aj));
                }
                if (const EditorFlagsComponent* flags = e.TryGet<EditorFlagsComponent>(); flags && (flags->locked || flags->hiddenInEditor))
                {
                    Value fj = Value::MakeObject();          // "editor": { "locked": true, "hidden": true }, only the ones that are on
                    if (flags->locked) fj.Set("locked", true);
                    if (flags->hiddenInEditor) fj.Set("hidden", true);
                    o.Set("editor", std::move(fj));
                }
                if (const CharacterControllerComponent* c = e.TryGet<CharacterControllerComponent>())
                {
                    Value cj = Value::MakeObject();
                    for (const auto& field : kCharacterFields) cj.Set(field.key, c->*field.field);
                    o.Set("character", std::move(cj));
                }
                if (const RotatorComponent* r = e.TryGet<RotatorComponent>())
                {
                    Value rj = Value::MakeObject();
                    rj.Set("axis", Floats(&r->axis.x, 3)).Set("degreesPerSecond", r->degreesPerSecond).Set("localAxis", r->localAxis);
                    o.Set("rotator", std::move(rj));
                }
                if (const MoverComponent* m = e.TryGet<MoverComponent>())
                {
                    Value mj = Value::MakeObject();
                    mj.Set("offset", Floats(&m->offset.x, 3)).Set("duration", m->duration).Set("pingPong", m->pingPong).Set("smooth", m->smooth);
                    o.Set("mover", std::move(mj));
                }

                if (e.Has<SkyboxComponent>())    o.Set("skybox", true);
                if (e.Has<SkinnedMeshComponent>()) o.Set("skinned", true);

                // the terrain's settings; its mesh is not named (it is built from them), see "terrainMesh" below
                const TerrainComponent* terrain = e.TryGet<TerrainComponent>();
                if (terrain)
                {
                    Value t = TerrainToJson(terrain->settings);
                    if (!terrain->layers.empty()) t.Set("layers", TerrainLayersToJson(terrain->layers, ctx, who));
                    if (terrain->paintFromRules) t.Set("paintFromRules", true);
                    if (!terrain->biome.empty()) t.Set("biome", terrain->biome);
                    o.Set("terrain", std::move(t));
                }
                if (const FoliageComponent* foliage = terrain ? e.TryGet<FoliageComponent>() : nullptr) o.Set("foliage", FoliageToJson(*foliage));

                // a body of water: its look and its shape; the mesh and materials are built from them and the ground
                const WaterComponent* water = e.TryGet<WaterComponent>();
                if (water)
                {
                    Value w = Value::MakeObject();
                    w.Set("deep", Floats(&water->deepColor.x, 3)).Set("shallow", Floats(&water->shallowColor.x, 3));
                    for (const auto& field : kWaterFields) w.Set(field.key, water->*field.field);
                    o.Set("water", std::move(w));
                }
                if (const RiverComponent* river = e.TryGet<RiverComponent>()) o.Set("river", RiverToJson(*river));
                if (const LakeComponent* lake = e.TryGet<LakeComponent>()) { Value l = Value::MakeObject(); l.Set("reach", lake->reach); o.Set("lake", std::move(l)); }
                if (const SeaComponent* sea = e.TryGet<SeaComponent>()) { Value s = Value::MakeObject(); s.Set("reach", sea->reach); o.Set("sea", std::move(s)); }

                if (const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>())
                {
                    const bool terrainMesh = terrain && !r->mesh;           // a terrain's renderer has no mesh: its chunks are drawn
                    const bool waterMesh = water != nullptr;                // built from the "water" above
                    const std::string meshName = r->mesh && !terrainMesh && !waterMesh ? ctx.bridge.NameMesh(*r->mesh) : std::string();
                    if (meshName.empty() && !terrainMesh && !waterMesh)
                        ctx.warnings.push_back(std::string(r->mesh ? "the mesh of " : "the mesh renderer of ") + who + (r->mesh ? " has no name a file can use" : " has no mesh") + ": it was not saved");
                    else
                    {
                        Value rj = Value::MakeObject();
                        if (terrainMesh)    rj.Set("terrainMesh", true);     // the mesh the terrain above builds, not one with a name
                        else if (waterMesh) rj.Set("waterMesh", true);    // (and its materials are generated)
                        else                rj.Set("mesh", meshName);
                        if (terrainMesh && !terrain->layers.empty() && !r->materials.empty() && r->materials[0]
                            && r->materials[0]->GetShadingModel() == ShadingModel::Terrain)
                            ctx.fromLayers.insert(r->materials[0].get());
                        Value materials = Value::MakeArray();
                        for (const auto& m : r->materials)
                        {
                            if (waterMesh) break;
                            if (!m) { materials.Push(Value()); continue; }          // "the mesh's own material"
                            const std::string ref = ctx.bridge.NameMaterial(*m);
                            Value entry = Value::MakeObject();
                            if (!ref.empty()) entry.Set("ref", ref);
                            else              entry.Set("material", InlineIndex(m, ctx));
                            materials.Push(entry);
                        }
                        rj.Set("materials", materials);
                        rj.Set("visible", r->visible).Set("castsShadows", r->castsShadows).Set("receivesShadows", r->receivesShadows);
                        if (r->lodBias != 0) rj.Set("lodBias", r->lodBias);          // only when set: files without it read the same
                        o.Set("meshRenderer", rj);
                    }
                }

                if (const AnimatorComponent* a = e.TryGet<AnimatorComponent>())
                {
                    const std::string model = a->skeleton ? ctx.bridge.NameModelOfSkeleton(*a->skeleton) : std::string();
                    if (model.empty())
                        ctx.warnings.push_back("the animator of " + who + " belongs to no model a file can name: it was not saved");
                    else
                    {
                        Value aj = Value::MakeObject();
                        aj.Set("model", model).Set("clip", a->clip).Set("speed", a->speed).Set("mode", NameOf(kModes, a->mode))
                          .Set("playing", a->playing).Set("time", a->time);
                        if (a->blendTime != AnimatorComponent().blendTime) aj.Set("blendTime", a->blendTime);
                        o.Set("animator", aj);
                    }
                }

                entities.Push(o);

                // children in their order, so loading appends them in the same order
                for (Entity c = scene.FirstChild(e); c.IsValid(); )
                {
                    const Entity next = scene.NextSibling(c);
                    WriteEntity(scene, c, ctx, entities);
                    c = next;
                }
            }

            // ================================================================ loading
            struct LoadContext
            {
                IAssetBridge& bridge;
                std::vector<std::string>& warnings;
                std::vector<std::shared_ptr<Material>> materials;                    // the scene's inline material table
                std::unordered_map<std::string, std::shared_ptr<Mesh>> meshes;       // by name: shared entities stay shared
                std::unordered_map<std::string, std::shared_ptr<Material>> namedMaterials;
                std::unordered_map<std::string, std::shared_ptr<ModelAsset>> models;
                std::unordered_map<std::string, bool> triedMeshes, triedMaterials, triedModels;

                template<class T, class F>
                std::shared_ptr<T> Cached(std::unordered_map<std::string, std::shared_ptr<T>>& cache, std::unordered_map<std::string, bool>& tried,
                                          const std::string& name, F&& resolve)
                {
                    if (tried.count(name)) return cache.count(name) ? cache[name] : nullptr;   // a failure is not retried (or reported) again
                    tried[name] = true;
                    std::shared_ptr<T> r = resolve(name);
                    if (r) cache[name] = r;
                    return r;
                }
            };

            // A value that is missing keeps the default; one that is out of range is repaired (TerrainSettings::Sanitize) with a warning.
            TerrainSettings TerrainFromJson(const Value& j, LoadContext& ctx, const std::string& who)
            {
                TerrainSettings s;
                if (j.Has("source") && !ParseEnum(kTerrainSources, j["source"].AsString(), s.source))
                    ctx.warnings.push_back(who + ": unknown terrain source '" + j["source"].AsString() + "', used noise");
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
                if (s.Sanitize()) ctx.warnings.push_back(who + ": some terrain settings were out of range and were repaired");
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
            void TerrainRulesFromJson(const Value& list, TerrainLayerRules& rules, LoadContext& ctx, const std::string& who)
            {
                for (size_t i = 0; i < list.Size(); ++i)
                {
                    const Value& j = list.At(i);
                    const int layer = j["layer"].AsInt(-1);
                    if (layer < 0 || layer >= static_cast<int>(rules.size()))
                    {
                        ctx.warnings.push_back(who + ": a terrain layer rule names no layer, it was dropped");
                        continue;
                    }
                    rules[static_cast<size_t>(layer)] = RuleFromJson(j);
                }
            }

            std::vector<TerrainLayer> TerrainLayersFromJson(const Value& list, LoadContext& ctx, const std::string& who)
            {
                std::vector<TerrainLayer> layers;
                for (size_t i = 0; i < list.Size(); ++i)
                {
                    if (layers.size() == TerrainLayers::kMaxLayers) { ctx.warnings.push_back(who + ": the terrain has more texture layers than the " + std::to_string(TerrainLayers::kMaxLayers) + " it can draw, the rest were dropped"); break; }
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
                        if (!texture) ctx.warnings.push_back(who + ": the " + key + " image '" + j[key].AsString() + "' of terrain layer '" + l.name + "' could not be loaded");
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

            std::vector<FoliageType> FoliageTypesFromJson(const Value& list, LoadContext& ctx, const std::string& who)
            {
                std::vector<FoliageType> types;
                for (size_t i = 0; i < list.Size(); ++i)
                {
                    if (types.size() == FoliageTypes::kMaxTypes) { ctx.warnings.push_back(who + ": more foliage types than a terrain can have, the rest were dropped"); break; }
                    const Value& j = list.At(i);
                    const std::string shape = j["shape"].AsString();
                    if (!shape.empty() && !FoliageTypes::IsShape(shape)) ctx.warnings.push_back(who + ": the foliage shape '" + shape + "' is not one, a bush is drawn");
                    FoliageType t = FoliageTypes::Builtin(shape);        // the shape's own rule is what a missing key keeps
                    if (j["name"].IsString()) t.name = j["name"].AsString();
                    t.model = j["model"].AsString();
                    ReadFoliageRule(j["rule"], t.rule);
                    types.push_back(std::move(t));
                }
                FoliageTypes::Sanitize(types);
                return types;
            }

            // The older form, before foliage types were open: the four built-in kinds, and a list of { "kind": k, ... } for the ones whose rule
            // (or model) somebody changed. They become the four built-in types, in the same order, so the rocks and plants keep their type.
            std::vector<FoliageType> OlderFoliageTypes(const Value& list, LoadContext& ctx, const std::string& who)
            {
                std::vector<FoliageType> types = FoliageTypes::Builtins();
                for (size_t i = 0; i < list.Size(); ++i)
                {
                    const Value& j = list.At(i);
                    const int kind = j["kind"].AsInt(-1);
                    if (kind < 0 || kind >= static_cast<int>(types.size()))
                    {
                        ctx.warnings.push_back(who + ": a foliage rule names no kind, it was dropped");
                        continue;
                    }
                    FoliageType& t = types[static_cast<size_t>(kind)];
                    ReadFoliageRule(j, t.rule);
                    t.model = j["model"].AsString();
                }
                return types;
            }

            // Each type's own model, loaded through the bridge (one that cannot be is drawn as its shape, and said so).
            void LoadFoliageModels(FoliageComponent& foliage, LoadContext& ctx, const std::string& who)
            {
                foliage.runtime.models.assign(foliage.types.size(), nullptr);
                for (size_t i = 0; i < foliage.types.size(); ++i)
                {
                    const std::string& path = foliage.types[i].model;
                    if (path.empty()) continue;
                    if (const std::shared_ptr<ModelAsset> asset = ctx.bridge.ResolveModel(path))
                        foliage.runtime.models[i] = FoliageModelFrom(*asset, foliage.types[i].shape);
                    if (!foliage.runtime.models[i]) ctx.warnings.push_back(who + ": the model '" + path + "' could not be scattered, the built-in one is used");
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
            }

            // A material of the file's table is either written in full or an OVERRIDE of a model's material: { "ref": ..., + only what
            // differs } (see OverrideToJson). An override starts as a copy of the material it names, so a key that is not in the
            // file keeps following that material; only the keys that are there are applied. nullptr = its parent could not be
            // loaded (the entity then falls back to the mesh's own material, which is what it did before it had an override).
            std::shared_ptr<Material> MaterialFromJson(const Value& j, LoadContext& ctx, size_t index)
            {
                std::shared_ptr<Material> parent;
                if (j.Has("ref"))
                {
                    const std::string ref = j["ref"].AsString();
                    parent = ctx.Cached(ctx.namedMaterials, ctx.triedMaterials, ref, [&](const std::string& n) { return ctx.bridge.ResolveMaterial(n); });
                    if (!parent)
                    {
                        ctx.warnings.push_back("material #" + std::to_string(index) + ": the material '" + ref + "' it changes could not be loaded, the mesh's own is used");
                        return nullptr;
                    }
                }

                const std::string name = j["name"].IsString() ? j["name"].AsString() : (parent ? parent->GetName() : "Material");
                const std::string owner = "'" + name + "' (#" + std::to_string(index) + ")";

                ShadingModel model = ShadingModel::Lit;
                if (!parent && j.Has("shading") && !ShadingModels::Parse(j["shading"].AsString(), model))      // an override keeps the shading model of its parent
                {
                    ctx.warnings.push_back("material " + owner + ": unknown shading model '" + j["shading"].AsString() + "', used Lit");
                    model = ShadingModel::Lit;
                }
                std::shared_ptr<Material> m = parent ? MaterialFactory::CreateOverride(parent) : std::make_shared<Material>(name, model);
                if (parent) m->SetName(name);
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
                vec("dataChannels", &p.dataChannels.x, 4);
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
                if (want("textureScale"))  m->SetTextureScale(p.textureScale);
                if (want("textureOffset")) m->SetTextureOffset(p.textureOffset);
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
                    if (!texture) ctx.warnings.push_back("material " + owner + ": the " + key + " texture '" + textures[key].AsString() + "' could not be loaded");
                    else m->SetTexture(slot, texture);
                }
                return m;
            }

            void ApplyEntity(Scene& scene, Entity e, const Value& j, const std::unordered_map<Uuid, Entity>& byId, LoadContext& ctx)
            {
                const std::string who = Describe(scene.Registry().get<NameComponent>(e.Id()).name, scene.GetUuid(e));

                // ---- parent (it may be listed later in a hand-edited file: every entity exists by now)
                if (j.Has("parent"))
                {
                    Uuid pid;
                    if (!Uuid::Parse(j["parent"].AsString(), pid)) ctx.warnings.push_back(who + ": the parent id is not valid, it is a root");
                    else
                    {
                        const auto it = byId.find(pid);
                        if (it == byId.end()) ctx.warnings.push_back(who + ": its parent " + pid.ToString() + " is not in the file, it is a root");
                        else if (!scene.SetParent(e, it->second)) ctx.warnings.push_back(who + ": its parent would make a cycle, it is a root");
                    }
                }

                // ---- transform
                if (j.Has("transform"))
                {
                    TransformComponent& t = e.Get<TransformComponent>();
                    const Value& tj = j["transform"];
                    if (tj.Has("position") && !ReadFloats(tj["position"], &t.position.x, 3)) ctx.warnings.push_back(who + ": position is not 3 numbers, kept the default");
                    if (tj.Has("scale") && !ReadFloats(tj["scale"], &t.scale.x, 3)) ctx.warnings.push_back(who + ": scale is not 3 numbers, kept the default");
                    if (tj.Has("rotation"))
                    {
                        float q[4];
                        if (!ReadFloats(tj["rotation"], q, 4)) ctx.warnings.push_back(who + ": rotation is not 4 numbers, kept the default");
                        else
                        {
                            const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
                            if (len < 1e-6f) ctx.warnings.push_back(who + ": rotation is a zero quaternion, kept the default");
                            else if (std::fabs(len - 1.0f) <= 1e-4f) t.rotation = { q[0], q[1], q[2], q[3] };      // already unit: stored bit for bit
                            else t.rotation = { q[0] / len, q[1] / len, q[2] / len, q[3] / len };                  // a hand-written one: made unit
                        }
                    }
                }

                // ---- light
                if (j["light"].IsObject())
                {
                    const Value& lj = j["light"];
                    LightComponent l;
                    if (lj.Has("type") && !ParseEnum(kLightTypes, lj["type"].AsString(), l.type)) ctx.warnings.push_back(who + ": unknown light type '" + lj["type"].AsString() + "', used point");
                    if (lj.Has("color") && !ReadFloats(lj["color"], &l.color.x, 3)) ctx.warnings.push_back(who + ": light color is not 3 numbers, kept the default");
                    const auto num = [&](const char* key, float& dst) { if (lj.Has(key) && !ReadFloat(lj[key], dst)) ctx.warnings.push_back(who + ": light '" + key + "' is not a number, kept the default"); };
                    num("intensity", l.intensity); num("range", l.range); num("innerCone", l.innerConeDegrees); num("outerCone", l.outerConeDegrees);
                    l.castsShadows = lj["castsShadows"].AsBool(l.castsShadows);
                    e.Add<LightComponent>(l);
                }

                // ---- particle emitter
                if (j["particles"].IsObject())
                {
                    ParticleEmitterComponent emitter;
                    ParticleSerialization::FromJson(j["particles"], emitter, ctx.warnings, who);
                    e.Add<ParticleEmitterComponent>(std::move(emitter));
                }

                // ---- camera and gameplay: a value that is not a number, or out of range, keeps the default / is clamped, with a warning
                const auto number = [&](const Value& from, const char* what, const char* key, float& dst, float lowest, float highest)
                {
                    if (!from.Has(key)) return;
                    float v = dst;
                    if (!ReadFloat(from[key], v)) { ctx.warnings.push_back(who + ": " + what + " '" + key + "' is not a number, kept the default"); return; }
                    const float clamped = std::clamp(v, lowest, highest);
                    if (clamped != v) ctx.warnings.push_back(who + ": " + what + " '" + key + "' is out of range, clamped");
                    dst = clamped;
                };
                if (j["camera"].IsObject())
                {
                    const Value& cj = j["camera"];
                    CameraComponent c;
                    number(cj, "camera", "fov", c.fieldOfView, 1.0f, 170.0f);
                    number(cj, "camera", "near", c.nearPlane, 0.001f, 1000.0f);
                    number(cj, "camera", "far", c.farPlane, 0.01f, 1.0e7f);
                    if (c.farPlane <= c.nearPlane)
                    {
                        ctx.warnings.push_back(who + ": the camera's far plane is not beyond its near plane, moved out");
                        c.farPlane = c.nearPlane * 1000.0f;
                    }
                    c.primary = cj["primary"].AsBool(c.primary);
                    if (cj.Has("priority"))
                    {
                        float p = 0.0f;
                        if (ReadFloat(cj["priority"], p)) c.priority = static_cast<int>(std::clamp(p, -1000000.0f, 1000000.0f));
                        else ctx.warnings.push_back(who + ": camera 'priority' is not a number, kept the default");
                    }
                    if (cj.Has("projection") && !ParseEnum(kCameraProjections, cj["projection"].AsString(), c.projection))
                        ctx.warnings.push_back(who + ": unknown camera projection '" + cj["projection"].AsString() + "', used perspective");
                    number(cj, "camera", "orthoSize", c.orthoSize, 0.01f, 1.0e6f);
                    number(cj, "camera", "blend", c.blendSeconds, 0.0f, 60.0f);
                    e.Add<CameraComponent>(c);
                }
                if (j["springArm"].IsObject())
                {
                    const Value& aj = j["springArm"];
                    SpringArmComponent a;
                    for (const auto& field : kSpringArmFields) number(aj, "spring arm", field.key, a.*field.field, field.lowest, field.highest);
                    if (aj.Has("offset") && !ReadFloats(aj["offset"], &a.offset.x, 3)) ctx.warnings.push_back(who + ": spring arm offset is not 3 numbers, kept the default");
                    a.collide = aj["collide"].AsBool(a.collide);
                    e.Add<SpringArmComponent>(a);
                }
                if (j["editor"].IsObject())
                {
                    EditorFlagsComponent flags;
                    flags.locked = j["editor"]["locked"].AsBool(false);
                    flags.hiddenInEditor = j["editor"]["hidden"].AsBool(false);
                    if (flags.locked || flags.hiddenInEditor) e.Add<EditorFlagsComponent>(flags);
                }
                if (j["character"].IsObject())
                {
                    CharacterControllerComponent c;
                    for (const auto& field : kCharacterFields) number(j["character"], "character", field.key, c.*field.field, field.lowest, field.highest);
                    e.Add<CharacterControllerComponent>(c);
                }
                if (j["rotator"].IsObject())
                {
                    const Value& rj = j["rotator"];
                    RotatorComponent r;
                    if (rj.Has("axis") && !ReadFloats(rj["axis"], &r.axis.x, 3)) ctx.warnings.push_back(who + ": rotator axis is not 3 numbers, kept the default");
                    number(rj, "rotator", "degreesPerSecond", r.degreesPerSecond, -36000.0f, 36000.0f);
                    r.localAxis = rj["localAxis"].AsBool(r.localAxis);
                    e.Add<RotatorComponent>(r);
                }
                if (j["mover"].IsObject())
                {
                    const Value& mj = j["mover"];
                    MoverComponent m;
                    if (mj.Has("offset") && !ReadFloats(mj["offset"], &m.offset.x, 3)) ctx.warnings.push_back(who + ": mover offset is not 3 numbers, kept the default");
                    number(mj, "mover", "duration", m.duration, 0.0f, 3600.0f);
                    m.pingPong = mj["pingPong"].AsBool(m.pingPong);
                    m.smooth = mj["smooth"].AsBool(m.smooth);
                    e.Add<MoverComponent>(m);
                }

                if (j["skybox"].AsBool())  e.Add<SkyboxComponent>();
                if (j["skinned"].AsBool()) e.Add<SkinnedMeshComponent>();

                // ---- terrain: the settings are in the file, the ground and its mesh are built now
                bool terrainBuilt = false;
                const bool layersInFile = j["terrain"]["layers"].IsArray();
                TerrainLayerRules olderRules{};                              // (a file from before layers were data: see the mesh renderer)
                if (j["terrain"].IsObject())
                {
                    TerrainComponent t;
                    t.settings = TerrainFromJson(j["terrain"], ctx, who);
                    if (layersInFile) t.layers = TerrainLayersFromJson(j["terrain"]["layers"], ctx, who);
                    else TerrainRulesFromJson(j["terrain"]["rules"], olderRules, ctx, who);
                    t.paintFromRules = j["terrain"]["paintFromRules"].AsBool();
                    t.biome = j["terrain"]["biome"].AsString();
                    const TerrainBuild built = ctx.bridge.BuildTerrain(t.settings);
                    if (!built.ok())
                        ctx.warnings.push_back(who + ": the terrain could not be built (" + (built.error.empty() ? std::string("unknown reason") : built.error) + "), it has no terrain");
                    else
                    {
                        t.heightfield = built.heightfield;
                        t.chunks = built.chunks;
                        t.splat = built.splat;
                        t.splatTextures = built.splatTextures;
                        t.foliage = built.foliage;
                        terrainBuilt = true;
                        const bool plants = t.foliage && !t.foliage->Empty();
                        e.Add<TerrainComponent>(std::move(t));

                        // ---- its foliage: the types (the rocks and plants came with the ground). A file from before types were open
                        // had the four built-in kinds on every terrain: one with plants, or with a kind's rule changed, gets them as types.
                        std::optional<FoliageComponent> foliage;
                        if (j["foliage"].IsObject())
                            foliage.emplace().types = FoliageTypesFromJson(j["foliage"]["types"], ctx, who);
                        else if (plants || j["terrain"]["foliage"].Size() > 0)
                            foliage.emplace().types = OlderFoliageTypes(j["terrain"]["foliage"], ctx, who);
                        if (foliage)
                        {
                            LoadFoliageModels(*foliage, ctx, who);
                            e.Add<FoliageComponent>(std::move(*foliage));
                        }
                    }
                }

                // ---- water
                if (j["water"].IsObject())
                {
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
                if (j["river"].IsObject()) e.Add<RiverComponent>(RiverFromJson(j["river"]));
                if (j["lake"].IsObject()) e.Add<LakeComponent>(LakeComponent{ std::clamp(j["lake"]["reach"].AsFloat(LakeComponent{}.reach), 0.0f, 100000.0f) });
                else if (j["lake"].AsBool()) e.Add<LakeComponent>(LakeComponent{ 0.0f });     // "lake": true, before it had a reach: no limit
                if (j["sea"].IsObject()) e.Add<SeaComponent>(SeaComponent{ std::clamp(j["sea"]["reach"].AsFloat(), 0.0f, 100000.0f) });

                // ---- mesh renderer
                if (j["meshRenderer"].IsObject())
                {
                    const Value& rj = j["meshRenderer"];
                    const bool drawsTerrain = rj["terrainMesh"].AsBool();
                    const bool drawsWater = rj["waterMesh"].AsBool() && j["water"].IsObject();
                    const std::string meshName = rj["mesh"].AsString();
                    std::shared_ptr<Mesh> mesh = drawsTerrain || drawsWater ? nullptr      // (water's is built by WaterBodies)
                              : ctx.Cached(ctx.meshes, ctx.triedMeshes, meshName, [&](const std::string& n) { return ctx.bridge.ResolveMesh(n); });
                    if (drawsTerrain && !terrainBuilt) ctx.warnings.push_back(who + ": the terrain it draws is not there, it has no mesh renderer");
                    else if (!drawsTerrain && !drawsWater && !mesh) ctx.warnings.push_back(who + ": the mesh '" + meshName + "' could not be loaded, it has no mesh renderer");
                    else
                    {
                        MeshRendererComponent r;
                        r.mesh = mesh;
                        const Value& materials = rj["materials"];
                        for (size_t i = 0; i < materials.Size(); ++i)
                        {
                            const Value& entry = materials.At(i);
                            std::shared_ptr<Material> m;
                            if (entry.IsObject() && entry.Has("ref"))
                            {
                                const std::string ref = entry["ref"].AsString();
                                m = ctx.Cached(ctx.namedMaterials, ctx.triedMaterials, ref, [&](const std::string& n) { return ctx.bridge.ResolveMaterial(n); });
                                if (!m) ctx.warnings.push_back(who + ": the material '" + ref + "' could not be loaded, the mesh's own is used");
                            }
                            else if (entry.IsObject() && entry.Has("material"))
                            {
                                const int index = entry["material"].AsInt(-1);
                                if (index >= 0 && static_cast<size_t>(index) < ctx.materials.size()) m = ctx.materials[static_cast<size_t>(index)];
                                else ctx.warnings.push_back(who + ": material #" + std::to_string(index) + " is not in the file, the mesh's own is used");
                            }
                            r.materials.push_back(m);                         // null = the mesh's own material
                        }
                        r.visible = rj["visible"].AsBool(true);
                        r.castsShadows = rj["castsShadows"].AsBool(true);
                        r.receivesShadows = rj["receivesShadows"].AsBool(true);
                        r.lodBias = std::clamp(rj["lodBias"].AsInt(0), -8, 8);
                        e.Add<MeshRendererComponent>(std::move(r));
                    }
                }

                // ---- a terrain's texture layers and the material derived from them. A file from before layers were data kept them in the
                // material (colours, tile sizes, images) and a list of rules: they are read from there, and saved as layers from now on.
                if (terrainBuilt)
                {
                    TerrainComponent& t = e.Get<TerrainComponent>();
                    const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
                    Material* look = r && !r->materials.empty() && r->materials[0] && r->materials[0]->GetShadingModel() == ShadingModel::Terrain
                                   ? r->materials[0].get() : nullptr;
                    if (!layersInFile)
                    {
                        if (look) t.layers = TerrainLayers::FromMaterial(*look, olderRules, t.biome);
                        else if (TerrainRules::Any(olderRules)) { TerrainLayers::Grow(t.layers, 1); TerrainLayers::SetRules(t.layers, olderRules); }
                    }
                    if (look && !t.layers.empty()) TerrainLayers::SyncMaterial(t.layers, *look);
                }

                // ---- animator
                if (j["animator"].IsObject())
                {
                    const Value& aj = j["animator"];
                    const std::string modelName = aj["model"].AsString();
                    auto model = ctx.Cached(ctx.models, ctx.triedModels, modelName, [&](const std::string& n) { return ctx.bridge.ResolveModel(n); });
                    if (!model || !model->skeleton) ctx.warnings.push_back(who + ": the model '" + modelName + "' could not be loaded (or has no skeleton), it has no animator");
                    else
                    {
                        AnimatorComponent a;
                        a.skeleton = model->skeleton;
                        a.clips = model->clips;
                        a.clip = aj["clip"].AsInt(0);
                        const auto num = [&](const char* key, float& dst) { if (aj.Has(key) && !ReadFloat(aj[key], dst)) ctx.warnings.push_back(who + ": animator '" + key + "' is not a number, kept the default"); };
                        num("speed", a.speed); num("time", a.time); num("blendTime", a.blendTime);
                        a.blendTime = std::clamp(a.blendTime, 0.0f, 10.0f);
                        if (aj.Has("mode") && !ParseEnum(kModes, aj["mode"].AsString(), a.mode)) ctx.warnings.push_back(who + ": unknown playback mode '" + aj["mode"].AsString() + "', used loop");
                        a.playing = aj["playing"].AsBool(true);
                        e.Add<AnimatorComponent>(std::move(a));
                    }
                }
            }
        }

        // ==================================================================== public
        namespace
        {
        // ---------------------------------------------------------------- the environment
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
        }

        SaveResult Save(Scene& scene, IAssetBridge& bridge)
        {
            SaveResult result;
            SaveContext ctx{ bridge, result.warnings, {}, {} };

            // The roots in their order (the hierarchy's), each followed by its subtree. Loading creates entities in file order and
            // a new entity goes last, so a saved-then-loaded scene has the same order and saves the same text again.
            Value entities = Value::MakeArray();
            for (Entity root = scene.FirstRoot(); root.IsValid(); root = scene.NextRoot(root))
                WriteEntity(scene, root, ctx, entities);

            Value materials = Value::MakeArray();
            for (size_t i = 0; i < ctx.inlineMaterials.size(); ++i)      // (the table can grow while earlier ones are written: textures only)
                materials.Push(MaterialToJson(*ctx.inlineMaterials[i], ctx, "#" + std::to_string(i)));

            Value doc = Value::MakeObject();
            doc.Set("format", kFormat).Set("version", kVersion);
            if (materials.Size() > 0) doc.Set("materials", materials);
            doc.Set("entities", entities);
            const Value environment = EnvironmentToJson(scene.GetEnvironment());
            if (environment.Size() > 0) doc.Set("environment", environment);
            result.text = doc.Dump(2);
            return result;
        }

        LoadResult Load(const std::string& text, Scene& into, IAssetBridge& bridge)
        {
            LoadResult result;
            const Json::ParseResult parsed = Json::Parse(text);
            if (!parsed.ok) { result.error = "not a valid scene file: " + parsed.error; return result; }

            const Value& root = parsed.value;
            if (!root.IsObject() || root["format"].AsString() != kFormat) { result.error = "not a DXEngine scene file (the 'format' key is missing or different)"; return result; }
            const int version = root["version"].AsInt(0);
            if (version < 1) { result.error = "the scene file has no valid version"; return result; }
            if (version > kVersion) { result.error = "the scene file is version " + std::to_string(version) + ", this build reads up to version " + std::to_string(kVersion) + ": update the engine"; return result; }
            if (!root["entities"].IsArray()) { result.error = "the scene file has no 'entities' list"; return result; }

            LoadContext ctx{ bridge, result.warnings, {}, {}, {}, {}, {}, {}, {} };

            const Value& materials = root["materials"];
            for (size_t i = 0; i < materials.Size(); ++i)
            {
                if (!materials.At(i).IsObject()) { result.warnings.push_back("material #" + std::to_string(i) + " is not an object, replaced by a default one"); ctx.materials.push_back(std::make_shared<Material>()); continue; }
                ctx.materials.push_back(MaterialFromJson(materials.At(i), ctx, i));
            }

            Scene fresh;                                   // built on the side: a failure half way leaves the caller's scene alone
            const Value& entities = root["entities"];
            std::vector<Entity> created(entities.Size());
            std::unordered_map<Uuid, Entity> byId;

            // pass 1: every entity exists, so a parent listed after its child can still be found
            for (size_t i = 0; i < entities.Size(); ++i)
            {
                const Value& j = entities.At(i);
                if (!j.IsObject()) { result.warnings.push_back("entity #" + std::to_string(i) + " is not an object, skipped"); continue; }
                const std::string name = j["name"].IsString() ? j["name"].AsString() : "Entity";
                Uuid id;
                const bool hasId = Uuid::Parse(j["id"].AsString(), id) && !id.IsNull();
                Entity e = hasId ? fresh.CreateEntityWithUuid(name, id) : Entity();
                if (!e.IsValid())
                {
                    result.warnings.push_back(hasId ? "entity '" + name + "' repeats the id " + id.ToString() + ", it got a new one"
                                                    : "entity '" + name + "' has no valid id, it got a new one");
                    e = fresh.CreateEntity(name);
                }
                else byId.emplace(id, e);
                created[i] = e;
            }

            // pass 2: parents, transforms, components
            for (size_t i = 0; i < entities.Size(); ++i)
                if (created[i].IsValid())
                    ApplyEntity(fresh, created[i], entities.At(i), byId, ctx);

            // a file without an environment has the default one: loading a scene replaces the whole picture, not just the entities
            fresh.SetEnvironment(root.Has("environment") ? EnvironmentFromJson(root["environment"], result.warnings) : SceneEnvironment());

            result.entities = fresh.EntityCount();
            into = std::move(fresh);
            result.ok = true;
            return result;
        }
    }
}
