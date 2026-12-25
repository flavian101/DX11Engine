#include "dxpch.h"
#include "scene/prefab/Prefab.h"
#include "resources/material/Material.h"
#include "scene/ComponentSerialization.h"
#include "scene/LinkedCopies.h"
#include "scene/SceneMaterials.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/SceneSnapshot.h"
#include "scene/prefab/PrefabLibrary.h"
#include "scene/rock/RockComponent.h"
#include <algorithm>
#include <set>
#include <unordered_set>

namespace DXEngine::Prefabs
{
    using Json::Value;

    namespace
    {
        const std::string& NameOf(Entity e)
        {
            static const std::string none = "Entity";
            const NameComponent* name = e.TryGet<NameComponent>();
            return name ? name->name : none;
        }

        // The root of the copy an entity is part of; invalid: of none.
        Entity OwnerOf(Scene& scene, Entity e)
        {
            const PrefabComponent* mark = e.TryGet<PrefabComponent>();
            if (!mark || mark->part.IsNull()) return Entity();
            int skip = mark->up;
            for (Entity at = scene.GetParent(e); at.IsValid(); at = scene.GetParent(at))
                if (IsCopy(at) && skip-- == 0) return at;
            return Entity();
        }

        // The highest copy the entity is anywhere below: what the serializer writes as one piece.
        Entity Outermost(Scene& scene, Entity e)
        {
            Entity found;
            for (Entity at = e; at.IsValid(); at = scene.GetParent(at)) if (IsCopy(at)) found = at;
            return found;
        }

        PrefabText::ContentOf Contents(IAssetBridge& bridge)
        {
            return [&bridge](const PrefabNode& root) { return bridge.Prefabs().Get(root.file, bridge); };
        }

        // 'entities' (a subtree in tree order) with each one's owner by its place in the list: writes "up" for where the owners are now.
        void SetUps(Scene& scene, const std::vector<Entity>& entities, const std::vector<int>& owners)
        {
            for (size_t i = 1; i < entities.size(); ++i)
            {
                Entity e = entities[i];
                PrefabComponent* mark = e.TryGet<PrefabComponent>();
                if (!mark || mark->part.IsNull()) continue;
                if (owners[i] < 0) { mark->part = Uuid(); mark->up = 0; if (mark->file.empty()) e.Remove<PrefabComponent>(); continue; }
                mark->up = 0;
                for (Entity at = scene.GetParent(e); at.IsValid() && at != entities[static_cast<size_t>(owners[i])]; at = scene.GetParent(at))
                    if (IsCopy(at)) ++mark->up;
            }
        }

        // The entities are the copy of 'file' whose parts are 'parts' (PrefabText::Extract).
        void MarkAs(Scene& scene, const Collected& all, const std::string& file, const std::vector<Uuid>& parts)
        {
            std::vector<int> owners = PrefabText::Owners(all.nodes);
            for (size_t i = 0; i < all.entities.size(); ++i)
            {
                Entity e = all.entities[i];
                PrefabComponent mark = e.Has<PrefabComponent>() ? e.Get<PrefabComponent>() : PrefabComponent{};
                if (i == 0) { mark.file = file; mark.part = Uuid(); mark.up = 0; mark.missing.clear(); mark.waiting.clear(); }
                else if (owners[i] <= 0) { mark.part = parts[i]; owners[i] = 0; }
                e.Add<PrefabComponent>(std::move(mark));
            }
            SetUps(scene, all.entities, owners);
        }

        // Everything a change to the scene through its text needs: nothing in it may be lost on the way.
        bool Complete(Scene& scene, IAssetBridge& bridge, Outcome& outcome)
        {
            SceneSerializer::SaveResult trial = SceneSerializer::Save(scene, bridge, { .snapshot = true });
            if (trial.warnings.empty()) return true;
            outcome.error = "the scene holds something that cannot be saved: " + trial.warnings.front();
            return false;
        }

        // The entries of the copy that 'inner' (a copy added below it) is in, without what 'inner' is: a place is kept for it.
        std::vector<Value> EntriesAround(Scene& scene, Entity outer, Entity inner, ComponentSaveContext& ctx, IAssetBridge& bridge)
        {
            Collected all = Collect(scene, outer, ctx);
            const Uuid id = scene.GetUuid(inner);
            PrefabNodes nodes;
            std::unordered_set<Uuid> below;
            for (PrefabNode& node : all.nodes)
            {
                if (node.id == id)
                {
                    below.insert(id);
                    PrefabNode place;
                    place.id = id;
                    place.parent = node.parent;
                    nodes.push_back(std::move(place));
                }
                else if (below.count(node.parent)) below.insert(node.id);
                else nodes.push_back(std::move(node));
            }
            std::vector<Value> entries = PrefabText::Compact(nodes, Contents(bridge));
            std::erase_if(entries, [&](const Value& entry) { return entry["id"].AsString() == id.ToString(); });
            return entries;
        }

        // The scene again, with these entities made from the entries.
        Outcome Rebuild(Scene& scene, IAssetBridge& bridge, const EntriesInstead& instead)
        {
            Outcome outcome;
            const SceneSerializer::SaveResult text = SceneSerializer::Save(scene, bridge, { .snapshot = true, .instead = &instead });
            SceneSnapshot::RestoreResult back = SceneSnapshot::RestoreText(text.text, scene, bridge);
            outcome.ok = back.ok;
            outcome.error = std::move(back.error);
            outcome.warnings = std::move(back.warnings);
            return outcome;
        }

        // The scene with 'copy' made from 'entries'.
        Outcome RebuildCopy(Scene& scene, Entity copy, std::vector<Value> entries, IAssetBridge& bridge)
        {
            Outcome outcome;
            ComponentSaveContext ctx(bridge, outcome.warnings);
            EntriesInstead instead;
            const Entity outer = Outermost(scene, copy);
            std::vector<Value> all;
            if (outer != copy) all = EntriesAround(scene, outer, copy, ctx, bridge);
            all.insert(all.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
            instead.of.emplace(outer.Id(), std::move(all));
            return Rebuild(scene, bridge, instead);
        }

        // Update and Revert are about a copy whose file is there, and that is not part of another one.
        std::shared_ptr<const PrefabContent> ContentFor(Scene& scene, Entity copy, IAssetBridge& bridge, std::string& error)
        {
            if (!IsCopy(copy) || copy.GetScene() != &scene) { error = "it is not a copy of a prefab"; return nullptr; }
            if (const Entity owner = OwnerOf(scene, copy); owner.IsValid()) { error = "it is part of '" + NameOf(owner) + "', a copy of another prefab"; return nullptr; }
            const PrefabComponent& mark = copy.Get<PrefabComponent>();
            if (!mark.missing.empty()) { error = "the prefab '" + mark.file + "' could not be read"; return nullptr; }
            return bridge.Prefabs().Get(mark.file, bridge, nullptr, &error);
        }

        // Marks of this scene's editor: a difference that is saved, but not one of the object.
        bool Ignored(const std::string& path)
        {
            const std::string key = path.substr(0, path.find('/'));
            return key == "editor" || key == "link";
        }

    }

    // ---------------------------------------------------------------- asking
    bool IsCopy(Entity entity)
    {
        const PrefabComponent* mark = entity.TryGet<PrefabComponent>();
        return mark && !mark->file.empty();
    }

    Entity CopyOf(Scene& scene, Entity entity)
    {
        Entity copy = entity;
        while (copy.IsValid() && !IsCopy(copy)) copy = scene.GetParent(copy);
        while (copy.IsValid())
        {
            const Entity owner = OwnerOf(scene, copy);
            if (!owner.IsValid()) break;
            copy = owner;
        }
        return copy;
    }

    std::vector<Entity> Copies(Scene& scene, const std::string& file)
    {
        std::vector<Entity> copies;
        for (const auto [id, mark] : scene.Registry().view<PrefabComponent>().each())
            if (!file.empty() && mark.file == file) copies.push_back(scene.Wrap(id));
        return copies;
    }

    bool CanMake(Scene& scene, Entity root, std::string* why)
    {
        std::string reason;
        if (!root.IsValid() || root.GetScene() != &scene) reason = "Nothing is selected";
        else if (!LinkedCopies::CanLink(scene, root)) reason = "A terrain, water and the sky cannot be in a prefab";
        if (why) *why = reason;
        return reason.empty();
    }

    // ---------------------------------------------------------------- text form
    Collected Collect(Scene& scene, Entity root, ComponentSaveContext& ctx)
    {
        const bool byValue = ctx.materialsByValue, snapshot = ctx.snapshot;
        ctx.materialsByValue = true;
        ctx.snapshot = false;
        Collected all;
        std::vector<Entity> pending{ root };
        while (!pending.empty())
        {
            Entity e = pending.back();
            pending.pop_back();
            PrefabNode node;
            node.id = scene.GetUuid(e);
            if (const Entity parent = scene.GetParent(e); parent.IsValid()) node.parent = scene.GetUuid(parent);
            node.name = NameOf(e);
            node.data = SceneSerializer::ComponentsToJson(scene, e, ctx);
            if (const Value* waits = node.data.Find("parent")) { Uuid::Parse(waits->AsString(), node.parent); node.data.Erase("parent"); }      // (KeepUnloaded)
            if (const PrefabComponent* mark = e.TryGet<PrefabComponent>())
            {
                node.file = mark->file;
                node.part = mark->part;
                node.up = mark->up;
                node.missing = mark->missing;
                node.waiting = mark->waiting;
            }
            if (e.Has<UnloadedComponent>() && e.Has<PrefabComponent>())      // which materials are one is said in scenes only (CopyUnloaded)
                for (const UnloadedComponent::Part& part : e.Get<UnloadedComponent>().parts)
                    if (Value* kept = node.data.Find(part.key))
                        if (Value* materials = kept->Find("materials"))
                            for (size_t i = 0; i < materials->Size(); ++i) materials->Element(i)->Erase("same");
            all.entities.push_back(e);
            all.nodes.push_back(std::move(node));
            const std::vector<Entity> children = scene.GetChildren(e);
            pending.insert(pending.end(), children.rbegin(), children.rend());
        }
        ctx.materialsByValue = byValue;
        ctx.snapshot = snapshot;
        return all;
    }

    std::vector<Value> EntriesOf(Scene& scene, Entity copy, ComponentSaveContext& ctx)
    {
        return PrefabText::Compact(Collect(scene, copy, ctx).nodes, Contents(ctx.bridge));
    }

    PrefabNodes Expanded(const Value& entry, IAssetBridge& bridge, std::vector<std::string>& warnings, std::vector<std::string>* missing)
    {
        const std::string file = entry["prefab"]["file"].AsString();
        Uuid id, parent;
        if (!Uuid::Parse(entry["id"].AsString(), id) || id.IsNull()) id = Uuid::Generate();
        Uuid::Parse(entry["parent"].AsString(), parent);

        std::string why;
        if (const auto content = bridge.Prefabs().Get(file, bridge, &warnings, &why, missing))
            return PrefabText::Expand(entry, id, parent, *content, warnings);

        PrefabNode node;
        node.id = id;
        node.parent = parent;
        node.name = entry["name"].IsString() ? entry["name"].AsString() : "Entity";
        for (const std::string& key : entry.Keys())
            if (key != "id" && key != "name" && key != "parent" && key != "prefab" && key != "children") node.data.Set(key, entry[key]);
        node.file = file;
        Value said = entry["prefab"];
        if (!said.Has("of")) said.Set("of", id.ToString());                    // (a duplicate has another id: then it says whose ids are in it)
        if (Value* waiting = said.Find("waiting"))
            for (size_t i = 0; i < waiting->Size(); ++i)
                if (Value& one = *waiting->Element(i); !one.Has("of")) one.Set("of", id.ToString());
        node.missing = said.Dump(0);
        (missing ? *missing : warnings).push_back("'" + node.name + "' is a copy of a prefab and is empty: " + why);
        return { std::move(node) };
    }

    // ---------------------------------------------------------------- doing
    Outcome Make(Scene& scene, Entity root, const std::string& file, IAssetBridge& bridge)
    {
        Outcome outcome;
        if (!CanMake(scene, root, &outcome.error)) return outcome;
        if (std::string there; bridge.ReadProjectFile(file, there)) { outcome.error = "there is a prefab '" + file + "' already"; return outcome; }

        ComponentSaveContext ctx(bridge, outcome.warnings);
        const Collected all = Collect(scene, root, ctx);
        if (!outcome.warnings.empty()) { outcome.error = "it holds something that cannot be saved: " + outcome.warnings.front(); return outcome; }
        for (size_t i = 0; i < all.nodes.size(); ++i)
        {
            if (all.nodes[i].file == file) { outcome.error = "a prefab cannot be inside itself"; return outcome; }
            if (!all.nodes[i].missing.empty()) { outcome.error = "'" + all.nodes[i].name + "' in it is a copy of a prefab that could not be read"; return outcome; }
        }
        const PrefabText::Extracted made = PrefabText::Extract(all.nodes, nullptr, Contents(bridge));
        if (!bridge.Prefabs().Write(file, made.entities, bridge, &outcome.error)) return outcome;
        if (!bridge.Prefabs().Get(file, bridge, &outcome.warnings, &outcome.error)) return outcome;
        MarkAs(scene, all, file, made.parts);
        outcome.ok = true;
        return outcome;
    }

    Entity Place(Scene& scene, const std::string& file, IAssetBridge& bridge, Entity parent, Outcome* outcome)
    {
        Outcome local;
        Outcome& said = outcome ? *outcome : local;
        said = {};
        bridge.Prefabs().TryAgain(file, bridge);
        const auto content = bridge.Prefabs().Get(file, bridge, &said.warnings, &said.error);
        if (!content) return Entity();

        ComponentLoadContext load(bridge, said.warnings);
        // the copies that are there draw with materials made from the same file: this one shares them
        {
            std::vector<std::string> ignored;
            ComponentSaveContext save(bridge, ignored);
            save.materialsByValue = true;
            std::unordered_set<const Material*> seen;
            for (Entity copy : Copies(scene, file))
            {
                std::vector<Entity> pending{ copy };
                while (!pending.empty())
                {
                    Entity e = pending.back();
                    pending.pop_back();
                    if (const MeshRendererComponent* renderer = e.TryGet<MeshRendererComponent>())
                        for (const std::shared_ptr<Material>& m : renderer->materials)
                            if (m && seen.insert(m.get()).second && save.NameMaterial(*m).empty())
                                load.valueMaterials.emplace(SceneSerializer::MaterialValueToJson(*m, save).Dump(0), m);
                    for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c)) pending.push_back(c);
                }
            }
        }

        Value entry = Value::MakeObject();
        entry.Set("name", content->nodes[0].name);
        const PrefabNodes nodes = PrefabText::Expand(entry, Uuid::Generate(), parent.IsValid() ? scene.GetUuid(parent) : Uuid(), *content, said.warnings);
        std::vector<Value> values;
        for (const PrefabNode& node : nodes) values.push_back(PrefabText::ToValue(node));
        std::vector<const Value*> entries;
        for (const Value& v : values) entries.push_back(&v);
        const std::vector<Entity> made = SceneSerializer::AddEntities(scene, entries, load);
        said.ok = !made.empty() && made.front().IsValid();
        return said.ok ? made.front() : Entity();
    }

    Outcome Update(Scene& scene, Entity copy, IAssetBridge& bridge)
    {
        Outcome outcome;
        const auto before = ContentFor(scene, copy, bridge, outcome.error);
        if (!before || !CanMake(scene, copy, &outcome.error) || !Complete(scene, bridge, outcome)) return outcome;
        const std::string file = before->file;
        if (!bridge.Prefabs().IsCurrent(file, bridge))
        {
            outcome.error = "the file '" + file + "' was changed or removed by another program: save the scene and open it again to see it";
            return outcome;
        }

        ComponentSaveContext ctx(bridge, outcome.warnings);
        const Collected all = Collect(scene, copy, ctx);
        for (size_t i = 1; i < all.nodes.size(); ++i)
        {
            const PrefabNode& node = all.nodes[i];
            if (node.file.empty()) continue;
            if (!node.missing.empty()) { outcome.error = "'" + node.name + "' in it is a copy of a prefab that could not be read"; return outcome; }
            // (a copy of a prefab this one is inside of would put it inside itself, too)
            const auto inner = bridge.Prefabs().Get(node.file, bridge);
            const bool inside = node.file == file || (inner && std::any_of(inner->nodes.begin(), inner->nodes.end(), [&](const PrefabNode& n) { return n.file == file; }));
            if (inside) { outcome.error = "a prefab cannot be inside itself"; return outcome; }
        }

        // what the other copies have of their own: compared with the file as it still is
        EntriesInstead instead;
        const Entity outer = Outermost(scene, copy);
        std::vector<Entity> pending;
        for (Entity other : Copies(scene, file))
            if (const Entity top = Outermost(scene, other); top != outer && !instead.of.count(top.Id()))
                instead.of.emplace(top.Id(), EntriesOf(scene, top, ctx));
        if (outer != copy) instead.of.emplace(outer.Id(), EntriesAround(scene, outer, copy, ctx, bridge));

        const std::string version = bridge.Prefabs().Version(file);
        const PrefabText::Extracted made = PrefabText::Extract(all.nodes, before.get(), Contents(bridge));
        if (!bridge.Prefabs().Write(file, made.entities, bridge, &outcome.error)) return outcome;
        if (!bridge.Prefabs().Get(file, bridge, &outcome.warnings, &outcome.error)) return outcome;

        // this copy is what the file says now
        MarkAs(scene, all, file, made.parts);
        std::vector<Value> own = EntriesOf(scene, copy, ctx);
        std::vector<Value>& entries = instead.of[outer.Id()];
        entries.insert(entries.end(), std::make_move_iterator(own.begin()), std::make_move_iterator(own.end()));

        Outcome rebuilt = Rebuild(scene, bridge, instead);
        rebuilt.warnings.insert(rebuilt.warnings.begin(), outcome.warnings.begin(), outcome.warnings.end());
        if (!rebuilt.ok) bridge.Prefabs().GoBack({ { file, version } }, bridge, rebuilt.warnings);
        return rebuilt;
    }

    Outcome Revert(Scene& scene, Entity copy, IAssetBridge& bridge)
    {
        Outcome outcome;
        if (!ContentFor(scene, copy, bridge, outcome.error) || !Complete(scene, bridge, outcome)) return outcome;
        ComponentSaveContext ctx(bridge, outcome.warnings);
        std::vector<Value> entries = EntriesOf(scene, copy, ctx);
        entries.resize(1);                                             // what was added comes after the copy itself
        entries[0].Find("prefab")->Erase("changes");
        entries[0].Find("prefab")->Erase("removed");
        if (const Value waiting = entries[0]["prefab"]["waiting"]; waiting.Size() > 0)       // (which ids its parts had is no change: others may name them)
        {
            Value left = Value::MakeArray();
            for (size_t i = 0; i < waiting.Size(); ++i)
                if (waiting.At(i).Has("ids") && !waiting.At(i).Has("of")) left.Push(Value::MakeObject().Set("ids", waiting.At(i)["ids"]));
            entries[0].Find("prefab")->Erase("waiting");
            if (left.Size() > 0) entries[0].Find("prefab")->Set("waiting", std::move(left));
        }
        return RebuildCopy(scene, copy, std::move(entries), bridge);
    }

    Outcome RenameFiles(Scene& scene, const std::function<std::string(const AssetReferences::Reference&)>& map, IAssetBridge& bridge, std::vector<std::string>* changed,
                        const std::function<bool(const std::string&)>& leave)
    {
        Outcome outcome;
        if (!Complete(scene, bridge, outcome)) return outcome;

        // The copies as their prefab and what is different: a prefab that is found again, or has more than it had, is made into all of its parts.
        std::set<std::string> files;
        EntriesInstead instead;
        ComponentSaveContext ctx(bridge, outcome.warnings);
        for (const auto [id, mark] : scene.Registry().view<PrefabComponent>().each())
        {
            if (mark.file.empty()) continue;
            files.insert(mark.file);
            const Entity outer = Outermost(scene, scene.Wrap(id));
            if (!instead.of.count(outer.Id())) instead.of.emplace(outer.Id(), EntriesOf(scene, outer, ctx));
        }
        // (what only the copies of a prefab name is in neither of the texts below)
        const Value whole = Json::Parse(SceneSerializer::Save(scene, bridge, { .snapshot = true }).text).value;
        std::vector<std::string> written;
        if (!bridge.Prefabs().Rename(files, map, bridge, written, &outcome.error, leave)) return outcome;
        bridge.Prefabs().Refresh(bridge);                        // (they were read without what is there now)

        // (written now: the text says which version each prefab has)
        std::vector<std::string> said;
        for (const std::string& file : files) bridge.Prefabs().Get(file, bridge, &said);
        const SceneSerializer::SaveResult text = SceneSerializer::Save(scene, bridge, { .snapshot = true, .instead = &instead });
        const Value then = Json::Parse(text.text).value;
        Value renamed = AssetReferences::Rewrite(then, map);
        if (Value* materials = renamed.Find("materialFiles"))
        {
            Value stay = Value::MakeArray();
            for (size_t i = 0; i < materials->Size(); ++i)
            {
                const Value& entry = then["materialFiles"].At(i);
                const std::string file = entry["file"].AsString();
                if (leave && leave(file)) stay.Push(entry);                                      // somebody else's material file stays as it is
                else if (materials->At(i)["file"].AsString() == file) stay.Push(materials->At(i));    // (another file instead of it: that one says what it is)
            }
            *materials = std::move(stay);
        }
        // Material files whose text is on the disk only: another one instead (a copy of it), those that could not be read for want of their model,
        // and those only prefabs use.
        std::set<std::string> loaded, others;
        for (size_t i = 0; i < then["materialFiles"].Size(); ++i) loaded.insert(then["materialFiles"].At(i)["file"].AsString());
        for (const Value* text : { &then, &whole })
            AssetReferences::ForEach(*text, [&](const AssetReferences::Reference& r) { if (MaterialLibrary::IsFile(r.file)) others.insert(r.file); });
        for (const std::string& file : others)
        {
            const std::string now = AssetReferences::Rewrite(Value::MakeObject().Set("ref", file), map)["ref"].AsString();
            if (now != file || (!loaded.count(file) && !(leave && leave(file)))) bridge.Materials().Rewrite(now, map, bridge);
        }

        // A rock is its own copy of its file. That is read again where it is another one now, or was missing.
        std::set<std::string> asTheyAre, read;
        for (const auto [id, rock] : scene.Registry().view<RockComponent>().each())
        {
            if (rock.asset.empty()) continue;
            const std::string now = AssetReferences::Rewrite(Value::MakeObject().Set("asset", rock.asset), map)["asset"].AsString();
            (rock.assetMissing || now != rock.asset ? read : asTheyAre).insert(now);
        }
        for (const std::string& file : read) asTheyAre.erase(file);
        SceneSnapshot::RestoreResult back = SceneSnapshot::RestoreText(renamed.Dump(2), scene, bridge, &asTheyAre);
        outcome.ok = back.ok;
        outcome.error = std::move(back.error);
        outcome.warnings = std::move(back.warnings);
        if (changed) *changed = std::move(written);
        return outcome;
    }

    bool Unpack(Scene& scene, Entity copy, std::string* why)
    {
        if (!IsCopy(copy)) return false;
        for (const auto [id, mark] : scene.Registry().view<PrefabComponent>().each())
        {
            if (mark.missing.empty()) continue;
            bool inside = false;                                       // (it may be in a prefab inside this one)
            for (Entity at = scene.Wrap(id); at.IsValid() && !inside; at = OwnerOf(scene, at)) inside = at == copy;
            if (!inside) continue;
            if (why) *why = "the prefab '" + mark.file + "' is missing: find it first, or what this scene changed in it would be lost";
            return false;
        }
        if (!copy.Get<PrefabComponent>().waiting.empty())
        {
            if (why) *why = "a prefab inside it was missing when the scene was opened: use \"Load again\" first, or what this scene changed in it would be lost";
            return false;
        }
        const Entity top = Outermost(scene, copy);
        std::vector<Entity> entities;
        std::vector<Entity> pending{ top };
        while (!pending.empty())
        {
            const Entity e = pending.back();
            pending.pop_back();
            entities.push_back(e);
            const std::vector<Entity> children = scene.GetChildren(e);
            pending.insert(pending.end(), children.rbegin(), children.rend());
        }
        std::vector<int> owners(entities.size(), -1);
        for (size_t i = 1; i < entities.size(); ++i)
        {
            const Entity owner = OwnerOf(scene, entities[i]);
            if (owner == copy || entities[i] == copy) continue;
            const auto at = std::find(entities.begin(), entities.end(), owner);
            if (at != entities.end()) owners[i] = static_cast<int>(at - entities.begin());
        }
        copy.Remove<PrefabComponent>();
        SetUps(scene, entities, owners);
        return true;
    }

    bool CanMove(Scene& scene, Entity entity, Entity parent, std::string* why)
    {
        for (const auto [id, mark] : scene.Registry().view<PrefabComponent>().each())
        {
            if (mark.missing.empty() || mark.part.IsNull()) continue;
            bool goes = false;
            for (Entity at = scene.Wrap(id); at.IsValid() && !goes; at = scene.GetParent(at)) goes = at == entity;
            if (!goes) continue;
            for (Entity owner = OwnerOf(scene, scene.Wrap(id)); owner.IsValid(); owner = OwnerOf(scene, owner))
            {
                bool with = false, stays = false;                      // the copy that knows what is changed in it goes along, or it stays in that
                for (Entity at = owner; at.IsValid() && !with; at = scene.GetParent(at)) with = at == entity;
                for (Entity at = parent; at.IsValid() && !stays; at = scene.GetParent(at)) stays = at == owner;
                if (with || stays || owner.Get<PrefabComponent>().waiting.empty()) continue;
                if (why) *why = "the prefab '" + mark.file + "' in it is missing: find it first, or what this scene changed in it would be lost";
                return false;
            }
        }
        return true;
    }

    void Detach(Scene& scene, Entity root)
    {
        if (!root.IsValid()) return;
        std::vector<Entity> pending{ root };
        std::unordered_set<uint32_t> inside;
        while (!pending.empty())                                       // parents first: an owner is looked at before what it owns
        {
            Entity e = pending.back();
            pending.pop_back();
            inside.insert(entt::to_integral(e.Id()));
            if (PrefabComponent* mark = e.TryGet<PrefabComponent>(); mark && !mark->part.IsNull())
            {
                const Entity owner = OwnerOf(scene, e);
                if (e == root || !owner.IsValid() || !inside.count(entt::to_integral(owner.Id())))
                {
                    mark->part = Uuid();
                    mark->up = 0;
                    if (mark->file.empty()) e.Remove<PrefabComponent>();
                }
            }
            for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c)) pending.push_back(c);
        }
    }

    // ---------------------------------------------------------------- changes
    std::vector<Change> Changes(Scene& scene, Entity copy, IAssetBridge& bridge)
    {
        std::vector<Change> changes;
        std::string error;
        const auto content = ContentFor(scene, copy, bridge, error);
        if (!content) return changes;
        std::vector<std::string> ignored;
        ComponentSaveContext ctx(bridge, ignored);
        const std::vector<Value> entries = EntriesOf(scene, copy, ctx);
        const Value& prefab = entries[0]["prefab"];

        const auto nameOf = [&](Uuid part)
        {
            for (const PrefabNode& node : content->nodes) if (node.id == part) return node.name;
            return std::string("(a part that is missing)");
        };
        for (size_t i = 0; i < prefab["changes"].Size(); ++i)
        {
            const Value& change = prefab["changes"].At(i);
            Change c;
            Uuid::Parse(change["part"].AsString(), c.part);
            c.name = c.part == content->nodes[0].id ? NameOf(copy) : nameOf(c.part);
            const auto add = [&](Change::Kind kind, const std::string& path)
            {
                c.kind = kind;
                c.path = path;
                if (path.empty() || !Ignored(path)) changes.push_back(c);
            };
            if (change.Has("name"))     add(Change::Kind::Renamed, "");
            if (change.Has("parent"))   add(Change::Kind::Moved, "");
            // (where something was added among the parts, or moved there, the order says so and is no change of its own)
            bool among = false;
            for (size_t k = 0; k < change["children"].Size(); ++k)
                for (size_t n = 1; n < entries.size(); ++n) among = among || entries[n]["id"].AsString() == change["children"].At(k).AsString();
            if (change.Has("children") && !among) add(Change::Kind::Order, "");
            for (const std::string& path : change["set"].Keys()) add(Change::Kind::Value, path);
            for (size_t k = 0; k < change["unset"].Size(); ++k) add(Change::Kind::Gone, change["unset"].At(k).AsString());
        }
        // (what is below a removed part, or below something added, goes with it: said once)
        std::unordered_set<std::string> gone, added;
        for (size_t i = 0; i < prefab["removed"].Size(); ++i) gone.insert(prefab["removed"].At(i).AsString());
        for (const PrefabNode& node : content->nodes)
            if (gone.count(node.id.ToString()) && !gone.count(node.parent.ToString())) changes.push_back({ Change::Kind::Removed, node.name, "", node.id });
        for (size_t i = 1; i < entries.size(); ++i) added.insert(entries[i]["id"].AsString());
        for (size_t i = 1; i < entries.size(); ++i)
        {
            if (added.count(entries[i]["parent"].AsString())) continue;
            Change c{ Change::Kind::Added, entries[i]["name"].AsString(), "", Uuid() };
            Uuid::Parse(entries[i]["id"].AsString(), c.part);
            changes.push_back(std::move(c));
        }
        return changes;
    }

    Outcome RevertChange(Scene& scene, Entity copy, const Change& change, IAssetBridge& bridge)
    {
        Outcome outcome;
        const auto content = ContentFor(scene, copy, bridge, outcome.error);
        if (!content || !Complete(scene, bridge, outcome)) return outcome;
        ComponentSaveContext ctx(bridge, outcome.warnings);
        std::vector<Value> entries = EntriesOf(scene, copy, ctx);
        Value& prefab = *entries[0].Find("prefab");

        if (change.kind == Change::Kind::Added)
        {
            std::unordered_set<std::string> dropped{ change.part.ToString() };
            for (bool more = true; more;)
            {
                more = false;
                for (size_t i = 1; i < entries.size(); ++i)
                    if (dropped.count(entries[i]["parent"].AsString()) && dropped.insert(entries[i]["id"].AsString()).second) more = true;
            }
            for (size_t i = entries.size(); i-- > 1;) if (dropped.count(entries[i]["id"].AsString())) entries.erase(entries.begin() + static_cast<ptrdiff_t>(i));
        }
        else if (change.kind == Change::Kind::Removed)
        {
            // the part and what was below it
            std::unordered_set<std::string> back;
            for (const PrefabNode& node : content->nodes)
                if (node.id == change.part || back.count(node.parent.ToString()))
                {
                    back.insert(node.id.ToString());
                    if (node.missing.empty()) continue;
                    for (size_t i = 0; i < prefab["waiting"].Size(); ++i)     // (which of those are its parts is not known now)
                        if (prefab["waiting"].At(i)["removed"].Size() > 0) { outcome.error = "the prefab '" + node.file + "' is missing: find it first"; return outcome; }
                }
            Value left = Value::MakeArray();
            for (size_t i = 0; i < prefab["removed"].Size(); ++i)
                if (!back.count(prefab["removed"].At(i).AsString())) left.Push(prefab["removed"].At(i));
            prefab.Set("removed", std::move(left));
        }
        else
        {
            for (size_t i = 0; i < prefab["changes"].Size(); ++i)
            {
                Value& entry = *prefab.Find("changes")->Element(i);
                if (entry["part"].AsString() != change.part.ToString()) continue;
                if (change.kind == Change::Kind::Renamed) entry.Erase("name");
                if (change.kind == Change::Kind::Moved)   entry.Erase("parent");
                if (change.kind == Change::Kind::Order)   entry.Erase("children");
                if (change.kind == Change::Kind::Value && entry.Has("set")) entry.Find("set")->Erase(change.path);
                if (change.kind == Change::Kind::Gone)
                {
                    Value left = Value::MakeArray();
                    for (size_t k = 0; k < entry["unset"].Size(); ++k)
                        if (entry["unset"].At(k).AsString() != change.path) left.Push(entry["unset"].At(k));
                    entry.Set("unset", std::move(left));
                }
            }
        }
        return RebuildCopy(scene, copy, std::move(entries), bridge);
    }

    std::shared_ptr<Material> OwnMaterial(Scene& scene, Entity entity, const std::shared_ptr<Material>& material)
    {
        const Entity copy = CopyOf(scene, entity);
        if (!material || !copy.IsValid() || !material->GetFile().empty()) return material;       // (a material file is everybody's)
        const auto inside = [&](Entity e)
        {
            for (; e.IsValid(); e = scene.GetParent(e)) if (e == copy) return true;
            return false;
        };
        bool shared = false;
        SceneMaterials::ForEach(scene, [&](Entity e, const std::shared_ptr<Material>& m) { if (!shared && m == material && !inside(e)) shared = true; });
        if (!shared) return material;

        std::shared_ptr<Material> own;
        if (material->IsOverride()) own = MaterialFactory::CreateOverride(material);
        else
        {
            own = std::make_shared<Material>(material->GetName(), material->GetShadingModel());
            own->CopyValuesFrom(*material);
        }
        const std::shared_ptr<Material> old = material;                 // ('material' may be one of the slots written below)
        SceneMaterials::ForEach(scene, [&](Entity e, std::shared_ptr<Material>& m) { if (m == old && inside(e)) m = own; });
        return own;
    }
}
