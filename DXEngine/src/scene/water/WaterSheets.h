#pragma once
// ============================================================================
// WaterSheets: where the scene's water lies, as plain numbers that can be asked thousands of times, from any thread: "is this place
// under water?". Taken from the meshes of the water surfaces as they are now (every mesh drawn with the Water shading model); each
// triangle counts as the rectangle around it, at its highest corner.
// ============================================================================
#include <compare>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class Scene;

    class WaterSheets
    {
    public:
        struct Area { float x0, z0, x1, z1; };           // of the world, metres

        // The water over 'area'. Null when none reaches it. World matrices must be current (TransformSystem::Update).
        static std::shared_ptr<const WaterSheets> Over(Scene& scene, const Area& area);
        // Changes whenever a water surface is rebuilt, moved, added or taken away; 0 without water.
        static uint64_t StampOf(Scene& scene);

        // The highest water surface over (x, z) of the world. False when there is none (or the place is outside the area it was made for
        // and no water lies there).
        bool LevelAt(float x, float z, float& level) const;
        bool Under(float x, float y, float z) const { float level; return LevelAt(x, z, level) && y < level; }

        // The same water, whatever objects it was read from and in whatever order.
        bool SameAs(const WaterSheets& other) const;

    private:
        struct Sheet { float x0, z0, x1, z1, level; auto operator<=>(const Sheet&) const = default; };
        int CellOf(float offset, int count) const;

        std::vector<Sheet> m_Sheets;
        std::vector<std::vector<uint32_t>> m_Cells;      // by place: a river or a sea is thousands of sheets
        float m_Left = 0.0f, m_Front = 0.0f, m_Cell = 16.0f;
        int m_Columns = 0, m_Rows = 0;
    };
}
