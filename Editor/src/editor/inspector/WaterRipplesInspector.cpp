#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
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
                FieldRows::Of<WaterRipplesComponent>(ctx, e).Rest();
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

            void Draw(EditorContext& ctx, Entity e) override
            {
                FieldRows::Of<WaterDisturberComponent>(ctx, e).Rest();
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
