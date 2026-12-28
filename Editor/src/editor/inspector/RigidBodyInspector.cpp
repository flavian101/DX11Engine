#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/EntityBounds.h"
#include "editor/PropertyGrid.h"
#include "physics/RigidBodies.h"
#include "scene/scatter/ScatterComponent.h"

#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        // Three ticks in a row, one for each axis
        bool Axes(const char* label, const char* tooltip, bool& x, bool& y, bool& z)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            bool changed = ImGui::Checkbox("X", &x);
            ImGui::SameLine();
            changed |= ImGui::Checkbox("Y", &y);
            ImGui::SameLine();
            changed |= ImGui::Checkbox("Z", &z);
            ImGui::PopID();
            return changed;
        }

        // Falls and is pushed while the game runs (physics/RigidBodyComponent.h).
        class RigidBodyEditor final : public ValueComponentEditor<RigidBodyComponent>
        {
        public:
            const char* Name() const override { return "Rigid Body"; }
            ComponentCategory Category() const override { return ComponentCategory::Physics; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<RigidBodyComponent>(); }
            // A terrain is the ground, a character moves by its own rules, and what a Scatter places stands still
            bool CanAdd(const EditorContext&, Entity e) const override
            {
                return !e.Has<RigidBodyComponent>() && !e.Has<TerrainComponent>() && !e.Has<CharacterControllerComponent>() && !e.Has<ScatterComponent>();
            }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<RigidBodyComponent>();
                if (ctx.scene && RigidBodies::PartsOf(*ctx.scene, e).empty()) AddCollider(*ctx.scene, e);     // it cannot do without
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                RigidBodyComponent& b = e.Get<RigidBodyComponent>();
                if (!PropertyGrid::Begin("rigid body")) return;
                PropertyGrid::Float("Mass", b.mass, 0.5f, 0.0f, 10000000.0f, b.mass > 0.0f ? "%.1f kg" : "from its size", "0: from its size, as if it were of light wood (a cubic metre has 300 kg)");
                PropertyGrid::Float("Gravity", b.gravity, 0.01f, -100.0f, 100.0f, "x %.2f", "1: as usual, 0: it floats, below 0: it rises");
                PropertyGrid::Float("Slows down", b.damping, 0.005f, 0.0f, 100.0f, "%.2f", "By itself, without touching anything, as in water");
                PropertyGrid::Float("Turns slower", b.turnDamping, 0.005f, 0.0f, 100.0f, "%.2f", "The same for turning: more, and round things come to rest sooner");
                if (Axes("Not along", "It does not move along these axes of the world", b.lockX, b.lockY, b.lockZ)) ctx.MarkEdited();
                if (Axes("Not about", "It does not turn about these axes of the world: X and Z, and it stays upright", b.lockTurnX, b.lockTurnY, b.lockTurnZ)) ctx.MarkEdited();
                PropertyGrid::Checkbox("Fast", b.fast, "Never goes through a thin wall, however fast it is. Costs more.");
                PropertyGrid::End();
                if (!ctx.scene) return;

                if (e.Has<MoverComponent>() || e.Has<RotatorComponent>() || e.Has<PathFollowerComponent>())
                    PropertyGrid::Note("A Mover, a Rotator or a path it follows says where it is: it does not fall.");
                else if (e.Has<ScatterComponent>())
                    PropertyGrid::Note("What a Scatter places stands still: this does nothing here. For one that falls, click it in the viewport, press Make object, and give that a Rigid Body.");
                else if (!RigidBodies::Falls(*ctx.scene, e))
                    PropertyGrid::Note("It is part of a character: it does not fall.");
                else if (RigidBodies::PartsOf(*ctx.scene, e).empty())
                {
                    PropertyGrid::Note("It has no Collider, on it or under it: it does not fall.");
                    if (ImGui::SmallButton("Add a Collider")) { AddCollider(*ctx.scene, e); ctx.MarkEdited(); }
                }
                else if (const float size = Largest(e); size > 0.0f && (size < 0.05f || size > 20.0f))
                    PropertyGrid::Note(size < 1.0f ? "It is very small: things under 5 cm may tremble or fall through others." : "It is very large: things over 20 m fall as if they were slow and may not come to rest.");
            }

        private:
            static void AddCollider(Scene& scene, Entity e)
            {
                ColliderComponent c;
                if (ColliderShapes::PiecesOf(scene, e).empty()) c.shape = ColliderShape::Box;
                e.Add<ColliderComponent>(c);
            }
            // metres, the longest side of the box round what one sees
            static float Largest(Entity e)
            {
                DirectX::XMFLOAT3 lo, hi;
                return ComputeSubtreeBox(e, lo, hi) ? std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z }) : 0.0f;
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeRigidBodyEditor() { return std::make_unique<RigidBodyEditor>(); }
}
