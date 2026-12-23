#pragma once
#include "DXEngine.h"

namespace Forest
{
    // Fills 'scene' with rolling terrain, a few hundred pines standing on it, and a dim sun.
    // Returns the terrain's heights, so gameplay can ask "how high is the ground here?" (the camera uses it to stay above it).
    //
    // The pines are placed by a Scatter (ScatterComponent) and drawn instanced: give its item a model of your own and nothing else changes.
    DXEngine::Heightfield Build(DXEngine::Scene& scene, const std::shared_ptr<DXEngine::RHI::IGraphicsDevice>& device);
}
