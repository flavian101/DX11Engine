#include "dxpch.h"
#include "TerrainToolsPanel.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "scene/terrain/Heightfield.h"
#include "scene/foliage/FoliageModels.h"
#include "assets/model/ModelAsset.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainStitch.h"
#include "scene/TransformSystem.h"
#include "assets/AssetNames.h"
#include "PlatformDialogs.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageLoader.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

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
            float g_SeamBlend = TerrainStitch::kDefaultBlend;
            bool g_SeamHalfway = false;
            bool g_Hilly = false;

            // The terrain's own material when it is of the Terrain shading model (what the layer list edits); null otherwise.
            Material* LayerMaterial(Entity terrain)
            {
                MeshRendererComponent* r = terrain.TryGet<MeshRendererComponent>();
                if (!r || r->materials.empty() || !r->materials[0]) return nullptr;
                return r->materials[0]->GetShadingModel() == ShadingModel::Terrain ? r->materials[0].get() : nullptr;
            }

            // The material holds LINEAR colours (the shader's numbers); the swatch and the picker show display (sRGB) ones.
            float ToDisplay(float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / 2.2f); }
            float ToLinear(float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 2.2f); }

            ImVec4 LayerColor(const Material& m, uint32_t layer)          // what the layer looks like with no texture
            {
                const DirectX::XMFLOAT4& c = m.GetProperties().terrainColor[layer];
                return ImVec4(ToDisplay(c.x), ToDisplay(c.y), ToDisplay(c.z), 1.0f);
            }

            // The image files a biome preset names, relative to the project folder; one that is not there leaves the flat colour.
            std::shared_ptr<RHI::ITexture> LoadPresetImage(const std::shared_ptr<RHI::IGraphicsDevice>& device, const char* path, TextureSlot slot)
            {
                std::error_code ec;
                if (!device || !std::filesystem::exists(path, ec)) return nullptr;
                return ImageLoader::LoadForSlot(*device, path, slot);
            }

            // A preset was chosen for ground with hand painting on it: it waits here for the answer to what happens to the paint.
            constexpr const char* kPaintQuestion = "Hand painting on this terrain";
            const TerrainBiome* g_PendingBiome = nullptr;
            entt::entity        g_PendingTerrain = entt::null;

            bool g_BiomeJoined = false;       // presets go on the terrains joined to the selected one too

            std::vector<Entity> BiomeTargets(EditorContext& ctx, Entity terrain)
            {
                if (g_BiomeJoined && ctx.scene) return TerrainStitch::Connected(*ctx.scene, terrain);
                return { terrain };
            }

            bool PutBiome(EditorContext& ctx, Entity terrain, const TerrainBiome& biome, bool replaceHandPaint)
            {
                if (!ctx.scene) return false;
                bool any = false;
                for (const Entity target : BiomeTargets(ctx, terrain))       // one click, one undo step
                    any |= TerrainEditing::ApplyBiome(*ctx.scene, target, biome, replaceHandPaint, ctx.device,
                                                         [&ctx](const char* path, TextureSlot slot) { return LoadPresetImage(ctx.device, path, slot); });
                if (!any) return false;
                ctx.terrainTools.layers = TerrainBiome::kLayers;
                ctx.terrainTools.layer = std::min(ctx.terrainTools.layer, TerrainBiome::kLayers - 1);
                ctx.MarkEdited();
                return true;
            }

            // The preset buttons, and the question they ask when there is paint to lose. True when a preset was applied.
            bool BiomePresets(EditorContext& ctx, Entity selected)
            {
                bool applied = false;
                if (PropertyGrid::Section("Biome presets"))
                {
                    const auto& biomes = TerrainBiomes::All();
                    const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
                    for (size_t i = 0; i < biomes.size(); ++i)
                    {
                        if (i % 3) ImGui::SameLine();
                        const TerrainBiome& biome = biomes[i];
                        const TerrainComponent& terrain = selected.Get<TerrainComponent>();
                        const bool current = terrain.biome == biome.name;
                        if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
                        const bool clicked = ImGui::Button(biome.name, ImVec2(width, 0));
                        if (current) ImGui::PopStyleColor();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", biome.hint);
                        if (!clicked) continue;
                        bool painted = false;
                        for (Entity target : BiomeTargets(ctx, selected))
                            painted = painted || !TerrainEditing::PaintFollowsRules(target.Get<TerrainComponent>());
                        if (!painted) applied |= PutBiome(ctx, selected, biome, false);
                        else { g_PendingBiome = &biome; g_PendingTerrain = selected.Id(); }
                    }
                    const size_t joined = ctx.scene ? TerrainStitch::Connected(*ctx.scene, selected).size() - 1 : 0;
                    if (joined > 0)
                    {
                        char label[64];
                        std::snprintf(label, sizeof(label), "Also the %zu joined to it###joined", joined);
                        ImGui::Checkbox(label, &g_BiomeJoined);
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The preset goes on every terrain joined to this one, with its height bands in the same places.");
                    }
                    PropertyGrid::Note("Sets the texture layers (colours, textures, tile sizes) and their rules. Edit them below; Ctrl+Z takes a preset back.");
                }

                // (outside the section and any PushID: the popup is opened and drawn under the same id)
                if (g_PendingBiome && g_PendingTerrain != selected.Id()) g_PendingBiome = nullptr;
                if (g_PendingBiome && !ImGui::IsPopupOpen(kPaintQuestion)) ImGui::OpenPopup(kPaintQuestion);
                if (ImGui::BeginPopupModal(kPaintQuestion, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
                {
                    if (g_PendingBiome)
                    {
                        ImGui::Text("Parts of this ground were painted by hand.");
                        ImGui::Text("What should %s do with that paint?", g_PendingBiome->name);
                        ImGui::Spacing();
                        bool answered = false;
                        if (ImGui::Button("Keep my paint")) { applied |= PutBiome(ctx, selected, *g_PendingBiome, false); answered = true; }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("New layers and rules; every painted spot keeps its layer number.");
                        ImGui::SameLine();
                        if (ImGui::Button("Replace it")) { applied |= PutBiome(ctx, selected, *g_PendingBiome, true); answered = true; }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The preset's rules paint the whole ground again. Ctrl+Z brings your paint back.");
                        ImGui::SameLine();
                        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) answered = true;
                        if (answered) { g_PendingBiome = nullptr; ImGui::CloseCurrentPopup(); }
                    }
                    else ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
                return applied;
            }

            // Browse / Replace / Clear for one texture slot of the terrain's material. True when it changed something. The image is decoded
            // FOR THAT SLOT (colours as sRGB, normal maps linear).
            bool LayerTextureRow(const EditorContext& ctx, Material& m, TextureSlot slot, const char* label)
            {
                bool changed = false;
                PropertyGrid::Label(label);
                ImGui::PushID(static_cast<int>(slot));
                const bool bound = m.GetTexture(slot) != nullptr;
                if (ImGui::Button(bound ? "Replace..." : "Browse..."))
                {
                    const std::string path = PlatformDialogs::OpenImageFile();
                    if (!path.empty())
                        if (const auto& device = ctx.device)
                            if (auto texture = ImageLoader::LoadForSlot(*device, path, slot)) { m.SetTexture(slot, texture); changed = true; }
                }
                if (bound)
                {
                    PropertyGrid::SameLineIfFits("Clear");
                    if (ImGui::Button("Clear")) { m.SetTexture(slot, nullptr); changed = true; }
                }
                ImGui::PopID();
                return changed;
            }

            // The drag (or click) on a rule control that is under way, and the terrain revision it made: what makes it one undo step.
            entt::entity g_RuleDrag = entt::null;
            uint32_t     g_RuleDragRevision = 0;

            // A rule was changed: the paint follows at once, unless it has hand painting on it that this would replace.
            void FollowRules(EditorContext& ctx, Entity entity)
            {
                const TerrainComponent& terrain = entity.Get<TerrainComponent>();
                if (!ctx.scene || !TerrainEditing::PaintFollowsRules(terrain)) return;
                const bool sameDrag = g_RuleDrag == entity.Id() && g_RuleDragRevision == terrain.settings.revision;
                if (!TerrainEditing::ApplyRules(*ctx.scene, entity, ctx.device, sameDrag)) return;
                g_RuleDrag = entity.Id();
                g_RuleDragRevision = terrain.settings.revision;
            }

            const char* g_ModelProblem = nullptr;       // why the last model chosen for scattering was not taken

            // Which model one kind of plant is, on the selected terrain and those joined to it. True when it changed.
            bool FoliageModelRow(EditorContext& ctx, Entity selected, FoliageKind kind)
            {
                const TerrainComponent& t = selected.Get<TerrainComponent>();
                const size_t k = static_cast<size_t>(kind);
                const std::string current = t.foliageRules[k].model;
                const std::string shown = current.empty() ? "Built in" : current.substr(current.find_last_of("/\\") + 1);
                PropertyGrid::Label("Model");
                ImGui::TextUnformatted(shown.c_str());
                if (const FoliageModel* own = t.ownModels[k].get())
                    ImGui::TextDisabled(own->fitted == 1.0f ? "%.2f m tall at 1 x" : "%.2f m tall at 1 x (resized to fit)", own->height);

                const auto use = [&](const std::string& path, const ModelAsset* asset)
                {
                    bool any = false;
                    for (const Entity terrain : ctx.scene ? TerrainStitch::Connected(*ctx.scene, selected) : std::vector<Entity>{ selected })
                        any |= TerrainEditing::SetFoliageModel(terrain, kind, path, asset);
                    if (any) ctx.MarkEdited();
                    return any;
                };
                bool changed = false;
                PropertyGrid::Label("");
                if (ImGui::Button("Use my model...") && ctx.loadModel)
                {
                    const std::string picked = PlatformDialogs::OpenModelFile();
                    if (!picked.empty())
                    {
                        const std::string path = AssetNames::ToStoredPath(picked, ctx.projectRoot);
                        const std::shared_ptr<ModelAsset> asset = ctx.loadModel(path);
                        changed = asset && use(path, asset.get());
                        g_ModelProblem = changed ? nullptr : !asset ? "That file could not be imported (the Console says why)."
                                                                    : "That model has nothing to scatter: it needs a mesh that is not animated.";
                    }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Any model the engine imports (glTF, FBX, OBJ ...). Set its size with Smallest and Biggest.");
                if (!current.empty())
                {
                    PropertyGrid::SameLineIfFits("Built in");
                    if (ImGui::Button("Built in")) { changed |= use(std::string(), nullptr); g_ModelProblem = nullptr; }
                }
                return changed;
            }

            // The selected layer's rule: where the ground itself asks for this layer. True when something changed.
            bool LayerRuleRows(TerrainLayerRule& rule)
            {
                bool edited = PropertyGrid::Checkbox("Auto place", rule.enabled);
                if (!rule.enabled) return edited;
                edited |= PropertyGrid::Float("Min slope", rule.minSlope, 0.5f, 0.0f, 90.0f, "%.0f deg", "Only ground at least this steep (0 = no limit). Cliffs start around 35.");
                edited |= PropertyGrid::Float("Max slope", rule.maxSlope, 0.5f, 0.0f, 90.0f, "%.0f deg", "Only ground at most this steep (90 = no limit). Snow and sand do not hold on cliffs.");
                edited |= PropertyGrid::Checkbox("Only above", rule.useMinHeight);
                if (rule.useMinHeight) edited |= PropertyGrid::Float("Lowest", rule.minHeight, 0.25f, 0.0f, 0.0f, "%.1f m", "Metres above the terrain's zero: a snow line.");
                edited |= PropertyGrid::Checkbox("Only below", rule.useMaxHeight);
                if (rule.useMaxHeight) edited |= PropertyGrid::Float("Highest", rule.maxHeight, 0.25f, 0.0f, 0.0f, "%.1f m", "Metres above the terrain's zero: a shore.");
                edited |= PropertyGrid::Float("Slope blend", rule.slopeFade, 0.25f, 0.0f, 45.0f, "%.0f deg", "How softly the slope limits fade.");
                edited |= PropertyGrid::Float("Height blend", rule.heightFade, 0.25f, 0.0f, 1000.0f, "%.1f m", "How softly the height limits fade.");
                edited |= PropertyGrid::Slider("Ragged edges", rule.ragged, 0.0f, 1.0f, "%.2f");
                edited |= PropertyGrid::Float("Patch size", rule.raggedSize, 0.5f, 1.0f, 1000.0f, "%.0f m", "How wide the bumps in a ragged edge are.");
                if (edited) rule.Sanitize();
                return edited;
            }

            const char* ToolName(TerrainTool t)
            {
                switch (t)
                {
                case TerrainTool::Raise:   return "Raise";
                case TerrainTool::Lower:   return "Lower";
                case TerrainTool::Smooth:  return "Smooth";
                case TerrainTool::Flatten: return "Flatten";
                case TerrainTool::Roughen: return "Roughen";
                case TerrainTool::Erode:   return "Erode";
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
            if (!ImGui::IsAnyItemActive()) g_RuleDrag = entt::null;          // nothing held: the next change is a new undo step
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
            const TerrainTool all[] = { TerrainTool::Raise, TerrainTool::Lower, TerrainTool::Smooth, TerrainTool::Flatten, TerrainTool::Roughen, TerrainTool::Erode };
            const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
            for (int i = 0; i < 9; ++i)
            {
                if (i % 3) ImGui::SameLine();
                const bool isPaint = i == 6, isScatter = i == 7, isHole = i == 8, isSculpt = i < 6;
                const bool current = (isPaint ? tools.painting : isScatter ? tools.scattering : isHole ? tools.cutting
                                                 : (!tools.painting && !tools.scattering && !tools.cutting && tools.tool == all[i]));
                if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
                char label[32];
                std::snprintf(label, sizeof(label), "%s", isPaint ? "Paint" : isScatter ? "Scatter" : isHole ? "Hole" : ToolName(all[i]));
                if (ImGui::Button(label, ImVec2(width, 0)))
                {
                    tools.painting = isPaint;
                    tools.scattering = isScatter;
                    tools.cutting = isHole;
                    if (isSculpt) tools.tool = all[i];
                }
                if (ImGui::IsItemHovered())
                {
                    static const char* kHints[] = { "Push the ground up.  (1)", "Dig.  (2)", "Soften bumps and sharp edges.  (3)",
                                                    "Pull the ground to the height where the stroke started: terraces, building plots.  (4)",
                                                    "Break smooth slopes into rocky ridges: cliffs stop looking flat.  (8)",
                                                    "Rain runs down and cuts gullies, leaving fans below, as on real mountains.  (9)",
                                                    "Paint a texture layer onto the ground (choose the layer below).  (5)",
                                                    "Scatter rocks and plants (choose which below). Shift takes them away.  (6)",
                                                    "Cut a hole in the ground, the way into a cave. Shift fills it back.  (7)" };
                    static_assert(sizeof(kHints) / sizeof(kHints[0]) == 9);       // one for each button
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
                if (tools.tool == TerrainTool::Roughen && !tools.painting && !tools.scattering && !tools.cutting)
                    brushChanged |= PropertyGrid::Float("Feature size", tools.brush.detail, 0.25f, 1.0f, 500.0f, "%.1f m", "Metres between the ridges: small for broken rock, large for crags.");
                if (brushChanged) tools.brush.Clamp();
                PropertyGrid::End();
            }
            ImGui::EndDisabled();

            // ---- biome presets ----
            ImGui::Spacing();
            if (BiomePresets(ctx, selected)) changedScene = true;

            // ---- the texture layers ----
            ImGui::Spacing();
            if (PropertyGrid::Section("Texture layers"))
            {
                Material* layers = LayerMaterial(selected);
                if (!layers)
                {
                    PropertyGrid::Note("This terrain has one material. Texture layers let you paint grass, dirt, rock ... onto it.");
                    if (ImGui::Button("Use texture layers", ImVec2(-FLT_MIN, 0)) && ctx.scene)
                        if (TerrainEditing::UseLayers(*ctx.scene, selected, ctx.device)) { ctx.MarkEdited(); changedScene = true; }
                }
                else
                {
                    static entt::entity s_lastTerrain = entt::null;           // a different terrain: start from the layers IT has
                    if (s_lastTerrain != selected.Id()) { s_lastTerrain = selected.Id(); tools.layers = 1; }
                    TerrainLayerRules& rules = selected.Get<TerrainComponent>().rules;
                    if (TerrainBiomes::Find(terrain.biome))                  // a preset's layers are all there to be painted
                        tools.layers = std::max(tools.layers, TerrainBiome::kLayers);
                    for (uint32_t i = 1; i < kTerrainLayers; ++i)            // a layer with a rule is a layer to show
                        if (rules[i].enabled) tools.layers = std::max(tools.layers, i + 1);
                    tools.layers = std::clamp<uint32_t>(std::max(tools.layers, TerrainEditing::LayerCount(*layers)), 1u, kTerrainLayers);
                    tools.layer = std::min(tools.layer, tools.layers - 1);

                    for (uint32_t i = 0; i < tools.layers; ++i)
                    {
                        ImGui::PushID(static_cast<int>(i));
                        const bool selectedLayer = tools.layer == i;
                        const bool hasColour = layers->GetTexture(TerrainAlbedoSlot(i)) != nullptr;

                        // one line per layer: its swatch (the default colour, or "textured"), its name and which one the brush paints
                        const ImVec2 start = ImGui::GetCursorScreenPos();
                        char label[64];
                        std::snprintf(label, sizeof(label), "      %u  %s%s%s", i + 1, TerrainBiomes::Find(terrain.biome) || !hasColour ? TerrainBiomes::LayerName(terrain.biome, i) : "textured",
                                      i > 0 && rules[i].enabled ? "   [auto]" : "", selectedLayer ? "   (painting)" : "");
                        if (ImGui::Selectable(label, selectedLayer, 0, ImVec2(0, ImGui::GetTextLineHeight() + 4.0f)))
                        {
                            tools.layer = i;
                            tools.painting = true;                       // choosing a layer is choosing to paint it
                            tools.scattering = tools.cutting = false;
                        }
                        const float h = ImGui::GetTextLineHeight();
                        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(start.x + 2.0f, start.y + 1.0f), ImVec2(start.x + 2.0f + h * 1.3f, start.y + 1.0f + h),
                                                                  hasColour ? IM_COL32(150, 150, 150, 255) : ImGui::ColorConvertFloat4ToU32(LayerColor(*layers, i)), 3.0f);

                        if (selectedLayer && PropertyGrid::Begin("layer"))
                        {
                            bool edited = false;
                            edited |= LayerTextureRow(ctx, *layers, TerrainAlbedoSlot(i), "Colour");
                            edited |= LayerTextureRow(ctx, *layers, TerrainNormalSlot(i), "Normal");
                            if (!layers->GetTexture(TerrainAlbedoSlot(i)))
                            {
                                const ImVec4 shown = LayerColor(*layers, i);
                                float rgb[3] = { shown.x, shown.y, shown.z };
                                if (PropertyGrid::Color3("Flat colour", rgb))
                                {
                                    layers->SetTerrainColor(i, { ToLinear(rgb[0]), ToLinear(rgb[1]), ToLinear(rgb[2]) });
                                    edited = true;
                                }
                            }

                            DirectX::XMFLOAT4 a = layers->GetProperties().terrainTileA, b = layers->GetProperties().terrainTileB;
                            float& tile = i < 4 ? (&a.x)[i] : (&b.x)[i - 4];
                            if (PropertyGrid::Float("Tile size", tile, 0.1f, 0.1f, 1000.0f, "%.1f m", "How many metres of ground one repeat of the texture covers."))
                            {
                                layers->SetTerrainTiling(a, b);
                                edited = true;
                            }
                            PropertyGrid::End();
                            if (edited) { ctx.MarkEdited(); changedScene = true; }
                        }
                        if (selectedLayer && i > 0 && PropertyGrid::Begin("layerrule"))       // (layer 1 is the ground everywhere: no rule)
                        {
                            if (LayerRuleRows(rules[i])) { FollowRules(ctx, selected); ctx.MarkEdited(); changedScene = true; }
                            PropertyGrid::End();
                        }
                        ImGui::PopID();
                    }

                    ImGui::BeginDisabled(tools.layers >= kTerrainLayers);
                    if (ImGui::Button("Add layer", ImVec2(-FLT_MIN, 0)))
                    {
                        tools.layer = tools.layers;
                        ++tools.layers;
                        tools.painting = true;
                        tools.scattering = tools.cutting = false;
                    }
                    ImGui::EndDisabled();
                    PropertyGrid::Note("Painting a layer fades the others out under the brush. Paint layer 1 to erase.");

                    // ---- the layer rules: cliffs, sand and snow from the shape of the ground
                    ImGui::Spacing();
                    const TerrainBiome* biome = TerrainBiomes::Find(terrain.biome);
                    if (ImGui::Button(biome ? "Reset the rules to the preset" : "Suggest rock, sand and snow", ImVec2(-FLT_MIN, 0)) && terrain.heightfield)
                    {
                        float lowest = 0.0f, highest = 0.0f;
                        if (ctx.scene) TerrainEditing::HeightRange(*ctx.scene, selected, lowest, highest);     // joined terrains: the same bands
                        rules = biome ? TerrainBiomes::Rules(*biome, lowest, highest) : TerrainRules::Suggested(lowest, highest);
                        FollowRules(ctx, selected);
                        ctx.MarkEdited();
                        changedScene = true;
                    }
                    const bool follows = TerrainEditing::PaintFollowsRules(terrain);
                    ImGui::BeginDisabled(!TerrainRules::Any(rules) && !terrain.paintFromRules);
                    if (ImGui::Button("Apply rules", ImVec2(-FLT_MIN, 0)) && ctx.scene)
                        if (TerrainEditing::ApplyRules(*ctx.scene, selected, ctx.device)) { ctx.MarkEdited(); changedScene = true; }
                    ImGui::EndDisabled();
                    if (follows)
                        PropertyGrid::Note("The paint follows the rules as you change them and as you sculpt. Painting by hand stops the following.");
                    else
                        PropertyGrid::Note("There is hand painting here, so changing a rule leaves it alone. Apply rules replaces it (Ctrl+Z brings it back), and the paint follows the rules again.");
                }
            }

            // ---- rocks and plants ----
            ImGui::Spacing();
            if (PropertyGrid::Section("Rocks and plants"))
            {
                TerrainComponent& t = selected.Get<TerrainComponent>();
                for (uint32_t i = 0; i < kFoliageKinds; ++i)
                {
                    const FoliageKind kind = static_cast<FoliageKind>(i);
                    const bool chosen = tools.foliage == kind;
                    ImGui::PushID(static_cast<int>(i));
                    char label[64];
                    std::snprintf(label, sizeof(label), "%s   (%zu placed)", FoliageName(kind), t.foliage ? t.foliage->Count(kind) : 0);
                    if (ImGui::Selectable(label, chosen))
                    {
                        tools.foliage = kind;
                        tools.scattering = true;                 // choosing one is choosing to scatter it
                        tools.painting = tools.cutting = false;
                    }
                    if (chosen && PropertyGrid::Begin("foliage"))
                    {
                        if (FoliageModelRow(ctx, selected, kind)) changedScene = true;
                        FoliageRule& rule = t.foliageRules[i];
                        bool edited = false;
                        edited |= PropertyGrid::Float("Spacing", rule.spacing, 0.05f, 0.25f, 100.0f, "%.2f m", "How close two of them may stand. Used by the strokes that follow.");
                        edited |= PropertyGrid::Float("Smallest", rule.minScale, 0.01f, 0.05f, 20.0f, "%.2f x");
                        edited |= PropertyGrid::Float("Biggest", rule.maxScale, 0.01f, 0.05f, 20.0f, "%.2f x");
                        edited |= PropertyGrid::Float("Max slope", rule.maxSlope, 0.5f, 0.0f, 90.0f, "%.0f deg", "Steeper ground gets none.");
                        edited |= PropertyGrid::Float("Draw distance", rule.viewDistance, 1.0f, 5.0f, 10000.0f, "%.0f m", "Farther than this they are not drawn: what keeps a big meadow fast.");
                        edited |= PropertyGrid::Checkbox("Shadows", rule.castsShadows);
                        if (edited) { rule.Sanitize(); ctx.MarkEdited(); changedScene = true; }
                        PropertyGrid::End();
                    }
                    if (chosen && t.foliage && t.foliage->Count(kind) > 0 && ImGui::Button("Remove all of this kind", ImVec2(-FLT_MIN, 0)))
                        if (TerrainEditing::ClearFoliage(selected, kind)) { ctx.MarkEdited(); changedScene = true; }
                    ImGui::PopID();
                }
                if (g_ModelProblem) PropertyGrid::Note("%s", g_ModelProblem);
                if (PropertyGrid::Begin("scatter"))
                {
                    PropertyGrid::Checkbox("Erase", tools.erase);
                    PropertyGrid::End();
                }
                PropertyGrid::Note("Drag over the ground to fill the brush; Size, Strength and Hardness above apply. Shift-drag takes the chosen kind away. Plants are not put under water.");
            }

            if (tools.cutting)
            {
                if (PropertyGrid::Begin("holes"))
                {
                    PropertyGrid::Checkbox("Fill back", tools.erase);
                    PropertyGrid::End();
                }
                PropertyGrid::Note("Drag to cut squares of ground away; Size above applies, Shift-drag fills them again. Put a cave model under the hole. For a dark inside, turn on \"Casts shadows\" for the terrain in the Inspector.");
            }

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
                        float lowest = 0.0f, highest = 0.0f;
                        g.RangeIn(0, 0, g.Columns() - 1, g.Rows() - 1, lowest, highest);
                        PropertyGrid::Text("Heights", "%.1f m to %.1f m", lowest, highest);
                    }
                    PropertyGrid::Text("Chunks", "%zu  (%u cells each)", terrain.chunks.size(), terrain.settings.chunkCells);
                    if (terrain.settings.source == TerrainSettings::Source::Data)
                        PropertyGrid::Text("Ground", "sculpted, version %u", terrain.settings.revision);
                    else
                        PropertyGrid::Text("Ground", "generated (the first stroke makes it sculpted)");
                    PropertyGrid::End();
                }
            }
            // ---- terrains side by side (TerrainStitch). Last: adding one can move the components read above ----
            ImGui::Spacing();
            if (ctx.scene && PropertyGrid::Section("Neighbouring terrains"))
            {
                const size_t touching = TerrainStitch::Neighbours(*ctx.scene, selected).size();
                if (PropertyGrid::Begin("seams"))
                {
                    const float step = TerrainStitch::Step(*ctx.scene, selected);
                    if (step > 0.05f) PropertyGrid::Text("Touching", "%zu   (open: a step of %.1f m)", touching, step);
                    else              PropertyGrid::Text("Touching", "%zu", touching);
                    PropertyGrid::Float("Blend", g_SeamBlend, 1.0f, 0.0f, 500.0f, "%.0f m",
                                        "How far into the changed terrain a difference in height fades out when terrains are joined. A large step fades further, so that it does not become a cliff.");
                    PropertyGrid::Checkbox("Meet half way", g_SeamHalfway, "This terrain gives way too, not only its neighbours: each side takes half the step.");
                    PropertyGrid::End();
                }
                PropertyGrid::Note("Add a terrain beside this one:");
                const struct { const char* label; TerrainStitch::Side side; } sides[] = {
                    { "+X", TerrainStitch::Side::East }, { "-X", TerrainStitch::Side::West },
                    { "+Z", TerrainStitch::Side::North }, { "-Z", TerrainStitch::Side::South } };
                const float width = (ImGui::GetContentRegionAvail().x - 3 * ImGui::GetStyle().ItemSpacing.x) / 4;
                bool first = true;
                Entity added;
                for (const auto& s : sides)
                {
                    if (!first) ImGui::SameLine();
                    first = false;
                    if (ImGui::Button(s.label, ImVec2(width, 0)))
                        added = TerrainStitch::AddNeighbour(*ctx.scene, selected, s.side, g_SeamBlend, ctx.device);
                }
                ImGui::BeginDisabled(touching == 0);
                if (ImGui::Button("Join the neighbours to this one", ImVec2(-FLT_MIN, 0))
                    && TerrainStitch::JoinNeighbours(*ctx.scene, selected, g_SeamBlend, ctx.device, g_SeamHalfway) > 0)
                {
                    ctx.MarkEdited();
                    changedScene = true;
                }
                ImGui::EndDisabled();
                DirectX::XMFLOAT3 move{};
                if (touching == 0 && TerrainStitch::BesideNearest(*ctx.scene, selected, move))
                {
                    if (ImGui::Button("Line up with the nearest terrain", ImVec2(-FLT_MIN, 0)))
                    {
                        auto& transform = selected.Get<TransformComponent>();
                        transform.position = { transform.position.x + move.x, transform.position.y, transform.position.z + move.z };
                        TransformSystem::Update(*ctx.scene);
                        ctx.MarkEdited();
                        changedScene = true;
                    }
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Moves this terrain %.1f m so that the two lie edge to edge and can be joined.", std::hypot(move.x, move.z));
                }
                if (added.IsValid())
                {
                    ctx.MarkEdited();
                    changedScene = true;
                    ctx.selection.Set(added);
                    ctx.revealSelection = true;
                }
            }

            PropertyGrid::Note("Ctrl+Z undoes a whole stroke, sculpted or painted. Sculpted ground is saved next to the scene's project in 'terrains/' when you save the scene.");
            ImGui::End();
            return changedScene;
        }
    }
}
