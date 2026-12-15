#include "dxpch.h"
#include "editor/modes/LandscapeMode.h"
#include "editor/EditorTheme.h"
#include "editor/PlatformDialogs.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "assets/AssetNames.h"
#include "assets/model/ModelAsset.h"
#include "camera/Camera.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageLoader.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainQuery.h"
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

        // The image files a biome preset names, relative to the project folder; one that is not there leaves the flat colour.
        std::shared_ptr<RHI::ITexture> LoadPresetImage(const std::shared_ptr<RHI::IGraphicsDevice>& device, const char* path, TextureSlot slot)
        {
            std::error_code ec;
            if (!device || !std::filesystem::exists(path, ec)) return nullptr;
            return ImageLoader::LoadForSlot(*device, path, slot);
        }

        // Browse / Replace / Clear for one image of a layer. True when it changed something. The image is decoded FOR the shader slot it
        // goes to (colours as sRGB, normal maps linear).
        bool LayerTextureRow(const EditorContext& ctx, std::shared_ptr<RHI::ITexture>& image, TextureSlot slot, const char* label)
        {
            bool changed = false;
            PropertyGrid::Label(label);
            ImGui::PushID(static_cast<int>(slot));
            const bool bound = image != nullptr;
            if (ImGui::Button(bound ? "Replace..." : "Browse..."))
            {
                const std::string path = PlatformDialogs::OpenImageFile();
                if (!path.empty())
                    if (const auto& device = ctx.device)
                        if (auto texture = ImageLoader::LoadForSlot(*device, path, slot)) { image = std::move(texture); changed = true; }
            }
            if (bound)
            {
                PropertyGrid::SameLineIfFits("Clear");
                if (ImGui::Button("Clear")) { image.reset(); changed = true; }
            }
            ImGui::PopID();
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

    const LandscapeMode::Preset* LandscapeMode::Presets(int& count)
    {
        count = static_cast<int>(std::size(kPresets));
        return kPresets;
    }

    bool LandscapeMode::ShowsGizmo(const EditorContext& ctx) const { return !SelectedTerrain(ctx).IsValid(); }

    // ---------------------------------------------------------------- the brush in the viewport
    void LandscapeMode::EndStroke(EditorContext& ctx)
    {
        if (m_Stroke && m_Stroke->Finish()) ctx.MarkEdited();           // a new revision: one undo step for the whole stroke
        m_Stroke.reset();
        m_Shaping = false;
    }

    TerrainEditing::BrushAction LandscapeMode::CurrentAction() const
    {
        using TerrainEditing::BrushAction;
        const bool shift = ImGui::GetIO().KeyShift;
        if (tools.cutting)    return BrushAction::Hole(tools.erase || shift);
        if (tools.scattering) return BrushAction::Scatter(static_cast<uint16_t>(tools.foliage), tools.erase || shift);
        if (tools.painting)   return BrushAction::Paint(tools.layer);
        return BrushAction::Sculpt(tools.tool);
    }

    bool LandscapeMode::OnViewport(EditorContext& ctx, const ViewportInput& in)
    {
        using namespace DirectX;
        Entity terrain = SelectedTerrain(ctx);
        TerrainComponent* component = terrain.IsValid() ? terrain.TryGet<TerrainComponent>() : nullptr;
        const TransformComponent* transform = terrain.IsValid() ? terrain.TryGet<TransformComponent>() : nullptr;
        if (!component || !component->heightfield || !transform || !ctx.scene || !ctx.camera || ctx.flying)
        {
            EndStroke(ctx);                     // the selection moved, or the camera took the mouse, mid-stroke
            return false;                       // no terrain: the left button picks, as in Select mode
        }

        const bool over = ctx.viewportHovered;
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool stroking = m_Stroke != nullptr;
        if (stroking && !down) { EndStroke(ctx); return true; }

        // where the mouse ray meets the ground, in the terrain's own space. The sculpt brush works over the joined neighbours too
        // (TerrainStitch): the ray may meet one of them first, and the point is still given in this terrain's space.
        const XMMATRIX world = transform->World();
        XMVECTOR determinant;
        const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
        std::vector<Entity> reach{ terrain };
        if (tools.Sculpting())
            for (const TerrainStitch::Neighbour& n : TerrainStitch::Neighbours(*ctx.scene, terrain)) reach.push_back(n.entity);
        float localX = 0, localZ = 0;
        bool hit = false;
        XMFLOAT3 origin, direction;
        if ((over || stroking) && std::fabs(XMVectorGetX(determinant)) > 1e-18f && in.MouseRay(ctx, origin, direction))
        {
            TerrainHit ground;
            if (TerrainQuery::Raycast(*ctx.scene, origin, direction, ground, 1.0e9f, TerrainQuery::Filter{ &reach }))
            {
                XMFLOAT3 local;
                XMStoreFloat3(&local, XMVector3Transform(XMLoadFloat3(&ground.point), inverse));
                localX = local.x;
                localZ = local.z;
                hit = true;
            }
        }

        // the brush is in metres of the WORLD; the ground is measured in its own units, which a scaled entity makes different
        const float scale = std::max(XMVectorGetX(XMVector3Length(world.r[0])), 1e-4f);
        TerrainBrush brush = tools.brush;
        brush.radius /= scale;

        if (hit && over && !stroking && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            bool materialChanged = false;
            m_Stroke = TerrainEditing::BeginStroke(*ctx.scene, terrain, CurrentAction(), brush, localX, localZ, ctx.device, &materialChanged);
            if (materialChanged) ctx.MarkEdited();
        }
        if (down && hit && m_Stroke)
        {
            m_Stroke->Move(localX, localZ, ImGui::GetIO().DeltaTime);
            m_Shaping = m_Stroke->ShapesGround();
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(in.imageX, in.imageY), ImVec2(in.imageX + in.imageW, in.imageY + in.imageH), true);
        // the ring on the ground: 64 points at the brush radius, each on the surface (a ring on a hill hugs the hill)
        if (hit)
        {
            const Heightfield& ground = *component->heightfield;
            Camera& camera = *ctx.camera->GetCamera();
            const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
            const ImU32 color = stroking ? IM_COL32(255, 200, 70, 255)
                                : tools.cutting ? IM_COL32(255, 140, 120, 230)
                                : tools.painting ? IM_COL32(120, 230, 255, 230)
                                : tools.scattering ? IM_COL32(150, 240, 130, 230) : IM_COL32(255, 255, 255, 230);
            const auto ringPoint = [&](float x, float z, ImVec2& out)
            {
                XMFLOAT3 w;
                XMStoreFloat3(&w, XMVector3Transform(XMVectorSet(x, ground.HeightAt(x, z), z, 1.0f), world));
                if (std::fabs(x) > ground.Width() * 0.5f || std::fabs(z) > ground.Depth() * 0.5f)       // over a neighbour (not rotated or scaled)
                    TerrainQuery::HeightAt(*ctx.scene, w.x, w.z, w.y, TerrainQuery::Filter{ &reach });
                w.y += 0.05f;
                XMFLOAT2 s;
                if (!ViewportMath::ProjectToViewport(w, view, proj, in.imageW, in.imageH, s)) return false;
                out = ImVec2(in.imageX + s.x, in.imageY + s.y);
                return true;
            };
            for (const float radius : { brush.radius, brush.radius * brush.hardness })       // the edge, and where full strength ends
            {
                if (radius < 0.05f) continue;
                ImVec2 previous; bool havePrevious = false;
                for (int i = 0; i <= 64; ++i)
                {
                    const float a = 6.2831853f * static_cast<float>(i) / 64.0f;
                    ImVec2 p;
                    const bool ok = ringPoint(localX + radius * std::cos(a), localZ + radius * std::sin(a), p);
                    if (ok && havePrevious) dl->AddLine(previous, p, radius == brush.radius ? color : (color & 0x00FFFFFF) | 0x70000000, radius == brush.radius ? 2.0f : 1.0f);
                    previous = p; havePrevious = ok;
                }
            }
            ImVec2 center;
            if (ringPoint(localX, localZ, center)) dl->AddCircleFilled(center, 2.5f, color);
        }
        char hint[160];
        std::snprintf(hint, sizeof(hint), "%s: drag on the ground   |   1-9 tools   |   [ ] size   |   %s   |   Esc: Select",
                      tools.cutting ? "Hole" : tools.painting ? "Paint" : tools.scattering ? "Scatter" : ToolName(tools.tool),
                      tools.cutting ? "Shift: fill back" : tools.scattering ? "Shift: take away" : "Ctrl+Z: undo a stroke");
        in.Hint(dl, hint);
        dl->PopClipRect();
        return over || stroking;       // over the picture: a click here uses the brush; no picking, no box
    }

    bool LandscapeMode::HandleKeys(EditorContext& ctx)
    {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyShift || io.KeyCtrl || !SelectedTerrain(ctx).IsValid()) return false;      // (Shift+number switches modes)
        if (ImGui::IsKeyPressed(ImGuiKey_1, false)) tools.Sculpt(TerrainTool::Raise);
        if (ImGui::IsKeyPressed(ImGuiKey_2, false)) tools.Sculpt(TerrainTool::Lower);
        if (ImGui::IsKeyPressed(ImGuiKey_3, false)) tools.Sculpt(TerrainTool::Smooth);
        if (ImGui::IsKeyPressed(ImGuiKey_4, false)) tools.Sculpt(TerrainTool::Flatten);
        if (ImGui::IsKeyPressed(ImGuiKey_5, false)) tools.Paint();
        if (ImGui::IsKeyPressed(ImGuiKey_6, false)) tools.Scatter();
        if (ImGui::IsKeyPressed(ImGuiKey_7, false)) tools.Cut();
        if (ImGui::IsKeyPressed(ImGuiKey_8, false)) tools.Sculpt(TerrainTool::Roughen);
        if (ImGui::IsKeyPressed(ImGuiKey_9, false)) tools.Sculpt(TerrainTool::Erode);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true))  tools.brush.radius *= 0.9f;
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, true)) tools.brush.radius *= 1.1f;
        tools.brush.Clamp();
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
        for (const Entity target : BiomeTargets(ctx, terrain))       // one click, one undo step
            any |= TerrainEditing::ApplyBiome(*ctx.scene, target, biome, replaceHandPaint, ctx.device,
                                                 [&ctx](const char* path, TextureSlot slot) { return LoadPresetImage(ctx.device, path, slot); });
        if (!any) return false;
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

    // Which model one foliage type draws, on the selected terrain and the terrains joined to it that have the same type (by name at that
    // place in their list). True when it changed.
    bool LandscapeMode::FoliageModelRow(EditorContext& ctx, Entity selected, uint32_t index)
    {
        const FoliageComponent& f = selected.Get<FoliageComponent>();
        const FoliageType& type = f.types[index];
        const std::string current = type.model;
        const std::string shown = current.empty() ? "Built in (" + type.shape + ")" : current.substr(current.find_last_of("/\\") + 1);
        PropertyGrid::Label("Model");
        ImGui::TextUnformatted(shown.c_str());
        if (const FoliageModel* own = index < f.runtime.models.size() ? f.runtime.models[index].get() : nullptr)
            ImGui::TextDisabled(own->fitted == 1.0f ? "%.2f m tall at 1 x" : "%.2f m tall at 1 x (resized to fit)", own->height);

        const std::string name = type.name;
        const auto use = [&](const std::string& path, const ModelAsset* asset)
        {
            bool any = false;
            for (const Entity terrain : ctx.scene ? TerrainStitch::Connected(*ctx.scene, selected) : std::vector<Entity>{ selected })
            {
                const FoliageComponent* other = terrain.TryGet<FoliageComponent>();
                if (other && index < other->types.size() && other->types[index].name == name)
                    any |= TerrainEditing::SetFoliageModel(terrain, index, path, asset);
            }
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
                m_ModelProblem = changed ? nullptr : !asset ? "That file could not be imported (the Console says why)."
                                                            : "That model has nothing to scatter: it needs a mesh that is not animated.";
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Any model the engine imports (glTF, FBX, OBJ ...). Set its size with Smallest and Biggest.");
        if (!current.empty())
        {
            PropertyGrid::SameLineIfFits("Built in");
            if (ImGui::Button("Built in")) { changed |= use(std::string(), nullptr); m_ModelProblem = nullptr; }
        }
        return changed;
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

    bool LandscapeMode::LayersSection(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        if (!PropertyGrid::Section("Texture layers")) return false;
        const TerrainComponent& terrain = selected.Get<TerrainComponent>();
        if (!HasLayers(selected))
        {
            PropertyGrid::Note("This terrain has one material. Texture layers let you paint grass, dirt, rock ... onto it.");
            if (ImGui::Button("Use texture layers", ImVec2(-FLT_MIN, 0)) && ctx.scene)
                if (TerrainEditing::UseLayers(*ctx.scene, selected, ctx.device)) { ctx.MarkEdited(); changedScene = true; }
            return changedScene;
        }

        std::vector<TerrainLayer>& layers = selected.Get<TerrainComponent>().layers;
        const uint32_t count = static_cast<uint32_t>(layers.size());
        tools.layer = std::min(tools.layer, count - 1);
        bool layersEdited = false;               // the material is derived from them again, once, after the list

        for (uint32_t i = 0; i < count; ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            TerrainLayer& layer = layers[i];
            const bool selectedLayer = tools.layer == i;

            // one line per layer: its swatch (its flat colour, or grey when an image covers it), its name and whether the brush paints it
            const ImVec2 start = ImGui::GetCursorScreenPos();
            char label[96];
            std::snprintf(label, sizeof(label), "      %u  %s%s%s", i + 1, layer.name.c_str(),
                          i > 0 && layer.rule.enabled ? "   [auto]" : "", selectedLayer && tools.painting ? "   (painting)" : "");
            if (ImGui::Selectable(label, selectedLayer, 0, ImVec2(0, ImGui::GetTextLineHeight() + 4.0f)))
            {
                tools.layer = i;
                tools.Paint();                                   // choosing a layer is choosing to paint it
            }
            const float h = ImGui::GetTextLineHeight();
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(start.x + 2.0f, start.y + 1.0f), ImVec2(start.x + 2.0f + h * 1.3f, start.y + 1.0f + h),
                                                      layer.albedo ? IM_COL32(150, 150, 150, 255) : ImGui::ColorConvertFloat4ToU32(LayerColor(layer)), 3.0f);

            if (selectedLayer && PropertyGrid::Begin("layer"))
            {
                bool edited = false;
                char name[64];
                std::snprintf(name, sizeof(name), "%s", layer.name.c_str());
                PropertyGrid::Label("Name");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputText("##name", name, sizeof(name))) { layer.name = name; edited = true; }
                edited |= LayerTextureRow(ctx, layer.albedo, TerrainAlbedoSlot(i), "Colour");
                edited |= LayerTextureRow(ctx, layer.normal, TerrainNormalSlot(i), "Normal");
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
                PropertyGrid::End();
                layersEdited |= edited;
            }
            if (selectedLayer && i > 0 && PropertyGrid::Begin("layerrule"))       // (layer 1 is the ground everywhere: no rule)
            {
                if (LayerRuleRows(layer.rule)) { FollowRules(ctx, selected); ctx.MarkEdited(); changedScene = true; }
                PropertyGrid::End();
            }
            ImGui::PopID();
        }

        ImGui::BeginDisabled(count >= TerrainLayers::kMaxLayers);
        if (ImGui::Button("Add layer", ImVec2(-FLT_MIN, 0)))
        {
            TerrainLayers::Grow(layers, count + 1);
            tools.layer = count;
            tools.Paint();
            layersEdited = true;
        }
        ImGui::EndDisabled();
        PropertyGrid::Note("Painting a layer fades the others out under the brush. Paint layer 1 to erase.");
        if (layersEdited && ctx.scene)
        {
            TerrainEditing::SyncLayers(*ctx.scene, selected, ctx.device);
            ctx.MarkEdited();
            changedScene = true;
        }

        // ---- the layer rules: cliffs, sand and snow from the shape of the ground
        ImGui::Spacing();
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

    bool LandscapeMode::FoliageSection(EditorContext& ctx, Entity selected)
    {
        bool changedScene = false;
        if (!PropertyGrid::Section("Rocks and plants")) return false;
        TerrainComponent& t = selected.Get<TerrainComponent>();
        if (!selected.Has<FoliageComponent>())
        {
            PropertyGrid::Note("Foliage lets you scatter rocks, trees, bushes and grass on this terrain, by brush or over all of it.");
            if (ImGui::Button("Add foliage", ImVec2(-FLT_MIN, 0)) && TerrainEditing::UseFoliage(selected)) { ctx.MarkEdited(); changedScene = true; }
            return changedScene;
        }

        FoliageComponent& f = selected.Get<FoliageComponent>();
        tools.foliage = f.types.empty() ? 0u : std::min<uint32_t>(tools.foliage, static_cast<uint32_t>(f.types.size()) - 1);
        int removeType = -1;
        for (uint32_t i = 0; i < f.types.size(); ++i)
        {
            const uint16_t type = static_cast<uint16_t>(i);
            const bool chosen = tools.foliage == i;
            ImGui::PushID(static_cast<int>(i));
            char label[96];
            std::snprintf(label, sizeof(label), "%s   (%zu placed)", f.types[i].name.c_str(), t.foliage ? t.foliage->Count(type) : 0);
            if (ImGui::Selectable(label, chosen))
            {
                tools.foliage = i;
                tools.Scatter();                         // choosing one is choosing to scatter it
            }
            if (chosen && PropertyGrid::Begin("foliage"))
            {
                if (FoliageModelRow(ctx, selected, i)) changedScene = true;
                FoliageType& ft = f.types[i];
                FoliageRule& rule = ft.rule;
                bool edited = false;
                char name[64];
                std::snprintf(name, sizeof(name), "%s", ft.name.c_str());
                PropertyGrid::Label("Name");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputText("##name", name, sizeof(name)) && name[0]) { ft.name = name; edited = true; }
                int shape = 0;
                for (int s = 0; s < static_cast<int>(std::size(FoliageTypes::kShapes)); ++s) if (ft.shape == FoliageTypes::kShapes[s]) shape = s;
                if (PropertyGrid::Combo("Shape", shape, FoliageTypes::kShapes, static_cast<int>(std::size(FoliageTypes::kShapes))))
                {
                    ft.shape = FoliageTypes::kShapes[shape];
                    edited = true;
                }
                edited |= PropertyGrid::Float("Spacing", rule.spacing, 0.05f, 0.25f, 100.0f, "%.2f m", "How close two of them may stand. Used by the strokes that follow.");
                edited |= PropertyGrid::Float("Smallest", rule.minScale, 0.01f, 0.05f, 20.0f, "%.2f x");
                edited |= PropertyGrid::Float("Biggest", rule.maxScale, 0.01f, 0.05f, 20.0f, "%.2f x");
                edited |= PropertyGrid::Float("Max slope", rule.maxSlope, 0.5f, 0.0f, 90.0f, "%.0f deg", "Steeper ground gets none.");
                edited |= PropertyGrid::Slider("Lean with slope", rule.lean, 0.0f, 1.0f, "%.2f");
                edited |= PropertyGrid::Checkbox("Under water", rule.underWater, "May stand under a lake or the sea (stones). Plants do not.");
                edited |= PropertyGrid::Checkbox("Not below", rule.useMinHeight);
                if (rule.useMinHeight) edited |= PropertyGrid::Float("Lowest", rule.minHeight, 0.1f, -100000.0f, 100000.0f, "%.1f m");
                edited |= PropertyGrid::Checkbox("Not above", rule.useMaxHeight);
                if (rule.useMaxHeight) edited |= PropertyGrid::Float("Highest", rule.maxHeight, 0.1f, -100000.0f, 100000.0f, "%.1f m");
                std::vector<const char*> layerItems{ "Any" };
                for (const TerrainLayer& layer : t.layers) layerItems.push_back(layer.name.c_str());
                int onLayer = std::clamp(rule.layer + 1, 0, static_cast<int>(layerItems.size()) - 1);
                if (PropertyGrid::Combo("Only on layer", onLayer, layerItems.data(), static_cast<int>(layerItems.size())))
                {
                    rule.layer = onLayer - 1;
                    edited = true;
                }
                edited |= PropertyGrid::Float("Draw distance", rule.viewDistance, 1.0f, 5.0f, 10000.0f, "%.0f m", "Farther than this they are not drawn: what keeps a big meadow fast.");
                edited |= PropertyGrid::Checkbox("Shadows", rule.castsShadows);
                if (edited) { FoliageTypes::Sanitize(f.types); ctx.MarkEdited(); changedScene = true; }
                PropertyGrid::End();
            }
            if (chosen)
            {
                if (ImGui::Button("Fill the terrain") && ctx.scene)
                    if (TerrainEditing::FillFoliage(*ctx.scene, selected, i, t.settings.revision + 1) > 0) { ctx.MarkEdited(); changedScene = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Up to its spacing everywhere its rule lets it stand. Ctrl+Z takes it back.");
                ImGui::SameLine();
                ImGui::BeginDisabled(!t.foliage || t.foliage->Count(type) == 0);
                if (ImGui::Button("Clear"))
                    if (TerrainEditing::ClearFoliage(selected, i)) { ctx.MarkEdited(); changedScene = true; }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Remove type")) removeType = static_cast<int>(i);
            }
            ImGui::PopID();
        }
        if (removeType >= 0 && TerrainEditing::RemoveFoliageType(selected, static_cast<uint32_t>(removeType))) { ctx.MarkEdited(); changedScene = true; }

        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        ImGui::Combo("##newshape", &m_NewShape, FoliageTypes::kShapes, static_cast<int>(std::size(FoliageTypes::kShapes)));
        ImGui::SameLine();
        ImGui::BeginDisabled(f.types.size() >= FoliageTypes::kMaxTypes);
        if (ImGui::Button("Add type", ImVec2(-FLT_MIN, 0)))
        {
            const int added = TerrainEditing::AddFoliageType(selected, FoliageTypes::Builtin(FoliageTypes::kShapes[m_NewShape]));
            if (added >= 0) { tools.foliage = static_cast<uint32_t>(added); ctx.MarkEdited(); changedScene = true; }
        }
        ImGui::EndDisabled();
        if (m_ModelProblem) PropertyGrid::Note("%s", m_ModelProblem);
        if (PropertyGrid::Begin("scatter"))
        {
            PropertyGrid::Checkbox("Erase", tools.erase);
            PropertyGrid::End();
        }
        PropertyGrid::Note("Drag over the ground to fill the brush; Size, Strength and Hardness above apply. Shift-drag takes the chosen type away.");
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
        if (ImGui::Button("Join the neighbours to this one", ImVec2(-FLT_MIN, 0))
            && TerrainStitch::JoinNeighbours(*ctx.scene, selected, m_SeamBlend, ctx.device, m_SeamHalfway) > 0)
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
        return changedScene;
    }

    bool LandscapeMode::DrawPanel(EditorContext& ctx)
    {
        if (!ImGui::IsAnyItemActive()) m_RuleDrag = entt::null;          // nothing held: the next change is a new undo step
        Entity selected = SelectedTerrain(ctx);
        if (!selected.IsValid()) return CreatePanel(ctx);

        bool changedScene = false;
        // ---- the tools: six sculpt tools, paint, scatter, hole ----
        const TerrainTool all[] = { TerrainTool::Raise, TerrainTool::Lower, TerrainTool::Smooth, TerrainTool::Flatten, TerrainTool::Roughen, TerrainTool::Erode };
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        static const char* const kHints[] = { "Push the ground up.  (1)", "Dig.  (2)", "Soften bumps and sharp edges.  (3)",
                                              "Pull the ground to the height where the stroke started: terraces, building plots.  (4)",
                                              "Break smooth slopes into rocky ridges: cliffs stop looking flat.  (8)",
                                              "Rain runs down and cuts gullies, leaving fans below, as on real mountains.  (9)",
                                              "Paint a texture layer onto the ground (choose the layer below).  (5)",
                                              "Scatter rocks and plants (choose which below). Shift takes them away.  (6)",
                                              "Cut a hole in the ground, the way into a cave. Shift fills it back.  (7)" };
        for (int i = 0; i < 9; ++i)
        {
            if (i % 3) ImGui::SameLine();
            const bool isPaint = i == 6, isScatter = i == 7, isHole = i == 8;
            const bool current = isPaint ? tools.painting : isScatter ? tools.scattering : isHole ? tools.cutting
                                         : tools.Sculpting() && tools.tool == all[i];
            if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
            const bool clicked = ImGui::Button(isPaint ? "Paint" : isScatter ? "Scatter" : isHole ? "Hole" : ToolName(all[i]), ImVec2(width, 0));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kHints[i]);
            if (current) ImGui::PopStyleColor();
            if (!clicked) continue;
            if (isPaint) tools.Paint();
            else if (isScatter) tools.Scatter();
            else if (isHole) tools.Cut();
            else tools.Sculpt(all[i]);
        }

        if (PropertyGrid::Begin("brush"))
        {
            bool brushChanged = false;
            brushChanged |= PropertyGrid::Float("Size", tools.brush.radius, 0.5f, TerrainBrush::kMinRadius, TerrainBrush::kMaxRadius, "%.1f m", "The brush radius. [ and ] change it in the viewport.");
            brushChanged |= PropertyGrid::Slider("Strength", tools.brush.strength, 0.0f, 1.0f, "%.2f");
            brushChanged |= PropertyGrid::Slider("Hardness", tools.brush.hardness, 0.0f, 1.0f, "%.2f");
            if (tools.tool == TerrainTool::Roughen && tools.Sculpting())
                brushChanged |= PropertyGrid::Float("Feature size", tools.brush.detail, 0.25f, 1.0f, 500.0f, "%.1f m", "Metres between the ridges: small for broken rock, large for crags.");
            if (brushChanged) tools.brush.Clamp();
            PropertyGrid::End();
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

        ImGui::Spacing();
        changedScene |= BiomePresets(ctx, selected);
        ImGui::Spacing();
        changedScene |= LayersSection(ctx, selected);
        ImGui::Spacing();
        changedScene |= FoliageSection(ctx, selected);

        // ---- what the ground is ----
        ImGui::Spacing();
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
            PropertyGrid::Text("Chunks", "%zu  (%u cells each)", terrain.chunks.size(), terrain.settings.chunkCells);
            if (terrain.settings.source == TerrainSettings::Source::Data)
                PropertyGrid::Text("Ground", "sculpted, version %u", terrain.settings.revision);
            else
                PropertyGrid::Text("Ground", "generated (the first stroke makes it sculpted)");
            PropertyGrid::End();
        }
        ImGui::Spacing();
        changedScene |= NeighboursSection(ctx, selected);

        PropertyGrid::Note("Ctrl+Z undoes a whole stroke, sculpted or painted. Sculpted ground is saved next to the scene's project in 'terrains/' when you save the scene.");
        return changedScene;
    }
}
