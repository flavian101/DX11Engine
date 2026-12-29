#pragma once
#include "EditorContext.h"
#include "HierarchyModel.h"

namespace DXEngine
{
    // The "Hierarchy" window: the scene's entities as a tree, in the scene's own order (Unity's Hierarchy, Unreal's Outliner).
    //   click          select                      double click   expand / collapse (a row with nothing below it: rename)
    //   up / down      the row above / below (Shift: these too)   right / left   open, then into it / close, then to what it is under
    //   F              the viewport's camera goes to it           Ctrl+G   put the selection into a folder of its own
    //   Ctrl+click     add to / remove from the selection      Shift+click   select the rows from the last click to this one
    //   (every command below acts on the whole selection: Delete, Ctrl+D, H, Unparent, and a drag of any selected row)
    //   arrow          expand / collapse (Alt: the whole subtree)  F2 or slow second click   rename in place (Enter keeps, Esc cancels)
    //   drag onto a row's middle   make it a child (it stays where it is in the world)
    //   drag onto a row's top / bottom edge   put it before / after that row (a line shows where)
    //   drag to the empty area   to the end of the top level
    //   eye            hide / show in the editor (H)     lock   the viewport does not pick or move it (both: the whole subtree, saved)
    //   right click    create child, select children, expand / collapse all, hide, lock, align, pilot, rename, duplicate, delete
    //   search box     the matching entities as a flat list, each with where it is; "t:light" (or the filter button) keeps one kind. When it is cleared
    //                  the tree opens where the selected one is
    class HierarchyPanel
    {
    public:
        static constexpr const char* kWindowTitle = "Hierarchy";
        void OnImGui(EditorContext& ctx, bool* open);

        void BeginRename(Entity e);

        HierarchyModel& Model() { return m_Model; }        // the expanded / collapsed state, for the host to carry over a restored scene

    private:
        void DrawRow(EditorContext& ctx, const HierarchyRow& row);
        void ApplyPending(EditorContext& ctx);
        void SelectByClick(EditorContext& ctx, Entity clicked);
        void DrawFilterMenu();
        void HandleArrows(EditorContext& ctx);
        void DrawFooter(EditorContext& ctx);
        void Group(EditorContext& ctx);
        void DrawRowMenu(EditorContext& ctx, const HierarchyRow& row);
        void Move(std::vector<Entity> entities, Entity parent, Entity before);

        HierarchyModel m_Model;
        char m_Filter[96] = {};
        bool m_ScrollToSelection = false;
        bool m_WasFiltering = false;

        // in-place rename
        Entity m_RenameEntity;
        char   m_RenameBuffer[128] = {};
        bool   m_RenameFocus = false;

        // Structural changes are collected while the rows are drawn and applied after: changing the scene in the middle of
        // the loop would invalidate the rows being walked.
        bool   m_PendingDelete = false;                // delete / duplicate: the selection
        bool   m_PendingDuplicate = false;
        bool   m_PendingDuplicateLinked = false;       // Shift+D: linked copies
        bool   m_PendingUnlink = false;
        bool   m_PendingGroup = false;
        std::vector<Entity> m_PendingMove;             // what a drag carried (a selected row carries the whole selection) ...
        Entity m_PendingMoveParent;                    // ... under which parent it goes (invalid = the top level) ...
        Entity m_PendingMoveBefore;                    // ... and before which of its children (invalid = last)
        bool   m_HasPendingMove = false;

        Entity m_Anchor;                               // where a Shift+click range starts: the last entity selected without Shift
    };
}
