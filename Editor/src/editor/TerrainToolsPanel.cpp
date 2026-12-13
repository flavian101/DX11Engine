#include "dxpch.h"
#include "TerrainToolsPanel.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "scene/Heightfield.h"
#include "scene/TerrainEditing.h"
#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    namespace TerrainToolsPanel
    {
        namespace
        {
            const Preset kPresets[] = {
                { "Small    256 m  (1 m grid)",  257u, 1.0f },
                { "Medium   1 km  (2 m grid)",   513u, 2.0f },
                { "Large    2 km  (2 m grid)",  1025u, 2.0f },
                { "Huge     4 km  (4 m grid)",  1025u, 4.0f },
            };
            int  g_Preset = 1;
            bool g_Hilly = false;

            const char* ToolName(TerrainTool t)
            {
                switch (t)
                {
                case TerrainTool::Raise:   return "Raise";
                case TerrainTool::Lower:   return "Lower";
                case TerrainTool::Smooth:  return "Smooth";
                case TerrainTool::Flatten: return "Flatten";
                }
                return "";
            }
        }

        const Preset* Presets(int& count)
        {
            count = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
            return kPresets;
        }

        bool OnImGui(EditorContext& ctx, bool* open)
        {
            bool changedScene = false;
            if (open && !*open) return false;
            if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return false; }

            auto& tools = ctx.terrainTools;
            Entity selected = ctx.selection.Get();
            const bool terrainSelected = selected.IsValid() && selected.Has<TerrainComponent>();

            if (!terrainSelected)
            {
                tools.active = false;
                ImGui::TextWrapped("Select a terrain to sculpt it, or make a new one.");
                ImGui::Spacing();

                if (PropertyGrid::Begin("newterrain"))
                {
                    int count = 0;
                    const Preset* presets = Presets(count);
                    const char* names[8];
                    for (int i = 0; i < count && i < 8; ++i) names[i] = presets[i].name;
                    PropertyGrid::Combo("Size", g_Preset, names, std::min(count, 8));
                    static const char* kStart[] = { "Flat", "Gentle hills" };
                    int start = g_Hilly ? 1 : 0;
                    if (PropertyGrid::Combo("Start as", start, kStart, 2)) g_Hilly = start == 1;
                    PropertyGrid::End();
                }
                if (ImGui::Button("Create terrain", ImVec2(-FLT_MIN, 0)) && ctx.scene)
                {
                    const Preset& p = kPresets[std::clamp(g_Preset, 0, static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0])) - 1)];
                    TerrainSettings s = TerrainEditing::FlatSettings(p.samples, p.samples, p.spacing);
                    if (g_Hilly) { s.amplitude = std::min(12.0f, p.samples * p.spacing * 0.02f); s.featureSize = std::max(30.0f, p.samples * p.spacing * 0.15f); }
                    Entity e = SceneEditing::CreateTerrain(*ctx.scene, ctx.device, Entity(), s, "Terrain");
                    if (e.IsValid())
                    {
                        ctx.selection.Set(e);                                // centred on the origin, like every terrain
                        ctx.revealSelection = true;
                        tools.active = true;
                        ctx.MarkEdited();
                        changedScene = true;
                    }
                }
                ImGui::Spacing();
                PropertyGrid::Note("A region is one terrain up to 1025 x 1025 samples. For a bigger world, place several terrains side by side.");
                ImGui::End();
                return changedScene;
            }

            // ---- the tool switch ----
            const TerrainComponent& terrain = selected.Get<TerrainComponent>();
            ImGui::PushStyleColor(ImGuiCol_Button, tools.active ? EditorTheme::Colors().accent : ImGui::GetStyleColorVec4(ImGuiCol_Button));
            if (ImGui::Button(tools.active ? "Sculpting is ON   (T)" : "Start sculpting   (T)", ImVec2(-FLT_MIN, 0))) tools.active = !tools.active;
            ImGui::PopStyleColor();
            if (!tools.active) PropertyGrid::Note("Turn it on, then drag with the left button over the terrain.");

            ImGui::Spacing();
            ImGui::BeginDisabled(!tools.active);
            const TerrainTool all[] = { TerrainTool::Raise, TerrainTool::Lower, TerrainTool::Smooth, TerrainTool::Flatten };
            const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f;
            for (int i = 0; i < 4; ++i)
            {
                if (i) ImGui::SameLine();
                const bool current = tools.tool == all[i];
                if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
                char label[32];
                std::snprintf(label, sizeof(label), "%s", ToolName(all[i]));
                if (ImGui::Button(label, ImVec2(width, 0))) tools.tool = all[i];
                if (ImGui::IsItemHovered())
                {
                    static const char* kHints[] = { "Push the ground up.  (1)", "Dig.  (2)", "Soften bumps and sharp edges.  (3)",
                                                    "Pull the ground to the height where the stroke started: terraces, building plots.  (4)" };
                    ImGui::SetTooltip("%s", kHints[i]);
                }
                if (current) ImGui::PopStyleColor();
            }

            if (PropertyGrid::Begin("brush"))
            {
                bool brushChanged = false;
                brushChanged |= PropertyGrid::Float("Size", tools.brush.radius, 0.5f, TerrainBrush::kMinRadius, TerrainBrush::kMaxRadius, "%.1f m", "The brush radius. [ and ] change it in the viewport.");
                brushChanged |= PropertyGrid::Slider("Strength", tools.brush.strength, 0.0f, 1.0f, "%.2f");
                brushChanged |= PropertyGrid::Slider("Hardness", tools.brush.hardness, 0.0f, 1.0f, "%.2f");
                if (brushChanged) tools.brush.Clamp();
                PropertyGrid::End();
            }
            ImGui::EndDisabled();

            // ---- what the ground is ----
            ImGui::Spacing();
            if (PropertyGrid::Section("Ground"))
            {
                if (PropertyGrid::Begin("ground"))
                {
                    if (terrain.heightfield)
                    {
                        const Heightfield& g = *terrain.heightfield;
                        PropertyGrid::Text("Size", "%.0f m x %.0f m", g.Width(), g.Depth());
                        PropertyGrid::Text("Samples", "%u x %u  (%.2f m apart)", g.Columns(), g.Rows(), g.Spacing());
                    }
                    PropertyGrid::Text("Chunks", "%zu  (%u cells each)", terrain.chunks.size(), terrain.settings.chunkCells);
                    if (terrain.settings.source == TerrainSettings::Source::Data)
                        PropertyGrid::Text("Ground", "sculpted, version %u", terrain.settings.revision);
                    else
                        PropertyGrid::Text("Ground", "generated (the first stroke makes it sculpted)");
                    PropertyGrid::End();
                }
            }
            PropertyGrid::Note("Ctrl+Z undoes a whole stroke. Sculpted ground is saved next to the scene's project in 'terrains/' when you save the scene.");
            ImGui::End();
            return changedScene;
        }
    }
}
