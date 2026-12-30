#include "dxpch.h"
#include "editor/inspector/ArrivalField.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "editor/inspector/TriggerField.h"
#include "editor/PropertyGrid.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneDoorComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Who goes in goes on in another scene (scene/SceneDoorComponent.h). It acts only while the game runs.
        class SceneDoorEditor final : public ValueComponentEditor<SceneDoorComponent>
        {
        public:
            const char* Name() const override { return "Scene Door"; }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<SceneDoorComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<SceneDoorComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<SceneDoorComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                SceneDoorComponent& d = e.Get<SceneDoorComponent>();
                if (!PropertyGrid::Begin("scene door")) return;
                FieldRows rows = FieldRows::Of<SceneDoorComponent>(ctx, e);
                rows.Row("scene", { .none = "Nowhere" });
                rows.Leave({ "arriveAt" });
                m_Arrival.Draw(ctx, d.arriveAt, d.scene);
                rows.Row("trigger");
                rows.Row("fade");
                rows.Row("colour");
                PropertyGrid::End();
                rows.Rest();

                if (!ctx.scene) return;
                if (!d.trigger && !e.Has<TriggerComponent>())
                {
                    PropertyGrid::Note("It has no Trigger: nobody can go in.");
                    if (ImGui::SmallButton("Add a Trigger")) { e.Add<TriggerComponent>(); ctx.MarkEdited(); }
                }
                else if (d.trigger && !TriggerField::Of(*ctx.scene, d.trigger).IsValid())
                    PropertyGrid::Note("There is no such Trigger any more: nobody can go in.");
                else if (d.scene.empty()) PropertyGrid::Note("Choose the scene it leads to.");
                else if (const std::string problem = ArrivalField::Problem(d.arriveAt, d.scene); !problem.empty())
                    PropertyGrid::Note("%s", problem.c_str());
            }

        private:
            ArrivalField m_Arrival;
        };
    }

    std::unique_ptr<IComponentEditor> MakeSceneDoorEditor() { return std::make_unique<SceneDoorEditor>(); }
}
