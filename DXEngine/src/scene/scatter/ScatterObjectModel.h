#pragma once
// ============================================================================
// ScatterObjectModel: an object of the scene, with everything below it, as a model a Scatter can place (ScatterVariant::object). It shares
// the object's meshes and materials, so it is only a list of parts: it is looked at every frame, and an object that is edited (moved
// parts, another material, a rock that is sculpted) shows at once wherever it is scattered.
//
// Its turn and its size count, where it stands does not: the middle of the bottom of its box is the foot. Of an object only the meshes are
// scattered (no lights, no physics), and no animated ones, terrains or water. A hidden mesh in it is left out; but when all are hidden
// they are all taken, so the original can be hidden and only what is scattered be seen.
// ============================================================================
#include "scene/Scene.h"
#include <memory>

namespace DXEngine
{
    struct FoliageModel;
    struct ScatterItem;

    namespace ScatterObjectModel
    {
        // Whether there is anything in it to scatter.
        bool Possible(Scene& scene, Entity object);

        // As a model. World matrices must be current. 'before' itself when that is still what it looks like; null when there is nothing.
        std::shared_ptr<const FoliageModel> Of(Scene& scene, Entity object, const std::shared_ptr<const FoliageModel>& before = nullptr);

        // An item that places it, with a spacing that suits its size. World matrices must be current.
        ScatterItem ItemOf(Scene& scene, Entity object);

        // The object's own turn and size: its world matrix without the place. 'FoliageModel::stand' follows on it.
        DirectX::XMFLOAT4X4 Own(Entity object);

        // Whether all meshes in it are hidden (then a copy of it that is to be seen has to show them).
        bool AllHidden(Scene& scene, Entity object);
    }
}
