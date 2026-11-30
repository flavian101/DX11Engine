#pragma once
#include "DXEngine.h"

namespace Forest
{
    // Fills 'scene' with rolling terrain, a few hundred placeholder trees standing on it, and a dim sun.
    // Returns the terrain's heights, so gameplay can ask "how high is the ground here?" (the camera uses it to stay above it).
    //
    // The trees are a cylinder and a squashed sphere (no art needed yet): swap CreateTree for an imported model later and
    // nothing else changes, because the PLACES come from ScatterOnTerrain, not from the tree.
    DXEngine::Heightfield Build(DXEngine::Scene& scene, const std::shared_ptr<DXEngine::RHI::IGraphicsDevice>& device);
}
