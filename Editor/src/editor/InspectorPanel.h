#pragma once
#include "EditorContext.h"
#include "inspector/ComponentEditor.h"

namespace DXEngine
{
    // The "Inspector" window: the selected entity, component by component, in a label | control grid (PropertyGrid).
    // The header holds the kind icon, the name and "Add component" (a search field, then what this entity can have, grouped by category).
    // Under it one collapsible section per component, drawn by that component's editor (ComponentEditors, in editor/inspector/); a
    // removable one has a close button, and the removal is carried out once every section has been drawn.
    class InspectorPanel
    {
    public:
        InspectorPanel();
        void OnImGui(EditorContext& ctx, bool* open);

        const ComponentEditors& Editors() const { return m_Editors; }

    private:
        void DrawHeader(EditorContext& ctx, Entity e);
        bool AddComponentMenu(EditorContext& ctx, Entity e);

        ComponentEditors m_Editors;
        IComponentEditor* m_Remove = nullptr;      // the section whose close button was pressed this frame
        Entity m_LastEntity;                       // the entity the editors' state belongs to
        char   m_NameBuffer[128] = {};
        bool   m_EditingName = false;
        char   m_AddFilter[64] = {};               // the Add component search
    };
}
