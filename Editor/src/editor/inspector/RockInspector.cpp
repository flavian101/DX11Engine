#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/RockMode.h"
#include "scene/rock/RockComponent.h"

#include "imgui.h"

// A rock (scene/rock): what it was made from and its size here, and the way into Rock mode, where it is shaped, sculpted and coloured.
// Its mesh is built from it, so taking the Rock away takes its mesh renderer too. Add Component > Rock makes an empty entity a boulder.
namespace DXEngine
{
    namespace
    {
        class RockEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Rock"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<RockComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext& ctx, Entity e) override
            {
                if (ctx.Modes().Active() == EditorModeId::Rock) ctx.Modes().Enter(ctx, EditorModeId::Select);
                e.Remove<RockComponent>();
                e.Remove<MeshRendererComponent>();               // its mesh was the rock's: nothing a file could name
            }
            // an entity that draws nothing yet: the rock is what it draws
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<RockComponent>() && !e.Has<MeshRendererComponent>(); }
            const char* AlsoAdds() const override { return "meshRenderer"; }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                const Rocks::Preset& boulder = Rocks::Presets().front();
                RockComponent rock;
                rock.shape = boulder.shape;
                rock.look = boulder.look;
                rock.preset = boulder.name;
                e.Add<RockComponent>(std::move(rock));
                RockSystem::Build(e, ctx.device);
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                const RockComponent& r = e.Get<RockComponent>();
                if (PropertyGrid::Begin("rock"))
                {
                    if (!r.preset.empty()) PropertyGrid::Text("From", "%s", r.preset.c_str());
                    PropertyGrid::Text("Size", "%.2f x %.2f x %.2f m", r.shape.size.x, r.shape.size.y, r.shape.size.z);
                    PropertyGrid::Text("Seed", "%u", r.shape.seed);
                    PropertyGrid::Text("Triangles", "%u%s", 20u << (2u * r.shape.detail), r.shape.faceted ? ", faceted" : "");
                    if (!r.sculpt.Empty()) PropertyGrid::Text("Sculpted", "yes");
                    if (!r.asset.empty())
                    {
                        const size_t slash = r.asset.find_last_of('/');
                        PropertyGrid::Text("File", "%s", slash == std::string::npos ? r.asset.c_str() : r.asset.c_str() + slash + 1);
                    }
                    PropertyGrid::End();
                }
                RockMode& mode = ctx.Modes().Rock();
                const bool editing = ctx.Modes().Active() == EditorModeId::Rock;
                const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
                const struct { RockMode::Tab tab; const char* label; const char* tip; } buttons[] = {
                    { RockMode::Tab::Shape, "Shape", "Its preset, seed, size and the settings that make it a stone (Rock mode)." },
                    { RockMode::Tab::Sculpt, "Sculpt", "Brushes on the rock in the viewport (Rock mode)." },
                    { RockMode::Tab::Look, "Look", "Its colours: the stone, cracks, worn edges, moss or snow on top (Rock mode)." } };
                for (size_t i = 0; i < std::size(buttons); ++i)
                {
                    if (i) ImGui::SameLine();
                    const bool lit = editing && mode.tab == buttons[i].tab;
                    if (lit) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
                    const bool clicked = ImGui::Button(buttons[i].label, ImVec2(width, 0));
                    if (lit) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", buttons[i].tip);
                    if (clicked)
                    {
                        mode.tab = buttons[i].tab;
                        ctx.Modes().Enter(ctx, EditorModeId::Rock);
                    }
                }
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeRockEditor() { return std::make_unique<RockEditor>(); }
}
