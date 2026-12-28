#pragma once
#include "scene/Scene.h"

namespace DXEngine
{
    class EditorContext;

    // The settings of a terrain's Cliffs component, for the Inspector and for Landscape mode. True when something was changed.
    bool DrawCliffs(EditorContext& ctx, Entity terrain);
}
