#pragma once
// ============================================================================
// ScatterPainting: a round brush over what a Scatter covers. It writes the items' masks (ScatterMask), on every surface of the Scatter the
// brush reaches: over the join of two terrains, over a rock and the ground around it. What stands follows from that as from any change.
// ============================================================================
#include "scene/Scene.h"
#include "scene/scatter/ScatterComponent.h"
#include <DirectXMath.h>
#include <span>

namespace DXEngine
{

    namespace ScatterPainting
    {
        enum class Tool : uint8_t
        {
            Paint,                                       // more of them, up to all the spacing and the rules allow
            Erase,                                       // fewer, down to none
            Clear,                                       // back to what the rules say alone
        };

        struct Dab
        {
            Tool tool = Tool::Paint;
            DirectX::XMFLOAT3 point{};                   // world
            bool onTerrain = true;                       // the point is on a terrain: other terrains are measured along the ground, however steep
            float radius = 4.0f;                         // metres
            float hardness = 0.5f;                       // as a TerrainBrush's: how much of it has its full strength
            float amount = 1.0f;                         // how far this dab goes, in the middle: 1 = all the way
        };

        // One dab, for the items with these ids. True when it changed something. Erase also takes away what was put there by hand or
        // planted, once the paint there says less than half.
        bool Apply(Scene& scene, ScatterComponent& scatter, std::span<const uint32_t> items, const Dab& dab);

        // Whether the Scatter covers this entity itself (as last worked out).
        bool Covers(Scene& scene, const ScatterComponent& scatter, Entity surface);
        // What was painted for an item (0: for any) on every surface goes. True when there was anything.
        bool ClearAll(ScatterComponent& scatter, uint32_t item);
        bool Painted(const ScatterComponent& scatter, uint32_t item);
    }
}
