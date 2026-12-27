#pragma once
// ============================================================================
// CollisionCosts: what each model of the scene costs for being solid (View > Collision costs). What counts most is how many triangles there are
// near one spot (PhysicsShapes::Cost::crowd): a character that walks there is tested against all of them, sixty times a second. Such a model is
// "heavy"; following it within a centimetre, instead of exactly, makes it quick again.
//
// The numbers are those of the shapes the game uses (ShapeCache), made on workers: a heavy model's come a moment later.
// ============================================================================
#include "physics/ShapeCache.h"
#include "scene/Scene.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    namespace CollisionCosts
    {
        struct Row
        {
            std::string name;                                    // of the first one that has it
            std::vector<Entity> who;                             // the things with this shape (the Scatter, for a scattered one)
            bool scattered = false;                              // one of the items of a Scatter
            ColliderComponent collider;                          // its shape resolved (never Automatic)
            std::shared_ptr<const ShapeCache::Known> known;      // null: still being made
            bool Heavy() const { return known && known->cost.Heavy(); }
            // It follows the drawn triangles exactly, and need not (Simplify).
            bool CanSimplify() const { return !scattered && collider.shape == ColliderShape::Triangles && collider.tolerance <= 0.0f; }
        };
        // One row for each different shape made of a model, the ones that cost a character the most first. Boxes, spheres and capsules cost nothing
        // worth a row.
        std::vector<Row> Collect(Scene& scene);

        constexpr float kTolerance = 0.01f;                      // metres
        // Their triangles may lie so far from the drawn ones. How many were changed.
        size_t Simplify(const std::vector<Entity>& who, float tolerance = kTolerance);

        // "1,744 triangles", "13 wraps"
        std::string Describe(const ShapeCache::Known& known);
    }

    class CollisionCostWindow
    {
    public:
        static constexpr const char* kWindowTitle = "Collision costs";
        void OnImGui(EditorContext& ctx, bool& open);

    private:
        std::vector<CollisionCosts::Row> m_Rows;
        double m_Looked = -1.0;                                  // when (ImGui's time)
        const Scene* m_Of = nullptr;
    };
}
