#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/EntityField.h"
#include "editor/inspector/FieldRows.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/PathMode.h"
#include "scene/Components.h"
#include "scene/path/PathLine.h"
#include "scene/terrain/GroundPainting.h"
#include "scene/terrain/GroundShaping.h"
#include "scene/TransformSystem.h"

#include "imgui.h"
#include <algorithm>

// A path, and what uses one: the ground shaped along it (Ground shape), painted along it (Ground paint), and what goes along it (Follow path).
namespace DXEngine
{
    namespace
    {
        void NeedsPath(EditorContext& ctx, Entity e)
        {
            if (e.Has<PathComponent>()) return;
            PropertyGrid::Note("It needs a path to work along.");
            if (ImGui::Button("Add a Path", ImVec2(-FLT_MIN, 0))) { e.Add<PathComponent>(); ctx.MarkEdited(); }
        }

        void Another(EditorContext& ctx, uint32_t& seed)
        {
            PropertyGrid::Label("Variation", "The same settings, uneven in other places.");
            if (ImGui::Button("Another one", ImVec2(-FLT_MIN, 0))) { seed = seed * 1664525u + 1013904223u; ctx.MarkEdited(); }
        }

        class PathEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Path"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<PathComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext& ctx, Entity e) override
            {
                if (ctx.scene) { GroundPainting::Heal(*ctx.scene, e, ctx.device); GroundShaping::Heal(*ctx.scene, e, ctx.device); }
                e.Remove<PathComponent>();
                ctx.Modes().Path().Stop(ctx);
            }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<PathComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<PathComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                PathComponent& path = e.Get<PathComponent>();
                PathMode& mode = ctx.Modes().Path();
                const bool editing = ctx.Modes().Active() == EditorModeId::Path;
                if (editing) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
                const bool toggle = ImGui::Button(editing ? "Moving its points  (Enter: done)" : "Edit in the viewport", ImVec2(-FLT_MIN, 0));
                if (editing) ImGui::PopStyleColor();
                if (toggle) { if (editing) mode.Stop(ctx); else mode.Edit(ctx); }

                if (PropertyGrid::Begin("path"))
                {
                    const std::shared_ptr<const PathLine> line = Paths::LineOf(e);
                    PropertyGrid::Text("Points", "%zu,  %.0f m", path.points.size(), line ? line->Length() : 0.0f);
                    PropertyGrid::Float("Width", path.width, 0.05f, 0.0f, PathComponent::kWidest, "%.2f m", "From edge to edge. Each point can be wider or narrower.");
                    PropertyGrid::Checkbox("Ring", path.closed, "Its end joins its start. O in the viewport.");
                    PropertyGrid::End();
                }
                if (path.points.size() < 2) { PropertyGrid::Note("Two points or more make a path: click in the viewport."); return; }
                const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
                if (ImGui::Button("Lay on the ground", ImVec2(half, 0)) && ctx.scene)
                {
                    // (on the ground as it is without what this path does to it)
                    GroundShaping::Heal(*ctx.scene, e, ctx.device);
                    TransformSystem::Update(*ctx.scene);
                    Paths::LayOnGround(*ctx.scene, e);
                    ctx.MarkEdited();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every point goes to the height of the terrain under it.");
                ImGui::SameLine();
                if (ImGui::Button("Other way round", ImVec2(half, 0))) { Paths::Reverse(path); ctx.MarkEdited(); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its start becomes its end.");
            }
        };

        class GroundShapeEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Ground shape"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<GroundShapeComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext& ctx, Entity e) override
            {
                if (ctx.scene) GroundShaping::Heal(*ctx.scene, e, ctx.device);       // the ground is as it was
                e.Remove<GroundShapeComponent>();
            }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<GroundShapeComponent>() && !e.Has<TerrainComponent>(); }
            const char* AlsoAdds() const override { return "path"; }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                if (!e.Has<PathComponent>()) e.Add<PathComponent>();
                e.Add<GroundShapeComponent>().area = e.Get<PathComponent>().closed;
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                GroundShapeComponent& s = e.Get<GroundShapeComponent>();
                NeedsPath(ctx, e);
                const PathComponent* path = e.TryGet<PathComponent>();
                if (PropertyGrid::Begin("shape"))
                {
                    PropertyGrid::Checkbox("On", s.on, "Off: the ground is as it was.");
                    if (path && path->closed) PropertyGrid::Checkbox("All inside the ring", s.area, "A terrace, a plateau, a pit. Off: only along the line.");
                    PropertyGrid::Float("Height", s.height, 0.05f, -1000.0f, 1000.0f, "%.2f m", "Above the path (below it: less than 0). A sunken road, a dam.");
                    static const char* const kMoves[] = { "Up and down", "Only up", "Only down" };
                    int move = static_cast<int>(s.move);
                    if (PropertyGrid::Combo("Moves the ground", move, kMoves, 3)) s.move = static_cast<GroundMove>(move);
                    PropertyGrid::End();
                }
                if (PropertyGrid::Section("Sides") && PropertyGrid::Begin("sides"))
                {
                    static const char* const kSides[] = { "Soft", "Straight", "Ledges" };
                    int side = static_cast<int>(s.side);
                    if (PropertyGrid::Combo("Shape", side, kSides, 3)) s.side = static_cast<GroundSide>(side);
                    PropertyGrid::Float("Width", s.sideWidth, 0.1f, 0.0f, 1000.0f, "%.1f m", "How far from the edge it takes to come back to the ground. Little: a cliff.");
                    if (s.side == GroundSide::Ledges)
                    {
                        float ledges = static_cast<float>(s.ledges);
                        if (PropertyGrid::Slider("Ledges", ledges, 1.0f, 20.0f, "%.0f")) s.ledges = static_cast<int>(ledges + 0.5f);
                    }
                    PropertyGrid::Slider("Uneven", s.ragged, 0.0f, 1.0f, "%.2f", "The sides reach further here and less far there, as in nature.");
                    if (s.ragged > 0.0f)
                    {
                        PropertyGrid::Float("Uneven over", s.raggedSize, 0.1f, 0.1f, 1000.0f, "%.1f m", "About how far it is from one bulge to the next.");
                        Another(ctx, s.seed);
                    }
                    PropertyGrid::End();
                }
                if (path && path->points.size() > 1 && ctx.scene && ctx.scene->Registry().view<TerrainComponent>().empty())
                    PropertyGrid::Note("There is no terrain in the scene: nothing to shape.");
                else
                    PropertyGrid::Note("The ground is as it was wherever the path leaves it. What lies lower in the Hierarchy is laid over what lies higher.");
            }
        };

        class GroundPaintEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Ground paint"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<GroundPaintComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext& ctx, Entity e) override
            {
                if (ctx.scene) GroundPainting::Heal(*ctx.scene, e, ctx.device);
                e.Remove<GroundPaintComponent>();
            }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<GroundPaintComponent>() && !e.Has<TerrainComponent>(); }
            const char* AlsoAdds() const override { return "path"; }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                if (!e.Has<PathComponent>()) e.Add<PathComponent>();
                GroundPaintComponent& paint = e.Add<GroundPaintComponent>();
                paint.area = e.Get<PathComponent>().closed;
                if (ctx.scene) paint.layer = SceneEditing::RoadLayer(*ctx.scene);
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                GroundPaintComponent& p = e.Get<GroundPaintComponent>();
                NeedsPath(ctx, e);
                const PathComponent* path = e.TryGet<PathComponent>();
                const std::vector<TerrainLayer>* layers = nullptr;
                if (ctx.scene)
                    for (auto [id, terrain] : ctx.scene->Registry().view<TerrainComponent>().each())
                        if (!layers || terrain.layers.size() > layers->size()) layers = &terrain.layers;
                const size_t count = layers ? layers->size() : 0;
                if (PropertyGrid::Begin("paint"))
                {
                    PropertyGrid::Checkbox("On", p.on, "Off: the paint is as it was.");
                    PropertyGrid::Label("Layer", "Which of the terrain's texture layers");
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    const auto name = [&](int i) { return static_cast<size_t>(i) < count ? std::to_string(i + 1) + "  " + (*layers)[static_cast<size_t>(i)].name : "Layer " + std::to_string(i + 1); };
                    if (ImGui::BeginCombo("##layer", name(p.layer).c_str()))
                    {
                        for (int i = 0; i < static_cast<int>(count); ++i)
                        {
                            ImGui::PushID(i);
                            if (ImGui::Selectable(name(i).c_str(), i == p.layer) && i != p.layer) { p.layer = i; ctx.MarkEdited(); }
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                    if (path && path->closed) PropertyGrid::Checkbox("All inside the ring", p.area, "Off: only along the line.");
                    PropertyGrid::Slider("Strength", p.strength, 0.0f, 1.0f);
                    PropertyGrid::Float("Wider", p.wider, 0.05f, -500.0f, 500.0f, "%.2f m", "Past the path's edge (narrower: less than 0)");
                    PropertyGrid::Float("Fade", p.fade, 0.05f, 0.0f, 500.0f, "%.2f m", "Over how much it gives way to what is beside it");
                    PropertyGrid::Slider("Uneven", p.ragged, 0.0f, 1.0f, "%.2f", "Its edge wanders in and out.");
                    if (p.ragged > 0.0f)
                    {
                        PropertyGrid::Float("Uneven over", p.raggedSize, 0.05f, 0.1f, 1000.0f, "%.1f m");
                        Another(ctx, p.seed);
                    }
                    PropertyGrid::End();
                }
                if (static_cast<size_t>(std::max(p.layer, 0)) >= count)
                    PropertyGrid::Note(count ? "No terrain has this layer: choose another one, or add it in Landscape mode." : "The terrain has no texture layers yet: add them in Landscape mode, under Paint.");
            }
        };

        class PathFollowerEditor final : public ValueComponentEditor<PathFollowerComponent>
        {
        public:
            const char* Name() const override { return "Follow path"; }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<PathFollowerComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<PathFollowerComponent>(); }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                PathFollowerComponent& f = e.Add<PathFollowerComponent>();
                if (!ctx.scene) return true;
                const auto paths = ctx.scene->Registry().view<PathComponent>();       // (the only one there is, is the one)
                if (paths.size() == 1 && *paths.begin() != e.Id()) f.path = ctx.scene->GetUuid(ctx.scene->Wrap(*paths.begin()));
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                if (!ctx.scene) return;
                PathFollowerComponent& f = e.Get<PathFollowerComponent>();
                const Entity path = EntityField::Of(*ctx.scene, f.path, LinkTo::Path);
                const bool there = path.IsValid();
                const std::shared_ptr<const PathLine> line = there ? Paths::LineOf(path) : nullptr;
                const float length = line ? line->Length() : 0.0f;
                FieldRows rows = FieldRows::Of<PathFollowerComponent>(ctx, e);
                if (PropertyGrid::Begin("follow"))
                {
                    for (const char* key : { "path", "speed", "atEnd", "start", "backwards" }) rows.Row(key);
                    rows.RowIf(f.atEnd != PathEnd::Again, "ease");
                    rows.Row("trigger");
                    rows.RowIf(f.trigger && f.atEnd == PathEnd::Back, "stay");
                    PropertyGrid::End();
                }
                rows.BeginGroup("Where on it");
                for (const char* key : { "side", "up", "onGround", "turns" }) rows.Row(key);
                rows.RowIf(f.turns, "level");
                rows.RowIf(f.turns, "turnSpeed", { .format = f.turnSpeed > 0.0f ? nullptr : "at once" });
                rows.RowIf(f.turns, "yaw");
                rows.EndGroup();
                rows.Rest();
                if (!f.path) PropertyGrid::Note("Choose the path it follows.");
                else if (!there) PropertyGrid::Note("There is no such path any more: it stands still.");
                else if (length <= 0.0f) PropertyGrid::Note("The path has no two points yet.");
                else if (f.speed > 0.0f) PropertyGrid::Note("%.0f m, %.0f seconds from one end to the other. It moves while the game runs.", length, length / f.speed);
                else PropertyGrid::Note("It stands still: its speed is 0.");
            }

        protected:
            // which path, and who it waits for, are of this one
            void KeepOnPaste(PathFollowerComponent& pasted, const PathFollowerComponent& now) const override { if (now.path) pasted.path = now.path; }
            void KeepOnReset(PathFollowerComponent& fresh, const PathFollowerComponent& now) const override { fresh.path = now.path; }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakePathEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<PathEditor>());
        editors.push_back(std::make_unique<GroundShapeEditor>());
        editors.push_back(std::make_unique<GroundPaintEditor>());
        editors.push_back(std::make_unique<PathFollowerEditor>());
        return editors;
    }
}
