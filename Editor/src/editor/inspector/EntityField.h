#pragma once
#include "scene/ComponentRegistry.h"
#include "scene/Scene.h"
#include "scene/Uuid.h"

namespace DXEngine
{
    struct EditorContext;

    // Another entity that a component names: chosen from those of the scene that will do, or dropped there from the Hierarchy. A row of a property grid.
    namespace EntityField
    {
        // Whether 'e' is what is asked for: a Trigger, a path, a menu (LinkTo).
        bool Is(Entity e, LinkTo to);
        // The entity, invalid when there is none of that id (any more), or it is something else now.
        Entity Of(Scene& scene, Uuid id, LinkTo to);
        // Marks its edits itself, and is true in the frame another one was chosen. 'none': what it says without one. 'self' is not offered (a follower on
        // its own path would carry it along).
        bool Draw(EditorContext& ctx, const char* label, Uuid& id, LinkTo to, const char* tooltip, const char* none, Entity self = {});
    }
}
