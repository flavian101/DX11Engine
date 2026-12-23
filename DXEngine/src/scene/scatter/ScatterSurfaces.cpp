#include "dxpch.h"
#include "ScatterSurfaces.h"
#include "ScatterComponent.h"
#include "scene/Components.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace DXEngine::ScatterSurfaces
{
    namespace
    {
        bool Names(const ScatterComponent& s, Uuid surface) { return std::find(s.surfaces.begin(), s.surfaces.end(), surface) != s.surfaces.end(); }

        // One of the named ones is it, or above it.
        bool Covers(Scene& scene, const ScatterComponent& s, Entity e)
        {
            for (; e.IsValid(); e = scene.GetParent(e)) if (Names(s, scene.GetUuid(e))) return true;
            return false;
        }

        // What a Scatter keeps for 'from', kept for 'to' as well.
        void CopyKept(ScatterComponent& s, Uuid from, Uuid to)
        {
            for (size_t i = 0, count = s.planted.size(); i < count; ++i)
                if (s.planted[i].surface == from && !s.PlantedOf(s.planted[i].item, to))
                {
                    ScatterPlanted copy = s.planted[i];
                    copy.surface = to;
                    s.planted.push_back(std::move(copy));
                }
            for (size_t i = 0, count = s.masks.size(); i < count && s.masks.size() < ScatterComponent::kMaxMasks; ++i)
                if (s.masks[i].surface == from)
                {
                    ScatterMask copy = s.masks[i];
                    copy.surface = to;
                    s.masks.push_back(std::move(copy));
                }
            for (size_t i = 0, count = s.edits.size(); i < count && s.edits.size() < ScatterComponent::kMaxEdits; ++i)
            {
                // (one that was carried off to another surface, or came from another, stands once: it stays the original's)
                if (s.edits[i].surface != from || (!s.edits[i].removed && s.edits[i].on != from)) continue;
                ScatterEdit copy = s.edits[i];
                copy.surface = copy.on = to;
                copy.number = s.nextEdit++;
                if (copy.added) copy.id = copy.number;
                s.edits.push_back(std::move(copy));
            }
        }
    }

    void Copied(Scene& scene, const std::vector<std::pair<Entity, Entity>>& pairs)
    {
        std::unordered_map<Uuid, Uuid> copyOf;
        std::unordered_set<Uuid> originals, copies;
        std::vector<std::pair<Uuid, Uuid>> terrains;
        for (const auto& [from, to] : pairs)
        {
            const Uuid a = scene.GetUuid(from), b = scene.GetUuid(to);
            copyOf.emplace(a, b);
            originals.insert(a);
            copies.insert(b);
            if (to.Has<TerrainComponent>()) terrains.push_back({ a, b });
        }
        const auto swap = [&](Uuid& id) { if (const auto it = copyOf.find(id); it != copyOf.end()) id = it->second; };
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
        {
            const Uuid self = scene.GetUuid(scene.Wrap(id));
            if (copies.contains(self))
            {
                for (Uuid& surface : s.surfaces) swap(surface);
                for (ScatterPlanted& p : s.planted) swap(p.surface);
                for (ScatterMask& m : s.masks) swap(m.surface);
                for (ScatterEdit& e : s.edits) { swap(e.surface); swap(e.on); }
            }
            else if (!originals.contains(self))          // (one that was copied along: its copy covers the copies)
                for (const auto& [from, to] : terrains)
                {
                    if (Covers(scene, s, scene.FindByUuid(from)) && !Covers(scene, s, scene.FindByUuid(to))) s.surfaces.push_back(to);
                    CopyKept(s, from, to);
                }
        }
    }

    void AddBeside(Scene& scene, Entity beside, Entity made)
    {
        if (!beside.IsValid() || !made.IsValid()) return;
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
            if (Covers(scene, s, beside) && !Covers(scene, s, made)) s.surfaces.push_back(scene.GetUuid(made));
    }

    bool Forget(Scene& scene, const std::vector<Entity>& entities)
    {
        std::unordered_set<Uuid> gone;
        for (Entity e : entities) if (e.IsValid()) gone.insert(scene.GetUuid(e));
        size_t dropped = 0;
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
        {
            if (gone.contains(scene.GetUuid(scene.Wrap(id)))) continue;
            dropped += std::erase_if(s.surfaces, [&](Uuid u) { return gone.contains(u); });
            dropped += std::erase_if(s.planted, [&](const ScatterPlanted& p) { return gone.contains(p.surface); });
            dropped += std::erase_if(s.masks, [&](const ScatterMask& m) { return gone.contains(m.surface); });
            // (one that was carried off to a surface that stays goes on standing there)
            for (ScatterEdit& e : s.edits)
                if (!e.removed && !e.on.IsNull() && !gone.contains(e.on) && gone.contains(e.surface)) { e.surface = e.on; e.added = true; e.id = e.number; ++dropped; }
            dropped += std::erase_if(s.edits, [&](const ScatterEdit& e) { return gone.contains(e.surface); });
        }
        return dropped > 0;
    }

    void LayersMoved(Scene& scene, Entity terrain, const std::vector<TerrainLayer>& was, const std::vector<int>& newIndex)
    {
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
        {
            if (!Covers(scene, s, terrain)) continue;
            // whether another terrain it covers has the layer where it was
            const auto elsewhere = [&](size_t layer)
            {
                for (auto [other, t] : scene.Registry().view<TerrainComponent>().each())
                    if (other != terrain.Id() && layer < t.layers.size() && t.layers[layer].name == was[layer].name && t.layers[layer].albedo == was[layer].albedo
                        && Covers(scene, s, scene.Wrap(other))) return true;
                return false;
            };
            for (ScatterItem& item : s.items)
                for (ScatterRule& rule : item.rules)
                {
                    if (!rule.type) continue;
                    for (const ScatterRuleField& field : rule.type->fields)
                    {
                        if (field.kind != ScatterRuleField::Kind::Layer) continue;
                        const size_t layer = static_cast<size_t>(std::max(rule.Get(field.key), 0.0f));
                        if (layer >= newIndex.size() || layer >= was.size() || newIndex[layer] == static_cast<int>(layer) || elsewhere(layer)) continue;
                        if (newIndex[layer] < 0) rule.on = false;
                        else rule.Set(field.key, static_cast<float>(newIndex[layer]));
                    }
                }
        }
    }
}
