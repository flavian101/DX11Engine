#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "editor/modes/EditorModes.h"
#include "scene/terrain/TerrainEditing.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Foliage: the terrain's types of rocks and plants and how many of each stand on it. They are painted, filled and given their
        // rules in Foliage mode; here they are shown. Removing the component takes every one of them away (Ctrl+Z brings them back).
        class FoliageEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Foliage"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<FoliageComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override
            {
                const FoliageComponent& f = e.Get<FoliageComponent>();
                for (uint32_t i = 0; i < f.types.size(); ++i) TerrainEditing::ClearFoliage(e, i);      // (a new version of the terrain's data)
                e.Remove<FoliageComponent>();
            }
            // only on a terrain: foliage stands on its ground
            bool CanAdd(const EditorContext&, Entity e) const override { return e.Has<TerrainComponent>() && !e.Has<FoliageComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                return TerrainEditing::UseFoliage(e);          // rock, pine, bush and grass to start with
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                const FoliageComponent& f = e.Get<FoliageComponent>();
                const TerrainComponent* t = e.TryGet<TerrainComponent>();
                if (f.types.empty()) PropertyGrid::Note("No types yet.");
                else if (ImGui::BeginTable("##foliagetypes", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
                {
                    ImGui::TableSetupColumn("Type");
                    ImGui::TableSetupColumn("Model");
                    ImGui::TableSetupColumn("Placed", ImGuiTableColumnFlags_WidthFixed);
                    ImGui::TableHeadersRow();
                    for (uint32_t i = 0; i < f.types.size(); ++i)
                    {
                        const FoliageType& type = f.types[i];
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::Text("%u  %s", i + 1, type.name.c_str());
                        ImGui::TableSetColumnIndex(1);
                        if (type.model.empty()) ImGui::TextDisabled("built in (%s)", type.shape.c_str());
                        else ImGui::TextUnformatted(type.model.substr(type.model.find_last_of("/\\") + 1).c_str());
                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%zu", t && t->foliage ? t->foliage->Count(static_cast<uint16_t>(i)) : 0);
                    }
                    ImGui::EndTable();
                }
                if (ImGui::Button("Paint in Foliage mode  (Shift+3)", ImVec2(-FLT_MIN, 0))) ctx.Modes().Enter(ctx, EditorModeId::Foliage);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Paint, erase and fill them, add types and change their rules.");
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeFoliageEditor() { return std::make_unique<FoliageEditor>(); }
}
