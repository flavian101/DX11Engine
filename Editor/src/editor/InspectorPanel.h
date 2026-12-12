#pragma once
#include "EditorContext.h"
#include "TransformEditing.h"

namespace DXEngine
{
    // The "Inspector" window: the selected entity, component by component, in a label | control grid (PropertyGrid).
    // The header holds the kind icon, the name and "Add component"; every component is a collapsible section (the removable
    // ones have a close button). A model's materials are shared by every object made from it, so they are never written to: the
    // first change of one gives THIS object an override (MaterialFactory::CreateOverride, copy on write) and edits that, and the
    // panel says which of the two it shows. A material set on the renderer itself is edited in place. Material edits go through
    // Material's setters (they mark the GPU copy as outdated).
    class InspectorPanel
    {
    public:
        void OnImGui(EditorContext& ctx, bool* open);

    private:
        void DrawHeader(EditorContext& ctx, Entity e);
        void DrawTransform(Entity e);
        void DrawMeshRenderer(Entity e);
        void DrawLight(Entity e);
        void DrawParticleEmitter(EditorContext& ctx, Entity e);
        void DrawAnimator(Entity e);

        TransformEditing::EulerCache m_Euler;
        Entity m_LastEntity;               // the entity the Euler cache belongs to
        char   m_NameBuffer[128] = {};
        bool   m_EditingName = false;
        bool   m_UniformScale = false;
        bool   m_RemoveLight = false;
        bool   m_RemoveRenderer = false;
        bool   m_RemoveParticles = false;
        bool   m_MaterialEdited = false;   // an edit that is not a value widget (a texture, an override made or reset): the scene needs an undo step
    };
}
