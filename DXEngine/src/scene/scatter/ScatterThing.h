#pragma once
#include "scene/Uuid.h"
#include <cstdint>

namespace DXEngine
{
    // Which scattered thing: things are not entities, so this is how a tool names one (what was clicked, what is outlined). It goes on naming
    // it when the thing is edited, and when that is undone (ScatterEditing).
    struct ScatterThing
    {
        Uuid surface;              // the entity whose place it stands on, or stood on before it was moved
        uint32_t item = 0;         // ScatterItem::id; 0 = no thing
        uint64_t id = 0;           // the place
        uint32_t edit = 0;         // ScatterEdit::number; 0 = it stands as the rules put it

        explicit operator bool() const { return item != 0; }
        bool operator==(const ScatterThing&) const = default;
    };
}
