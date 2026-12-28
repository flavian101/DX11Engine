#pragma once
#include "scene/terrain/GroundShapeComponent.h"
#include "scene/Scene.h"
#include <cstdint>
#include <memory>

namespace DXEngine
{
    class PathLine;
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // What GroundShapeComponents do to the terrains under their paths. A terrain that is turned or scaled is left alone (as rivers do).
    //
    // Shapes that lie over each other are always laid down together, in the order of the Hierarchy, on the ground as it is without any of
    // them; the rivers that run there then dig their beds again. So the result does not depend on which was moved last.
    // ==================================================================
    namespace GroundShaping
    {
        // What the result depends on: the line and the settings.
        uint64_t KeyOf(Scene& scene, Entity e);

        // Lays down again every shape that changed (WorldSystems::Settle, once an edit is finished). 'onlyWaiting': only what waited for a
        // terrain that was not loaded. True when a terrain changed: each has one new revision, more when a river runs there.
        bool Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool onlyWaiting = false);
        // The ground as it is without this one: before it is deleted, or its component taken off.
        bool Heal(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // The height a shape gives a place whose ground is at 'ground' (world heights). 'nearest' metres: how the sides are at least, whatever
        // is asked for (a cliff cannot be steeper than the samples of the terrain). False where it does not reach.
        bool HeightAt(const GroundShapeComponent& shape, const PathLine& line, float x, float z, float ground, float finest, float& height);
    }
}
