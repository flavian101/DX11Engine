#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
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
        constexpr const char* kUpdates[] = { "When something changed", "Always" };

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
                ReflectionProbeComponent& p = e.Get<ReflectionProbeComponent>();
                if (!PropertyGrid::Begin("reflection probe")) return;
                PropertyGrid::Vec3("Middle", p.offset, 0.02f);
                PropertyGrid::Vec3("Size", p.size, 0.02f, { 10.0f, 5.0f, 10.0f });
                PropertyGrid::Float("Fades over", p.blendDistance, 0.01f, 0.0f, 10000.0f, "%.2f m",
                                    "Outside of the box, until it is the sky's turn (or another probe's). For a room: no more than its walls are thick.");
                PropertyGrid::Float("Intensity", p.intensity, 0.01f, 0.0f, 100.0f);
                PropertyGrid::Checkbox("Box is the room", p.boxProjection,
                                       "The reflections lie on the sides of the box, where the walls are. Off: as if everything were far away, for a place that is no room.");
                PropertyGrid::Checkbox("Lights the place", p.lightsPlace,
                                       "The light from all around comes from here too, not from the sky: a cellar is dark, and a red wall shines red on the floor.");
                PropertyGrid::Label("Priority", "Where two overlap the higher one counts; with the same, the smaller box");
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::DragInt("##priority", &p.priority, 0.1f, -1000, 1000);
                int update = p.update == ProbeUpdate::Always ? 1 : 0;
                if (PropertyGrid::Combo("Taken", update, kUpdates, IM_ARRAYSIZE(kUpdates)))
                {
                    p.update = update == 1 ? ProbeUpdate::Always : ProbeUpdate::WhenChanged;
                    ctx.MarkEdited();
                }
                PropertyGrid::End();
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
