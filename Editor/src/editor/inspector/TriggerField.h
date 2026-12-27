#pragma once
#include "scene/Scene.h"
#include "scene/Uuid.h"

namespace DXEngine
{
    struct EditorContext;

    // "Waits for": which Trigger something waits for, chosen from the scene's or dropped there from the Hierarchy. A row of a property grid.
    namespace TriggerField
    {
        // The entity, invalid when there is no such Trigger (any more).
        Entity Of(Scene& scene, Uuid trigger);
        // Marks its edits itself. 'none': what it says without one.
        void Draw(EditorContext& ctx, Uuid& trigger, const char* tooltip, const char* none = "Nothing", const char* label = "Waits for");
    }
}
