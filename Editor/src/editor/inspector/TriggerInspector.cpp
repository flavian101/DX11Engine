#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "editor/PropertyGrid.h"
#include "editor/TriggerNotes.h"
#include "physics/ColliderShapes.h"
#include "physics/TriggerComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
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
                FieldRows rows = FieldRows::Of<TriggerComponent>(ctx, e);
                rows.Row("shape");
                rows.Row("offset");
                rows.RowIf(t.shape == ColliderShape::Box, "size");
                rows.RowIf(t.shape != ColliderShape::Box, "radius");
                rows.RowIf(t.shape == ColliderShape::Capsule, "height");
                rows.Row("characters");
                rows.Row("things");
                rows.Row("only", { .none = "All of them" });
                PropertyGrid::End();
                rows.Rest();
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
