#pragma once
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // WaterBed: what lies under a lake or a sea, on a grid: how deep the still water is, and in which cells it stands at all (a lake fills only its
    // own hollow). Made from the ground by TerrainWater::BedOf. Waves are calmer where it is shallow, and there are none where no water is.
    // Places are of the world, metres.
    // ==================================================================
    struct WaterBed
    {
        static constexpr float kDeep = 200.0f;          // where there is no ground: as deep as one likes
        static constexpr float kFalls = 0.15f;          // past the last ground its bed goes down by so much a metre

        float level = 0.0f;                             // of the still water
        float x0 = 0.0f, z0 = 0.0f, step = 1.0f;        // the first point, and how far it is to the next
        int columns = 0, rows = 0;                      // points
        std::vector<float> depth;                       // at each point; below 0 on land
        std::vector<uint8_t> wet;                       // in each cell (columns - 1) x (rows - 1): 1 = water
        bool open = false;                              // water all round the grid as well (an ocean)
        float left = 0.0f, front = 0.0f, right = 0.0f, back = 0.0f;      // the water reaches from here to here

        // After filling in the above: finds how many wet cells there are up to each one.
        void Finish();
        bool Empty() const { return !(right > left && back > front); }

        float DepthAt(float x, float z) const;
        bool WetAt(float x, float z) const;
        bool AnyWet(float fromX, float fromZ, float toX, float toZ) const;

    private:
        std::vector<uint32_t> m_Until;                  // [r][c]: wet cells in rows before r and columns before c
    };
}
