#pragma once
// What the surface of water looks like: of a sea and a lake from the ground they lie on, of a river from its course. Triangles and stones only; which entity
// they are for, when they are made again and what is dug is TerrainWater's.
#include "scene/terrain/GroundLand.h"
#include "scene/water/RiverShape.h"
#include "scene/water/TerrainWater.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine::WaterShapes
{
    // The ground of all the terrains on one grid: what seas and lakes are cut from.
    struct GroundMap
    {
        static constexpr size_t kMostPoints = 1500000;
        float x0 = 0.0f, z0 = 0.0f, step = 1.0f;
        int columns = 0, rows = 0;
        std::vector<float> height;          // kNone where there is no ground

        float At(int c, int r) const { return height[static_cast<size_t>(r) * columns + c]; }
    };
    GroundMap MapGround(const std::vector<GroundLand::Land>& land);

    // The cells a lake at 'at' covers: below its level and reached from its own place, side to side, no further than 'reach' metres from it (0 = no limit).
    // True when the water would run on past that.
    bool Flood(const GroundMap& map, const DirectX::XMFLOAT3& at, float reach, std::vector<uint8_t>& wet);
    // The cells with ground below 'level'; those without ground count as it when 'open'.
    std::vector<uint8_t> LowCells(const GroundMap& map, float level, bool open);

    // 'reach': for a sea, its open water round the land; for a lake, how far it may spread.
    WaterSurface SeaOrLake(bool lake, float reach, const GroundMap& map, const DirectX::XMFLOAT3& at, const StoneSettings& stones);
    WaterSurface River(const RiverComponent& river, const RiverShape& shape, const GroundFunction& ground, const DirectX::XMFLOAT3& origin, float flowSpeed);

    // Null for a surface without triangles. 'colored': a river's, which has the foam in its colours.
    std::shared_ptr<Mesh> MeshOf(const WaterSurface& surface, bool colored, const std::shared_ptr<RHI::IGraphicsDevice>& device);
}
