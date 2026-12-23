#pragma once
// ============================================================================
// ScatterSurfaces: what happens to the Scatters of a scene when the things they cover are copied, joined, removed or painted differently.
// A Scatter names its surfaces and keeps things for each of them (what was planted, painted and changed by hand); these keep that in step.
// No GPU, no window.
// ============================================================================
#include "scene/Scene.h"
#include <utility>
#include <vector>

namespace DXEngine
{
    struct TerrainLayer;

    namespace ScatterSurfaces
    {
        // Entities were duplicated: every original with its copy. A copied terrain is covered by the Scatters that cover the original, with what
        // was planted, painted and changed by hand there. A Scatter that was copied along covers the copies in place of the originals.
        void Copied(Scene& scene, const std::vector<std::pair<Entity, Entity>>& pairs);

        // 'made' was put beside 'beside': the Scatters that cover that one cover it too, by their rules (nothing is planted or painted there).
        void AddBeside(Scene& scene, Entity beside, Entity made);

        // These entities are about to go: the Scatters let go of them, and of what they kept for them. True when any did.
        bool Forget(Scene& scene, const std::vector<Entity>& entities);

        // The texture layers of a terrain moved: 'was' is what they were, old layer i is newIndex[i] now (-1: it is gone). Rules that keep to one
        // of them keep to it where it went, and are switched off when it is gone. While another terrain of the Scatter still has that layer
        // in the old place the rule stays: it is one number for all of them.
        void LayersMoved(Scene& scene, Entity terrain, const std::vector<TerrainLayer>& was, const std::vector<int>& newIndex);
    }
}
