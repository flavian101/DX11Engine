#pragma once
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class Entity;

    // ==================================================================
    // WaterQuery: where the surface of ONE body of water lies (a river, a lake, a sea), exactly as it is drawn: a river's slopes and all. Made
    // from its mesh once, then asked as often as one likes, from any thread. It is the still water: neither waves nor rings are in it.
    // (WaterSheets answers "is this place under any water?" for a whole scene, in rough rectangles.)
    // ==================================================================
    class WaterQuery
    {
    public:
        // Null when the entity is no water, or its mesh is not made yet. Its world matrix must be current.
        static std::shared_ptr<const WaterQuery> Of(Entity water);
        // Changes when the surface does (made anew, moved). 0: Of would be null.
        static uint64_t StampOf(Entity water);

        // The surface over (x, z) of the world, the highest where it lies over itself. False where there is none.
        bool HeightAt(float x, float z, float& height) const;

        // The same for many places at once: a grid of columns x rows, 'step' metres apart, the first at (x, z). kNone where there is none.
        static constexpr float kNone = -3.0e38f;
        void Heights(float x, float z, float step, int columns, int rows, float* heights) const;

        // Whether any of it may lie in there.
        bool Reaches(float x0, float z0, float x1, float z1) const { return x0 <= m_X1 && x1 >= m_X0 && z0 <= m_Z1 && z1 >= m_Z0; }

    private:
        struct Triangle { float x0, z0, x1, z1; float ax, az, bx, bz, cx, cz; float ya, yb, yc, area; };
        static bool Over(const Triangle& t, float x, float z, float& height);

        std::vector<Triangle> m_Triangles;
        std::vector<uint32_t> m_Large;                       // too large to list in every cell they cover
        std::vector<std::vector<uint32_t>> m_Cells;
        float m_X0 = 0, m_Z0 = 0, m_X1 = 0, m_Z1 = 0;        // all of it
        float m_Left = 0, m_Front = 0, m_Cell = 16.0f;       // the cells
        int m_Columns = 0, m_Rows = 0;
    };
}
