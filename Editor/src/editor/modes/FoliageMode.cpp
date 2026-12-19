#include "dxpch.h"
#include "editor/modes/FoliageMode.h"
#include "editor/AssetPicker.h"
#include "editor/EditorTheme.h"
#include "editor/PlatformDialogs.h"
#include "editor/PropertyGrid.h"
#include "editor/ViewportMath.h"
#include "editor/inspector/MaterialEditor.h"
#include "camera/Camera.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetNames.h"
#include "assets/model/ModelAsset.h"
#include "core/Log.h"
#include "scene/SceneSerializer.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockAsset.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainStitch.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>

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

        // The rock of the file 'stored' (made in Rock mode) as a foliage model: the one a terrain of the scene scatters already, else read
        // now. Null when the file could not be read (the Console says why).
        std::shared_ptr<const FoliageModel> RockModel(const EditorContext& ctx, const std::string& stored)
        {
            if (ctx.scene)
                for (auto [entity, other] : ctx.scene->Registry().view<FoliageComponent>().each())
                    for (size_t k = 0; k < other.types.size() && k < other.runtime.models.size(); ++k)
                        if (other.types[k].model == stored && other.runtime.models[k]) return other.runtime.models[k];
            if (!ctx.makeBridge) return nullptr;
            const RockAsset::Read read = RockAsset::Load(*ctx.makeBridge(), stored);
            for (const std::string& w : read.warnings) Log::Warning("Foliage", w);
            if (!read.ok) { Log::Warning("Foliage", read.error); return nullptr; }
            return RockAsset::FoliageModelOf(read.rock, ctx.device);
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
            m_Selection.clear();
            m_SelectionMap = nullptr;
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
                            : painting.empty() && tool != Tool::Single ? "Foliage: tick a type in the Tools window to work on it" : nullptr;
        if (problem)
        {
            m_Tool.End(ctx);
            EndMove(ctx);
            if (!ctx.flying) in.Hint(ImGui::GetWindowDrawList(), (std::string(problem) + "   |   Esc: Select").c_str());
            return false;                       // the left button picks, as in Select mode
        }
        KeepSelection(terrain);

        const bool shift = ImGui::GetIO().KeyShift;
        const FoliageComponent& f = terrain.Get<FoliageComponent>();
        std::string what;
        for (const uint16_t i : painting) what += (what.empty() ? "" : ", ") + f.types[i].name;
        char hint[300];
        TerrainBrushTool::Look look;
        bool owns = false;
        if (tool == Tool::Paint || tool == Tool::Erase)
        {
            const bool erasing = (tool == Tool::Erase) != shift;               // Shift turns the chosen tool round, either way
            look.color = erasing ? IM_COL32(255, 140, 120, 230) : IM_COL32(150, 240, 130, 230);
            owns = m_Tool.Update(ctx, in, terrain, m_Brush, TerrainEditing::BrushAction::Scatter(painting, erasing), look);
            std::snprintf(hint, sizeof(hint), "%s %s: drag on the ground   |   1-9 type   |   [ ] or Ctrl+wheel: size   |   %s   |   Esc: Select",
                          erasing ? "Erase" : "Paint", what.c_str(), shift ? (erasing ? "release Shift: paint" : "release Shift: erase") : erasing ? "Shift: paint" : "Shift: erase");
        }
        else
        {
            look.color = tool == Tool::Select ? IM_COL32(120, 200, 255, 230) : tool == Tool::Single ? IM_COL32(150, 240, 130, 230)
                                                                                                    : IM_COL32(255, 210, 120, 230);
            TerrainBrush brush = m_Brush;
            if (tool == Tool::Single) brush.radius = TerrainBrush::kMinRadius;          // a point, not an area
            owns = m_Tool.Update(ctx, in, terrain, brush,
                                 [&](float x, float z, const TerrainBrush& local) { return Press(ctx, terrain, x, z, local); }, look);
            Drag(ctx, terrain);
            const char* chosenName = chosen < f.types.size() ? f.types[chosen].name.c_str() : "";
            const char* into = replaceWith < f.types.size() ? f.types[replaceWith].name.c_str() : "";
            switch (tool)
            {
            case Tool::Single:
                std::snprintf(hint, sizeof(hint), "Single %s: click to place one   |   Shift+click: take the one there away   |   Esc: Select", chosenName);
                break;
            case Tool::Select:
                std::snprintf(hint, sizeof(hint), "Select %s: click one, drag to select under the brush, drag a selected one to move   |   Ctrl: add   |   Shift: deselect   |   Del: remove (%zu)",
                              what.c_str(), m_Selection.size());
                break;
            case Tool::Reapply:
                std::snprintf(hint, sizeof(hint), "Reapply %s: drag over them to give them their rule again   |   [ ] or Ctrl+wheel: size   |   Esc: Select", what.c_str());
                break;
            default:
                std::snprintf(hint, sizeof(hint), "Replace %s with %s: drag over them   |   [ ] or Ctrl+wheel: size   |   Esc: Select", what.c_str(), into);
                break;
            }
        }
        if (!ctx.flying)
        {
            DrawSelection(ctx, in, terrain);
            in.Hint(ImGui::GetWindowDrawList(), hint);
        }
        return owns || m_Moving != nullptr;
    }

    // ---------------------------------------------------------------- the tools that work on what stands there
    namespace
    {
        // Select under the brush: what it passes over joins the selection (or leaves it). Changes no scene.
        class SelectStroke final : public TerrainEditing::ITerrainStroke
        {
        public:
            SelectStroke(Entity terrain, FoliageEdit::Set& selection, std::vector<uint16_t> types, float radius, bool remove)
                : m_Terrain(terrain), m_Selection(selection), m_Types(std::move(types)), m_Radius(radius), m_Remove(remove) {}
            bool valid() const override { return true; }
            bool Move(float x, float z, float) override
            {
                const TerrainComponent* t = m_Terrain.IsValid() ? m_Terrain.TryGet<TerrainComponent>() : nullptr;
                if (!t || !t->foliage) return false;
                bool any = false;
                for (const FoliageInstance& i : FoliageEdit::Within(*t->foliage, x, z, m_Radius, m_Types))
                    any |= m_Remove ? m_Selection.erase(i) > 0 : m_Selection.insert(i).second;
                return any;
            }
            bool Finish() override { return false; }            // (a selection is not an edit of the scene)
            bool changed() const override { return false; }

        private:
            Entity m_Terrain;
            FoliageEdit::Set& m_Selection;
            std::vector<uint16_t> m_Types;
            float m_Radius;
            bool m_Remove;
        };
    }

    uint32_t FoliageMode::NextSeed(Entity terrain)
    {
        const TerrainSettings& s = terrain.Get<TerrainComponent>().settings;
        return (s.revision * 2654435761u) ^ (static_cast<uint32_t>(s.dataId) * 40503u) ^ (m_Seed++ * 0x9e3779b9u);
    }

    std::unique_ptr<TerrainEditing::ITerrainStroke> FoliageMode::Press(EditorContext& ctx, Entity terrain, float x, float z, const TerrainBrush& local)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const FoliageComponent& f = terrain.Get<FoliageComponent>();
        const TerrainComponent& t = terrain.Get<TerrainComponent>();
        switch (tool)
        {
        case Tool::Single:
        {
            if (io.KeyShift)                                     // the one under the mouse, whatever its type, goes
            {
                FoliageInstance hit;
                if (t.foliage && FoliageEdit::Pick(*t.foliage, x, z, FoliageEdit::Reach(f), {}, hit))
                {
                    bool changed = false;
                    TerrainEditing::EditFoliage(*ctx.scene, terrain, { hit }, [](size_t, FoliageInstance&) { return false; }, &changed);
                    if (changed) ctx.MarkEdited();
                }
            }
            else if (chosen < f.types.size()
                     && TerrainEditing::PlaceFoliage(*ctx.scene, terrain, static_cast<uint16_t>(chosen), x, z, NextSeed(terrain)))
                ctx.MarkEdited();
            return nullptr;
        }
        case Tool::Select:
        {
            FoliageInstance hit;
            if (!io.KeyShift && t.foliage && FoliageEdit::Pick(*t.foliage, x, z, FoliageEdit::Reach(f), painting, hit))
            {
                if (io.KeyCtrl)                                  // in or out of the selection
                {
                    if (!m_Selection.erase(hit)) m_Selection.insert(hit);
                    return nullptr;
                }
                if (!m_Selection.count(hit)) m_Selection = { hit };
                // the drag moves the whole selection: one change (one undo step) until the button comes up
                m_Moving = std::make_unique<TerrainEditing::FoliageChange>(*ctx.scene, terrain);
                if (!m_Moving->valid()) { m_Moving.reset(); return nullptr; }
                m_MoveFrom.assign(m_Selection.begin(), m_Selection.end());
                m_MoveNow = m_MoveFrom;
                m_GrabX = x;
                m_GrabZ = z;
                return nullptr;
            }
            if (!io.KeyCtrl && !io.KeyShift) m_Selection.clear();
            return std::make_unique<SelectStroke>(terrain, m_Selection, painting, local.radius, io.KeyShift);
        }
        case Tool::Reapply:
        case Tool::Replace:
        {
            TerrainEditing::FoliageToolStroke::Settings settings;
            settings.replace = tool == Tool::Replace;
            settings.types = painting;
            settings.to = replaceWith;
            settings.reapply = reapply;
            settings.seed = NextSeed(terrain);
            return std::make_unique<TerrainEditing::FoliageToolStroke>(*ctx.scene, terrain, settings, local);
        }
        default:
            return nullptr;
        }
    }

    void FoliageMode::Drag(EditorContext& ctx, Entity terrain)
    {
        if (!m_Moving) return;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) { EndMove(ctx); return; }
        float x, z;
        if (!m_Tool.Hit(x, z)) return;
        const Heightfield& ground = *terrain.Get<TerrainComponent>().heightfield;
        const float halfWidth = ground.Width() * 0.5f, halfDepth = ground.Depth() * 0.5f;
        const float dx = x - m_GrabX, dz = z - m_GrabZ;
        std::vector<FoliageInstance> now = m_Moving->Map().Change(m_MoveNow, [&](size_t k, FoliageInstance& i)
        {
            i.x = std::clamp(m_MoveFrom[k].x + dx, -halfWidth, halfWidth);       // (kept on its own ground)
            i.z = std::clamp(m_MoveFrom[k].z + dz, -halfDepth, halfDepth);
            return true;
        });
        if (now.size() != m_MoveNow.size())                      // one could not be found again: carry on from where they are
        {
            m_MoveFrom = now;
            m_GrabX = x;
            m_GrabZ = z;
        }
        m_MoveNow = std::move(now);
        SetSelection(m_MoveNow);
    }

    void FoliageMode::EndMove(EditorContext& ctx)
    {
        if (!m_Moving) return;
        if (m_Moving->Finish()) ctx.MarkEdited();
        m_Moving.reset();
        m_MoveFrom.clear();
        m_MoveNow.clear();
    }

    void FoliageMode::SetSelection(const std::vector<FoliageInstance>& now)
    {
        m_Selection = FoliageEdit::Set(now.begin(), now.end());
    }

    void FoliageMode::KeepSelection(Entity terrain)
    {
        const FoliageMap* map = terrain.IsValid() && terrain.Has<TerrainComponent>() ? terrain.Get<TerrainComponent>().foliage.get() : nullptr;
        if (!map) { m_Selection.clear(); m_SelectionMap = nullptr; return; }
        if (m_Moving || (map == m_SelectionMap && map->Count() == m_SelectionCount)) return;
        m_Selection = FoliageEdit::StillThere(*map, m_Selection);          // an undo step, an erase stroke, a type removed ...
        m_SelectionMap = map;
        m_SelectionCount = map->Count();
    }

    size_t FoliageMode::SelectAll(Entity terrain)
    {
        const FoliageMap* map = terrain.IsValid() && terrain.Has<TerrainComponent>() ? terrain.Get<TerrainComponent>().foliage.get() : nullptr;
        if (!map) return 0;
        SetSelection(FoliageEdit::OfTypes(*map, painting));
        return m_Selection.size();
    }

    // A ring on the ground round each selected one (at most a few thousand: more are counted, not drawn).
    void FoliageMode::DrawSelection(EditorContext& ctx, const ViewportInput& in, Entity terrain) const
    {
        if (m_Selection.empty() || !ctx.camera) return;
        const TerrainComponent& t = terrain.Get<TerrainComponent>();
        const TransformComponent* transform = terrain.TryGet<TransformComponent>();
        if (!t.heightfield || !transform) return;
        const std::vector<float> reach = FoliageEdit::Reach(terrain.Get<FoliageComponent>());
        const DirectX::XMMATRIX world = transform->World();
        Camera& camera = *ctx.camera->GetCamera();
        const DirectX::XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(in.imageX, in.imageY), ImVec2(in.imageX + in.imageW, in.imageY + in.imageH), true);
        const auto onScreen = [&](float x, float z, ImVec2& out)
        {
            DirectX::XMFLOAT3 w;
            DirectX::XMStoreFloat3(&w, DirectX::XMVector3Transform(DirectX::XMVectorSet(x, t.heightfield->HeightAt(x, z) + 0.05f, z, 1.0f), world));
            DirectX::XMFLOAT2 s;
            if (!ViewportMath::ProjectToViewport(w, view, proj, in.imageW, in.imageH, s)) return false;
            out = ImVec2(in.imageX + s.x, in.imageY + s.y);
            return true;
        };
        const ImU32 color = IM_COL32(120, 200, 255, 240);
        size_t drawn = 0;
        for (const FoliageInstance& i : m_Selection)
        {
            if (++drawn > 4000) break;
            const float r = (i.type < reach.size() ? reach[i.type] : 0.3f) * std::max(i.scale, 0.25f);
            ImVec2 previous;
            bool have = false;
            for (int k = 0; k <= 12; ++k)
            {
                const float a = 6.2831853f * static_cast<float>(k) / 12.0f;
                ImVec2 p;
                const bool ok = onScreen(i.x + r * std::cos(a), i.z + r * std::sin(a), p);
                if (ok && have) dl->AddLine(previous, p, color, 1.5f);
                previous = p;
                have = ok;
            }
        }
        dl->PopClipRect();
    }

    bool FoliageMode::HandleKeys(EditorContext& ctx)
    {
        const ImGuiIO& io = ImGui::GetIO();
        Entity terrain = SelectedTerrain(ctx);
        // Delete with rocks or plants selected takes them away (not the terrain, which is the selected entity)
        bool ownsDelete = false;
        if (tool == Tool::Select && terrain.IsValid() && ctx.scene)
        {
            KeepSelection(terrain);
            if (!m_Selection.empty() && !m_Moving && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                bool changed = false;
                TerrainEditing::EditFoliage(*ctx.scene, terrain, std::vector<FoliageInstance>(m_Selection.begin(), m_Selection.end()),
                                            [](size_t, FoliageInstance&) { return false; }, &changed);
                m_Selection.clear();
                if (changed) ctx.MarkEdited();
                return true;
            }
            ownsDelete = !m_Selection.empty();                    // (Delete stays the selection's)
        }
        if (io.KeyShift || io.KeyCtrl || !terrain.IsValid()) return ownsDelete;      // (Shift+number switches modes)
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
        return ownsDelete;
    }

    // ---------------------------------------------------------------- the panel
    // Which model one foliage type draws, on the selected terrain and the terrains joined to it that have the same type (by name at that
    // place in their list). True when it changed.
    bool FoliageMode::ModelRow(EditorContext& ctx, Entity selected, uint32_t index)
    {
        const FoliageComponent& f = selected.Get<FoliageComponent>();
        const FoliageType& type = f.types[index];
        const std::string current = type.model;
        const std::string name = type.name;
        // (a model file is made into a model for each terrain; a rock file's is made once, 'rock')
        const auto use = [&](const std::string& path, const ModelAsset* asset, const std::shared_ptr<const FoliageModel>& rock = nullptr)
        {
            bool any = false;
            for (const Entity terrain : ctx.scene ? TerrainStitch::Connected(*ctx.scene, selected) : std::vector<Entity>{ selected })
            {
                const FoliageComponent* other = terrain.TryGet<FoliageComponent>();
                if (other && index < other->types.size() && other->types[index].name == name)
                    any |= rock ? TerrainEditing::SetFoliageModel(terrain, index, path, rock) : TerrainEditing::SetFoliageModel(terrain, index, path, asset);
            }
            if (any) ctx.MarkEdited();
            return any;
        };
        const bool isRock = RockAsset::IsRockFile(current);

        // the model: one of the project's (the list, or a drop from the Content Browser), or any file; empty = the built-in shape
        bool changed = false;
        std::string path = isRock ? std::string() : current;
        AssetPicker::Options options;
        options.kind = AssetPicker::Kind::Model;
        options.allowClear = !path.empty();
        const std::string builtIn = isRock ? std::string("None: the rock file below") : "Built in (" + type.shape + ")";
        options.emptyText = builtIn.c_str();
        options.tooltip = "Any model the engine imports (glTF, FBX, OBJ ...). Set its size with Smallest and Biggest. Clear it for the built-in shape.";
        if (AssetPicker::Row("Model", path, options) && ctx.loadModel)
        {
            if (path.empty()) { changed = use(std::string(), nullptr); m_ModelProblem = nullptr; }
            else
            {
                const std::shared_ptr<ModelAsset> asset = ctx.loadModel(path);
                changed = asset && use(path, asset.get());
                m_ModelProblem = changed ? nullptr : !asset ? "That file could not be imported (the Console says why)."
                                                            : "That model has nothing to scatter: it needs a mesh that is not animated.";
            }
        }

        // or a rock made in Rock mode (Save as rock file): edited there, every terrain that scatters it changes with it
        std::string rockPath = isRock ? current : std::string();
        AssetPicker::Options rockOptions;
        rockOptions.kind = AssetPicker::Kind::Rock;
        rockOptions.importFolder = "rocks";
        rockOptions.allowClear = isRock;
        rockOptions.emptyText = "None";
        rockOptions.tooltip = "A rock made in Rock mode and saved as a rock file. Editing that rock changes what this type scatters.";
        if (AssetPicker::Row("Rock", rockPath, rockOptions))
        {
            if (rockPath.empty()) { changed = use(std::string(), nullptr); m_ModelProblem = nullptr; }
            else
            {
                const std::shared_ptr<const FoliageModel> model = RockModel(ctx, rockPath);
                changed = model && use(rockPath, nullptr, model);
                m_ModelProblem = changed ? nullptr : "That rock file could not be used (the Console says why).";
            }
        }
        if (const FoliageModel* own = index < f.runtime.models.size() ? f.runtime.models[index].get() : nullptr)
        {
            PropertyGrid::Label("");
            ImGui::TextDisabled(own->fitted == 1.0f ? "%.2f m tall at 1 x" : "%.2f m tall at 1 x (resized to fit)", own->height);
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
            if (ImGui::BeginMenu("From a model", ctx.loadModel != nullptr))
            {
                AssetPicker::Options options;
                options.kind = AssetPicker::Kind::Model;
                std::string path;
                if (AssetPicker::MenuItems(options, path))
                {
                    const std::shared_ptr<ModelAsset> asset = ctx.loadModel(path);
                    FoliageType type = FoliageTypes::Builtin("bush");
                    type.name = Assets::FileStem(path);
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
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("From a rock file", ctx.makeBridge != nullptr))
            {
                AssetPicker::Options options;
                options.kind = AssetPicker::Kind::Rock;
                options.importFolder = "rocks";
                std::string path;
                if (AssetPicker::MenuItems(options, path))
                {
                    const std::shared_ptr<const FoliageModel> model = RockModel(ctx, path);
                    FoliageType type = FoliageTypes::Builtin("rock");
                    type.name = Assets::FileStem(path);
                    added = model ? TerrainEditing::AddFoliageType(terrain, type) : -1;
                    if (added >= 0) TerrainEditing::SetFoliageModel(terrain, static_cast<uint32_t>(added), path, model);
                    m_ModelProblem = model ? nullptr : "That rock file could not be used (the Console says why).";
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("From a foliage asset", ctx.makeBridge != nullptr))
            {
                AssetPicker::Options options;
                options.kind = AssetPicker::Kind::Foliage;
                options.importFolder = "foliage";
                std::string path;
                if (AssetPicker::MenuItems(options, path)) added = AddFromAsset(ctx, terrain, path);
                ImGui::EndMenu();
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

    // ---------------------------------------------------------------- the tools
    bool FoliageMode::ToolBar(EditorContext& ctx)
    {
        const struct { Tool tool; const char* name; const char* tip; } tools[] = {
            { Tool::Paint,   "Paint",   "Scatter the ticked types under the brush, each by its rule. Shift erases." },
            { Tool::Erase,   "Erase",   "Take the ticked types away under the brush. Shift paints." },
            { Tool::Single,  "Single",  "A click places one of the chosen type there. Shift + click takes away the one under the mouse." },
            { Tool::Select,  "Select",  "Pick rocks and plants of the ticked types: click, or drag the brush. Drag a selected one to move them;\n"
                                        "Delete takes them away. Turn, resize, reapply or change the type of the selection below." },
            { Tool::Reapply, "Reapply", "The ticked types under the brush take their rule again: a new size and turn, and gone where it may\n"
                                        "no longer stand. For after you changed the rule." },
            { Tool::Replace, "Replace", "The ticked types under the brush become another type." } };
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float width = (ImGui::GetContentRegionAvail().x - spacing * 2.0f) / 3.0f;
        bool changed = false;
        for (int k = 0; k < static_cast<int>(std::size(tools)); ++k)
        {
            if (k % 3) ImGui::SameLine();
            const bool current = tool == tools[k].tool;
            if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
            char label[32];
            std::snprintf(label, sizeof(label), "%s##foliagetool", tools[k].name);
            if (ImGui::Button(label, ImVec2(width, 0)) && !current)
            {
                m_Tool.End(ctx);
                EndMove(ctx);
                tool = tools[k].tool;
                changed = true;
            }
            if (current) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tools[k].tip);
        }
        return changed;
    }

    bool FoliageMode::ToolPanel(EditorContext& ctx, Entity terrain)
    {
        bool changedScene = false;
        FoliageComponent& f = terrain.Get<FoliageComponent>();
        const auto ticked = [&]
        {
            std::vector<FoliageInstance> all;
            if (const FoliageMap* map = terrain.Get<TerrainComponent>().foliage.get()) all = FoliageEdit::OfTypes(*map, painting);
            return all;
        };
        switch (tool)
        {
        case Tool::Paint:
        case Tool::Erase:
            TerrainBrushTool::DrawSettings(m_Brush);
            break;
        case Tool::Single:
            PropertyGrid::Note("Click on the ground: one %s there, with a turn and size from its rule. Shift + click takes away the one under "
                               "the mouse. (The chosen type: the row picked under Types.)", chosen < f.types.size() ? f.types[chosen].name.c_str() : "");
            break;
        case Tool::Select:
            changedScene |= SelectionPanel(ctx, terrain);
            break;
        case Tool::Reapply:
            if (PropertyGrid::Begin("reapply"))
            {
                PropertyGrid::Checkbox("Size", reapply.size, "A new size between the rule's Smallest and Biggest.");
                PropertyGrid::Checkbox("Turn", reapply.turn, "A new turn about the upright.");
                PropertyGrid::Checkbox("Where it stands", reapply.ground,
                                       "Take away those standing where the rule no longer lets them: too steep, out of the height band,\n"
                                       "off their texture layer, in a hole, or a plant under water.");
                PropertyGrid::End();
            }
            TerrainBrushTool::DrawSettings(m_Brush);
            ImGui::BeginDisabled(painting.empty() || !ctx.scene);
            if (ImGui::Button("Reapply on the whole terrain", ImVec2(-FLT_MIN, 0)))
            {
                bool changed = false;
                TerrainEditing::ReapplyFoliage(*ctx.scene, terrain, ticked(), reapply, NextSeed(terrain), &changed);
                if (changed) { ctx.MarkEdited(); changedScene = true; }
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Every one of the ticked types at once. Ctrl+Z takes it back.");
            break;
        case Tool::Replace:
        {
            replaceWith = static_cast<uint16_t>(std::min<size_t>(replaceWith, f.types.empty() ? 0 : f.types.size() - 1));
            if (PropertyGrid::Begin("replace"))
            {
                PropertyGrid::Label("With", "What the ticked types under the brush become (their place and turn stay, the size is the new type's).");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##with", replaceWith < f.types.size() ? f.types[replaceWith].name.c_str() : ""))
                {
                    for (uint16_t k = 0; k < f.types.size(); ++k)
                    {
                        ImGui::PushID(k);
                        if (ImGui::Selectable(f.types[k].name.c_str(), k == replaceWith)) replaceWith = k;
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                PropertyGrid::End();
            }
            TerrainBrushTool::DrawSettings(m_Brush);
            ImGui::BeginDisabled(painting.empty() || !ctx.scene);
            if (ImGui::Button("Replace on the whole terrain", ImVec2(-FLT_MIN, 0)))
            {
                bool changed = false;
                std::vector<FoliageInstance> all = ticked();
                std::erase_if(all, [&](const FoliageInstance& i) { return i.type == replaceWith; });
                TerrainEditing::ReplaceFoliage(*ctx.scene, terrain, all, replaceWith, NextSeed(terrain), &changed);
                if (changed) { ctx.MarkEdited(); changedScene = true; }
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Every one of the ticked types at once. Ctrl+Z takes it back.");
            break;
        }
        }
        return changedScene;
    }

    // The selection: how many, and what can be done to it. True when the scene changed.
    bool FoliageMode::SelectionPanel(EditorContext& ctx, Entity terrain)
    {
        bool changedScene = false;
        FoliageComponent& f = terrain.Get<FoliageComponent>();
        if (PropertyGrid::Begin("selectbrush"))
        {
            if (PropertyGrid::Float("Brush size", m_Brush.radius, 0.5f, TerrainBrush::kMinRadius, TerrainBrush::kMaxRadius, "%.1f m",
                                    "How wide a drag selects.  [ ]  or  Ctrl + mouse wheel  in the viewport."))
                m_Brush.Clamp();
            PropertyGrid::End();
        }
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float half = (ImGui::GetContentRegionAvail().x - spacing) / 2.0f;
        if (ImGui::Button("Select all", ImVec2(half, 0))) SelectAll(terrain);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every one of the ticked types on this terrain.");
        ImGui::SameLine();
        ImGui::BeginDisabled(m_Selection.empty());
        if (ImGui::Button("Select none", ImVec2(half, 0))) m_Selection.clear();
        ImGui::EndDisabled();

        if (m_Selection.empty())
        {
            PropertyGrid::Note("Nothing selected. Click one of the ticked types, or drag over them.");
            return false;
        }
        std::vector<size_t> perType(f.types.size(), 0);
        for (const FoliageInstance& i : m_Selection) if (i.type < perType.size()) ++perType[i.type];
        std::string what;
        for (size_t k = 0; k < perType.size(); ++k)
            if (perType[k]) what += (what.empty() ? "" : ", ") + std::to_string(perType[k]) + " " + f.types[k].name;
        PropertyGrid::Note("%zu selected: %s", m_Selection.size(), what.c_str());

        // every action below is one undo step, and the selection follows what it made
        const std::vector<FoliageInstance> selected(m_Selection.begin(), m_Selection.end());
        bool changed = false;
        const auto apply = [&](const std::function<bool(size_t, FoliageInstance&)>& edit)
        {
            SetSelection(TerrainEditing::EditFoliage(*ctx.scene, terrain, selected, edit, &changed));
        };
        const float third = (ImGui::GetContentRegionAvail().x - spacing * 2.0f) / 3.0f;
        ImGui::BeginDisabled(!ctx.scene || m_Moving != nullptr);
        if (ImGui::Button("Turn -45", ImVec2(third, 0))) apply([](size_t, FoliageInstance& i) { i.yaw -= 0.7853982f; return true; });
        ImGui::SameLine();
        if (ImGui::Button("Turn +45", ImVec2(third, 0))) apply([](size_t, FoliageInstance& i) { i.yaw += 0.7853982f; return true; });
        ImGui::SameLine();
        if (ImGui::Button("Any turn", ImVec2(third, 0)))
        {
            const uint32_t seed = NextSeed(terrain);
            apply([seed](size_t, FoliageInstance& i) { i.yaw = FoliageEdit::Roll(i, seed, 2) * 6.2831853f; return true; });
        }
        if (ImGui::Button("Smaller", ImVec2(third, 0))) apply([](size_t, FoliageInstance& i) { i.scale = std::max(0.05f, i.scale / 1.15f); return true; });
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Each a seventh smaller (whatever its rule says).");
        ImGui::SameLine();
        if (ImGui::Button("Bigger", ImVec2(third, 0))) apply([](size_t, FoliageInstance& i) { i.scale = std::min(20.0f, i.scale * 1.15f); return true; });
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Each a seventh bigger (whatever its rule says).");
        ImGui::SameLine();
        if (ImGui::Button("Reapply", ImVec2(third, 0)))
            SetSelection(TerrainEditing::ReapplyFoliage(*ctx.scene, terrain, selected, reapply, NextSeed(terrain), &changed));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Their rule again, as the Reapply tool sets it (size, turn, where they may stand).");

        replaceWith = static_cast<uint16_t>(std::min<size_t>(replaceWith, f.types.empty() ? 0 : f.types.size() - 1));
        ImGui::SetNextItemWidth(half);
        if (ImGui::BeginCombo("##into", replaceWith < f.types.size() ? f.types[replaceWith].name.c_str() : ""))
        {
            for (uint16_t k = 0; k < f.types.size(); ++k)
            {
                ImGui::PushID(k);
                if (ImGui::Selectable(f.types[k].name.c_str(), k == replaceWith)) replaceWith = k;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Change type", ImVec2(half, 0)))
            SetSelection(TerrainEditing::ReplaceFoliage(*ctx.scene, terrain, selected, replaceWith, NextSeed(terrain), &changed));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("They become the type on the left: the same place and turn, a size from its rule.");

        if (ImGui::Button("Delete", ImVec2(-FLT_MIN, 0)))
        {
            TerrainEditing::EditFoliage(*ctx.scene, terrain, selected, [](size_t, FoliageInstance&) { return false; }, &changed);
            m_Selection.clear();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes them away (the Delete key does too). Ctrl+Z brings them back.");
        ImGui::EndDisabled();
        if (changed)
        {
            ctx.MarkEdited();
            changedScene = true;
            KeepSelection(terrain);
        }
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
        bool typeEdited = false;                                    // the type's settings (not which types there are)
        if (PropertyGrid::Begin("foliagetype"))
        {
            if (AssetRow(ctx, terrain, i)) changedScene = true;
            if (ModelRow(ctx, terrain, i)) changedScene = typeEdited = true;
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
            if (edited) { FoliageTypes::Sanitize(f.types); ctx.MarkEdited(); changedScene = typeEdited = true; }
            PropertyGrid::End();
        }
        if (MaterialsOf(ctx, terrain, i)) changedScene = typeEdited = true;
        if (typeEdited && i < f.types.size() && !f.types[i].asset.empty())      // a linked type: its file, once the gesture is over
            m_Pending = { ctx.scene ? ctx.scene->GetUuid(terrain) : Uuid(), i, f.types[i].asset };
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

    // ---------------------------------------------------------------- foliage assets
    // A type linked to the foliage asset 'stored', added to the terrain. One already in the scene is copied (with its materials and model:
    // one asset, one set of objects); else the file is read. The index added, or -1 (m_ModelProblem says why).
    int FoliageMode::AddFromAsset(EditorContext& ctx, Entity terrain, const std::string& stored)
    {
        if (ctx.scene)
            for (auto [entity, other] : ctx.scene->Registry().view<FoliageComponent>().each())
                for (size_t k = 0; k < other.types.size(); ++k)
                    if (other.types[k].asset == stored)
                    {
                        const FoliageType type = other.types[k];
                        const std::shared_ptr<const FoliageModel> model = k < other.runtime.models.size() ? other.runtime.models[k] : nullptr;
                        const int added = TerrainEditing::AddFoliageType(terrain, type);
                        if (added >= 0) terrain.Get<FoliageComponent>().runtime.models[static_cast<size_t>(added)] = model;
                        return added;
                    }

        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge();
        std::string text;
        if (!bridge->ReadProjectFile(stored, text)) { m_ModelProblem = "That file could not be read."; return -1; }
        FoliageAsset::Read read = FoliageAsset::FromText(text, *bridge, stored);
        for (const std::string& w : read.warnings) Log::Warning("Foliage", w);
        if (!read.ok) { Log::Warning("Foliage", read.error); m_ModelProblem = "That is not a foliage asset (the Console says why)."; return -1; }
        read.type.asset = stored;
        const int added = TerrainEditing::AddFoliageType(terrain, read.type);
        if (added < 0 || read.type.model.empty()) return added;
        if (RockAsset::IsRockFile(read.type.model))
        {
            const std::shared_ptr<const FoliageModel> rock = RockModel(ctx, read.type.model);
            if (!rock || !TerrainEditing::SetFoliageModel(terrain, static_cast<uint32_t>(added), read.type.model, rock))
                m_ModelProblem = "The asset's rock file could not be used: its built-in shape stands in.";
        }
        else
        {
            const std::shared_ptr<ModelAsset> asset = ctx.loadModel ? ctx.loadModel(read.type.model) : nullptr;
            if (!asset || !TerrainEditing::SetFoliageModel(terrain, static_cast<uint32_t>(added), read.type.model, asset.get()))
                m_ModelProblem = "The asset's model could not be used: its built-in shape stands in.";
        }
        terrain.Get<FoliageComponent>().types[static_cast<size_t>(added)].materials = read.type.materials;   // (SetFoliageModel clears them)
        return added;
    }

    bool FoliageMode::WriteAsset(EditorContext& ctx, const FoliageType& type, const std::string& stored)
    {
        if (!ctx.makeBridge) return false;
        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge();
        const FoliageAsset::Written written = FoliageAsset::ToText(type, *bridge);
        for (const std::string& w : written.warnings) Log::Warning("Foliage", w);
        const std::string path = AssetNames::FromStoredPath(stored, ctx.projectRoot);
        const std::filesystem::path file(std::u8string(path.begin(), path.end()));
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << written.text;
        if (!out)
        {
            Log::Error("Foliage", "the foliage asset '" + stored + "' could not be written");
            return false;
        }
        Log::Trace("Foliage", "wrote the foliage asset '" + stored + "'");
        return true;
    }

    bool FoliageMode::AssetRow(EditorContext& ctx, Entity terrain, uint32_t index)
    {
        FoliageType& type = terrain.Get<FoliageComponent>().types[index];
        PropertyGrid::Label("Asset", "A foliage asset is a file of the project: the type set up once, used on any terrain and in any scene.");
        if (type.asset.empty())
        {
            ImGui::TextDisabled("this terrain's own");
            PropertyGrid::Label("");
            if (ImGui::Button("Save as asset..."))
            {
                // straight into the project's assets/foliage, named after the type (no file dialog: it is an asset of the project, as in
                // Unreal's "Create asset"; the Content Browser renames and moves it)
                const std::filesystem::path folder = std::filesystem::path(ctx.projectRoot) / "assets" / "foliage";
                std::error_code ec;
                std::filesystem::create_directories(folder, ec);
                std::string base = type.name.empty() ? std::string("Foliage") : type.name;
                for (char& c : base) if (std::strchr("<>:\"/\\|?*", c) || static_cast<unsigned char>(c) < 32) c = '_';
                std::filesystem::path file = folder / (base + FoliageAsset::kExtension);
                for (int n = 2; std::filesystem::exists(file, ec) && n < 1000; ++n)
                    file = folder / (base + " " + std::to_string(n) + FoliageAsset::kExtension);
                const std::string stored = AssetNames::ToStoredPath(file.generic_string(), ctx.projectRoot);
                if (!WriteAsset(ctx, type, stored)) return false;
                type.asset = stored;
                ctx.MarkEdited();
                return true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Saves it to assets/foliage in the project: use this type on other terrains and in other scenes,\nand change it in one place.");
            return false;
        }
        const size_t slash = type.asset.find_last_of('/');
        ImGui::TextUnformatted(slash == std::string::npos ? type.asset.c_str() : type.asset.c_str() + slash + 1);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nEditing the type changes this file and every terrain that uses it.", type.asset.c_str());
        PropertyGrid::Label("");
        if (ImGui::Button("Make local"))
        {
            if (m_Pending.asset == type.asset) SaveLinked(ctx, true);     // what was edited reaches the file first
            type.asset.clear();
            ctx.MarkEdited();
            return true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("This terrain keeps the type as it is, as its own: editing it no longer changes the file.");
        return false;
    }

    void FoliageMode::SaveLinked(EditorContext& ctx, bool force)
    {
        if (m_Pending.asset.empty() || !ctx.scene) return;
        if (!force && (ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left))) return;     // a drag still going on
        const PendingAsset pending = std::move(m_Pending);
        m_Pending = {};

        Entity terrain = ctx.scene->FindByUuid(pending.terrain);
        FoliageComponent* source = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        if (!source || pending.index >= source->types.size() || source->types[pending.index].asset != pending.asset) return;   // gone meanwhile
        const FoliageType& type = source->types[pending.index];
        if (!WriteAsset(ctx, type, pending.asset)) return;

        // every other use of the file, in this scene, takes the change (the same material objects: one asset, one look)
        const std::shared_ptr<const FoliageModel> model = pending.index < source->runtime.models.size() ? source->runtime.models[pending.index] : nullptr;
        bool any = false;
        for (auto [entity, other] : ctx.scene->Registry().view<FoliageComponent>().each())
            for (size_t k = 0; k < other.types.size(); ++k)
            {
                if ((&other == source && k == pending.index) || other.types[k].asset != pending.asset || other.types[k] == type) continue;
                other.types[k] = type;
                other.runtime.models.resize(other.types.size());
                other.runtime.models[k] = model;
                any = true;
            }
        if (any) ctx.MarkEdited();
    }

    bool FoliageMode::DrawPanel(EditorContext& ctx)
    {
        SaveLinked(ctx);                                           // a linked type edited last frame: written once the drag is over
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
        KeepSelection(terrain);
        ToolBar(ctx);
        ImGui::Spacing();
        changedScene |= ToolPanel(ctx, terrain);
        ImGui::Spacing();
        if (PropertyGrid::Section("Types")) changedScene |= Palette(ctx, terrain);
        if (PropertyGrid::Section("Chosen type")) changedScene |= Details(ctx, terrain);
        PropertyGrid::Note("Strength sets how fast a stroke fills the brush; the spacing of each type how close they stand.");
        return changedScene;
    }
}
