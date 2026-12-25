#pragma once
#include "scene/Uuid.h"
#include <string>

namespace DXEngine
{
    // ==================================================================
    // PrefabComponent: what ties an entity to a prefab (scene/prefab/Prefab.h). The root of a placed copy has 'file'; everything below it that
    // came from the file has 'part', its id in there. The root of a prefab INSIDE another one has both. What the user added below a copy has
    // no PrefabComponent.
    //
    // The entities of a copy are ordinary entities with ordinary components: nothing that runs or draws a scene knows about prefabs.
    // ==================================================================
    struct PrefabComponent
    {
        std::string file;            // the prefab this is the root of a copy of (as the project stores paths); "" = it is only a part
        Uuid part;                   // which part of the copy it is in ("its owner"); null: not part of one
        int up = 0;                  // the owner is the nearest root of a copy above it, 0; the one above that, 1 ...
        std::string missing;         // the file could not be read: what the scene said about this copy (its changes), to be saved again
        std::string waiting;         // the file could be read, a prefab inside it not: the changes to parts of that one, to be saved again (JSON, as 'missing')
    };
}
