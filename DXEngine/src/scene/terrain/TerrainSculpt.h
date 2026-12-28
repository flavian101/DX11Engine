#pragma once
#include <cstdint>

namespace DXEngine
{
    class Heightfield;

    // ==================================================================
    // Sculpting: the brush maths of the terrain tools. Pure arithmetic on a Heightfield (no GPU, no window, no mouse), so a stroke is
    // the same numbers on every machine and a test can paint with it.
    //
    // A STROKE is a series of stamps. The mouse moves in jumps (a fast flick covers many metres between two frames), so the stroke
    // fills the path between two mouse positions with stamps no further apart than a quarter of the brush radius, and shares the
    // frame's time between them: the ground changes by the same amount however fast the mouse moves or the frame rate runs.
    // ==================================================================
    enum class TerrainTool : uint8_t
    {
        Raise,        // push the ground up under the brush
        Lower,        // dig
        Smooth,       // blend each sample towards the average of its neighbours
        Flatten,      // blend towards the height the stroke started at: terraces, building plots, a road bed
        Roughen,      // raise rocky ridges and bumps: what turns a smooth slope into rock
        Erode,        // let rain run over it: gullies down the slopes, the loosened ground left at their feet
    };

    struct TerrainBrush
    {
        static constexpr float kMinRadius = 0.5f, kMaxRadius = 500.0f;

        float radius   = 15.0f;     // metres, to where the brush stops having any effect
        float strength = 0.5f;      // 0..1: how fast the ground changes (Raise / Lower: up to kRaiseSpeed metres per second at the centre)
        float hardness = 0.3f;      // 0..1: how much of the radius is full strength; the rest fades out smoothly (0 = a soft dome, 1 = a flat disc)

        float detail   = 12.0f;     // metres: how far apart the ridges Roughen makes are

        static constexpr float kRaiseSpeed = 8.0f;     // metres per second at strength 1, centre of the brush

        void Clamp();               // brings every value inside its range (NaN included)
    };

    // The samples a change touched: the rectangle [column0, column1] x [row0, row1] (inclusive). empty() = nothing changed.
    struct SampleRect
    {
        uint32_t column0 = 1, row0 = 1, column1 = 0, row1 = 0;      // starts empty (0 > 1)
        bool empty() const { return column0 > column1 || row0 > row1; }
        void Include(const SampleRect& other);
        // Grown by 'n' samples on every side and kept inside a grid of 'columns' x 'rows'. An empty rectangle stays empty.
        SampleRect Grown(uint32_t n, uint32_t columns, uint32_t rows) const;
    };

    // What rain, frost and time do to a whole ground at once (TerrainSculpt::Weather).
    struct TerrainWeather
    {
        float ridges  = 0.4f;       // 0..1: slopes are broken into rocky ridges and hollows; level ground hardly
        float size    = 25.0f;      // metres: how far apart the ridges are
        float rain    = 0.5f;       // 0..1: water cuts gullies and leaves what it loosened at the foot of the slopes
        uint32_t seed = 1;          // where the drops fall

        void Clamp();
    };

    namespace TerrainSculpt
    {
        // Weathers all of the ground. The outermost samples stay as they are (a neighbouring terrain is joined there), and so does ground
        // that is as good as level. The same settings on the same ground give the same result.
        SampleRect Weather(Heightfield& ground, const TerrainWeather& how, float originX = 0.0f, float originZ = 0.0f);

        // How strongly the brush acts at 'distance' from its centre: 1 inside 'hardness * radius', then a smooth fall to 0 at the radius.
        float Weight(float distance, float radius, float hardness);

        // How many taps across a cell the brush is read with (CellWeight): 1 for a brush 6 or more samples wide (read at the sample), more
        // for smaller ones, so it is read at least every quarter of its radius.
        uint32_t BrushTaps(float radius, float spacing);
        // The brush's weight over the cell (spacing wide) whose centre is (dx, dz) from the brush: the average of taps x taps readings.
        float CellWeight(float dx, float dz, float spacing, uint32_t taps, const TerrainBrush& brush);

        // One stamp at world (x, z) of the ground's space. 'amount' is the time it stands for, in seconds. 'flattenHeight' is the target
        // of Flatten (ignored by the other tools). Returns the samples it may have changed.
        // 'originX', 'originZ' is where the ground lies in the world, so that Roughen's ridges carry on from one terrain to the next;
        // 'seed' chooses where Erode's rain falls.
        SampleRect Stamp(Heightfield& ground, TerrainTool tool, const TerrainBrush& brush, float x, float z, float amount, float flattenHeight,
                         float originX = 0.0f, float originZ = 0.0f, uint32_t seed = 0);

        // A stroke of one tool. Create one when the mouse goes down, call Move for every frame it is held, drop it when it goes up.
        class Stroke
        {
        public:
            // 'startHeight' is the ground height under the first point (what Flatten flattens to).
            Stroke(TerrainTool tool, const TerrainBrush& brush, float startHeight, float originX = 0.0f, float originZ = 0.0f);

            // The mouse is at (x, z) now, and 'dt' seconds went by since the last call. Stamps from the last position (or just one
            // at this position on the first call, or when it did not move). Returns what changed.
            SampleRect Move(Heightfield& ground, float x, float z, float dt);

            TerrainTool Tool() const { return m_Tool; }
            uint32_t StampCount() const { return m_Stamps; }

        private:
            TerrainTool  m_Tool;
            TerrainBrush m_Brush;
            float m_FlattenHeight;
            float m_OriginX, m_OriginZ;
            bool  m_HasLast = false;
            float m_LastX = 0.0f, m_LastZ = 0.0f;
            uint32_t m_Stamps = 0;
        };
    }
}
