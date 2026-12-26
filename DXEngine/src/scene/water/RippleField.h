#pragma once
#include <DirectXMath.h>
#include <cstdint>
#include <functional>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // RippleField: rings that spread on water, in a square window of small cells. Each cell is pulled towards the height of its four
    // neighbours (the wave equation), a 60th of a second at a time, so it does the same at any frame rate. Where there is no water is a wall:
    // rings come back from a steep bank and die on a flat beach. At the window's edge they fade out.
    //
    //     RippleField field(256, 0.125f);                        // 32 x 32 m
    //     field.MoveTo(x, z, depthOf);                           // round this place; asks for the water's depth where it is new
    //     field.Push(before, now);                               // something went from there to here, or deeper
    //     field.Step();                                          // kStep later
    //     field.Write(between, texels);                          // the slopes, for the shader
    //
    // Numbers only: no scene, no graphics card. What is in the scene is WaterRipplesSystem's business (game/WaterRipples.h).
    // ==================================================================
    class RippleField
    {
    public:
        static constexpr float kStep = 1.0f / 60.0f;          // seconds
        static constexpr float kSpeed = 1.6f;                 // metres a second a ring spreads
        static constexpr float kSteepest = 1.0f;              // metres up a metre along, at most, in what Write gives

        // 'cells' along a side (rounded up to a multiple of 4), 'cell' metres each.
        RippleField(int cells, float cell);

        int   Cells() const { return m_N; }
        float Cell() const { return m_Cell; }
        float Width() const { return m_N * m_Cell; }          // metres
        float Left() const { return m_Column * m_Cell; }      // of the world, the window's corner
        float Front() const { return m_Row * m_Cell; }

        // A block of cells, for whoever knows the water: 'left' and 'front' are its corner in the world; its cells' middles are half a cell in.
        // Writes for each, row by row, how high the water's surface is, and how deep the water (0 or less: none).
        struct Block { float left, front, cell; int columns, rows; float* level; float* depth; };
        using Water = std::function<void(const Block&)>;

        // The window goes where (x, z) is about its middle, by whole cells, and only once that is some cells away: what is in it stays where it is
        // in the world. 'water' is asked for what is new. True when it moved.
        bool MoveTo(float x, float z, const Water& water);
        void Refill(const Water& water);                      // the water itself changed: all of the window is asked for again
        bool AnyWater() const { return m_WetCells > 0; }
        // The height of the still water in the cell there. False: none, or outside the window.
        bool LevelAt(float x, float z, float& level) const;

        // What something does to the surface where it stands: a dome 'height' metres high in the middle over an ellipse, none outside it.
        struct Dent
        {
            float x = 0.0f, z = 0.0f;                         // its middle, in the world
            float xx = 1.0f, xz = 0.0f, zz = 1.0f;            // the ellipse: for a circle xx = zz = radius squared, xz = 0
            float height = 0.0f;
        };
        // It is at 'now' and was at 'before': the water rises where it came and falls where it left. As much one as the other as long as
        // its height stays the same, so a thing that stands still makes nothing.
        void Push(const Dent& before, const Dent& now);
        // Something hits the water: a dimple of its outline, 'height' deep, with a rim round it that holds what it pushed aside.
        void Hit(const Dent& dent);
        void Drop(float x, float z, float height) { Hit({ x, z, 0.0f, 0.0f, 0.0f, height }); }       // of rain

        // How long rings live: after 'seconds' a twentieth is left of them.
        void SetFade(float seconds);
        void Step();

        // Nothing moves that anybody could see. (It is then still at once.)
        bool Calm() const { return m_Calm; }

        // The surface against still water at a place of the world, metres; 0 outside the window and on land. 'between' 0..1: from the step before the
        // last to the last one.
        float HeightAt(float x, float z, float between = 1.0f) const;

        // How steeply it rises towards +x and +z in every cell, as two 16 bit floats each (RG16_FLOAT), row by row, fading out towards the
        // window's edge, where it is 0.
        void Write(float between, std::vector<uint32_t>& texels) const;
        // The rows that are not all 0 in there, from first to last. False: none.
        bool WrittenRows(int& first, int& last) const;

    private:
        size_t At(int column, int row) const { return static_cast<size_t>(row + 1) * m_Stride + column + 1; }
        void Fill(int column, int row, int columns, int rows, const Water& water);
        void Add(const Dent& dent, float sign);
        void Rest();

        int   m_N, m_Stride;
        float m_Cell;
        int   m_Column = 0, m_Row = 0;                        // the window's corner, in cells from the world's middle
        bool  m_Placed = false, m_Calm = true;
        float m_Shrinks = 1.0f, m_Stiff = 0.0f;
        size_t m_WetCells = 0;
        // Where anything moves: rows, and columns by fours, both ends included. All of the rest is 0, and nobody looks at it.
        int   m_Row0 = 0, m_Row1 = -1, m_Four0 = 0, m_Four1 = -1;
        // one cell of nothing all round, so that no neighbour has to be asked for
        std::vector<float> m_Height, m_Before;                // now, a step ago (metres against still water)
        std::vector<float> m_Wet, m_Keep;                     // 1 = water; what is left of a wave in a step (0 on land, less where it is shallow)
        std::vector<float> m_Level;                           // the still water's height in the world
        std::vector<float> m_Swallow, m_Fade;                 // along a side: the edge that takes the waves in, and how much of them shows
        std::vector<uint32_t> m_RowWet;                       // wet cells in each row
        std::vector<float> m_AskLevel, m_AskDepth, m_RowMost;
    };
}
