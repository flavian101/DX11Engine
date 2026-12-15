#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/EditorTheme.h"
#include "editor/PlatformDialogs.h"
#include "editor/PropertyGrid.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/LandscapeMode.h"
#include "assets/AssetNames.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainChunks.h"
#include "resources/material/Material.h"
#include "RHI/GraphicsDevice.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        // The Terrain: what the ground is made from, its texture layers (shown; they are edited in Landscape mode) and its data.
        //
        //   Ground   the numbers the ground is built from (TerrainSettings), edited on a DRAFT and built only when Apply is pressed (rebuilding
        //            a big grid for every tick of a slider would be slow). The build goes through the editor's asset bridge
        //            (EditorContext::buildTerrain), exactly as a scene load does. The draft is taken again when another entity is selected
        //            or the settings changed by something else (undo, a stroke, a scene load).
        //   Layers   the texture layers, as a list.
        //   Data     the version of the sculpted ground, and the ground out to a heightmap picture.
        // Shaping and painting are Landscape mode's: the buttons at the bottom open it on the right tab.
        class TerrainEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Terrain"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<TerrainComponent>(); }     // no remove: the entity IS the ground, delete it instead
            void OnSelect(Entity) override { m_ExportNote.clear(); m_Error.clear(); }

            void Draw(EditorContext& ctx, Entity e) override
            {
                const TerrainComponent& terrain = e.Get<TerrainComponent>();
                if (e != m_DraftEntity || terrain.settings != m_DraftSource)
                {
                    m_Draft = terrain.settings;
                    m_DraftSource = terrain.settings;
                    m_DraftEntity = e;
                    m_Error.clear();
                }
                if (PropertyGrid::Section("Ground")) Ground(ctx, e);
                if (PropertyGrid::Section("Layers")) Layers(e);
                if (PropertyGrid::Section("Data")) Data(e);

                if (!m_Error.empty())
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().danger);
                    ImGui::TextWrapped("%s", m_Error.c_str());
                    ImGui::PopStyleColor();
                }
                ImGui::Spacing();
                const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
                if (ImGui::Button("Sculpt  (Landscape)", ImVec2(width, 0)))
                {
                    ctx.Modes().Enter(ctx, EditorModeId::Landscape);
                    LandscapeMode::Tools& tools = ctx.Modes().Landscape().tools;
                    if (tools.tab != LandscapeMode::Tab::Sculpt) tools.Sculpt(tools.tool);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Raise, lower, smooth ... the ground with a brush.  (T)");
                ImGui::SameLine();
                if (ImGui::Button("Paint  (Landscape)", ImVec2(width, 0)))
                {
                    ctx.Modes().Enter(ctx, EditorModeId::Landscape);
                    ctx.Modes().Landscape().tools.Paint(ctx.Modes().Landscape().tools.layer);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Texture layers, biome presets and painting.");
            }

        private:
            void Ground(EditorContext& ctx, Entity e)
            {
                const TerrainComponent& terrain = e.Get<TerrainComponent>();
                TerrainSettings& draft = m_Draft;
                // a whole-number field (a count, a seed) in the grid's label | control layout
                const auto counter = [](const char* label, uint32_t& value, uint32_t min, uint32_t max, const char* tooltip = nullptr)
                {
                    PropertyGrid::Label(label, tooltip);
                    ImGui::PushID(label);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    const bool changed = ImGui::DragScalar("##v", ImGuiDataType_U32, &value, 0.5f, &min, &max);
                    ImGui::PopID();
                    return changed;
                };

                if (PropertyGrid::Begin("terrain"))
                {
                    static const char* kSources[] = { "Noise (hills)", "Heightmap (16-bit picture)", "Sculpted by hand" };
                    const bool wasSculpted = terrain.settings.source == TerrainSettings::Source::Data;
                    // "Sculpted" is only offered for ground that already is (the first stroke of the sculpt tools makes a terrain sculpted); the
                    // other two are the ways to START OVER from numbers, which replaces the sculpted ground (Ctrl+Z brings it back)
                    const int sourceCount = wasSculpted ? 3 : 2;
                    int source = draft.source == TerrainSettings::Source::Noise ? 0 : draft.source == TerrainSettings::Source::Heightmap ? 1 : 2;
                    if (PropertyGrid::Combo("Source", source, kSources, sourceCount))
                    {
                        draft.source = source == 0 ? TerrainSettings::Source::Noise : source == 1 ? TerrainSettings::Source::Heightmap : TerrainSettings::Source::Data;
                        if (draft.source == TerrainSettings::Source::Data) { draft.dataId = terrain.settings.dataId; draft.revision = terrain.settings.revision; }
                    }
                    const bool sculpted = draft.source == TerrainSettings::Source::Data;
                    const bool fromPicture = draft.source == TerrainSettings::Source::Heightmap;

                    if (sculpted)
                    {
                        // the grid belongs to the data: it is shown, not edited (a different size would not be the same ground)
                        PropertyGrid::Text("Grid", "%u x %u samples, %.2f m apart", terrain.settings.columns, terrain.settings.rows, terrain.settings.spacing);
                    }
                    else
                    {
                        const uint32_t lowest = fromPicture ? 0 : TerrainSettings::kMinSamples;
                        counter("Columns", draft.columns, lowest, TerrainSettings::kMaxSamples, fromPicture ? "Samples across. 0 = as many as the picture has." : "Samples across (x).");
                        counter("Rows", draft.rows, lowest, TerrainSettings::kMaxSamples, fromPicture ? "Samples deep. 0 = as many as the picture has." : "Samples deep (z).");
                        PropertyGrid::Float("Spacing", draft.spacing, 0.05f, 0.01f, 1000.0f, "%.2f m");
                    }
                    // a terrain of texture layers has no "repeat": each layer says how many metres one repeat covers (Landscape mode)
                    const MeshRendererComponent* ground = e.TryGet<MeshRendererComponent>();
                    const bool layered = ground && !ground->materials.empty() && ground->materials[0] && ground->materials[0]->GetShadingModel() == ShadingModel::Terrain;
                    if (!layered) PropertyGrid::Float("Texture repeat", draft.uvRepeat, 0.1f, 0.01f, 1000.0f, "%.1f x");
                    counter("Chunk size", draft.chunkCells, TerrainChunks::kMinCells, TerrainChunks::kMaxCells,
                            "How many cells wide each drawn piece of the ground is. Smaller pieces are culled better and rebuilt faster while sculpting; bigger ones mean fewer draws.");

                    if (!sculpted && !fromPicture)
                    {
                        counter("Seed", draft.seed, 0, 4294967295u, "The same seed always gives the same hills.");
                        PropertyGrid::Float("Hill height", draft.amplitude, 0.1f, 0.0f, 10000.0f, "%.1f m");
                        PropertyGrid::Float("Hill width", draft.featureSize, 0.5f, 0.01f, 100000.0f, "%.1f m");
                        counter("Detail", draft.octaves, 1, 8, "Layers of finer bumps on top of the hills.");
                    }
                    else if (fromPicture)
                    {
                        PropertyGrid::Label("File", "A 16-bit PNG or a raw .r16 / .raw (little endian, square). 8-bit pictures work but give 256 steps: visible terraces.");
                        ImGui::PushID("heightmapfile");
                        if (ImGui::Button("Choose...", ImVec2(-FLT_MIN, 0)))
                        {
                            const std::string picked = PlatformDialogs::OpenHeightmapFile();
                            if (!picked.empty()) draft.heightmap = AssetNames::ToStoredPath(picked, ctx.projectRoot);
                        }
                        ImGui::PopID();
                        PropertyGrid::Label("");
                        if (draft.heightmap.empty()) ImGui::TextDisabled("no file chosen");
                        else                         ImGui::TextWrapped("%s", draft.heightmap.c_str());

                        PropertyGrid::Float("Black is", draft.baseHeight, 0.1f, -10000.0f, 10000.0f, "%.1f m");
                        PropertyGrid::Float("White is", draft.heightScale, 0.1f, 0.0f, 10000.0f, "%.1f m above black");
                    }

                    TerrainSettings clean = draft;
                    clean.Sanitize();
                    if (clean.columns != 0 && clean.rows != 0)
                        PropertyGrid::Text("Size", "%.0f m x %.0f m   (%u x %u samples)", (clean.columns - 1) * clean.spacing, (clean.rows - 1) * clean.spacing, clean.columns, clean.rows);
                    else
                        PropertyGrid::Text("Size", "from the picture");
                    PropertyGrid::End();
                }

                TerrainSettings clean = draft;
                clean.Sanitize();
                const bool changed = clean != terrain.settings;
                ImGui::BeginDisabled(!changed);
                if (ImGui::Button("Apply"))
                {
                    if (!ctx.buildTerrain)
                        m_Error = "The editor cannot build terrain yet.";
                    else
                    {
                        const TerrainBuild built = ctx.buildTerrain(clean);
                        if (SceneFactory::SetTerrain(e, clean, built))
                        {
                            m_Error.clear();
                            ctx.MarkEdited();                       // the new ground is part of the scene: an undo step
                        }
                        else
                            m_Error = built.error.empty() ? std::string("The terrain could not be built.") : built.error;
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Revert")) { draft = terrain.settings; m_Error.clear(); }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled(changed ? "Not applied yet" : "Up to date");
            }

            void Layers(Entity e)
            {
                const std::vector<TerrainLayer>& layers = e.Get<TerrainComponent>().layers;
                if (layers.empty())
                {
                    PropertyGrid::Note("One material. Texture layers (grass, dirt, rock ...) are added in Landscape mode's Paint tab.");
                    return;
                }
                const float h = ImGui::GetTextLineHeight();
                for (size_t i = 0; i < layers.size(); ++i)
                {
                    const TerrainLayer& layer = layers[i];
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    const auto display = [](float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / 2.2f); };
                    const ImVec2 a(at.x, at.y + 1.0f), b(at.x + h * 1.4f, at.y + h);
                    if (layer.albedo && layer.albedo->GetNativeHandle())        // its image when it has one, else its colour
                        ImGui::GetWindowDrawList()->AddImageRounded(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(layer.albedo->GetNativeHandle()))),
                                                                    a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 3.0f);
                    else
                        ImGui::GetWindowDrawList()->AddRectFilled(a, b, ImGui::ColorConvertFloat4ToU32(ImVec4(display(layer.color.x), display(layer.color.y), display(layer.color.z), 1.0f)), 3.0f);
                    ImGui::Dummy(ImVec2(h * 1.4f, h));
                    ImGui::SameLine();
                    ImGui::Text("%zu  %s%s   %.1f m tile", i + 1, layer.name.c_str(), i > 0 && layer.rule.enabled ? "   [auto]" : "", layer.tile);
                }
                const std::string& biome = e.Get<TerrainComponent>().biome;
                if (!biome.empty()) PropertyGrid::Note("From the %s preset.", biome.c_str());
            }

            void Data(Entity e)
            {
                const TerrainComponent& terrain = e.Get<TerrainComponent>();
                if (PropertyGrid::Begin("terraindata"))
                {
                    if (terrain.settings.source == TerrainSettings::Source::Data)
                        PropertyGrid::Text("Ground", "sculpted, version %u", terrain.settings.revision);
                    else
                        PropertyGrid::Text("Ground", "generated (the first stroke makes it sculpted)");
                    if (terrain.heightfield)
                    {
                        float lowest = 0.0f, highest = 0.0f;
                        const Heightfield& g = *terrain.heightfield;
                        g.RangeIn(0, 0, g.Columns() - 1, g.Rows() - 1, lowest, highest);
                        PropertyGrid::Text("Heights", "%.1f m to %.1f m", lowest, highest);
                    }
                    PropertyGrid::End();
                }
                // the ground as it is now (not the draft) out to a picture
                if (terrain.heightfield && ImGui::Button("Export heightmap...", ImVec2(-FLT_MIN, 0)))
                {
                    const std::string path = PlatformDialogs::SaveHeightmapFile(e.Get<NameComponent>().name + ".png");
                    if (!path.empty())                               // empty: cancelled
                    {
                        TerrainBuilder::ExportedHeightmap picture;
                        std::string error;
                        if (TerrainBuilder::EncodeHeightmap(path, *terrain.heightfield, picture, &error)
                            && TerrainBuilder::WriteFile(path, picture.bytes, &error))
                        {
                            char note[256];
                            snprintf(note, sizeof(note), "Exported %u x %u samples. To load it back: Black is %.3f m, White is %.3f m above black, Spacing %.3f m.",
                                     terrain.heightfield->Columns(), terrain.heightfield->Rows(), picture.baseHeight, picture.heightScale, terrain.heightfield->Spacing());
                            m_ExportNote = note;
                            m_Error.clear();
                        }
                        else
                        {
                            m_ExportNote.clear();
                            m_Error = error;
                        }
                    }
                }
                if (!m_ExportNote.empty()) PropertyGrid::Note("%s", m_ExportNote.c_str());
                PropertyGrid::Note("Sculpted ground is saved in 'terrains/' next to the scene when the scene is saved.");
            }

            TerrainSettings m_Draft;
            TerrainSettings m_DraftSource;         // the component's settings when the draft was taken
            Entity          m_DraftEntity;
            std::string     m_Error;               // why the last Apply or export failed (empty = fine)
            std::string     m_ExportNote;          // what the last heightmap export says is needed to load it back
        };
    }

    std::unique_ptr<IComponentEditor> MakeTerrainEditor() { return std::make_unique<TerrainEditor>(); }
}
