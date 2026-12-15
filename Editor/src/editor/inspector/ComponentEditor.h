#pragma once
#include "editor/EditorContext.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // The Inspector's parts: one ComponentEditor per kind of component. The Inspector draws a collapsible section for each editor
    // whose component the selected entity has (in the registry's order), with a close button when it can be removed, and builds the
    // Add Component menu from the same list, grouped by category. Removal is a request the Inspector carries out after the frame's
    // sections are drawn. Adding a kind of component to the Inspector is writing one editor and listing it in ComponentEditors.
    //
    // An editor keeps its own UI state (the Euler angles of a rotation, a terrain's draft) and marks its own edits (ctx.MarkEdited)
    // where a change is not a value widget (ImGui's edits are noticed by the editor by themselves).
    // ==================================================================
    enum class ComponentCategory : uint8_t { General, Rendering, Lighting, Effects, Animation, World, Gameplay };
    const char* CategoryName(ComponentCategory category);

    class IComponentEditor
    {
    public:
        virtual ~IComponentEditor() = default;

        virtual const char* Name() const = 0;               // the section's title, and the entry in Add Component
        virtual ComponentCategory Category() const = 0;
        virtual bool Has(Entity e) const = 0;               // the entity has it: the section is drawn
        virtual bool DefaultOpen() const { return true; }

        // The section's contents (inside the header the Inspector draws).
        virtual void Draw(EditorContext& ctx, Entity e) = 0;
        // Another entity was selected: forget what belonged to the last one.
        virtual void OnSelect(Entity) {}

        // A close button on the header; Remove runs after the frame's sections are drawn (and is followed by MarkEdited).
        virtual bool Removable(Entity) const { return false; }
        virtual void Remove(EditorContext&, Entity) {}

        // Whether Add Component offers it for this entity, and its entry there: a menu item or a sub menu of variants (inside the open
        // Add Component popup). True when it added the component (followed by MarkEdited).
        virtual bool CanAdd(const EditorContext&, Entity) const { return false; }
        virtual bool AddMenu(EditorContext&, Entity) { return false; }
    };

    // Every editor, in the order the Inspector shows them.
    class ComponentEditors
    {
    public:
        static ComponentEditors Default();

        const std::vector<std::unique_ptr<IComponentEditor>>& All() const { return m_Editors; }
        void Add(std::unique_ptr<IComponentEditor> editor) { m_Editors.push_back(std::move(editor)); }
        // The editor of that name, or null.
        IComponentEditor* Find(const char* name) const;

    private:
        std::vector<std::unique_ptr<IComponentEditor>> m_Editors;
    };

    // The editors (each in its own file under editor/inspector/).
    std::unique_ptr<IComponentEditor> MakeTransformEditor();
    std::unique_ptr<IComponentEditor> MakeMeshRendererEditor();
    std::unique_ptr<IComponentEditor> MakeLightEditor();
    std::unique_ptr<IComponentEditor> MakeParticleEmitterEditor();
    std::unique_ptr<IComponentEditor> MakeAnimatorEditor();
    std::unique_ptr<IComponentEditor> MakeSkinnedMeshEditor();
    std::unique_ptr<IComponentEditor> MakeSkyboxEditor();
    std::unique_ptr<IComponentEditor> MakeTerrainEditor();
    std::unique_ptr<IComponentEditor> MakeFoliageEditor();
    std::vector<std::unique_ptr<IComponentEditor>> MakeWaterEditors();      // river, lake, sea, the look, and an older flat sheet
    std::unique_ptr<IComponentEditor> MakeCameraEditor();
    std::vector<std::unique_ptr<IComponentEditor>> MakeGameplayEditors();   // character controller, rotator, mover
}
