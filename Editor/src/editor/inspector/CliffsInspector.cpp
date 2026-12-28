#include "dxpch.h"
#include "editor/inspector/CliffsInspector.h"
#include "editor/EditorContext.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "scene/Components.h"
#include "scene/terrain/CliffsComponent.h"

#include "imgui.h"
#include <algorithm>
#include <string>
#include <vector>

namespace DXEngine
{
    namespace
    {
        // Which of the terrain's layers; -1 = chosen by the terrain, 'now' is what that gives.
        bool LayerCombo(const char* label, int& layer, const TerrainComponent& terrain, int now)
        {
            std::vector<std::string> names;
            const auto nameOf = [&](int i) { return i >= 0 && i < static_cast<int>(terrain.layers.size()) ? terrain.layers[i].name : std::string("none"); };
            names.push_back("By itself (" + nameOf(now) + ")");
            for (const TerrainLayer& l : terrain.layers) names.push_back(l.name);
            std::vector<const char*> shown;
            for (const std::string& n : names) shown.push_back(n.c_str());
            int chosen = std::clamp(layer + 1, 0, static_cast<int>(shown.size()) - 1);
            if (!PropertyGrid::Combo(label, chosen, shown.data(), static_cast<int>(shown.size()))) return false;
            layer = chosen - 1;
            return true;
        }

        // The rock on a terrain's steep ground (scene/terrain/CliffsComponent.h).
        class CliffsEditor final : public ValueComponentEditor<CliffsComponent>
        {
        public:
            const char* Name() const override { return "Cliffs"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<CliffsComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return e.Has<TerrainComponent>() && !e.Has<CliffsComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<CliffsComponent>();
                return true;
            }
            void Draw(EditorContext& ctx, Entity e) override { DrawCliffs(ctx, e); }
        };
    }

    bool DrawCliffs(EditorContext& ctx, Entity e)
    {
        CliffsComponent& cliffs = e.Get<CliffsComponent>();
        CliffSettings& s = cliffs.settings;
        const TerrainComponent* terrain = e.TryGet<TerrainComponent>();
        if (!terrain) { PropertyGrid::Note("There is no terrain here: it belongs on one."); return false; }
        bool changed = false;

        if (PropertyGrid::Begin("cliffs"))
        {
            const std::vector<Cliffs::Preset>& presets = Cliffs::Presets();
            const Cliffs::Preset* now = Cliffs::PresetOf(s);
            std::vector<const char*> names{ "Custom" };
            for (const Cliffs::Preset& p : presets) names.push_back(p.name);
            int chosen = now ? static_cast<int>(now - presets.data()) + 1 : 0;
            if (PropertyGrid::Combo("Kind of rock", chosen, names.data(), static_cast<int>(names.size())) && chosen > 0)
            {
                s = Cliffs::With(s, presets[chosen - 1]);
                changed = true;
            }
            if (now && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", now->tip);
            changed |= PropertyGrid::Slider("Steeper than", s.steep, 20.0f, 80.0f, "%.0f deg", "Ground steeper than this becomes rock.");
            changed |= PropertyGrid::Slider("Stands out", s.depth, 0.1f, 8.0f, "%.1f m", "How far the rock comes out of the ground, at most.");
            changed |= PropertyGrid::Slider("Grown over", s.cover, 0.0f, 1.0f, "%.2f", "How much of its ledges the ground layer lies on.");
            if (ImGui::Button("Another one", ImVec2(-FLT_MIN, 0))) { s.seed = s.seed * 1664525u + 1013904223u; changed = true; }
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Rock shape", false) && PropertyGrid::Begin("cliff shape"))
        {
            changed |= PropertyGrid::Float("Block width", s.blockWidth, 0.05f, 0.5f, 60.0f, "%.1f m");
            changed |= PropertyGrid::Float("Block height", s.blockHeight, 0.05f, 0.5f, 60.0f, "%.1f m");
            changed |= PropertyGrid::Slider("Blocks", s.blocks, 0.0f, 1.0f, "%.2f", "How much one block stands out further than the next.");
            changed |= PropertyGrid::Slider("Layers", s.strata, 0.0f, 1.0f, "%.2f", "Beds lying on each other, each ending in a ledge.");
            changed |= PropertyGrid::Float("Layer height", s.strataHeight, 0.02f, 0.3f, 40.0f, "%.1f m");
            changed |= PropertyGrid::Slider("Layers lean", s.strataTilt, 0.0f, 60.0f, "%.0f deg");
            changed |= PropertyGrid::Slider("Cracks", s.cracks, 0.0f, 1.0f, "%.2f");
            changed |= PropertyGrid::Slider("Roughness", s.roughness, 0.0f, 1.0f, "%.2f");
            changed |= PropertyGrid::Slider("Detail", s.detail, 0.3f, 2.0f, "%.2f m", "Metres between the points of the rock. Smaller is finer, and takes longer to make and more memory.");
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Where and look", false) && PropertyGrid::Begin("cliff look"))
        {
            const CliffSettings resolved = CliffSystem::Resolved(s, *terrain);
            changed |= LayerCombo("Rock layer", s.rockLayer, *terrain, resolved.rockLayer);
            changed |= LayerCombo("On its ledges", s.ledgeLayer, *terrain, resolved.ledgeLayer);
            changed |= PropertyGrid::Checkbox("Only where painted", s.onlyPainted, "Rock only where the rock layer is painted: paint another layer over a cliff and it goes.");
            changed |= PropertyGrid::Slider("Soft edge", s.soft, 1.0f, 40.0f, "%.0f deg", "Over how many degrees the ground turns to rock.");
            changed |= PropertyGrid::Slider("Reaches past", s.reach, 0.0f, 12.0f, "%.1f m", "How far the rock goes on past the steep ground, sinking into it.");
            changed |= PropertyGrid::Slider("Shades", s.variation, 0.0f, 1.0f, "%.2f", "How much blocks and layers differ in brightness.");
            changed |= PropertyGrid::Slider("Dark cracks", s.cavity, 0.0f, 1.0f, "%.2f");
            PropertyGrid::End();
        }
        if (cliffs.runtime.job) PropertyGrid::Note("Working on the rock ... the last one is shown until it is done.");
        else if (cliffs.runtime.skin)
            PropertyGrid::Note("Rock: %zu thousand triangles up close, fewer from afar. It follows the ground as it is sculpted, and is solid when the terrain is.",
                               (cliffs.runtime.skin->Triangles() + 999) / 1000);
        else PropertyGrid::Note("No ground here is steep enough: raise a cliff, or lower \"Steeper than\".");
        if (changed) { s.Sanitize(); ctx.MarkEdited(); }
        return changed;
    }

    std::unique_ptr<IComponentEditor> MakeCliffsEditor() { return std::make_unique<CliffsEditor>(); }
}
