#pragma once
// ============================================================================
// ScatterSolids: what the things of a Scatter are to someone who walks into them (ScatterItem::solid), for the game (ScatterPhysics) and for
// the editor, which draws it (CollisionView).
//
// A trunk is an upright post, not the leaves over it: as thick as the model is close above the ground, unless the item says otherwise.
// ============================================================================
#include "physics/ColliderShapes.h"
#include "scene/scatter/ScatterComponent.h"

namespace DXEngine
{
    struct FoliageModel;

    namespace ScatterSolids
    {
        struct Trunk
        {
            float x = 0.0f, z = 0.0f;            // where it stands in the model
            float radius = 0.0f, height = 0.0f;
        };
        Trunk TrunkOf(const FoliageModel& model);        // measured once for each model

        // What one variant of an item is, in the model's own space.
        struct Shape
        {
            ScatterItem::Solid solid = ScatterItem::Solid::No;       // No: it has no model, too
            Trunk trunk;
            ColliderShapes::Plan plan;           // of a Hull or an Exact: for ShapeCache
        };
        Shape ShapeOf(const ScatterItem& item, size_t variant, const FoliageModels* shapes);

        // A trunk as it stands: a capsule in the space of its body, a little into the ground so that it is full width there.
        struct Post { DirectX::XMFLOAT3 centre; float radius, height; };
        Post PostOf(const Trunk& trunk, const DirectX::XMFLOAT3& scale);

        // What suits an item: a tree its trunk, a rock its hull, bushes and grass nothing.
        ScatterItem::Solid Suggest(const ScatterItem& item);
    }
}
