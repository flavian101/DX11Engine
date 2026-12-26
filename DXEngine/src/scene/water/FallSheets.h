#pragma once
#include "scene/water/RiverShape.h"
#include <DirectXMath.h>
#include <cstddef>
#include <vector>

namespace DXEngine
{
    struct WaterSurface;

    // ==================================================================
    // Waterfalls. Where a river runs over an edge its water leaves the rock: it falls in an arc, faster and faster, breaks up on the way and lands on
    // a ledge or in the pool. ShapeFalls follows it down from the river's own course; FallSheets makes the curtains it is drawn with
    // (Waterfall.ps.hlsl): a nearly closed one behind, a torn one before it, and mist round the foot. Numbers only, worked out when the river is made.
    // ==================================================================
    struct FallRow
    {
        DirectX::XMFLOAT3 at{};          // world, the middle of the curtain
        DirectX::XMFLOAT3 flight{};      // unit, the way the water goes
        DirectX::XMFLOAT2 side{};        // unit, level: across it
        float half = 1.0f;               // half its width there
        float seconds = 0.0f;            // since it left the edge: a pattern laid out along this falls as fast as water does
        float speed = 0.0f;              // metres a second
        float fallen = 0.0f;             // metres below the edge
    };

    struct Fall
    {
        size_t lipNode = 0, footNode = 0;        // of the river: between them its own surface is not drawn
        std::vector<FallRow> rows;               // from the edge to where it lands for good
        float drop = 0.0f;                       // metres
        float flow = 0.0f;                       // square metres of water a second for each metre of width
        struct Landing { DirectX::XMFLOAT3 at{}; float speed = 0.0f; float along = 0.0f; };
        std::vector<Landing> landings;           // where it hits rock or water after falling free; the last is the pool
    };

    // Falls of a metre or more, where the water leaves the rock: a chute it runs down all the way stays the river's own surface. 'flowSpeed': metres a second where the river is calm (WaterComponent).
    std::vector<Fall> ShapeFalls(const RiverShape& shape, float flowSpeed);

    // Adds the curtains of 'fall' to 'out' (its indices at the end). uv: metres across, seconds since the edge (mist: 0 foot .. 1 top). Colour: r speed / 20,
    // g how far it has broken up, b 0 middle .. 1 side, a 0 the back curtain, 0.5 the front one, 1 mist.
    void FallSheets(WaterSurface& out, const Fall& fall, const DirectX::XMFLOAT3& origin);
}
