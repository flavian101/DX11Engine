#include "dxpch.h"
#include "editor/modes/LandscapeMode.h"
#include "assets/AssetNames.h"
#include "editor/AssetPicker.h"
#include "editor/EditorTheme.h"
#include "editor/inspector/CliffsInspector.h"
#include "editor/PlatformDialogs.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "resources/material/Material.h"
#include "RHI/GraphicsDevice.h"
#include "resources/texture/ImageLoader.h"
#include "scene/terrain/Heightfield.h"
#include "core/LoadProgress.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/TransformSystem.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace DXEngine
{
    namespace
    {
        const LandscapeMode::Preset kPresets[] = {
            { "Small    256 m  (1 m grid)",  257u, 1.0f },
            { "Medium   1 km  (2 m grid)",   513u, 2.0f },
            { "Large    2 km  (2 m grid)",  1025u, 2.0f },
            { "Huge     4 km  (4 m grid)",  1025u, 4.0f },
        };

        constexpr const char* kPaintQuestion = "Hand painting on this terrain";

        Entity SelectedTerrain(const EditorContext& ctx)
        {
            const Entity e = ctx.selection.Get();
            return e.IsValid() && e.Has<TerrainComponent>() ? e : Entity();
        }

        // Whether the terrain draws texture layers: it has layers, and the material derived from them (Terrain shading model).
        bool HasLayers(Entity terrain)
        {
            const MeshRendererComponent* r = terrain.TryGet<MeshRendererComponent>();
            if (terrain.Get<TerrainComponent>().layers.empty() || !r || r->materials.empty() || !r->materials[0]) return false;
            return r->materials[0]->GetShadingModel() == ShadingModel::Terrain;
        }

        // Layers hold LINEAR colours (the shader's numbers); the swatch and the picker show display (sRGB) ones.
        float ToDisplay(float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / 2.2f); }
        float ToLinear(float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 2.2f); }

        ImVec4 LayerColor(const TerrainLayer& layer)          // what the layer looks like with no image
        {
            return ImVec4(ToDisplay(layer.color.x), ToDisplay(layer.color.y), ToDisplay(layer.color.z), 1.0f);
        }

        // The image a biome preset names (a stored name: "engine:content/terrain/grass.jpg" is the engine's own); one that is not there
        // leaves the flat colour.
        std::shared_ptr<RHI::ITexture> LoadPresetImage(const std::shared_ptr<RHI::IGraphicsDevice>& device, const char* name, TextureSlot slot)
        {
            std::error_code ec;
            const std::string path = AssetNames::FromStoredPath(name, std::filesystem::current_path(ec).generic_string());
            if (!device || !std::filesystem::exists(path, ec)) return nullptr;
            return ImageLoader::LoadForSlot(*device, path, slot);
        }

        // One image of a layer, chosen from the project (AssetPicker: the list, a drop from the Content Browser, or a file copied in).
        // True when it changed something. The image is decoded FOR the shader slot it goes to (colours as sRGB, normal maps linear).
        // 'key': the image's name in TerrainLayer::missing (it is named, but was not there).
        bool LayerTextureRow(const EditorContext& ctx, TerrainLayer& layer, const char* key, std::shared_ptr<RHI::ITexture>& image, TextureSlot slot, const char* label)
        {
            const auto missing = layer.missing.find(key);
            std::string path = missing != layer.missing.end() ? missing->second : image ? image->GetDebugName() : std::string();
            AssetPicker::Options options;
            options.kind = AssetPicker::Kind::Texture;
            options.importFolder = "textures/terrain";
            options.notLoaded = missing != layer.missing.end();
            options.preview = image && image->GetNativeHandle() ? static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(image->GetNativeHandle())) : 0;
            if (!AssetPicker::Row(label, path, options)) return false;
            if (path.empty()) { image.reset(); layer.missing.erase(key); return true; }
            if (!ctx.device) return false;
            std::error_code ec;
            auto texture = ImageLoader::LoadForSlot(*ctx.device, AssetNames::FromStoredPath(path, std::filesystem::current_path(ec).generic_string()), slot);
            if (!texture) return false;                                  // (the loader logged why)
            image = std::move(texture);
            layer.missing.erase(key);
            return true;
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

    const LandscapeMode::Preset* LandscapeMode::Presets(int& count)
    {
        count = static_cast<int>(std::size(kPresets));
        return kPresets;
    }

    bool LandscapeMode::ShowsGizmo(const EditorContext& ctx) const
    {
        return !SelectedTerrain(ctx).IsValid() || tools.tab == Tab::Manage;
    }

    // ---------------------------------------------------------------- the brush in the viewport
    TerrainEditing::BrushAction LandscapeMode::CurrentAction() const
    {
        using TerrainEditing::BrushAction;
        const bool shift = ImGui::GetIO().KeyShift;
        if (tools.Painting() && tools.blending) return BrushAction::Blend(tools.biome);
        if (tools.Painting()) return BrushAction::Paint(tools.layer);
        if (tools.cutting)    return BrushAction::Hole(tools.fill || shift);
        TerrainTool tool = tools.tool;                                     // Shift: the other way
        if (shift && tool == TerrainTool::Raise) tool = TerrainTool::Lower;
        else if (shift && tool == TerrainTool::Lower) tool = TerrainTool::Raise;
        return BrushAction::Sculpt(tool);
    }

    bool LandscapeMode::OnViewport(EditorContext& ctx, const ViewportInput& in)
    {
        Entity terrain = SelectedTerrain(ctx);
        if (!terrain.IsValid() || tools.tab == Tab::Manage)
        {
            m_Tool.End(ctx);
            if (!ctx.flying)
                in.Hint(ImGui::GetWindowDrawList(), terrain.IsValid() ? "Landscape, Manage: the gizmo moves the terrain   |   Sculpt and Paint tabs: the brushes   |   Esc: Select"
                                                                      : "Landscape: select a terrain to shape it, or make one in the Tools window   |   Esc: Select");
            return false;                       // the left button picks, as in Select mode
        }

        TerrainBrushTool::Look look;
        look.acrossJoins = tools.Sculpting();
        look.color = tools.Painting() && tools.blending ? IM_COL32(210, 170, 255, 230) : tools.Painting() ? IM_COL32(120, 230, 255, 230)
                   : tools.cutting ? IM_COL32(255, 140, 120, 230) : IM_COL32(255, 255, 255, 230);
        const bool owns = m_Tool.Update(ctx, in, terrain, m_Brush, CurrentAction(), look);
        if (!ctx.flying)
        {
            char hint[200];
            if (tools.Painting() && tools.blending)
            {
                const TerrainComponent& t = terrain.Get<TerrainComponent>();
                const std::string name = tools.biome == 0 ? (t.biome.empty() ? std::string("its own layers") : t.biome)
                                       : tools.biome <= t.blends.size() ? (t.blends[tools.biome - 1].biome.empty() ? "biome " + std::to_string(tools.biome) : t.blends[tools.biome - 1].biome)
                                       : std::string();
                std::snprintf(hint, sizeof(hint), "Blend in %s: drag on the ground   |   [ ] or Ctrl+wheel: size   |   Esc: Select", name.c_str());
            }
            else if (tools.Painting())
            {
                const auto& layers = terrain.Get<TerrainComponent>().layers;
                std::snprintf(hint, sizeof(hint), "Paint %s: drag on the ground   |   1-8 layer   |   [ ] or Ctrl+wheel: size   |   Esc: Select",
                              tools.layer < layers.size() ? layers[tools.layer].name.c_str() : "");
            }
            else
                std::snprintf(hint, sizeof(hint), "%s: drag on the ground   |   1-7 tools   |   [ ] or Ctrl+wheel: size   |   %s   |   Esc: Select",
                              tools.cutting ? "Hole" : ToolName(tools.tool),
                              tools.cutting ? "Shift: fill back" : tools.tool == TerrainTool::Raise ? "Shift: lower"
                                            : tools.tool == TerrainTool::Lower ? "Shift: raise" : "Ctrl+Z: undo a stroke");
            in.Hint(ImGui::GetWindowDrawList(), hint);
        }
        return owns;
    }

    bool LandscapeMode::HandleKeys(EditorContext& ctx)
    {
        const ImGuiIO& io = ImGui::GetIO();
        Entity terrain = SelectedTerrain(ctx);
        if (io.KeyShift || io.KeyCtrl || !terrain.IsValid()) return false;      // (Shift+number switches modes)
        const ImGuiKey numbers[] = { ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5, ImGuiKey_6, ImGuiKey_7, ImGuiKey_8 };
        if (tools.tab == Tab::Sculpt)
        {
            const TerrainTool sculpt[] = { TerrainTool::Raise, TerrainTool::Lower, TerrainTool::Smooth, TerrainTool::Flatten, TerrainTool::Roughen, TerrainTool::Erode };
            for (size_t i = 0; i < std::size(sculpt); ++i)
                if (ImGui::IsKeyPressed(numbers[i], false)) { m_Tool.End(ctx); tools.Sculpt(sculpt[i]); }
            if (ImGui::IsKeyPressed(ImGuiKey_7, false)) { m_Tool.End(ctx); tools.Cut(); }
        }
        else if (tools.tab == Tab::Paint)
        {
            const size_t count = terrain.Get<TerrainComponent>().layers.size();
            for (size_t i = 0; i < std::size(numbers) && i < count; ++i)
                if (ImGui::IsKeyPressed(numbers[i], false)) { m_Tool.End(ctx); tools.Paint(static_cast<uint32_t>(i)); }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true))  m_Brush.radius *= 0.9f;
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, true)) m_Brush.radius *= 1.1f;
        m_Brush.Clamp();
        return false;
    }

    // ---------------------------------------------------------------- the panel
    std::vector<Entity> LandscapeMode::BiomeTargets(EditorContext& ctx, Entity terrain) const
    {
        if (m_BiomeJoined && ctx.scene) return TerrainStitch::Connected(*ctx.scene, terrain);
        return { terrain };
    }

    bool LandscapeMode::PutBiome(EditorContext& ctx, Entity terrain, const TerrainBiome& biome, bool replaceHandPaint)
    {
        if (!ctx.scene) return false;
        bool any = false;
        const std::vector<Entity> targets = BiomeTargets(ctx, terrain);
        for (const Entity target : targets)       // one click, one undo step
            any |= TerrainEditing::ApplyBiome(*ctx.scene, target, biome, replaceHandPaint, ctx.device,
                                                 [&ctx](const char* path, TextureSlot slot) { return LoadPresetImage(ctx.device, path, slot); });
        if (!any) return false;
        BlendAcrossJoins(ctx, targets);              // a neighbour of another biome now blends into it (the same: a blend there goes)
        tools.layer = std::min<uint32_t>(tools.layer, static_cast<uint32_t>(terrain.Get<TerrainComponent>().layers.size()) - 1);
        ctx.MarkEdited();
        return true;
    }

    // The preset buttons, and the question they ask when there is paint to lose. True when a preset was applied.
    bool LandscapeMode::BiomePresets(EditorContext& ctx, Entity selected)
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
                else { m_PendingBiome = &biome; m_PendingTerrain = selected.Id(); }
            }
            const size_t joined = ctx.scene ? TerrainStitch::Connected(*ctx.scene, selected).size() - 1 : 0;
            if (joined > 0)
            {
                char label[64];
                std::snprintf(label, sizeof(label), "Also the %zu joined to it###joined", joined);
                ImGui::Checkbox(label, &m_BiomeJoined);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The preset goes on every terrain joined to this one, with its height bands in the same places.");
            }
            PropertyGrid::Note("Sets the texture layers (colours, textures, tile sizes) and their rules. Edit them below; Ctrl+Z takes a preset back.");
        }

        // (outside the section and any PushID: the popup is opened and drawn under the same id)
        if (m_PendingBiome && m_PendingTerrain != selected.Id()) m_PendingBiome = nullptr;
        if (m_PendingBiome && !ImGui::IsPopupOpen(kPaintQuestion)) ImGui::OpenPopup(kPaintQuestion);
        if (ImGui::BeginPopupModal(kPaintQuestion, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            if (m_PendingBiome)
            {
                ImGui::Text("Parts of this ground were painted by hand.");
                ImGui::Text("What should %s do with that paint?", m_PendingBiome->name);
                ImGui::Spacing();
                bool answered = false;
                if (ImGui::Button("Keep my paint")) { applied |= PutBiome(ctx, selected, *m_PendingBiome, false); answered = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("New layers and rules; every painted spot keeps its layer number.");
                ImGui::SameLine();
                if (ImGui::Button("Replace it")) { applied |= PutBiome(ctx, selected, *m_PendingBiome, true); answered = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The preset's rules paint the whole ground again. Ctrl+Z brings your paint back.");
                ImGui::SameLine();
                if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) answered = true;
                if (answered) { m_PendingBiome = nullptr; ImGui::CloseCurrentPopup(); }
            }
            else ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        return applied;
    }

    void LandscapeMode::BlendAcrossJoins(EditorContext& ctx, const std::vector<Entity>& terrains)
    {
        if (!ctx.scene || !m_BlendJoins) return;
        for (const Entity terrain : terrains)
            TerrainEditing::BlendJoins(*ctx.scene, terrain, m_BlendBand, ctx.device);
    }

    // The biomes the terrain draws (TerrainBlend): its own and up to three more, each a brush that paints where its layers fill the ground.
    bool LandscapeMode::BiomeBlending(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        if (!PropertyGrid::Section("Biome blend", false)) return false;
        TerrainComponent& terrain = selected.Get<TerrainComponent>();
        if (tools.biome > terrain.blends.size()) tools.biome = 0;
        const float h = ImGui::GetTextLineHeight();
        const auto row = [&](uint32_t index, const std::string& name, const std::vector<TerrainLayer>& layers)
        {
            ImGui::PushID(static_cast<int>(index));
            const ImVec2 start = ImGui::GetCursorScreenPos();
            char label[128];
            std::snprintf(label, sizeof(label), "%*s%s", static_cast<int>(layers.size() * 2 + 4), "", name.c_str());
            if (ImGui::Selectable(label, tools.blending && tools.biome == index, 0, ImVec2(0, h + 6.0f))) tools.Blend(index);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(index == 0 ? "Paint the terrain's own layers back in." : "Paint where %s fills the ground.", name.c_str());
            for (size_t i = 0; i < layers.size(); ++i)          // its layers' colours, in role order
            {
                const ImVec2 a(start.x + 2.0f + static_cast<float>(i) * h * 0.8f, start.y + 3.0f), b(a.x + h * 0.7f, start.y + 3.0f + h);
                ImGui::GetWindowDrawList()->AddRectFilled(a, b, ImGui::ColorConvertFloat4ToU32(LayerColor(layers[i])), 2.0f);
            }
            ImGui::PopID();
        };
        row(0, terrain.biome.empty() ? std::string("Its own layers") : terrain.biome + "  (its own)", terrain.layers);
        for (uint32_t s = 0; s < terrain.blends.size(); ++s)
            row(s + 1, terrain.blends[s].biome.empty() ? "Biome " + std::to_string(s + 1) : terrain.blends[s].biome, terrain.blends[s].layers);

        // another biome to paint in: a preset
        const auto& biomes = TerrainBiomes::All();
        const char* names[TerrainBiomes::kCount];
        for (size_t i = 0; i < biomes.size(); ++i) names[i] = biomes[i].name;
        const bool full = terrain.blends.size() >= TerrainBlend::kMaxSets;
        ImGui::BeginDisabled(full);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
        ImGui::Combo("##addbiome", &m_AddBiome, names, static_cast<int>(biomes.size()));
        ImGui::SameLine();
        if (ImGui::Button("Add biome", ImVec2(-FLT_MIN, 0)) && ctx.scene)
        {
            const TerrainBiome& biome = biomes[static_cast<size_t>(std::clamp(m_AddBiome, 0, static_cast<int>(biomes.size()) - 1))];
            const TerrainBlendSet set = TerrainEditing::PresetBlendSet(*ctx.scene, selected, biome,
                                                                        [&ctx](const char* path, TextureSlot slot) { return LoadPresetImage(ctx.device, path, slot); });
            const int index = TerrainEditing::AddBlendSet(selected, set);
            if (index > 0)
            {
                tools.Blend(static_cast<uint32_t>(index));
                ctx.MarkEdited();
                changedScene = true;
            }
        }
        ImGui::EndDisabled();
        if (full) PropertyGrid::Note("A terrain draws its own biome and up to %u more.", TerrainBlend::kMaxSets);
        PropertyGrid::Note("Choose a biome and paint: its layers take over the ground under the brush, the cliffs, sand and snow following its rules. "
                           "Terrains of different biomes blend across a join by themselves (Manage tab).");
        return changedScene;
    }

    // A rule was changed: the paint follows at once, unless it has hand painting on it that this would replace.
    void LandscapeMode::FollowRules(EditorContext& ctx, Entity entity)
    {
        const TerrainComponent& terrain = entity.Get<TerrainComponent>();
        if (!ctx.scene || !TerrainEditing::PaintFollowsRules(terrain)) return;
        const bool sameDrag = m_RuleDrag == entity.Id() && m_RuleDragRevision == terrain.settings.revision;
        if (!TerrainEditing::ApplyRules(*ctx.scene, entity, ctx.device, sameDrag)) return;
        m_RuleDrag = entity.Id();
        m_RuleDragRevision = terrain.settings.revision;
    }

    bool LandscapeMode::CreatePanel(EditorContext& ctx)
    {
        bool changedScene = false;
        ImGui::TextWrapped("Select a terrain to shape it, or make a new one.");
        ImGui::Spacing();
        if (PropertyGrid::Begin("newterrain"))
        {
            const char* names[std::size(kPresets)];
            for (size_t i = 0; i < std::size(kPresets); ++i) names[i] = kPresets[i].name;
            PropertyGrid::Combo("Size", m_Preset, names, static_cast<int>(std::size(kPresets)));
            static const char* kStart[] = { "Flat", "Gentle hills" };
            int start = m_Hilly ? 1 : 0;
            if (PropertyGrid::Combo("Start as", start, kStart, 2)) m_Hilly = start == 1;
            PropertyGrid::End();
        }
        if (ImGui::Button("Create terrain", ImVec2(-FLT_MIN, 0)) && ctx.scene)
        {
            const Preset& p = kPresets[std::clamp(m_Preset, 0, static_cast<int>(std::size(kPresets)) - 1)];
            TerrainSettings s = TerrainEditing::FlatSettings(p.samples, p.samples, p.spacing);
            if (m_Hilly) { s.amplitude = std::min(12.0f, p.samples * p.spacing * 0.02f); s.featureSize = std::max(30.0f, p.samples * p.spacing * 0.15f); }
            Entity e = SceneEditing::CreateTerrain(*ctx.scene, ctx.device, Entity(), s, "Terrain");
            if (e.IsValid())
            {
                ctx.selection.Set(e);                                // centred on the origin, like every terrain
                ctx.revealSelection = true;
                ctx.MarkEdited();
                changedScene = true;
            }
        }
        ImGui::Spacing();
        PropertyGrid::Note("A region is one terrain up to 1025 x 1025 samples. For a bigger world, place several terrains side by side.");
        return changedScene;
    }

    // The texture layers as a palette: one row each (its swatch, number and name), the one the brush paints lit. Add, move up and down,
    // remove under it. True when it changed the scene.
    bool LandscapeMode::LayerPalette(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        std::vector<TerrainLayer>& layers = selected.Get<TerrainComponent>().layers;
        const uint32_t count = static_cast<uint32_t>(layers.size());
        tools.layer = std::min(tools.layer, count - 1);
        const float h = ImGui::GetTextLineHeight();
        for (uint32_t i = 0; i < count; ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            const TerrainLayer& layer = layers[i];
            const ImVec2 start = ImGui::GetCursorScreenPos();
            char label[96];
            std::snprintf(label, sizeof(label), "       %u   %s%s", i + 1, layer.name.c_str(), i > 0 && layer.rule.enabled ? "   [auto]" : "");
            if (ImGui::Selectable(label, !tools.blending && tools.layer == i, 0, ImVec2(0, h + 6.0f))) tools.Paint(i);     // choosing a layer is choosing to paint it
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Paint %s.  (%u)", layer.name.c_str(), i + 1);
            {
                // its image when it has one, else its colour
                const ImVec2 a(start.x + 2.0f, start.y + 2.0f), b(start.x + 2.0f + h * 1.6f, start.y + 4.0f + h);
                if (layer.albedo && layer.albedo->GetNativeHandle())
                    ImGui::GetWindowDrawList()->AddImageRounded(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(layer.albedo->GetNativeHandle()))),
                                                                a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 3.0f);
                else
                    ImGui::GetWindowDrawList()->AddRectFilled(a, b, ImGui::ColorConvertFloat4ToU32(LayerColor(layer)), 3.0f);
            }
            ImGui::PopID();
        }

        // add, up, down, remove: the last three act on the chosen layer, as one undo step each, and its paint goes with it
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f;
        const uint32_t chosen = tools.layer;
        ImGui::BeginDisabled(count >= TerrainLayers::kMaxLayers);
        if (ImGui::Button("Add", ImVec2(width, 0)) && ctx.scene)
        {
            TerrainLayers::Grow(layers, count + 1);
            TerrainEditing::SyncLayers(*ctx.scene, selected, ctx.device);
            tools.Paint(count);
            ctx.MarkEdited();
            changedScene = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(chosen == 0);
        if (ImGui::Button("Up", ImVec2(width, 0)) && ctx.scene && TerrainEditing::MoveLayer(*ctx.scene, selected, chosen, chosen - 1, ctx.device))
        {
            tools.Paint(chosen - 1);
            ctx.MarkEdited();
            changedScene = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Layer 1 is the ground wherever nothing else is painted.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(chosen + 1 >= count);
        if (ImGui::Button("Down", ImVec2(width, 0)) && ctx.scene && TerrainEditing::MoveLayer(*ctx.scene, selected, chosen, chosen + 1, ctx.device))
        {
            tools.Paint(chosen + 1);
            ctx.MarkEdited();
            changedScene = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(count < 2);
        if (ImGui::Button("Remove", ImVec2(width, 0)) && ctx.scene && TerrainEditing::RemoveLayer(*ctx.scene, selected, chosen, ctx.device))
        {
            tools.Paint(std::min<uint32_t>(chosen, static_cast<uint32_t>(layers.size()) - 1));
            ctx.MarkEdited();
            changedScene = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Takes the chosen layer and its paint away (the ground under it shows layer 1). Ctrl+Z brings it back.");
        ImGui::EndDisabled();
        return changedScene;
    }

    // The chosen layer: its name, images, flat colour and tile size. True when it changed the scene.
    bool LandscapeMode::LayerDetails(EditorContext& ctx, Entity selected)
    {
        std::vector<TerrainLayer>& layers = selected.Get<TerrainComponent>().layers;
        if (tools.layer >= layers.size() || !PropertyGrid::Begin("layer")) return false;
        const uint32_t i = tools.layer;
        TerrainLayer& layer = layers[i];
        bool edited = false;
        char name[64];
        std::snprintf(name, sizeof(name), "%s", layer.name.c_str());
        PropertyGrid::Label("Name");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText("##name", name, sizeof(name))) { layer.name = name; edited = true; }
        edited |= LayerTextureRow(ctx, layer, "albedo", layer.albedo, TerrainAlbedoSlot(i), "Colour");
        edited |= LayerTextureRow(ctx, layer, "normal", layer.normal, TerrainNormalSlot(i), "Normal");
        // the rest of the layer as a surface (a scanned ground material's maps): read as plain numbers, like a material's data maps
        edited |= LayerTextureRow(ctx, layer, "roughnessMap", layer.roughnessMap, TextureSlot::Roughness, "Roughness map");
        edited |= LayerTextureRow(ctx, layer, "occlusion", layer.occlusionMap, TextureSlot::AmbientOcclusion, "Occlusion");
        edited |= LayerTextureRow(ctx, layer, "height", layer.heightMap, TextureSlot::Height, "Height");
        if (!layer.albedo)
        {
            float rgb[3] = { ToDisplay(layer.color.x), ToDisplay(layer.color.y), ToDisplay(layer.color.z) };
            if (PropertyGrid::Color3("Flat colour", rgb))
            {
                layer.color = { ToLinear(rgb[0]), ToLinear(rgb[1]), ToLinear(rgb[2]) };
                edited = true;
            }
        }
        edited |= PropertyGrid::Float("Tile size", layer.tile, 0.1f, TerrainLayers::kMinTile, 1000.0f, "%.1f m",
                                      "How many metres of ground one repeat of the texture covers.");
        edited |= PropertyGrid::Slider("Roughness", layer.roughness, 0.0f, 1.0f, "%.2f");
        // the height map moving the ground itself (the GPU terrain adds vertices between the samples up close for it)
        ImGui::BeginDisabled(!layer.heightMap);
        edited |= PropertyGrid::Float("Displacement", layer.displacement, 0.01f, 0.0f, TerrainLayers::kMaxDisplacement, "%.2f m",
                                      layer.heightMap ? "Moves the ground up and down by the Height map: metres from its black to its white\n"
                                                        "(mid-grey stays put). 0 = the Height map only decides where layers meet.\n"
                                                        "Stones, ruts and roots stand out of the ground up close; the Normal map shades them."
                                                      : "Needs a Height map.");
        ImGui::EndDisabled();
        // (the whole terrain's, shown with its layers because it is about how they meet)
        float& blend = selected.Get<TerrainComponent>().heightBlend;
        const bool blendChanged = PropertyGrid::Slider("Height blending", blend, 0.0f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How much the layers' Height maps decide where one gives way to another:\n0 = the paint alone, 1 = crisp edges (stones standing out of sand).\nOnly layers with a Height map take part. For the whole terrain.");
        PropertyGrid::End();
        if (blendChanged) ctx.MarkEdited();                 // (the material takes it from the terrain every frame: nothing to sync)
        if (!edited || !ctx.scene) return blendChanged;
        TerrainEditing::SyncLayers(*ctx.scene, selected, ctx.device);       // the material is derived from the layers again
        ctx.MarkEdited();
        return true;
    }

    // Where the ground itself asks for the chosen layer (cliffs, sand, snow), and the buttons that apply the rules. True when it changed the scene.
    bool LandscapeMode::LayerRules(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        const TerrainComponent& terrain = selected.Get<TerrainComponent>();
        std::vector<TerrainLayer>& layers = selected.Get<TerrainComponent>().layers;
        if (tools.layer > 0 && tools.layer < layers.size() && PropertyGrid::Begin("layerrule"))       // (layer 1 is the ground everywhere: no rule)
        {
            if (LayerRuleRows(layers[tools.layer].rule)) { FollowRules(ctx, selected); ctx.MarkEdited(); changedScene = true; }
            PropertyGrid::End();
        }
        else if (tools.layer == 0)
            PropertyGrid::Note("Layer 1 is the ground wherever no other layer is painted or placed by a rule.");

        const TerrainBiome* biome = TerrainBiomes::Find(terrain.biome);
        if (ImGui::Button(biome ? "Reset the rules to the preset" : "Suggest rock, sand and snow", ImVec2(-FLT_MIN, 0)) && terrain.heightfield)
        {
            float lowest = 0.0f, highest = 0.0f;
            if (ctx.scene) TerrainEditing::HeightRange(*ctx.scene, selected, lowest, highest);     // joined terrains: the same bands
            TerrainLayers::SetRules(layers, biome ? TerrainBiomes::Rules(*biome, lowest, highest) : TerrainRules::Suggested(lowest, highest));
            if (ctx.scene) TerrainEditing::SyncLayers(*ctx.scene, selected, ctx.device);     // (a rule may have added a layer)
            FollowRules(ctx, selected);
            ctx.MarkEdited();
            changedScene = true;
        }
        const bool follows = TerrainEditing::PaintFollowsRules(terrain);
        ImGui::BeginDisabled(!TerrainLayers::AnyRule(layers) && !terrain.paintFromRules);
        if (ImGui::Button("Apply rules", ImVec2(-FLT_MIN, 0)) && ctx.scene)
            if (TerrainEditing::ApplyRules(*ctx.scene, selected, ctx.device)) { ctx.MarkEdited(); changedScene = true; }
        ImGui::EndDisabled();
        if (follows)
            PropertyGrid::Note("The paint follows the rules as you change them and as you sculpt. Painting by hand stops the following.");
        else
            PropertyGrid::Note("There is hand painting here, so changing a rule leaves it alone. Apply rules replaces it (Ctrl+Z brings it back), and the paint follows the rules again.");
        return changedScene;
    }

    // Terrains side by side (TerrainStitch). Drawn last: adding one can move the components read above.
    bool LandscapeMode::NeighboursSection(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        if (!ctx.scene || !PropertyGrid::Section("Neighbouring terrains")) return false;
        const size_t touching = TerrainStitch::Neighbours(*ctx.scene, selected).size();
        if (PropertyGrid::Begin("seams"))
        {
            const float step = TerrainStitch::Step(*ctx.scene, selected);
            if (step > 0.05f) PropertyGrid::Text("Touching", "%zu   (open: a step of %.1f m)", touching, step);
            else              PropertyGrid::Text("Touching", "%zu", touching);
            PropertyGrid::Float("Blend", m_SeamBlend, 1.0f, 0.0f, 500.0f, "%.0f m",
                                "How far into the changed terrain a difference in height fades out when terrains are joined. A large step fades further, so that it does not become a cliff.");
            PropertyGrid::Checkbox("Meet half way", m_SeamHalfway, "This terrain gives way too, not only its neighbours: each side takes half the step.");
            PropertyGrid::Checkbox("Blend biomes", m_BlendJoins,
                                   "Joined terrains of different biomes fade into each other over the band below, instead of meeting in a line.\n"
                                   "Done when terrains are joined and when a biome preset is put on one of them.");
            ImGui::BeginDisabled(!m_BlendJoins);
            PropertyGrid::Float("Biome band", m_BlendBand, 1.0f, 2.0f, 500.0f, "%.0f m", "How far each biome reaches into the other terrain across a join.");
            ImGui::EndDisabled();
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
                added = TerrainStitch::AddNeighbour(*ctx.scene, selected, s.side, m_SeamBlend, ctx.device);
        }
        ImGui::BeginDisabled(touching == 0);
        if (ImGui::Button("Join the neighbours to this one", ImVec2(-FLT_MIN, 0)))
        {
            const bool joined = TerrainStitch::JoinNeighbours(*ctx.scene, selected, m_SeamBlend, ctx.device, m_SeamHalfway) > 0;
            const bool blended = m_BlendJoins && TerrainEditing::BlendJoins(*ctx.scene, selected, m_BlendBand, ctx.device) > 0;
            if (joined || blended)
            {
                ctx.MarkEdited();
                changedScene = true;
            }
        }
        if (ImGui::Button("Blend biomes with the neighbours", ImVec2(-FLT_MIN, 0))
            && TerrainEditing::BlendJoins(*ctx.scene, selected, m_BlendBand, ctx.device) > 0)
        {
            ctx.MarkEdited();
            changedScene = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Each neighbour of another biome fades into this terrain and this one into it, %.0f m each way.\nA neighbour of the same biome takes back a blend along its edge.", m_BlendBand);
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
        return changedScene;
    }

    // The rock on the steep ground (CliffsComponent), and how to get some.
    bool LandscapeMode::CliffsSection(EditorContext& ctx, Entity selected)
    {
        if (!PropertyGrid::Section("Cliffs")) return false;
        if (selected.Has<CliffsComponent>())
        {
            const bool changed = DrawCliffs(ctx, selected);
            if (!ImGui::Button("Take the rock away", ImVec2(-FLT_MIN, 0))) return changed;
            selected.Remove<CliffsComponent>();
            ctx.MarkEdited();
            return true;
        }
        const bool add = ImGui::Button("Rock on steep ground", ImVec2(-FLT_MIN, 0));
        PropertyGrid::Note("Every slope that is steep enough becomes a rock face with ledges, blocks and cracks, joined to the ground all round. It grows and goes as you sculpt.");
        if (!add) return false;
        selected.Add<CliffsComponent>();
        ctx.MarkEdited();
        return true;
    }

    // What makes ground look less made: the shader's own variation, and weathering the shape of all of it.
    bool LandscapeMode::NaturalSection(EditorContext& ctx, Entity selected)
    {
        if (!PropertyGrid::Section("Natural look")) return false;
        bool changed = false;
        if (PropertyGrid::Begin("natural"))
        {
            if (PropertyGrid::Slider("Variation", selected.Get<TerrainComponent>().variation, 0.0f, 1.0f, "%.2f",
                                     "The ground's textures no longer repeat in rows, and there is lighter and darker, warmer and cooler country.\n0 = the textures as they are."))
            {
                ctx.MarkEdited();
                changed = true;
            }
            PropertyGrid::Slider("Ridges", m_Weather.ridges, 0.0f, 1.0f, "%.2f", "Slopes are broken into rocky ridges and hollows. Level ground hardly changes.");
            PropertyGrid::Float("Ridge size", m_Weather.size, 0.5f, 2.0f, 500.0f, "%.0f m", "How far apart they are.");
            PropertyGrid::Slider("Rain", m_Weather.rain, 0.0f, 1.0f, "%.2f", "Water cuts gullies, and leaves what it loosened at the foot of the slopes.");
            PropertyGrid::End();
        }
        if (ImGui::Button("Weather the whole terrain", ImVec2(-FLT_MIN, 0)) && ctx.scene)
        {
            m_Tool.End(ctx);
            const LoadProgress::Scope working("weathering the terrain");
            if (TerrainEditing::Weather(*ctx.scene, selected, m_Weather, ctx.device))
            {
                ++m_Weather.seed;                                    // (pressed again, the rain falls elsewhere)
                ctx.MarkEdited();
                changed = true;
            }
        }
        PropertyGrid::Note("Shapes all of the ground at once; press it again for older land. Edges joined to another terrain stay as they are. Ctrl+Z takes it back.");
        return changed;
    }

    // ---------------------------------------------------------------- the tabs
    bool LandscapeMode::ManageTab(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        const TerrainComponent& terrain = selected.Get<TerrainComponent>();
        if (PropertyGrid::Section("Ground") && PropertyGrid::Begin("ground"))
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
            if (terrain.settings.source == TerrainSettings::Source::Data)
                PropertyGrid::Text("Ground", "sculpted, version %u", terrain.settings.revision);
            else
                PropertyGrid::Text("Ground", "generated (the first stroke makes it sculpted)");
            PropertyGrid::End();
        }
        PropertyGrid::Note("Sculpted ground is saved next to the scene's project in 'terrains/' when you save the scene. The gizmo moves the terrain in this tab.");
        ImGui::Spacing();
        changedScene |= CliffsSection(ctx, selected);
        ImGui::Spacing();
        changedScene |= NaturalSection(ctx, selected);
        ImGui::Spacing();
        changedScene |= NeighboursSection(ctx, selected);       // (adding one can move the components read above)
        ImGui::Spacing();
        if (PropertyGrid::Section("New terrain", false)) changedScene |= CreatePanel(ctx);
        return changedScene;
    }

    bool LandscapeMode::SculptTab(EditorContext& ctx, Entity)
    {
        // seven tools, four to a row: the six sculpt tools and Hole
        const TerrainTool all[] = { TerrainTool::Raise, TerrainTool::Lower, TerrainTool::Smooth, TerrainTool::Flatten, TerrainTool::Roughen, TerrainTool::Erode };
        static const char* const kHints[] = { "Push the ground up. Shift lowers.  (1)", "Dig. Shift raises.  (2)", "Soften bumps and sharp edges.  (3)",
                                              "Pull the ground to the height where the stroke started: terraces, building plots.  (4)",
                                              "Break smooth slopes into rocky ridges: cliffs stop looking flat.  (5)",
                                              "Rain runs down and cuts gullies, leaving fans below, as on real mountains.  (6)",
                                              "Cut a hole in the ground, the way into a cave. Shift fills it back.  (7)" };
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f;
        for (int i = 0; i < 7; ++i)
        {
            if (i % 4) ImGui::SameLine();
            const bool isHole = i == 6;
            const bool current = isHole ? tools.cutting : tools.Sculpting() && tools.tool == all[i];
            if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
            const bool clicked = ImGui::Button(isHole ? "Hole" : ToolName(all[i]), ImVec2(width, 0));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kHints[i]);
            if (current) ImGui::PopStyleColor();
            if (!clicked) continue;
            m_Tool.End(ctx);
            if (isHole) tools.Cut();
            else tools.Sculpt(all[i]);
        }
        ImGui::Spacing();
        TerrainBrushTool::DrawSettings(m_Brush, tools.Sculpting() && tools.tool == TerrainTool::Roughen);
        if (tools.cutting)
        {
            if (PropertyGrid::Begin("holes"))
            {
                PropertyGrid::Checkbox("Fill back", tools.fill);
                PropertyGrid::End();
            }
            PropertyGrid::Note("Drag to cut squares of ground away; Size applies, Shift-drag fills them again. Put a cave model under the hole. For a dark inside, turn on \"Casts shadows\" for the terrain in the Inspector.");
        }
        else
            PropertyGrid::Note("A stroke reaches over the terrains joined to this one. Ctrl+Z undoes a whole stroke.");
        return false;
    }

    bool LandscapeMode::PaintTab(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        if (!HasLayers(selected))
        {
            PropertyGrid::Note("This terrain has one material. Texture layers let you paint grass, dirt, rock ... onto it.");
            if (ImGui::Button("Use texture layers", ImVec2(-FLT_MIN, 0)) && ctx.scene)
                if (TerrainEditing::UseLayers(*ctx.scene, selected, ctx.device)) { ctx.MarkEdited(); changedScene = true; }
            ImGui::Spacing();
            changedScene |= BiomePresets(ctx, selected);
            return changedScene;
        }
        TerrainBrushTool::DrawSettings(m_Brush);
        ImGui::Spacing();
        changedScene |= BiomePresets(ctx, selected);                 // a starting point: layers, colours and rules in one click
        changedScene |= BiomeBlending(ctx, selected);
        ImGui::Spacing();
        if (PropertyGrid::Section("Layers"))
        {
            changedScene |= LayerPalette(ctx, selected);
            PropertyGrid::Note("Painting a layer fades the others out under the brush. Paint layer 1 to erase.");
        }
        if (PropertyGrid::Section("Chosen layer")) changedScene |= LayerDetails(ctx, selected);
        if (PropertyGrid::Section("Rules")) changedScene |= LayerRules(ctx, selected);
        return changedScene;
    }

    bool LandscapeMode::DrawPanel(EditorContext& ctx)
    {
        if (!ImGui::IsAnyItemActive()) m_RuleDrag = entt::null;          // nothing held: the next change is a new undo step
        Entity selected = SelectedTerrain(ctx);
        if (!selected.IsValid())
        {
            return CreatePanel(ctx);
        }

        bool changedScene = false;
        if (!ImGui::BeginTabBar("landscape")) return false;
        const bool bringForward = tools.tab != m_ShownTab;       // a key or a click elsewhere chose another tab
        const struct { Tab tab; const char* name; const char* tip; } tabs[] = {
            { Tab::Manage, "Manage", "What the ground is, new terrains and terrains side by side. The gizmo moves the terrain." },
            { Tab::Sculpt, "Sculpt", "Raise, lower, smooth, flatten, roughen, erode, holes." },
            { Tab::Paint,  "Paint",  "Texture layers: paint them, their images and rules, biome presets." } };
        for (const auto& t : tabs)
        {
            const ImGuiTabItemFlags flags = bringForward && t.tab == tools.tab ? ImGuiTabItemFlags_SetSelected : 0;
            const bool open = ImGui::BeginTabItem(t.name, nullptr, flags);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t.tip);
            if (!open) continue;
            if (!bringForward && tools.tab != t.tab) { m_Tool.End(ctx); tools.tab = t.tab; }       // the user clicked this tab
            m_ShownTab = t.tab;
            ImGui::Spacing();
            switch (t.tab)
            {
            case Tab::Manage: changedScene |= ManageTab(ctx, selected); break;
            case Tab::Sculpt: changedScene |= SculptTab(ctx, selected); break;
            case Tab::Paint:  changedScene |= PaintTab(ctx, selected);  break;
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        return changedScene;
    }
}
