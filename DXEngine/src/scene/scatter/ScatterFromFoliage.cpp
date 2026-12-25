#include "dxpch.h"
#include "ScatterFromFoliage.h"
#include "ScatterGenerator.h"
#include "ScatterJson.h"
#include "core/Log.h"
#include "scene/Components.h"
#include "scene/ComponentSerialization.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/terrain/TerrainStitch.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace DXEngine::ScatterFromFoliage
{
    using namespace DirectX;
    using Json::Value;

    namespace
    {
        std::vector<FoliageType> TypesFromJson(const Value& list, ComponentLoadContext& ctx)
        {
            std::vector<FoliageType> types;
            for (size_t i = 0; i < list.Size(); ++i)
            {
                if (types.size() == FoliageTypes::kMaxTypes) { ctx.Warn(ctx.who + ": more foliage types than a terrain can have, the rest were dropped"); break; }
                const Value& j = list.At(i);
                if (!j["asset"].IsString()) { types.push_back(FoliageAsset::TypeFromJson(ctx, j)); continue; }
                types.push_back(FoliageAsset::Resolve(ctx, j["asset"].AsString(), j["name"].AsString()));
                types.back().materials = SceneJson::OwnOverrides(types.back().materials);      // (no longer the file's: edited apart from it)
            }
            FoliageTypes::Sanitize(types);
            return types;
        }

        // The oldest form: the four built-in kinds, and a list of { "kind": k, ... } for the ones whose rule (or model) somebody changed.
        std::vector<FoliageType> OldestTypes(const Value& list, ComponentLoadContext& ctx)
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
                FoliageAsset::ReadRule(j, types[static_cast<size_t>(kind)].rule);
                types[static_cast<size_t>(kind)].model = j["model"].AsString();
            }
            return types;
        }

        // Everything the file says about a terrain's types, as one text: two terrains with the same one have the same types.
        std::string TextOf(const Value& j, const Value& materials)
        {
            const Value& types = j["foliage"].IsObject() ? j["foliage"]["types"] : j["terrain"]["foliage"];
            std::string text = types.Dump(0);
            for (size_t i = 0; i < types.Size(); ++i)
                for (size_t m = 0; m < types.At(i)["materials"].Size(); ++m)
                {
                    const Value& entry = types.At(i)["materials"].At(m);        // (each terrain has overrides of its own that say the same)
                    if (!entry.Has("material")) continue;
                    const bool byValue = entry["material"].IsObject();          // (KeepUnloaded: it waited for a file)
                    const int index = byValue ? -1 : entry["material"].AsInt(-1);
                    const std::string named = entry.Dump(0);
                    for (size_t at = text.find(named); at != std::string::npos; at = text.find(named, at)) text.erase(at, named.size());
                    text += "\n" + (index >= 0 && static_cast<size_t>(index) < materials.Size() ? materials.At(static_cast<size_t>(index)).Dump(0) : byValue ? entry["material"].Dump(0) : named);
                }
            return text;
        }

        struct Older
        {
            Entity terrain;
            std::string text;                            // of its types, and of how they are changed for this terrain
            std::vector<FoliageType> types;
            bool castsShadows = true, visible = true;
        };
    }

    ScatterItem ItemOf(const FoliageType& type, const XMFLOAT4X4& world, float density)
    {
        const FoliageRule& r = type.rule;
        XMFLOAT4X4 rigid;
        XMFLOAT3X3 stretch;
        ScatterGenerator::Split(world, rigid, stretch);
        const float across = std::max(std::sqrt(std::fabs(stretch._11 * stretch._33)), 1e-4f);

        ScatterItem item;
        item.name = type.name;
        item.variants[0].shape = type.shape;
        item.variants[0].model = type.model;
        item.variants[0].materials = type.materials;
        item.on = ScatterItem::On::Terrain;
        item.spacing = r.spacing * across;
        item.density = density;
        item.minScale = r.minScale * across;
        item.maxScale = r.maxScale * across;
        item.lean = r.lean;
        item.viewDistance = r.viewDistance;
        item.castsShadows = r.castsShadows;
        item.rules.push_back(ScatterRule::Make("slope", { { "most", r.maxSlope }, { "fade", 0.0f } }));
        if (r.useMinHeight || r.useMaxHeight)
        {
            const auto height = [&](float own) { return world._42 + own * stretch._22; };
            item.rules.push_back(ScatterRule::Make("height", { { "useLowest", r.useMinHeight ? 1.0f : 0.0f }, { "lowest", height(r.minHeight) },
                { "useHighest", r.useMaxHeight ? 1.0f : 0.0f }, { "highest", height(r.maxHeight) }, { "fade", 0.0f } }));
        }
        if (r.layer >= 0) item.rules.push_back(ScatterRule::Make("layer", { { "layer", static_cast<float>(r.layer) }, { "least", 0.5f } }));
        if (!r.underWater) item.rules.push_back(ScatterRule::Make("water"));
        return item;
    }

    bool FilesAreThere(ComponentLoadContext& ctx, const Value& terrain)
    {
        const Value& types = terrain["foliage"]["types"];
        bool all = true;
        for (size_t i = 0; i < types.Size(); ++i)
        {
            const std::string asset = types.At(i)["asset"].AsString();
            if (std::string text; asset.empty() || ctx.bridge.ReadProjectFile(asset, text)) continue;
            ctx.Missing(ctx.who + ": the foliage asset '" + asset + "' is not there: the plants on this terrain are kept, and not shown until it is");
            all = false;
        }
        return all;
    }

    size_t Convert(ComponentLoadContext& ctx, Scene& scene, const Value& materials, const std::vector<std::pair<Entity, const Value*>>& terrains)
    {
        std::vector<Older> all;
        for (auto [e, json] : terrains)
        {
            const TerrainComponent* t = e.TryGet<TerrainComponent>();
            if (!t || !t->heightfield) continue;
            const Value& j = *json;
            const bool plants = t->foliage && !t->foliage->Empty(), open = j["foliage"].IsObject();
            if (!plants && !(open ? j["foliage"]["types"].Size() : j["terrain"]["foliage"].Size())) continue;
            ctx.who = "'" + e.Get<NameComponent>().name + "'";
            Older o;
            o.terrain = e;
            o.types = open ? TypesFromJson(j["foliage"]["types"], ctx) : OldestTypes(j["terrain"]["foliage"], ctx);
            // the four a terrain got by itself, never used: nothing to keep
            if (o.types.empty() || (!plants && o.types == FoliageTypes::Builtins())) continue;
            if (const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>()) { o.castsShadows = r->castsShadows; o.visible = r->visible; }
            o.text = TextOf(j, materials) + (o.castsShadows ? "" : " no shadows") + (o.visible ? "" : " not drawn");
            all.push_back(std::move(o));
        }
        if (all.empty()) return 0;
        TransformSystem::Update(scene);                      // (which terrains are joined, and where their heights are)

        size_t planted = 0;
        std::vector<bool> done(all.size(), false);
        for (size_t first = 0; first < all.size(); ++first)
        {
            if (done[first]) continue;
            Older& lead = all[first];
            const std::string name = lead.terrain.Get<NameComponent>().name;
            const XMFLOAT4X4 world = lead.terrain.Get<TransformComponent>().world;
            const std::vector<Entity> joined = TerrainStitch::Connected(scene, lead.terrain);
            std::vector<Older*> together;
            for (size_t i = first; i < all.size(); ++i)
            {
                const XMFLOAT4X4& other = all[i].terrain.Get<TransformComponent>().world;
                const bool level = std::fabs(other._42 - world._42) < 1e-4f && std::fabs(other._22 - world._22) < 1e-4f && std::fabs(other._11 - world._11) < 1e-4f;
                if (i != first && (done[i] || all[i].text != lead.text || !level || std::find(joined.begin(), joined.end(), all[i].terrain) == joined.end())) continue;
                together.push_back(&all[i]);
                done[i] = true;
            }

            ScatterComponent s;
            std::vector<uint32_t> ids;                       // the item each type became
            for (const FoliageType& type : lead.types)
            {
                ScatterItem item = ItemOf(type, world, 0.0f);
                item.castsShadows &= lead.castsShadows;
                item.enabled = lead.visible;
                const ScatterItem* added = s.AddItem(std::move(item));
                ids.push_back(added ? added->id : 0);
            }
            size_t lost = 0;
            for (Older* o : together)
            {
                const TerrainComponent& t = o->terrain.Get<TerrainComponent>();
                const Uuid surface = scene.GetUuid(o->terrain);
                s.surfaces.push_back(surface);
                if (!t.foliage) continue;
                for (const uint32_t id : ids) if (id) s.PlantedOf(id, surface, true);
                for (const auto& [key, tile] : t.foliage->GetTiles())
                    for (const FoliageInstance& i : *tile)
                    {
                        if (i.type >= ids.size() || !ids[i.type]) continue;                       // (it was not drawn either)
                        if (s.PlantedOf(ids[i.type], surface)->Add({ i.x, i.z, i.yaw, i.scale })) ++planted; else ++lost;
                    }
            }
            if (lost) ctx.Warn("'" + name + "': " + std::to_string(lost) + " of its rocks and plants had no valid place, they were left out");
            s.Sanitize();
            ctx.who = "the foliage of '" + name + "'";
            ScatterJson::LoadModels(ctx, s);

            // (always the same id for the same terrain: whoever loads the scene gets the same one)
            const uint64_t id = ScatterGenerator::MixIds(scene.GetUuid(lead.terrain).value, 0x53636174746572ull);
            const std::string called = all.size() == together.size() ? "Foliage" : "Foliage (" + name + ")";
            Entity made = scene.CreateEntityWithUuid(called, Uuid{ id });
            if (!made.IsValid()) made = scene.CreateEntity(called);
            made.Add<ScatterComponent>(std::move(s));
        }
        Log::Info("Scatter", "the foliage of " + std::to_string(all.size()) + " terrain(s) became a Scatter: " + std::to_string(planted) + " rocks and plants, each where it was");
        return planted;
    }
}
