#pragma once
#include "scene/Scene.h"
#include <string>
#include <unordered_set>
#include <vector>

namespace DXEngine
{
    // One line of the hierarchy panel.
    struct HierarchyRow
    {
        Entity entity;
        int    depth = 0;
        bool   hasChildren = false;
        bool   expanded = false;
        int    children = 0;            // how many children it has (shown on a collapsed row)
        bool   hidden = false;          // the editor does not draw it: hidden itself or under a hidden parent (EditorFlags)
        bool   locked = false;          // the viewport does not pick or move it: locked itself or under a locked parent
    };

    // The search box: words to find in the name, and "t:type" words that keep only entities of a kind, e.g. "t:light sun".
    // Types: light, camera, mesh, collision, terrain, water, particles, animator, player, empty, sky (unknown types match nothing).
    struct HierarchyFilter
    {
        std::string name;                   // the words that are not types, joined by single spaces
        std::vector<std::string> types;     // lower case, without "t:"; an entity of ANY of them passes

        static HierarchyFilter Parse(const std::string& text);
        bool Empty() const { return name.empty() && types.empty(); }
        bool Matches(Entity e) const;
    };

    // Something that is only there to be bumped into: it, or the thing it is a part of, has a Collider, and its mesh is not drawn.
    bool IsCollisionShape(Entity e);
    // "Cells / Lights": what 'e' is under, from the top; "" at the top level.
    std::string PathAbove(Scene& scene, Entity e);

    // Whether 'e' is of a kind the filter's "t:" words name (see HierarchyFilter).
    bool IsOfType(Entity e, const std::string& type);
    // The types "t:" understands, for a menu.
    const std::vector<const char*>& HierarchyTypes();

    // ==================================================================
    // HierarchyModel: the scene's tree flattened into the rows that are VISIBLE (a collapsed entity hides its subtree), in the
    // scene's own order (Scene::FirstRoot / NextRoot and each parent's children, which is what MoveSibling changes and what the
    // scene is saved in). Rebuilt every frame in O(visible rows): nothing scans entities that are not shown.
    //
    // Rows are flat so the panel can clip them (ImGuiListClipper) and draw only what is on screen.
    // The expanded / collapsed state lives here, keyed by entity; entries of destroyed entities are dropped on rebuild.
    // ==================================================================
    class HierarchyModel
    {
    public:
        // With a non-empty 'filter' the tree is replaced by the flat list of entities that match it (HierarchyFilter), in tree order.
        void Rebuild(Scene& scene, const std::string& filter = std::string());

        const std::vector<HierarchyRow>& Rows() const { return m_Rows; }
        bool IsFiltering() const { return m_Filtering; }

        bool IsExpanded(Entity e) const { return m_Expanded.count(e.Id()) != 0; }
        void SetExpanded(Entity e, bool expanded);
        void Toggle(Entity e) { SetExpanded(e, !IsExpanded(e)); }
        // 'e' and everything below it (an invalid 'e': the whole scene)
        void SetSubtreeExpanded(Scene& scene, Entity e, bool expanded);
        // Every entity of 'scene' that is expanded now (in no particular order). A restored scene has new handles: the host
        // keeps these by id and expands the same entities again (see PlayMode).
        std::vector<Entity> ExpandedEntities(Scene& scene) const;

        // Expands every ancestor of 'e', so its row exists after the next Rebuild (used when a pick in the viewport selects it).
        void RevealEntity(Scene& scene, Entity e);

    private:
        std::vector<HierarchyRow> m_Rows;
        std::unordered_set<entt::entity> m_Expanded;
        bool m_Filtering = false;

        struct Pending { Entity entity; int depth; bool hidden; bool locked; };
        std::vector<Pending> m_Stack;              // scratch, kept between frames so a steady scene does not reallocate
        std::vector<Entity> m_Scratch;
    };

    // case-insensitive "text contains needle" (ASCII); an empty needle matches everything
    bool ContainsNoCase(const std::string& text, const std::string& needle);
}
