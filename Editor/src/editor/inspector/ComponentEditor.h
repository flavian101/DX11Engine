#pragma once
#include "editor/EditorContext.h"
#include "scene/ComponentRegistry.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // The Inspector's parts: one ComponentEditor per kind of component. The Inspector draws a collapsible section for each editor
    // whose component the selected entity has (in the registry's order), with a close button when it can be removed, and builds the
    // Add Component menu from the same list, grouped by category. Removal is a request the Inspector carries out after the frame's
    // sections are drawn. Adding a kind of component to the Inspector is writing one editor and listing it in ComponentEditors; a component
    // that is described needs none (ComponentEditors::AddDescribed), and an editor for one draws its rows with FieldRows.
    //
    // An editor keeps its own UI state (the Euler angles of a rotation, a terrain's draft) and marks its own edits (ctx.MarkEdited)
    // where a change is not a value widget (ImGui's edits are noticed by the editor by themselves).
    // ==================================================================
    enum class ComponentCategory : uint8_t { General, Rendering, Lighting, Effects, Animation, World, Physics, Gameplay, Screen, Sound };
    const char* CategoryName(ComponentCategory category);

    class IComponentEditor
    {
    public:
        virtual ~IComponentEditor() = default;

        virtual const char* Name() const = 0;               // the section's title, and the entry in Add Component
        virtual ComponentCategory Category() const = 0;
        virtual entt::id_type Component() const { return 0; }   // the type it is for (entt::type_hash), where it is one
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
        // The key of another component that adding this one makes, too (a rock draws itself); "" = none.
        virtual const char* AlsoAdds() const { return ""; }

        // The header's menu (Unity's and Unreal's): Reset, Copy values, Paste values. Values are held by the Inspector as an opaque
        // copy and pasted only into a section of the same Name(). See ValueComponentEditor, which answers all of these for a
        // component that is plain values. Paste and Reset are followed by MarkEdited.
        virtual bool CanCopy() const { return false; }
        virtual std::shared_ptr<const void> CopyValues(Entity) const { return nullptr; }
        virtual bool PasteValues(EditorContext&, Entity, const void* /*values*/) { return false; }
        virtual bool CanReset() const { return false; }
        virtual void Reset(EditorContext&, Entity) {}
    };

    // A component that is plain values (what it keeps while it runs is beside it, core/Runtime.h, and stays as it is): Copy values,
    // Paste values and Reset come with it. KeepOnPaste / KeepOnReset hold on to what must not change that way (a light's kind
    // when reset, a camera's "primary" flag). After either, OnSelect runs, so the editor's own UI state follows the new values.
    template<typename T>
    class ValueComponentEditor : public IComponentEditor
    {
    public:
        entt::id_type Component() const override { return entt::type_hash<T>::value(); }
        bool Has(Entity e) const override { return e.Has<T>(); }
        bool CanCopy() const override { return true; }
        std::shared_ptr<const void> CopyValues(Entity e) const override
        {
            const T* c = e.TryGet<T>();
            return c ? std::make_shared<const T>(*c) : nullptr;
        }
        bool PasteValues(EditorContext&, Entity e, const void* values) override
        {
            T* c = e.TryGet<T>();
            if (!c || !values) return false;
            T pasted = *static_cast<const T*>(values);
            KeepOnPaste(pasted, *c);
            *c = pasted;
            OnSelect(e);
            return true;
        }
        bool CanReset() const override { return true; }
        void Reset(EditorContext&, Entity e) override
        {
            T* c = e.TryGet<T>();
            if (!c) return;
            T fresh{};
            KeepOnReset(fresh, *c);
            *c = fresh;
            OnSelect(e);
        }

    protected:
        virtual void KeepOnPaste(T& /*pasted*/, const T& /*current*/) const {}
        virtual void KeepOnReset(T& /*fresh*/, const T& /*current*/) const {}
    };

    // Every editor, in the order the Inspector shows them.
    class ComponentEditors
    {
    public:
        static ComponentEditors Default();

        // An editor for every component that is described (scene/ComponentFields.h) and has none: a game's own. Its section is a row for each setting.
        // Looks only at what was registered since the last time.
        void AddDescribed();

        const std::vector<std::unique_ptr<IComponentEditor>>& All() const { return m_Editors; }
        void Add(std::unique_ptr<IComponentEditor> editor) { m_Editors.push_back(std::move(editor)); }
        // The editor of that name, or null.
        IComponentEditor* Find(const char* name) const;

    private:
        std::vector<std::unique_ptr<IComponentEditor>> m_Editors;
        size_t m_Seen = 0;                                      // of the registry's types
    };

    // The editors (each in its own file under editor/inspector/).
    std::unique_ptr<IComponentEditor> MakeDescribedEditor(const ComponentType& type);       // of a component without one of its own
    std::unique_ptr<IComponentEditor> MakeTransformEditor();
    std::unique_ptr<IComponentEditor> MakeMeshRendererEditor();
    std::unique_ptr<IComponentEditor> MakeUnloadedEditor();              // what a missing file left out
    std::unique_ptr<IComponentEditor> MakeLightEditor();
    std::unique_ptr<IComponentEditor> MakeReflectionProbeEditor();
    std::unique_ptr<IComponentEditor> MakeParticleEmitterEditor();
    std::unique_ptr<IComponentEditor> MakeAnimatorEditor();
    std::unique_ptr<IComponentEditor> MakeAnimationStatesEditor();
    std::unique_ptr<IComponentEditor> MakeAnimationEventsEditor();
    std::unique_ptr<IComponentEditor> MakeRootMotionEditor();
    std::unique_ptr<IComponentEditor> MakeSkinnedMeshEditor();
    std::unique_ptr<IComponentEditor> MakeKeyframesEditor();
    std::unique_ptr<IComponentEditor> MakeSkyboxEditor();
    std::unique_ptr<IComponentEditor> MakeTerrainEditor();
    std::unique_ptr<IComponentEditor> MakeCliffsEditor();                   // the rock on a terrain's steep ground
    std::unique_ptr<IComponentEditor> MakeRockEditor();
    std::unique_ptr<IComponentEditor> MakeScatterEditor();
    std::vector<std::unique_ptr<IComponentEditor>> MakeWaterEditors();      // river, lake, sea, the look, and an older flat sheet
    std::vector<std::unique_ptr<IComponentEditor>> MakeWaterWavesEditors();         // a lake or a sea that goes up and down
    std::vector<std::unique_ptr<IComponentEditor>> MakeWaterRipplesEditors();       // rings on a body of water, and what makes more or less of them
    std::vector<std::unique_ptr<IComponentEditor>> MakePathEditors();       // a path, the ground shaped and painted along it, what follows one
    std::unique_ptr<IComponentEditor> MakeCameraEditor();
    std::unique_ptr<IComponentEditor> MakeColliderEditor();
    std::unique_ptr<IComponentEditor> MakeRigidBodyEditor();
    std::unique_ptr<IComponentEditor> MakeTriggerEditor();
    std::unique_ptr<IComponentEditor> MakeContactEventsEditor();
    std::unique_ptr<IComponentEditor> MakeSceneDoorEditor();
    std::vector<std::unique_ptr<IComponentEditor>> MakeScreenEditors();     // what a game shows over its picture: rect, text, image, button, menu
    std::vector<std::unique_ptr<IComponentEditor>> MakeSoundEditors();      // what is heard: sound, sound space
    std::vector<std::unique_ptr<IComponentEditor>> MakeGameplayEditors();   // character controller, rotator, mover
}
