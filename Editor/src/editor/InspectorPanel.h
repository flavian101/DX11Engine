#pragma once
#include "EditorContext.h"
#include "inspector/ComponentEditor.h"
#include <memory>
#include <string>

namespace DXEngine
{
    // The "Inspector" window: the selected entity, component by component, in a label | control grid (PropertyGrid).
    // The header holds the kind icon, the name and "Add component" (a search field, then what this entity can have, grouped by category).
    // Under it one collapsible section per component, drawn by that component's editor (ComponentEditors, in editor/inspector/); a
    // removable one has a close button, and the removal is carried out once every section has been drawn. Each header has a menu (its
    // ... button, or a right click): Reset, Copy values, Paste values, Remove. Reset and Paste act on every selected entity that has
    // the component; the Transform section edits every selected entity (InspectorPanel shows which values differ).
    class InspectorPanel
    {
    public:
        InspectorPanel();
        void OnImGui(EditorContext& ctx, bool* open);

        const ComponentEditors& Editors() const { return m_Editors; }

    private:
        void DrawHeader(EditorContext& ctx, Entity e);
        bool AddComponentMenu(EditorContext& ctx, Entity e);
        void DrawComponentMenu(EditorContext& ctx, Entity e, IComponentEditor& editor);

        ComponentEditors m_Editors;
        IComponentEditor* m_Remove = nullptr;      // the section whose close button was pressed this frame
        Entity m_LastEntity;                       // the entity the editors' state belongs to ...
        uint64_t m_PutBack = 0;                    // ... as it was after this undo (EditorContext::putBack)
        char   m_NameBuffer[128] = {};
        bool   m_EditingName = false;
        char   m_AddFilter[64] = {};               // the Add component search
        std::shared_ptr<const void> m_Clipboard;   // Copy values: the values ...
        const IComponentEditor* m_ClipboardOf = nullptr;                 // ... and the section they came from
    };
}
