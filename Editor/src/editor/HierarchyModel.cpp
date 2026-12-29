#include "dxpch.h"
#include "HierarchyModel.h"
#include "physics/ColliderComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneDoorComponent.h"
#include "ui/ScreenComponents.h"
#include "audio/SoundComponents.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/EditorFlags.h"
#include <algorithm>
#include <cctype>
#include <sstream>

namespace DXEngine
{
    bool ContainsNoCase(const std::string& text, const std::string& needle)
    {
        if (needle.empty()) return true;
        auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
        auto it = std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                              [&](char a, char b) { return lower(static_cast<unsigned char>(a)) == lower(static_cast<unsigned char>(b)); });
        return it != text.end();
    }

    // ---------------------------------------------------------------- the search box
    const std::vector<const char*>& HierarchyTypes()
    {
        static const std::vector<const char*> types = { "mesh", "collision", "light", "camera", "terrain", "water", "particles", "animator", "player", "trigger", "door", "path", "probe", "screen", "sound", "empty", "sky" };
        return types;
    }

    bool IsCollisionShape(Entity e)
    {
        const MeshRendererComponent* mesh = e.TryGet<MeshRendererComponent>();
        if (mesh && mesh->visible) return false;
        if (mesh && e.Has<ColliderComponent>()) return true;
        Scene* scene = e.GetScene();
        if (!scene) return false;
        if (mesh) { const Entity above = scene->GetParent(e); return above.IsValid() && above.Has<ColliderComponent>(); }
        if (!e.Has<ColliderComponent>()) return false;
        const Entity part = scene->FirstChild(e);                // in pieces: they are below it
        const MeshRendererComponent* first = part.IsValid() ? part.TryGet<MeshRendererComponent>() : nullptr;
        return first && !first->visible;
    }

    std::string PathAbove(Scene& scene, Entity e)
    {
        std::string path;
        for (Entity p = scene.GetParent(e); p.IsValid(); p = scene.GetParent(p))
        {
            const NameComponent* name = p.TryGet<NameComponent>();
            path = (name ? name->name : std::string("?")) + (path.empty() ? "" : " / ") + path;
        }
        return path;
    }

    bool IsOfType(Entity e, const std::string& type)
    {
        const bool water = e.Has<WaterComponent>() || e.Has<RiverComponent>() || e.Has<LakeComponent>() || e.Has<SeaComponent>();
        if (type == "light" || type == "lights")       return e.Has<LightComponent>();
        if (type == "camera" || type == "cameras")     return e.Has<CameraComponent>();
        if (type == "terrain")                         return e.Has<TerrainComponent>();
        if (type == "water")                           return water;
        if (type == "particles" || type == "emitter" || type == "fx") return e.Has<ParticleEmitterComponent>();
        if (type == "animator" || type == "animated")  return e.Has<AnimatorComponent>();
        if (type == "player" || type == "character")   return e.Has<CharacterControllerComponent>();
        if (type == "trigger" || type == "triggers")   return e.Has<TriggerComponent>();
        if (type == "door" || type == "doors")         return e.Has<SceneDoorComponent>();
        if (type == "path" || type == "paths")         return e.Has<PathComponent>();
        if (type == "screen" || type == "ui")          return e.Has<ScreenRectComponent>();
        if (type == "sound" || type == "sounds")       return e.Has<SoundComponent>() || e.Has<SoundSpaceComponent>();
        if (type == "probe" || type == "probes")       return e.Has<ReflectionProbeComponent>();
        if (type == "sky")                             return e.Has<SkyboxComponent>();
        if (type == "mesh" || type == "meshes" || type == "model")
            return e.Has<MeshRendererComponent>() && !e.Has<TerrainComponent>() && !water && !e.Has<SkyboxComponent>() && !IsCollisionShape(e);
        if (type == "collision" || type == "collider" || type == "solid") return IsCollisionShape(e);
        if (type == "empty")
            return !e.Has<MeshRendererComponent>() && !e.Has<LightComponent>() && !e.Has<CameraComponent>() && !e.Has<ParticleEmitterComponent>()
                && !e.Has<TerrainComponent>() && !water && !e.Has<SkyboxComponent>() && !e.Has<TriggerComponent>() && !e.Has<SceneDoorComponent>()
                && !e.Has<ReflectionProbeComponent>() && !e.Has<ScreenRectComponent>()
                && !e.Has<SoundComponent>() && !e.Has<SoundSpaceComponent>() && !e.Has<PathComponent>() && !IsCollisionShape(e);
        return false;
    }

    HierarchyFilter HierarchyFilter::Parse(const std::string& text)
    {
        HierarchyFilter f;
        std::istringstream words(text);
        for (std::string w; words >> w;)
        {
            if (w.size() > 2 && (w[0] == 't' || w[0] == 'T') && w[1] == ':')
            {
                std::string type = w.substr(2);
                std::transform(type.begin(), type.end(), type.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                f.types.push_back(type);
            }
            else
                f.name += (f.name.empty() ? "" : " ") + w;
        }
        return f;
    }

    bool HierarchyFilter::Matches(Entity e) const
    {
        if (!types.empty() && std::none_of(types.begin(), types.end(), [&](const std::string& t) { return IsOfType(e, t); })) return false;
        const NameComponent* n = e.TryGet<NameComponent>();
        return ContainsNoCase(n ? n->name : std::string(), name);
    }

    // ---------------------------------------------------------------- the tree
    void HierarchyModel::SetExpanded(Entity e, bool expanded)
    {
        if (!e.IsValid()) return;
        if (expanded) m_Expanded.insert(e.Id());
        else          m_Expanded.erase(e.Id());
    }

    void HierarchyModel::SetSubtreeExpanded(Scene& scene, Entity e, bool expanded)
    {
        std::vector<Entity> todo = e.IsValid() ? std::vector<Entity>{ e } : scene.GetRoots();
        while (!todo.empty())
        {
            const Entity at = todo.back();
            todo.pop_back();
            Entity child = scene.FirstChild(at);
            if (child.IsValid()) SetExpanded(at, expanded);
            for (; child.IsValid(); child = scene.NextSibling(child)) todo.push_back(child);
        }
    }

    std::vector<Entity> HierarchyModel::ExpandedEntities(Scene& scene) const
    {
        std::vector<Entity> out;
        out.reserve(m_Expanded.size());
        for (entt::entity id : m_Expanded)
            if (scene.Registry().valid(id)) out.push_back(scene.Wrap(id));
        return out;
    }

    void HierarchyModel::RevealEntity(Scene& scene, Entity e)
    {
        for (Entity parent = scene.GetParent(e); parent.IsValid(); parent = scene.GetParent(parent))
            m_Expanded.insert(parent.Id());
    }

    void HierarchyModel::Rebuild(Scene& scene, const std::string& filterText)
    {
        entt::registry& reg = scene.Registry();
        m_Rows.clear();
        const HierarchyFilter filter = HierarchyFilter::Parse(filterText);
        m_Filtering = !filter.Empty();

        // forget the state of entities that no longer exist
        for (auto it = m_Expanded.begin(); it != m_Expanded.end();)
            it = reg.valid(*it) ? std::next(it) : m_Expanded.erase(it);

        // depth first in the scene's order: the roots (pushed in reverse, so the first is popped first), each followed by its subtree.
        // Filtering walks every entity (a match can be deep in a collapsed subtree) and lists the matches flat.
        m_Stack.clear();
        m_Scratch.clear();
        for (Entity r = scene.FirstRoot(); r.IsValid(); r = scene.NextRoot(r)) m_Scratch.push_back(r);
        for (auto it = m_Scratch.rbegin(); it != m_Scratch.rend(); ++it) m_Stack.push_back({ *it, 0, false, false });

        while (!m_Stack.empty())
        {
            const Pending at = m_Stack.back();
            m_Stack.pop_back();
            const Entity e = at.entity;

            const bool hidden = at.hidden || EditorFlags::HiddenHere(e);
            const bool locked = at.locked || EditorFlags::LockedHere(e);
            m_Scratch.clear();
            for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c)) m_Scratch.push_back(c);
            const bool hasChildren = !m_Scratch.empty();
            const bool expanded = hasChildren && m_Expanded.count(e.Id()) != 0;

            if (!m_Filtering)
                m_Rows.push_back({ e, at.depth, hasChildren, expanded, static_cast<int>(m_Scratch.size()), hidden, locked });
            else if (filter.Matches(e))
                m_Rows.push_back({ e, 0, false, false, 0, hidden, locked });

            if (expanded || m_Filtering)
                for (auto it = m_Scratch.rbegin(); it != m_Scratch.rend(); ++it)
                    m_Stack.push_back({ *it, at.depth + 1, hidden, locked });
        }
    }
}
