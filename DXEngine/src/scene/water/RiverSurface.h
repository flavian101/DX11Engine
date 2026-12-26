#pragma once
#include "scene/water/FallSheets.h"
#include "scene/water/RiverShape.h"
#include <DirectXMath.h>
#include <cstdint>
#include <vector>

namespace DXEngine
{
    struct WaterSurface;

    // A stone in a river, seen from the water.
    struct RiverStone
    {
        float along = 0.0f;              // metres from the source,
        float lateral = 0.0f;            // and towards 'side' from the middle
        float radius = 0.0f;             // where the water's surface cuts it
        float stands = 0.0f;             // metres it stands out of it
    };

    // ==================================================================
    // The surface of a river, worked out once when the river is made: the water parts before a stone, piles up against it, runs faster past its
    // sides and closes behind it in a slack wake; fast water stands in waves; foam is made where it breaks, drifts down in threads and
    // comes apart. The shape goes into the mesh and the speeds and the foam into its vertices, so that the shader only has to carry fine detail
    // along (RunningWater in waterdetail.hlsli). A steady river needs no simulation while the game runs.
    // ==================================================================
    struct RiverFlow
    {
        int columns = 0, rows = 0;
        std::vector<float> along, lateral;       // rows; rows x columns
        std::vector<float> run, cross;           // how fast it runs along and across, in units of the river's calm speed
        std::vector<float> foam, height;         // 0..1; metres over the smooth surface
        size_t At(int row, int column) const { return static_cast<size_t>(row) * columns + column; }
    };

    // 'relief': how much of the height there is (0 = flat); 'flowSpeed': metres a second where it is calm.
    RiverFlow FlowOf(const RiverShape& shape, const std::vector<RiverStone>& stones, const std::vector<Fall>& falls, float flowSpeed, float relief, uint32_t seed);

    // Adds the water to 'out': what is seen first (its indices; 'waterIndices' is not touched). Returns the indices of what is not: the river's own
    // surface under a fall, which is still where the water is for anything that asks (WaterQuery).
    std::vector<uint32_t> RiverSheet(WaterSurface& out, const RiverShape& shape, const RiverFlow& flow, const std::vector<Fall>& falls, const DirectX::XMFLOAT3& origin);
}
