#include "dxpch.h"
#include "editor/inspector/ArrivalField.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/TriggerField.h"
#include "editor/AssetPicker.h"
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
                AssetPicker::Options scene;
                scene.kind = AssetPicker::Kind::Scene;
                scene.importFolder = "scenes";
                scene.tooltip = "The scene it leads to. Build Game takes it along.";
                scene.emptyText = "Nowhere";
                if (AssetPicker::Row("Leads to", d.scene, scene)) ctx.MarkEdited();
                m_Arrival.Draw(ctx, d.arriveAt, d.scene);
                if (ctx.scene) TriggerField::Draw(ctx, d.trigger, "The Trigger one has to go into", "Its own Trigger");
                PropertyGrid::Float("Fade", d.fade, 0.01f, 0.0f, 60.0f, "%.2f s", "Seconds to fade out, and to fade in again");
                PropertyGrid::Color3("Colour", &d.colour.x);
                PropertyGrid::End();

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
