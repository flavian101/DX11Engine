#include "dxpch.h"
#include "LinkedCopies.h"
#include "ComponentRegistry.h"
#include "ComponentSerialization.h"
#include "Components.h"
#include <algorithm>
#include <unordered_set>

namespace DXEngine
{
    namespace LinkedCopies
    {
        namespace
        {
            // what is one of a kind where it is, or is built from where it is: never linked
            bool Unlinkable(Entity e)
            {
                return e.Has<TerrainComponent>() || e.Has<WaterComponent>() || e.Has<RiverComponent>()
                    || e.Has<LakeComponent>() || e.Has<SeaComponent>() || e.Has<SkyboxComponent>()
                    || e.Has<GroundShapeComponent>() || e.Has<GroundPaintComponent>()
                    || (e.Has<UnloadedComponent>() && e.Get<UnloadedComponent>().Find("terrain"));     // (a terrain whose ground is not there)
            }

            bool Shared(const ComponentType& type)
            {
                using namespace ComponentFlag;
                // the transform, the scene's bookkeeping, and what stays with each entity (its editor marks, its link)
                return type.share && !type.Is(Internal) && !type.Is(Required) && !type.Is(NotDuplicated);
            }

            // What could not be loaded, as the components it stands for would be shared: the parts of those that are, with the exception that a
            // mesh renderer has (shown or not is each copy's own); the others stay as they are.
            void ShareUnloaded(Scene& scene, Entity from, Entity to)
            {
                const UnloadedComponent *source = from.TryGet<UnloadedComponent>(), *own = to.TryGet<UnloadedComponent>();
                if (!source && !own) return;
                const auto shared = [](const std::string& key) { const ComponentType* type = ComponentRegistry::Get().FindByKey(key); return type && Shared(*type); };
                UnloadedComponent result;
                if (own) for (const UnloadedComponent::Part& p : own->parts) if (!shared(p.key)) result.parts.push_back(p);
                if (source)
                    for (const UnloadedComponent::Part& p : source->parts)
                    {
                        if (!shared(p.key)) continue;
                        result.parts.push_back(p);
                        if (p.key != "meshRenderer") continue;
                        const UnloadedComponent::Part* before = own ? own->Find(p.key) : nullptr;
                        const MeshRendererComponent* living = to.TryGet<MeshRendererComponent>();
                        if (!before && !living) continue;
                        const bool visible = living ? living->visible : Json::Parse(before->text).value["visible"].AsBool(true);
                        Json::Value entry = Json::Parse(p.text).value;
                        if (entry["visible"].AsBool(true) == visible) continue;
                        entry.Set("visible", visible);
                        result.parts.back().text = entry.Dump(0);
                    }
                if (result.parts.empty()) to.Remove<UnloadedComponent>();
                else scene.Registry().emplace_or_replace<UnloadedComponent>(to.Id(), std::move(result));
            }
        }

        bool CanLink(Scene& scene, Entity entity)
        {
            if (!entity.IsValid() || entity.GetScene() != &scene) return false;
            std::vector<Entity> pending{ entity };
            while (!pending.empty())
            {
                const Entity e = pending.back();
                pending.pop_back();
                if (Unlinkable(e)) return false;
                for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) pending.push_back(c);
            }
            return true;
        }

        Uuid GroupOf(Entity entity)
        {
            const LinkComponent* link = entity.IsValid() ? entity.TryGet<LinkComponent>() : nullptr;
            return link ? link->group : Uuid();
        }

        std::vector<Entity> Members(Scene& scene, Uuid group)
        {
            std::vector<Entity> members;
            if (group.IsNull()) return members;
            for (auto [id, link] : scene.Registry().view<LinkComponent>().each())
                if (link.group == group) members.push_back(scene.Wrap(id));
            return members;
        }

        std::vector<Entity> Others(Scene& scene, Entity entity)
        {
            std::vector<Entity> others = Members(scene, GroupOf(entity));
            others.erase(std::remove(others.begin(), others.end(), entity), others.end());
            return others;
        }

        void Link(Scene& scene, Entity original, Entity copy)
        {
            if (!original.IsValid() || !copy.IsValid() || original == copy) return;
            Uuid group = GroupOf(original);
            if (group.IsNull())
            {
                group = Uuid::Generate();
                original.Add<LinkComponent>(LinkComponent{ group });
            }
            copy.Add<LinkComponent>(LinkComponent{ group });
            Share(scene, original, copy);
        }

        void Share(Scene& scene, Entity from, Entity to)
        {
            if (!from.IsValid() || !to.IsValid() || from == to) return;
            ShareUnloaded(scene, from, to);
            for (const ComponentType& type : ComponentRegistry::Get().All())
            {
                if (!Shared(type)) continue;
                if (type.has(scene, from.Id()))     type.share(scene, from.Id(), scene, to.Id());
                else if (type.has(scene, to.Id()))  type.remove(scene, to.Id());
            }
        }

        size_t Sync(Scene& scene, Entity source)
        {
            size_t given = 0;
            for (Entity other : Others(scene, source))
            {
                Share(scene, source, other);
                ++given;
            }
            return given;
        }

        size_t SyncFrom(Scene& scene, const std::vector<Entity>& sources)
        {
            std::unordered_set<Uuid> done;
            size_t given = 0;
            for (Entity e : sources)
            {
                const Uuid group = GroupOf(e);
                if (group.IsNull() || e.GetScene() != &scene || !done.insert(group).second) continue;
                given += Sync(scene, e);
            }
            return given;
        }

        bool Unlink(Scene& scene, Entity entity)
        {
            const Uuid group = GroupOf(entity);
            if (group.IsNull()) return false;
            entity.Remove<LinkComponent>();
            // material overrides of its own: what Duplicate gives a copy (its 'copy', from itself to itself)
            if (const ComponentType* renderer = ComponentRegistry::Get().Find<MeshRendererComponent>(); renderer && entity.Has<MeshRendererComponent>())
                renderer->copy(scene, entity.Id(), scene, entity.Id());
            if (entity.Has<UnloadedComponent>()) CopyUnloaded(scene, entity.Id(), scene, entity.Id());

            std::vector<Entity> left = Members(scene, group);
            if (left.size() == 1) left.front().Remove<LinkComponent>();
            return true;
        }
    }
}
