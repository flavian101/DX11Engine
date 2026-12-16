#include "dxpch.h"
#include "editor/modes/FoliageMode.h"
#include "editor/EditorTheme.h"
#include "editor/PlatformDialogs.h"
#include "editor/PropertyGrid.h"
#include "editor/inspector/MaterialEditor.h"
#include "assets/AssetNames.h"
#include "assets/model/ModelAsset.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainStitch.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace DXEngine
{
    namespace
    {
        Entity SelectedTerrain(const EditorContext& ctx)
        {
            const Entity e = ctx.selection.Get();
            return e.IsValid() && e.Has<TerrainComponent>() ? e : Entity();
        }

        bool Ticked(const std::vector<uint16_t>& painting, uint32_t i)
        {
            return std::find(painting.begin(), painting.end(), static_cast<uint16_t>(i)) != painting.end();
        }
    }

    bool FoliageMode::ShowsGizmo(const EditorContext& ctx) const { return !SelectedTerrain(ctx).IsValid(); }

    void FoliageMode::Follow(Entity terrain)
    {
        const FoliageComponent* f = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        const uint32_t count = f ? static_cast<uint32_t>(f->types.size()) : 0u;
        if (terrain.Id() != m_For)                   // another terrain: its own list
        {
            m_For = terrain.Id();
            painting.clear();
            if (count > 0) painting.push_back(0);
            chosen = 0;
        }
        std::erase_if(painting, [count](uint16_t i) { return i >= count; });
        chosen = count == 0 ? 0u : std::min(chosen, count - 1);
    }

    void FoliageMode::Removed(uint32_t index)
    {
        std::erase(painting, static_cast<uint16_t>(index));
        for (uint16_t& i : painting) if (i > index) --i;
        if (chosen > index || (chosen == index && chosen > 0)) --chosen;
    }

    // ---------------------------------------------------------------- the viewport
    bool FoliageMode::OnViewport(EditorContext& ctx, const ViewportInput& in)
    {
        Entity terrain = SelectedTerrain(ctx);
        Follow(terrain);
        const char* problem = !terrain.IsValid() ? "Foliage: select a terrain to paint on it"
                            : !terrain.Has<FoliageComponent>() ? "Foliage: \"Add foliage\" in the Tools window first"
                            : painting.empty() ? "Foliage: tick a type in the Tools window to paint it" : nullptr;
        if (problem)
        {
            m_Tool.End(ctx);
            if (!ctx.flying) in.Hint(ImGui::GetWindowDrawList(), (std::string(problem) + "   |   Esc: Select").c_str());
            return false;                       // the left button picks, as in Select mode
        }

        const bool shift = ImGui::GetIO().KeyShift;
        const bool erasing = erase != shift;                                    // Shift turns the chosen tool round, either way
        TerrainBrushTool::Look look;
        look.color = erasing ? IM_COL32(255, 140, 120, 230) : IM_COL32(150, 240, 130, 230);
        const bool owns = m_Tool.Update(ctx, in, terrain, m_Brush, TerrainEditing::BrushAction::Scatter(painting, erasing), look);
        if (!ctx.flying)
        {
            const FoliageComponent& f = terrain.Get<FoliageComponent>();
            std::string what;
            for (const uint16_t i : painting) what += (what.empty() ? "" : ", ") + f.types[i].name;
            char hint[240];
            std::snprintf(hint, sizeof(hint), "%s %s: drag on the ground   |   1-9 type   |   [ ] or Ctrl+wheel: size   |   %s   |   Esc: Select",
                          erasing ? "Erase" : "Paint", what.c_str(), shift ? (erasing ? "release Shift: paint" : "release Shift: erase") : erasing ? "Shift: paint" : "Shift: erase");
            in.Hint(ImGui::GetWindowDrawList(), hint);
        }
        return owns;
    }

    bool FoliageMode::HandleKeys(EditorContext& ctx)
    {
        const ImGuiIO& io = ImGui::GetIO();
        Entity terrain = SelectedTerrain(ctx);
        if (io.KeyShift || io.KeyCtrl || !terrain.IsValid()) return false;      // (Shift+number switches modes)
        if (const FoliageComponent* f = terrain.TryGet<FoliageComponent>())
        {
            Follow(terrain);
            const ImGuiKey numbers[] = { ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5, ImGuiKey_6, ImGuiKey_7, ImGuiKey_8, ImGuiKey_9 };
            for (uint32_t i = 0; i < std::size(numbers) && i < f->types.size(); ++i)
                if (ImGui::IsKeyPressed(numbers[i], false))
                {
                    m_Tool.End(ctx);
                    painting = { static_cast<uint16_t>(i) };       // only that one
                    chosen = i;
                }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true))  m_Brush.radius *= 0.9f;
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, true)) m_Brush.radius *= 1.1f;
        m_Brush.Clamp();
        return false;
    }

    // ---------------------------------------------------------------- the panel
    // Which model one foliage type draws, on the selected terrain and the terrains joined to it that have the same type (by name at that
    // place in their list). True when it changed.
    bool FoliageMode::ModelRow(EditorContext& ctx, Entity selected, uint32_t index)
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

    // "Add type": a built-in shape, or a model file (a type of its own, named after the file). True when one was added.
    bool FoliageMode::AddTypeMenu(EditorContext& ctx, Entity terrain)
    {
        const FoliageComponent& f = terrain.Get<FoliageComponent>();
        ImGui::BeginDisabled(f.types.size() >= FoliageTypes::kMaxTypes);
        if (ImGui::Button("Add type...", ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("addtype");
        ImGui::EndDisabled();
        int added = -1;
        if (ImGui::BeginPopup("addtype"))
        {
            for (const char* shape : FoliageTypes::kShapes)
            {
                std::string label = shape;
                label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
                if (ImGui::MenuItem(label.c_str())) added = TerrainEditing::AddFoliageType(terrain, FoliageTypes::Builtin(shape));
            }
            ImGui::Separator();
            if (ImGui::MenuItem("From a model...", nullptr, false, ctx.loadModel != nullptr))
            {
                const std::string picked = PlatformDialogs::OpenModelFile();
                if (!picked.empty())
                {
                    const std::string path = AssetNames::ToStoredPath(picked, ctx.projectRoot);
                    const std::shared_ptr<ModelAsset> asset = ctx.loadModel(path);
                    FoliageType type = FoliageTypes::Builtin("bush");
                    type.name = std::filesystem::path(picked).stem().string();
                    added = asset ? TerrainEditing::AddFoliageType(terrain, type) : -1;
                    if (added >= 0 && !TerrainEditing::SetFoliageModel(terrain, static_cast<uint32_t>(added), path, asset.get()))
                    {
                        TerrainEditing::RemoveFoliageType(terrain, static_cast<uint32_t>(added));
                        added = -1;
                        m_ModelProblem = "That model has nothing to scatter: it needs a mesh that is not animated.";
                    }
                    else if (!asset) m_ModelProblem = "That file could not be imported (the Console says why).";
                    else m_ModelProblem = nullptr;
                }
            }
            ImGui::EndPopup();
        }
        if (added < 0) return false;
        chosen = static_cast<uint32_t>(added);
        painting = { static_cast<uint16_t>(added) };            // the new one is what the brush paints next
        ctx.MarkEdited();
        return true;
    }

    // The ticked types and the chosen one, a row each, with Fill and Clear for the ticked ones. True when it changed the scene.
    bool FoliageMode::Palette(EditorContext& ctx, Entity terrain)
    {
        bool changedScene = false;
        FoliageComponent& f = terrain.Get<FoliageComponent>();
        const TerrainComponent& t = terrain.Get<TerrainComponent>();
        for (uint32_t i = 0; i < f.types.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            bool ticked = Ticked(painting, i);
            if (ImGui::Checkbox("##paint", &ticked))
            {
                m_Tool.End(ctx);
                if (ticked) painting.push_back(static_cast<uint16_t>(i));
                else std::erase(painting, static_cast<uint16_t>(i));
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The brush paints the ticked types together, each by its own rule.");
            ImGui::SameLine();
            char label[96];
            std::snprintf(label, sizeof(label), "%u  %s   (%zu)", i + 1, f.types[i].name.c_str(), t.foliage ? t.foliage->Count(static_cast<uint16_t>(i)) : 0);
            if (ImGui::Selectable(label, chosen == i)) chosen = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show its model and rule below. %u paints only this one.", i + 1);
            ImGui::PopID();
        }
        changedScene |= AddTypeMenu(ctx, terrain);

        // the ticked types over the whole terrain: one undo step for the click
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
        ImGui::BeginDisabled(painting.empty());
        if (ImGui::Button("Fill", ImVec2(width, 0)) && ctx.scene)
        {
            size_t placed = 0;
            for (const uint16_t i : painting) placed += TerrainEditing::FillFoliage(*ctx.scene, terrain, i, t.settings.revision + 1 + i);
            if (placed > 0) { ctx.MarkEdited(); changedScene = true; }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("The ticked types up to their spacing everywhere their rules let them stand. Ctrl+Z takes it back.");
        ImGui::SameLine();
        if (ImGui::Button("Clear", ImVec2(width, 0)))
        {
            bool any = false;
            for (const uint16_t i : painting) any |= TerrainEditing::ClearFoliage(terrain, i);
            if (any) { ctx.MarkEdited(); changedScene = true; }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Takes every one of the ticked types away. Ctrl+Z brings them back.");
        ImGui::EndDisabled();
        return changedScene;
    }

    // The chosen type: its model, name, shape and rule. True when it changed the scene.
    bool FoliageMode::Details(EditorContext& ctx, Entity terrain)
    {
        bool changedScene = false;
        FoliageComponent& f = terrain.Get<FoliageComponent>();
        const TerrainComponent& t = terrain.Get<TerrainComponent>();
        if (chosen >= f.types.size()) return false;
        const uint32_t i = chosen;
        if (PropertyGrid::Begin("foliagetype"))
        {
            if (ModelRow(ctx, terrain, i)) changedScene = true;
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
                if (ft.model.empty()) ft.materials.clear();        // a built-in shape draws with its own materials: the old shape's edits go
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
        if (MaterialsOf(ctx, terrain, i)) changedScene = true;
        if (m_ModelProblem) PropertyGrid::Note("%s", m_ModelProblem);
        if (ImGui::Button("Remove this type", ImVec2(-FLT_MIN, 0)) && TerrainEditing::RemoveFoliageType(terrain, i))
        {
            m_Tool.End(ctx);
            Removed(i);
            ctx.MarkEdited();
            changedScene = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes the type and every one of it away. Ctrl+Z brings them back.");
        return changedScene;
    }

    // The chosen type's materials, in the same panel the Mesh renderer has (MaterialEditor). A model's materials are shared with everything
    // made from it, so the first edit gives the TYPE an override; the terrains joined to this one that have the same type (by name at that
    // place in their list) get the same choice, as they get the same model, so the ground reads as one. True when it changed.
    bool FoliageMode::MaterialsOf(EditorContext& ctx, Entity terrain, uint32_t index)
    {
        FoliageComponent& f = terrain.Get<FoliageComponent>();
        const FoliageModel* model = f.ModelOf(index);
        if (!model || model->materials.empty()) return false;
        ImGui::SeparatorText("Materials");
        FoliageType& type = f.types[index];
        const MaterialEditor::SlotsResult slots = MaterialEditor::Slots(type.materials, model->materials.size(),
            [model](size_t s) { return model->materials[s]; }, ctx.device, true, 1000);
        if (!slots.changed) return false;
        for (Entity other : ctx.scene ? TerrainStitch::Connected(*ctx.scene, terrain) : std::vector<Entity>{})
            if (FoliageComponent* of = other.TryGet<FoliageComponent>(); of && of != &f && index < of->types.size() && of->types[index].name == type.name)
                of->types[index].materials = type.materials;
        ctx.MarkEdited();
        return true;
    }

    bool FoliageMode::DrawPanel(EditorContext& ctx)
    {
        Entity terrain = SelectedTerrain(ctx);
        Follow(terrain);
        if (!terrain.IsValid())
        {
            PropertyGrid::Note("Select a terrain to paint rocks and plants on it.");
            return false;
        }
        if (!terrain.Has<FoliageComponent>())
        {
            PropertyGrid::Note("Foliage lets you scatter rocks, trees, bushes and grass on this terrain, by brush or over all of it.");
            if (ImGui::Button("Add foliage", ImVec2(-FLT_MIN, 0)) && TerrainEditing::UseFoliage(terrain))
            {
                m_For = entt::null;              // the new list: its first type ticked
                Follow(terrain);
                ctx.MarkEdited();
                return true;
            }
            return false;
        }

        bool changedScene = false;
        // the brush: paint or erase
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
        for (const bool e : { false, true })
        {
            if (e) ImGui::SameLine();
            const bool current = erase == e;
            if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
            if (ImGui::Button(e ? "Erase" : "Paint", ImVec2(width, 0))) { m_Tool.End(ctx); erase = e; }
            if (current) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(e ? "Take the ticked types away under the brush. Shift paints." : "Scatter the ticked types under the brush. Shift erases.");
        }
        ImGui::Spacing();
        TerrainBrushTool::DrawSettings(m_Brush);
        ImGui::Spacing();
        if (PropertyGrid::Section("Types")) changedScene |= Palette(ctx, terrain);
        if (PropertyGrid::Section("Chosen type")) changedScene |= Details(ctx, terrain);
        PropertyGrid::Note("Strength sets how fast a stroke fills the brush; the spacing of each type how close they stand.");
        return changedScene;
    }
}
