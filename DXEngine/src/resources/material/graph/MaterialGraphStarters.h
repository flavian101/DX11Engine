#pragma once
// ============================================================================
// MaterialGraphStarters: graphs to begin with. A new one that already does something says more about the nodes than an empty sheet.
// One is a row of the table: a name, what it does, and the function that builds it. Pure: no GPU, no editor.
// ============================================================================
#include "MaterialGraph.h"
#include <vector>

namespace DXEngine
{
    struct MaterialGraphStarter
    {
        const char* name;
        const char* tooltip;
        MaterialGraph (*make)();
        bool cutout = false;                     // it makes holes: the material has to be a cut-out
    };

    namespace MaterialGraphStarters
    {
        const std::vector<MaterialGraphStarter>& All();
    }
}
