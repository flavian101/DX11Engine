#pragma once
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Heightfield: a grid of heights (metres), the data behind a terrain. Plain numbers, no GPU: the terrain MESH is
    // built from it, and gameplay (placing trees, keeping the player on the ground) asks it for heights directly,
    // so the picture and the rules can never disagree.
    //
    // Layout: 'columns' x 'rows' samples, 'spacing' metres apart, centred on the origin: x in [-Width/2, Width/2],
    // z in [-Depth/2, Depth/2]. Sample (column, row) sits at x = -Width/2 + column * spacing (same for z).
    // ==================================================================
    class Heightfield
    {
    public:
        Heightfield(uint32_t columns, uint32_t rows, float spacing);

        uint32_t Columns() const { return m_Columns; }
        uint32_t Rows() const { return m_Rows; }
        float Spacing() const { return m_Spacing; }
        float Width() const { return (m_Columns - 1) * m_Spacing; }
        float Depth() const { return (m_Rows - 1) * m_Spacing; }

        float& At(uint32_t column, uint32_t row) { return m_Heights[row * m_Columns + column]; }
        float At(uint32_t column, uint32_t row) const { return m_Heights[row * m_Columns + column]; }

        // World x / z of a sample.
        float SampleX(uint32_t column) const { return -Width() * 0.5f + column * m_Spacing; }
        float SampleZ(uint32_t row) const { return -Depth() * 0.5f + row * m_Spacing; }

        // Height at any world (x, z): bilinear between the four samples around it. Outside the grid it is the nearest edge.
        float HeightAt(float x, float z) const;

        // The slope at world (x, z): how fast the ground rises per metre towards +x (dhdx) and towards +z (dhdz), from the height
        // difference one sample to each side.
        void SlopeAt(float x, float z, float& dhdx, float& dhdz) const;

        // Unit surface normal at world (x, z), from that slope.
        void NormalAt(float x, float z, float& nx, float& ny, float& nz) const;

        // Rolling hills: several layers ("octaves") of smooth value noise. The same seed always gives the same hills, on
        // every machine (integer hashing, no std distributions). Heights end up in [0, amplitude].
        //   featureSize: width in metres of the biggest hill; each octave is half as wide and half as tall.
        void FillNoise(uint32_t seed, float amplitude, float featureSize, uint32_t octaves);

        // The ground from a PICTURE: 'samples' is width x height 16-bit grey values, row 0 = the TOP of the picture (a heightmap).
        // The picture is laid on the grid as a map seen from above: its top is the far side (+z), its left is -x, so a picture
        // that gets brighter to the right gives ground that rises towards +x. Every sample of this grid takes the value under it
        // (bilinear, so the picture and the grid may have different sizes), black = baseHeight, white = baseHeight + heightScale.
        // Nothing is done for an empty picture.
        void FillFromGrid16(const uint16_t* samples, uint32_t width, uint32_t height, float baseHeight, float heightScale);

    private:
        uint32_t m_Columns, m_Rows;
        float m_Spacing;
        std::vector<float> m_Heights;
    };
}
