#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/WaterMode.h"
#include "resources/material/Material.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"

#include "imgui.h"

// A body of water: its shape (River / Lake / Sea, a section each) and how it looks (Water, the same for every kind). The close button of
// a body's section takes the whole body away (a river gives its land back). An older scene's flat sheet of water offers to fit itself to
// the ground. A body is made in Water mode or with Add Component > Water.
namespace DXEngine
{
    namespace
    {
        bool IsBody(Entity e) { return e.Has<RiverComponent>() || e.Has<LakeComponent>() || e.Has<SeaComponent>(); }

        void DrawStones(StoneSettings& s, const char* where, bool open)
        {
            if (!PropertyGrid::Section("Stones", open) || !PropertyGrid::Begin("stones")) return;
            PropertyGrid::Slider("Amount", s.stones, 0.0f, 1.0f, "%.2f", where);
            PropertyGrid::Float("Size", s.stoneSize, 0.02f, 0.1f, 6.0f, "%.2f m");
            PropertyGrid::Color3("Colour", &s.stoneColor.x);
            PropertyGrid::Slider("Moss", s.stoneMoss, 0.0f, 1.0f, "%.2f", "How much of what faces up is grown over.");
            PropertyGrid::Checkbox("Solid", s.stonesSolid, "While the game runs they stop who walks into them.");
            PropertyGrid::End();
        }

        void RemoveWater(EditorContext& ctx, Entity e)
        {
            if (ctx.scene) TerrainWater::Heal(*ctx.scene, e, ctx.device);      // a river gives its land back
            e.Remove<RiverComponent>(); e.Remove<LakeComponent>(); e.Remove<SeaComponent>();
            e.Remove<WaterComponent>(); e.Remove<WaterRipplesComponent>(); e.Remove<WaterWavesComponent>(); e.Remove<MeshRendererComponent>();
            ctx.Modes().Water().Stop(ctx);
        }

        class RiverEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "River"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<RiverComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext& ctx, Entity e) override { RemoveWater(ctx, e); }

            void Draw(EditorContext& ctx, Entity e) override
            {
                RiverComponent& river = e.Get<RiverComponent>();
                const bool editing = ctx.Modes().Active() == EditorModeId::Water && ctx.Modes().Water().CurrentTool() == WaterMode::Tool::EditRiver;
                if (editing) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
                const bool toggle = ImGui::Button(editing ? "Editing the course  (Enter: done)" : "Edit course in the viewport", ImVec2(-FLT_MIN, 0));
                if (editing) ImGui::PopStyleColor();
                if (toggle) { if (editing) ctx.Modes().Water().Stop(ctx); else ctx.Modes().Water().EditCourse(ctx); }

                const int point = ctx.Modes().Water().Point();
                if (PropertyGrid::Begin("course"))
                {
                    PropertyGrid::Text("Points", "%zu", river.points.size());
                    if (editing && point >= 0 && point < static_cast<int>(river.points.size()))
                        PropertyGrid::Slider("Width at point", river.points[point].width, 0.2f, 4.0f, "x %.2f");
                    PropertyGrid::End();
                }
                if (river.points.size() < 2) PropertyGrid::Note("Click the ground in the viewport to place the course: two points or more.");

                if (PropertyGrid::Section("Shape") && PropertyGrid::Begin("shape"))
                {
                    PropertyGrid::Float("Width", river.width, 0.1f, 0.5f, 200.0f, "%.1f m");
                    PropertyGrid::Slider("Width variation", river.widthVariation, 0.0f, 1.0f);
                    PropertyGrid::Slider("Widens downstream", river.widening, 0.0f, 1.5f);
                    PropertyGrid::Slider("Meander", river.meander, 0.0f, 1.0f);
                    PropertyGrid::Float("Bend length", river.meanderLength, 0.5f, 5.0f, 1000.0f, "%.0f m", "About how far it is from one bend to the next.");
                    PropertyGrid::Label("Variation", "The same settings, wandering differently.");
                    if (ImGui::Button("Another one", ImVec2(-FLT_MIN, 0))) { river.seed = river.seed * 1664525u + 1013904223u; ctx.MarkEdited(); }
                    PropertyGrid::End();
                }
                if (PropertyGrid::Section("Bed and banks") && PropertyGrid::Begin("channel"))
                {
                    PropertyGrid::Float("Depth", river.depth, 0.05f, 0.2f, 30.0f, "%.1f m");
                    PropertyGrid::Slider("Deep on bends", river.bendDepth, 0.0f, 1.0f);
                    PropertyGrid::Float("Bank height", river.bankHeight, 0.02f, 0.0f, 5.0f, "%.2f m", "How high the ground beside the water stands over it.");
                    PropertyGrid::Float("Bank spread", river.bankWidth, 0.05f, 0.0f, 6.0f, "%.1f", "How far the banks slope out, in river widths.");
                    PropertyGrid::Checkbox("Dig the bed", river.carve, "Cuts the channel into the terrain. It is put back where the river moves or goes.");
                    PropertyGrid::End();
                }
                if (PropertyGrid::Section("Surface") && PropertyGrid::Begin("surface"))
                {
                    PropertyGrid::Float("Relief", river.relief, 0.01f, 0.0f, 2.0f, "%.2f",
                                        "How much the water piles up before stones and stands in waves where it runs fast. 0 = flat.");
                    PropertyGrid::End();
                }
                DrawStones(river, "Along the banks, and in the rapids out in the stream.", true);
                PropertyGrid::Note("It runs from the higher end to the lower. Steep stretches turn to rapids; a cliff makes a waterfall with a pool under it.");
            }
        };

        class LakeEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Lake / pond"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<LakeComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext& ctx, Entity e) override { RemoveWater(ctx, e); }

            void Draw(EditorContext& ctx, Entity e) override
            {
                TransformComponent& t = e.Get<TransformComponent>();
                LakeComponent& lake = e.Get<LakeComponent>();
                if (PropertyGrid::Begin("lake"))
                {
                    if (PropertyGrid::Float("Water level", t.position.y, 0.05f, 0.0f, 0.0f, "%.2f m", "Raise it and the lake fills further up its hollow.")) t.MarkDirty();
                    PropertyGrid::Float("Reach", lake.reach, 1.0f, 0.0f, 100000.0f, lake.reach > 0.0f ? "%.0f m" : "no limit",
                                        "The furthest the water spreads from the lake's place. Past it the water is cut off, so a level set too high "
                                        "cannot flood the land. 0 = no limit.");
                    PropertyGrid::End();
                }
                if (e.Has<WaterComponent>() && e.Runtime<WaterComponent>().spills)
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.72f, 0.35f, 1.0f));
                    ImGui::TextWrapped("The water is higher than its hollow holds and is cut off at its reach. Lower the level, or let it reach further.");
                    ImGui::PopStyleColor();
                    if (ImGui::Button("Lower to the rim", ImVec2(-FLT_MIN, 0)))
                    {
                        const DirectX::XMFLOAT3 at = t.WorldPosition();
                        const float fitted = TerrainWater::LakeLevel(*ctx.scene, at.x, at.z, at.y, lake.reach);
                        t.position.y += fitted - at.y;                   // the level is the world height: move by the difference
                        t.MarkDirty();
                        ctx.MarkEdited();
                    }
                }
                DrawStones(lake, "Along the shore. 0 = none.", false);
                PropertyGrid::Note("It fills only the hollow it stands in: move it to another hollow and it fills that one.");
            }
        };

        class SeaEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Sea / ocean"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<SeaComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext& ctx, Entity e) override { RemoveWater(ctx, e); }

            void Draw(EditorContext&, Entity e) override
            {
                SeaComponent* sea = &e.Get<SeaComponent>();
                TransformComponent& t = e.Get<TransformComponent>();
                if (PropertyGrid::Begin("sea"))
                {
                    if (PropertyGrid::Float("Water level", t.position.y, 0.05f, 0.0f, 0.0f, "%.2f m")) t.MarkDirty();
                    PropertyGrid::Float("Open sea", sea->reach, 10.0f, 0.0f, 100000.0f, "%.0f m", "Water out to this far round the land, towards the horizon. 0 = only where there is ground.");
                    PropertyGrid::End();
                }
                DrawStones(*sea, "Along the shore. 0 = none.", false);
            }
        };

        // How the water looks: a preset, another body's look, or the numbers. Add Component > Water makes the entity a body.
        class WaterLookEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Water"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override { return e.Has<WaterComponent>(); }
            bool CanAdd(const EditorContext& ctx, Entity e) const override { return ctx.scene && !IsBody(e) && !e.Has<TerrainComponent>(); }
            const char* AlsoAdds() const override { return "meshRenderer"; }

            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::BeginMenu(Name())) return false;
                bool added = false;
                static const struct { const char* name; WaterKind kind; } kBodies[] = {
                    { "River", WaterKind::River }, { "Lake or pond", WaterKind::Lake }, { "Sea or ocean", WaterKind::Sea } };
                for (const auto& body : kBodies)
                    if (ImGui::MenuItem(body.name) && ctx.scene && TerrainWater::AddBody(*ctx.scene, e, body.kind))
                    {
                        if (body.kind == WaterKind::River) ctx.Modes().Water().EditCourse(ctx);
                        added = true;
                    }
                ImGui::EndMenu();
                return added;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                WaterComponent& water = e.Get<WaterComponent>();
                const bool running = e.Has<RiverComponent>();
                if (PropertyGrid::Begin("look"))
                {
                    // a ready-made look, or the one another body has
                    const std::vector<WaterLook>& looks = TerrainWater::Looks();
                    std::vector<const char*> names{ "Custom" };
                    int chosen = 0;
                    for (size_t i = 0; i < looks.size(); ++i)
                    {
                        names.push_back(looks[i].name);
                        if (looks[i].water == water) chosen = static_cast<int>(i) + 1;
                    }
                    if (PropertyGrid::Combo("Preset", chosen, names.data(), static_cast<int>(names.size())) && chosen > 0)
                    {
                        water = looks[chosen - 1].water;
                        ctx.MarkEdited();
                    }
                    if (ctx.scene)
                    {
                        std::vector<Entity> others;
                        std::vector<const char*> otherNames{ "-" };
                        for (const auto id : ctx.scene->Registry().view<WaterComponent, NameComponent>())
                            if (id != e.Id())
                            {
                                others.push_back(ctx.scene->Wrap(id));
                                otherNames.push_back(others.back().Get<NameComponent>().name.c_str());
                            }
                        int from = 0;
                        if (!others.empty() && PropertyGrid::Combo("Copy from", from, otherNames.data(), static_cast<int>(otherNames.size())) && from > 0)
                        {
                            water = others[from - 1].Get<WaterComponent>();
                            ctx.MarkEdited();
                        }
                    }
                    PropertyGrid::Color3("Deep colour", &water.deepColor.x, false);
                    PropertyGrid::Color3("Shallow colour", &water.shallowColor.x, false);
                    PropertyGrid::Float("Clarity", water.clarity, 0.05f, 0.05f, 100.0f, "%.1f m", "How much water it takes to look deep.");
                    PropertyGrid::Slider("Opacity", water.opacity, 0.0f, 1.0f);
                    PropertyGrid::Slider("Roughness", water.roughness, 0.0f, 1.0f);
                    PropertyGrid::Float("Ripples", water.rippleStrength, 0.01f, 0.0f, 4.0f);
                    PropertyGrid::Float("Ripple size", water.rippleSize, 0.05f, 0.1f, 200.0f, "%.1f m");
                    PropertyGrid::Float("Ripple speed", water.rippleSpeed, 0.01f, 0.0f, 10.0f);
                    if (running) PropertyGrid::Float("Current", water.flowSpeed, 0.02f, 0.05f, 4.0f, "%.2f m/s", "How fast calm stretches run; steep ones run faster.");
                    PropertyGrid::Slider("Shore foam", water.shoreFoam, 0.0f, 1.0f);
                    PropertyGrid::Slider(running ? "White water" : "Whitecaps", water.whiteWater, 0.0f, 2.0f);      // (a sea's show from Ripples 0.7 on)
                    PropertyGrid::End();
                }
            }
        };

        // A flat sheet of water from an older scene (a Water material, no body): it shows through under hills and past the land.
        class WaterSheetEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Water sheet"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Has(Entity e) const override
            {
                const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
                return !e.Has<WaterComponent>() && !e.Has<TerrainComponent>() && r && !r->materials.empty() && r->materials[0]
                    && r->materials[0]->GetShadingModel() == ShadingModel::Water;
            }
            void Draw(EditorContext& ctx, Entity e) override
            {
                PropertyGrid::Note("A flat sheet of water: it shows through under hills and past the land.");
                if (ImGui::Button("Fit it to the ground", ImVec2(-FLT_MIN, 0)) && ctx.scene && TerrainWater::AddBody(*ctx.scene, e, WaterKind::Sea))
                    ctx.MarkEdited();
            }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakeWaterEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<RiverEditor>());
        editors.push_back(std::make_unique<LakeEditor>());
        editors.push_back(std::make_unique<SeaEditor>());
        editors.push_back(std::make_unique<WaterLookEditor>());
        editors.push_back(std::make_unique<WaterSheetEditor>());
        return editors;
    }
}
