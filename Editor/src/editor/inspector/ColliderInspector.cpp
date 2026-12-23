#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "physics/ColliderShapes.h"
#include "physics/RigidBodies.h"
#include "scene/scatter/ScatterComponent.h"

#include "imgui.h"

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
                    PropertyGrid::Note("Exact triangles cannot fall (it has a Rigid Body): it is up to 16 tight wraps instead, which follow the model closely.");
                else if (ColliderShapes::Resolve(e, c.shape) == ColliderShape::Hull)
                    PropertyGrid::Note("Hull: one tight wrap, with hollows filled in.");
                else if (ColliderShapes::Resolve(e, c.shape) == ColliderShape::Pieces)
                    PropertyGrid::Note("Pieces: up to 16 tight wraps that follow the model. It can fall and be pushed.");
                else
                    PropertyGrid::Note("Triangles: exactly as it is drawn.");
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeColliderEditor() { return std::make_unique<ColliderEditor>(); }
}
