#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/TriggerField.h"
#include "editor/AssetPicker.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneNames.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneDoorComponent.h"
#include <algorithm>
#include <cctype>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        bool Contains(const std::string& text, const char* part)
        {
            const auto same = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); };
            const std::string_view p(part);
            return p.empty() || std::search(text.begin(), text.end(), p.begin(), p.end(), same) != text.end();
        }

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
                const SceneNames::Answer nothing;
                const SceneNames::Answer& there = d.scene.empty() ? nothing : SceneNames::Of(d.scene);
                DrawArrival(ctx, d, there);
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
                else if (there.found && !d.arriveAt.empty() && !std::binary_search(there.names.begin(), there.names.end(), d.arriveAt))
                    PropertyGrid::Note("There is no '%s' in that scene (as it is saved).", d.arriveAt.c_str());
            }

        private:
            void DrawArrival(EditorContext& ctx, SceneDoorComponent& d, const SceneNames::Answer& there)
            {
                PropertyGrid::Label("Arrives at", "An object of the other scene: its character stands there and looks the way the object's blue arrow points. An empty one will do.");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (!ImGui::BeginCombo("##arrives", d.arriveAt.empty() ? "Where its character stands" : d.arriveAt.c_str(), ImGuiComboFlags_HeightLarge)) return;
                if (ImGui::IsWindowAppearing()) { m_Search[0] = '\0'; ImGui::SetKeyboardFocusHere(); }
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##search", "Search", m_Search, sizeof(m_Search));
                if (!m_Search[0] && ImGui::Selectable("Where its character stands", d.arriveAt.empty())) { d.arriveAt.clear(); ctx.MarkEdited(); }
                int shown = 0;
                for (const std::string& name : there.names)
                {
                    if (!Contains(name, m_Search)) continue;
                    ImGui::PushID(shown++);
                    if (ImGui::Selectable(name.c_str(), name == d.arriveAt)) { d.arriveAt = name; ctx.MarkEdited(); }
                    ImGui::PopID();
                }
                if (shown == 0) ImGui::TextDisabled(d.scene.empty() ? "Choose the scene first" : !there.found ? "The scene cannot be read" : "Nothing found");
                ImGui::EndCombo();
            }

            char m_Search[96] = {};
        };
    }

    std::unique_ptr<IComponentEditor> MakeSceneDoorEditor() { return std::make_unique<SceneDoorEditor>(); }
}
