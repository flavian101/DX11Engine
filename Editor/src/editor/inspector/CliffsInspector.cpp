#include "dxpch.h"
#include "editor/inspector/CliffsInspector.h"
#include "editor/EditorContext.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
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
        FieldRows rows = FieldRows::Of<CliffsComponent>(ctx, e);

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
            for (const char* key : { "steep", "depth", "cover" }) changed |= rows.Row(key);
            rows.Leave({ "seed" });
            if (ImGui::Button("Another one", ImVec2(-FLT_MIN, 0))) { s.seed = s.seed * 1664525u + 1013904223u; changed = true; }
            PropertyGrid::End();
        }
        rows.BeginGroup("Rock shape", false);
        for (const char* key : { "blockWidth", "blockHeight", "blocks", "strata", "strataHeight", "strataTilt", "cracks", "roughness", "detail" }) changed |= rows.Row(key);
        rows.EndGroup();
        rows.Leave({ "rockLayer", "ledgeLayer" });
        if (rows.BeginGroup("Where and look", false))
        {
            const CliffSettings resolved = CliffSystem::Resolved(s, *terrain);
            changed |= LayerCombo("Rock layer", s.rockLayer, *terrain, resolved.rockLayer);
            changed |= LayerCombo("On its ledges", s.ledgeLayer, *terrain, resolved.ledgeLayer);
        }
        for (const char* key : { "onlyPainted", "soft", "reach", "variation", "cavity" }) changed |= rows.Row(key);
        rows.EndGroup();
        changed |= rows.Rest();
        const CliffsRuntime& now = e.Runtime<CliffsComponent>();
        if (now.job) PropertyGrid::Note("Working on the rock ... the last one is shown until it is done.");
        else if (now.skin)
            PropertyGrid::Note("Rock: %zu thousand triangles up close, fewer from afar. It follows the ground as it is sculpted, and is solid when the terrain is.",
                               (now.skin->Triangles() + 999) / 1000);
        else PropertyGrid::Note("No ground here is steep enough: raise a cliff, or lower \"Steeper than\".");
        if (changed) { s.Sanitize(); ctx.MarkEdited(); }
        return changed;
    }

    std::unique_ptr<IComponentEditor> MakeCliffsEditor() { return std::make_unique<CliffsEditor>(); }
}
