#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "renderer/Renderer.h"
#include "renderer/Systems/ReflectionProbeSystem.h"
#include "scene/ReflectionProbeComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // What shiny things in an area reflect: the place they are in (scene/ReflectionProbeComponent.h).
        class ReflectionProbeEditor final : public ValueComponentEditor<ReflectionProbeComponent>
        {
        public:
            const char* Name() const override { return "Reflection Probe"; }
            ComponentCategory Category() const override { return ComponentCategory::Lighting; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<ReflectionProbeComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<ReflectionProbeComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<ReflectionProbeComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                if (!PropertyGrid::Begin("reflection probe")) return;
                FieldRows rows = FieldRows::Of<ReflectionProbeComponent>(ctx, e);
                for (const char* key : { "offset", "size", "blend", "intensity", "boxProjection", "lightsPlace", "priority", "update" }) rows.Row(key);
                PropertyGrid::End();
                rows.Rest();
                if (!ctx.scene) return;

                const bool shaping = ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Probe);
                if (shaping) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::SmallButton("Edit shape")) ctx.colliderHandles.Toggle(ctx, ColliderHandles::Of::Probe);
                if (shaping) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag its sides in the viewport");
                PropertyGrid::SameLineIfFits("Fit to the room");
                if (ImGui::SmallButton("Fit to the room"))
                {
                    m_Fitted = SceneEditing::FitReflectionProbe(*ctx.scene, e);
                    m_FittedTo = e;
                    if (m_Fitted > 0) ctx.MarkEdited();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its sides go to the walls, the floor and the ceiling seen from where it stands");
                PropertyGrid::SameLineIfFits("Take again");
                if (ImGui::SmallButton("Take again") && Renderer::HasInstance()) Renderer::Get().RequestReflectionProbes();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Take its pictures again now. The editor does it by itself when the scene was changed.");

                if (m_FittedTo == e && m_Fitted < 6)
                    PropertyGrid::Note(m_Fitted == 0 ? "No walls are to be seen from here: nothing was fitted." : "Only %d of its 6 sides found something; the others stay where they were.", m_Fitted);
                DrawState(ctx, e);
            }

            void OnSelect(Entity) override { m_FittedTo = Entity(); }

        private:
            static void DrawState(EditorContext& ctx, Entity e)
            {
                if (!Renderer::HasInstance()) return;
                switch (Renderer::Get().GetReflectionProbeState(ctx.scene->GetUuid(e)))
                {
                case ReflectionProbeState::Ready:     PropertyGrid::Note("Its pictures are there."); break;
                case ReflectionProbeState::Capturing: PropertyGrid::Note("Its pictures are being taken ..."); break;
                case ReflectionProbeState::Waiting:   PropertyGrid::Note("Its pictures are taken in a moment."); break;
                case ReflectionProbeState::TooMany:   PropertyGrid::Note("It does nothing: a scene has room for %u of them.", ReflectionProbeSystem::kMaxProbes); break;
                case ReflectionProbeState::Unknown:   break;
                }
            }

            int m_Fitted = 6;
            Entity m_FittedTo;                       // what was fitted last, while it is selected
        };
    }

    std::unique_ptr<IComponentEditor> MakeReflectionProbeEditor() { return std::make_unique<ReflectionProbeEditor>(); }
}
