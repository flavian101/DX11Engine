#pragma once
#include "scene/ViewVolume.h"
#include <DirectXCollision.h>
#include <DirectXMath.h>
#include <cstdint>
#include <vector>

namespace DXEngine
{
    struct WaterBed;

    // ==================================================================
    // WaveGrid: which pieces of a lake or a sea are drawn how fine. A wave needs points to lift, and they are only worth having near the eye: the water
    // is a tree of squares, each drawn as the same patch of 32 x 32 cells, the near ones small and the far ones large (CDLOD, as the terrain's
    // TerrainQuadtree). Towards the end of a level's range its points slide onto the coarser grid, so there is no gap where two levels meet
    // and nothing jumps. WaterWaves.vs.hlsl places the points; PointAt is the same, for the tests.
    // ==================================================================
    class WaveGrid
    {
    public:
        static constexpr uint32_t kPatchCells = 32;
        struct Node { uint32_t column, row, level; };       // its first point; it takes every 2^level-th

        WaveGrid() = default;
        // 'shortest': the shortest wave there is to show, metres.
        WaveGrid(const WaterBed& bed, float shortest);
        bool Empty() const { return m_Columns == 0; }

        float Spacing() const { return m_Spacing; }         // metres between the points nearby
        float FirstRange() const { return m_Spacing * kPatchCells * 2.0f; }         // so far the finest reaches; each level twice as far as the last
        uint32_t Levels() const { return m_Levels; }
        uint32_t Columns() const { return m_Columns; }      // the last point; the points past the edge fold onto it
        uint32_t Rows() const { return m_Rows; }
        float Left() const { return m_Left; }
        float Front() const { return m_Front; }

        // The nodes to draw for an eye at 'eye', nearest first. 'high' / 'wide': how far the waves lift and shift a point.
        void Select(const WaterBed& bed, const DirectX::XMFLOAT3& eye, float high, float wide, const ViewVolume* frustum, std::vector<Node>& out) const;

        static constexpr float kSlides = 0.3f;              // the last share of a level's range in which its points slide (half of that)
        static constexpr float kSlid = 0.99f;               // where they have arrived, as a share of the range
        // Where a node's point (gx, gz) lies in still water, seen from 'eye'
        DirectX::XMFLOAT2 PointAt(const Node& node, uint32_t gx, uint32_t gz, const DirectX::XMFLOAT3& eye, float level) const;

    private:
        struct Asked { const WaterBed& bed; DirectX::XMFLOAT3 eye; float high, wide; const ViewVolume* frustum; std::vector<Node>& out; };
        DirectX::BoundingBox BoxOf(const Node& node, float level, float high, float wide) const;
        bool Descend(const Asked& asked, const Node& node) const;
        bool Seen(const Asked& asked, const Node& node) const;

        float m_Left = 0.0f, m_Front = 0.0f, m_Spacing = 0.5f;
        uint32_t m_Columns = 0, m_Rows = 0, m_Levels = 0;
    };
}
