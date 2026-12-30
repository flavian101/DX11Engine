#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "editor/TriggerNotes.h"
#include "physics/ColliderShapes.h"
#include "physics/TriggerComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        constexpr const char* kShapes[] = { "Box", "Sphere", "Capsule" };
        constexpr ColliderShape kKinds[] = { ColliderShape::Box, ColliderShape::Sphere, ColliderShape::Capsule };

        // An area that notices who or what enters and leaves (physics/TriggerComponent.h). It acts only while the game runs.
        class TriggerEditor final : public ValueComponentEditor<TriggerComponent>
        {
        public:
            const char* Name() const override { return "Trigger"; }
            ComponentCategory Category() const override { return ComponentCategory::Physics; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<TriggerComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<TriggerComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<TriggerComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                TriggerComponent& t = e.Get<TriggerComponent>();
                if (!PropertyGrid::Begin("trigger")) return;
                int shape = t.shape == ColliderShape::Sphere ? 1 : t.shape == ColliderShape::Capsule ? 2 : 0;
                if (PropertyGrid::Combo("Shape", shape, kShapes, IM_ARRAYSIZE(kShapes))) { t.shape = kKinds[shape]; ctx.MarkEdited(); }
                PropertyGrid::Vec3("Middle", t.offset, 0.02f, { 0.0f, 1.0f, 0.0f });
                if (t.shape == ColliderShape::Box) PropertyGrid::Vec3("Size", t.size, 0.02f, { 2.0f, 2.0f, 2.0f });
                else PropertyGrid::Float("Radius", t.radius, 0.01f, 0.0f, 10000.0f, "%.2f m");
                if (t.shape == ColliderShape::Capsule) PropertyGrid::Float("Height", t.height, 0.02f, 0.0f, 10000.0f, "%.2f m", "From end to end");
                PropertyGrid::Checkbox("Characters", t.characters, "Notices who walks in and out");
                PropertyGrid::Checkbox("Things that fall", t.things, "Notices what has a Rigid Body: a plate that a crate holds down");
                PropertyGrid::End();
                if (!ctx.scene) return;

                const bool shaping = ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Trigger);
                if (shaping) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::SmallButton("Edit shape")) ctx.colliderHandles.Toggle(ctx, ColliderHandles::Of::Trigger);
                if (shaping) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag its sides in the viewport");

                for (const std::string& note : TriggerNotes(*ctx.scene, e)) PropertyGrid::Note("%s", note.c_str());
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeTriggerEditor() { return std::make_unique<TriggerEditor>(); }
}
