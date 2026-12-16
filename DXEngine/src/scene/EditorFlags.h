#pragma once
#include "Scene.h"
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // EditorFlags: reading and writing EditorFlagsComponent. A flag set on an entity applies to its whole subtree, so "is it
    // hidden" asks the entity and its ancestors (the depth of the hierarchy, nothing more). An entity whose flags are all off
    // carries no component: a scene nobody locked or hid has none, and every question here costs one pool lookup.
    // ==================================================================
    namespace EditorFlags
    {
        // its own flag
        bool HiddenHere(Entity e);
        bool LockedHere(Entity e);
        void SetHidden(Entity e, bool hidden);
        void SetLocked(Entity e, bool locked);

        // its own or an ancestor's
        bool IsHidden(Scene& scene, Entity e);
        bool IsLocked(Scene& scene, Entity e);

        // Every entity the editor does not draw (the hidden ones and everything below them), as entt::entity integers: what an
        // editor view hands RenderView::SetHidden. Empty (and no allocation) when nothing is hidden.
        std::vector<uint32_t> HiddenEntities(Scene& scene);
    }
}
