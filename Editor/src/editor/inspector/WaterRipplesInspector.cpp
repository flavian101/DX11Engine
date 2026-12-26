#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "scene/Components.h"
#include "scene/water/WaterRipplesComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Rings on a body of water (scene/water/WaterRipplesComponent.h). They move only while the game runs.
        class WaterRipplesEditor final : public ValueComponentEditor<WaterRipplesComponent>
        {
        public:
            const char* Name() const override { return "Water ripples"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<WaterRipplesComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return e.Has<WaterComponent>() && !e.Has<WaterRipplesComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<WaterRipplesComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                WaterRipplesComponent& r = e.Get<WaterRipplesComponent>();
                if (!PropertyGrid::Begin("water ripples")) return;
                PropertyGrid::Slider("Strength", r.strength, 0.0f, 4.0f, "%.2f");
                PropertyGrid::Slider("Fade", r.fade, 0.5f, 20.0f, "%.1f s");
                PropertyGrid::Slider("Rain", r.rain, 0.0f, 10.0f, "%.1f drops");
                static const char* const kDetails[] = { "Fine: 20 m around", "Normal: 32 m around", "Coarse: 64 m around" };
                int detail = static_cast<int>(r.detail);
                if (PropertyGrid::Combo("Detail", detail, kDetails, IM_ARRAYSIZE(kDetails))) { r.detail = static_cast<RippleDetail>(detail); ctx.MarkEdited(); }
                PropertyGrid::End();
                if (!e.Has<WaterComponent>()) PropertyGrid::Note("There is no water here: it belongs on a river, a lake or a sea.");
                else PropertyGrid::Note("In Play, characters and Rigid Bodies make rings in the water around the player. For anything else that moves, add a Water disturber to it. Rain: drops a second on each square metre.");
            }
        };

        // Something that stirs the water by more, or less, than it would by itself
        class WaterDisturberEditor final : public ValueComponentEditor<WaterDisturberComponent>
        {
        public:
            const char* Name() const override { return "Water disturber"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<WaterDisturberComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<WaterComponent>() && !e.Has<TerrainComponent>() && !e.Has<WaterDisturberComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<WaterDisturberComponent>();
                return true;
            }

            void Draw(EditorContext&, Entity e) override
            {
                WaterDisturberComponent& d = e.Get<WaterDisturberComponent>();
                if (!PropertyGrid::Begin("water disturber")) return;
                PropertyGrid::Float("Radius", d.radius, 0.01f, 0.01f, 100.0f, "%.2f m");
                PropertyGrid::Slider("Strength", d.strength, 0.0f, 10.0f, "%.2f");
                PropertyGrid::End();
                PropertyGrid::Note("In Play it makes rings in water that has Water ripples, where it moves. Strength 0: the water does not notice it.");
            }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakeWaterRipplesEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<WaterRipplesEditor>());
        editors.push_back(std::make_unique<WaterDisturberEditor>());
        return editors;
    }
}
