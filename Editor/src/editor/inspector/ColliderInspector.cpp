#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/CollisionCosts.h"
#include "editor/PropertyGrid.h"
#include "scene/Components.h"
#include "physics/ColliderShapes.h"
#include "physics/RigidBodies.h"
#include "scene/scatter/ScatterComponent.h"

#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        constexpr const char* kShapes[] = { "Automatic", "Box", "Sphere", "Capsule", "Hull", "Pieces", "Triangles" };      // as ColliderShape

        constexpr const char* kAxes[] = { "Its X", "Its Y", "Its Z" };                                           // as ColliderComponent::axis

        bool HasASize(ColliderShape s) { return s == ColliderShape::Box || s == ColliderShape::Sphere || s == ColliderShape::Capsule; }

        // What the entity is to someone who walks into it (physics/ColliderComponent.h). It acts only while the game runs.
        class ColliderEditor final : public ValueComponentEditor<ColliderComponent>
        {
        public:
            const char* Name() const override { return "Collider"; }
            ComponentCategory Category() const override { return ComponentCategory::Physics; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<ColliderComponent>(); }
            // A terrain is solid without one, a character is its own capsule, and a Scatter's items say themselves what they are
            bool CanAdd(const EditorContext&, Entity e) const override
            {
                return !e.Has<ColliderComponent>() && !e.Has<TerrainComponent>() && !e.Has<CharacterControllerComponent>() && !e.Has<ScatterComponent>();
            }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                ColliderComponent c;
                // nothing to take a shape from: a box, which one can see the size of
                if (ctx.scene && ColliderShapes::PiecesOf(*ctx.scene, e).empty()) c.shape = ColliderShape::Box;
                e.Add<ColliderComponent>(c);
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ColliderComponent& c = e.Get<ColliderComponent>();
                if (!PropertyGrid::Begin("collider")) return;
                int shape = static_cast<int>(c.shape);
                if (PropertyGrid::Combo("Shape", shape, kShapes, IM_ARRAYSIZE(kShapes)))
                {
                    const bool sized = HasASize(c.shape);
                    c.shape = static_cast<ColliderShape>(shape);
                    if (!sized && HasASize(c.shape) && ctx.scene) ColliderShapes::Fit(*ctx.scene, e, c);     // it starts round the model
                    ctx.MarkEdited();
                }
                if (HasASize(c.shape)) PropertyGrid::Vec3("Middle", c.offset, 0.02f);
                if (c.shape == ColliderShape::Box) PropertyGrid::Vec3("Size", c.size, 0.02f, { 1.0f, 1.0f, 1.0f });
                if (c.shape == ColliderShape::Sphere || c.shape == ColliderShape::Capsule) PropertyGrid::Float("Radius", c.radius, 0.01f, 0.0f, 10000.0f, "%.2f m");
                if (c.shape == ColliderShape::Capsule) PropertyGrid::Float("Height", c.height, 0.02f, 0.0f, 10000.0f, "%.2f m", "From end to end");
                if (int axis = c.axis; c.shape == ColliderShape::Capsule && PropertyGrid::Combo("Along", axis, kAxes, IM_ARRAYSIZE(kAxes))) { c.axis = static_cast<uint8_t>(axis); ctx.MarkEdited(); }
                const ColliderShape is = ColliderShapes::Resolve(e, c.shape);
                if (is == ColliderShape::Pieces)
                    if (float most = c.mostPieces; PropertyGrid::Float("At most", most, 0.1f, 1.0f, 64.0f, "%.0f wraps", "More follow the model more closely, take longer to make when the game starts, and cost a little more"))
                        c.mostPieces = static_cast<uint8_t>(std::clamp(most, 1.0f, 64.0f));
                if (is == ColliderShape::Triangles)
                    if (float cm = c.tolerance * 100.0f; PropertyGrid::Float("Within", cm, 0.02f, 0.0f, 10.0f, "%.1f cm",
                            "How far its triangles may lie from the drawn ones. 1 cm: nobody notices, and of a dense model few are left.\n0: exactly the drawn ones. From about 3 cm on thin things (a plank, a railing) may get holes."))
                        c.tolerance = std::clamp(cm, 0.0f, 10.0f) * 0.01f;
                PropertyGrid::Float("Friction", c.friction, 0.01f, 0.0f, 10.0f, "%.2f", "0 is ice");
                PropertyGrid::Float("Bounce", c.bounce, 0.01f, 0.0f, 1.0f, "%.2f", "0 is none, 1 is all of it");
                PropertyGrid::End();

                if (!ctx.scene) return;
                if (e.Has<ScatterComponent>())
                    PropertyGrid::Note("This is one shape where the Scatter itself stands, not one for each thing it scatters. For those, remove this and set Solid of the item in the Scatter section.");
                if (HasASize(c.shape))
                {
                    const bool shaping = ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Collider);
                    if (shaping) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::SmallButton("Edit shape")) ctx.colliderHandles.Toggle(ctx);
                    if (shaping) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag its sides in the viewport");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Fit to the model") && ColliderShapes::Fit(*ctx.scene, e, c)) ctx.MarkEdited();
                }
                else if (ColliderShapes::PiecesOf(*ctx.scene, e).empty())
                    PropertyGrid::Note("No mesh here or under it: it is not solid. Pick a box, a sphere or a capsule.");
                else if (c.shape == ColliderShape::Triangles && RigidBodies::Over(*ctx.scene, e).IsValid())
                    PropertyGrid::Note("Exact triangles cannot fall (it has a Rigid Body): it is tight wraps instead, which follow the model closely.");
                else if (ColliderShapes::Resolve(e, c.shape) == ColliderShape::Hull)
                    PropertyGrid::Note("Hull: one tight wrap, with hollows filled in.");
                else if (ColliderShapes::Resolve(e, c.shape) == ColliderShape::Pieces)
                    PropertyGrid::Note("Pieces: tight wraps that follow the model, for what falls and is pushed. What stands still is followed better by triangles.");
                else
                    PropertyGrid::Note(c.tolerance > 0.0f ? "Triangles: as it is drawn, within the distance above." : "Triangles: exactly as it is drawn.");
                if (!HasASize(c.shape)) Cost(ctx, e, c);
            }

        private:
            static void Cost(EditorContext& ctx, Entity e, ColliderComponent& c)
            {
                ColliderShapes::Pose pose;
                if (!ColliderShapes::PoseOf(e.Get<TransformComponent>().world, pose)) return;
                const ColliderShapes::Plan plan = ColliderShapes::PlanFor(*ctx.scene, e, c, pose);
                if (plan.pieces.empty()) return;
                const std::shared_ptr<const ShapeCache::Known> known = ShapeCache::Get().CostOf(plan);
                if (!known) { PropertyGrid::Note("Its shape is being made..."); return; }
                PropertyGrid::Note("%s, the model has %zu triangles.", CollisionCosts::Describe(*known).c_str(), known->drawn);
                if (!known->cost.Heavy()) return;
                PropertyGrid::Note("Heavy: %zu of them in one cubic metre. A character that walks there costs a lot of time.", known->cost.crowd);
                if (plan.collider.shape == ColliderShape::Triangles && c.tolerance < CollisionCosts::kTolerance && ImGui::SmallButton("Simplify"))
                {
                    c.tolerance = CollisionCosts::kTolerance;
                    ctx.MarkEdited();
                }
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeColliderEditor() { return std::make_unique<ColliderEditor>(); }
}
