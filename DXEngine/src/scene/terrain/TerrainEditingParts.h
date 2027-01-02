#pragma once
// What TerrainEditing.cpp and TerrainBlending.cpp have in common. Nobody else needs it: see TerrainEditing.h.
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/terrain/TerrainRules.h"
#include <vector>

namespace DXEngine::TerrainEditing
{
    void DropSharedImages(Scene& scene, Entity self);
    std::vector<TerrainLayerRules> RulesOfSets(const TerrainComponent& terrain);
    RulePlace PlaceOf(Entity entity);
}
