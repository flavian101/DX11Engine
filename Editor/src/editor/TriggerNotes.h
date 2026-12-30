#pragma once
#include "scene/Scene.h"
#include <string>
#include <vector>

namespace DXEngine
{
    // What the Inspector says under a Trigger: what somebody inside sets off, by the names of the objects. One sentence each; never empty.
    std::vector<std::string> TriggerNotes(Scene& scene, Entity trigger);
}
