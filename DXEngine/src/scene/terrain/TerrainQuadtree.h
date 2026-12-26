#pragma once
#include "scene/ViewVolume.h"
#include <DirectXCollision.h>
#include <cstdint>
#include <vector>

namespace DXEngine
{
    class Heightfield;

    // ==================================================================
    // TerrainQuadtree: which pieces of a terrain to draw, and how finely, for the GPU terrain (one grid patch drawn many times, raised by
    // the height texture in the vertex shader; ROADMAP T5). The scheme is CDLOD (continuous distance-dependent level of detail):
    //
    //   * a NODE is a square of the ground drawn as one patch of kPatchCells x kPatchCells cells. A node of level L takes every 2^L-th
    //     sample, so it covers kPatchCells * 2^L cells. Level 0 is every sample.
    //   * each level has a RANGE: a node of level L may be drawn only where it is within range[L] of the camera (range[L] = 2^L * range[0]).
    //     Selection goes down from the biggest nodes: a node is split into its four children while it reaches within range[L - 1] of the
    //     camera, so detail falls off with distance and two neighbours are never more than one level apart.
    //   * GEOMORPHING: over the last part of its range (morphStart to morphEnd) a node's vertices slide onto the grid of the level above, so
    //     a change of level never pops. The slide CASCADES: a vertex that has reached the coarser grid goes on to follow that grid's own
    //     slide, so where a vertex ends up depends only on where it is, not on which node draws it. Both sides of a join between two levels
    //     therefore compute the very same points: no cracks, no skirts. (VertexPosition is the reference the vertex shader mirrors.)
    //
    // FINER THAN THE SAMPLES: built with 'fine' > 0, the tree's grid (its VERTICES) is 2^fine times finer than the ground's samples, so the
    // nodes nearest the camera have vertices between the samples (their heights read bilinear). That is what a layer's displacement needs:
    // a 1.5 m ground with fine = 3 has a vertex every 0.19 m up close (TerrainGpu decides). Columns, rows, a node's corner and level and
    // the spacing below are all of that grid; with fine = 0 it is the samples.
    //
    // Everything here is in the terrain's own space (metres, the ground centred on the origin like the chunk meshes; the camera position
    // must be given in that space too). Pure: no GPU, no scene. Every node's bounding box holds every height of its samples, so culling
    // it against the camera's frustum never loses ground.
    // ==================================================================
    class TerrainQuadtree
    {
    public:
        static constexpr uint32_t kPatchCells = 32;         // a patch is 32 x 32 cells (33 x 33 vertices): one instanced draw draws them all
        static constexpr float kMorphEndShare = 0.99f;      // the slide ends this share of the range out (see MorphEnd)

        struct Node
        {
            uint32_t column0 = 0, row0 = 0;     // the grid point at its (-x, -z) corner (a sample when fine = 0)
            uint32_t level = 0;                 // it takes every 2^level-th sample (its patch cell is 2^level grid cells)
            float morphStart = 0.0f;            // its vertices start sliding onto the coarser grid this far from the camera ...
            float morphEnd = 0.0f;              // ... and are on it from here (just short of its range)
            DirectX::BoundingBox box;           // terrain space

            uint32_t Step() const { return 1u << level; }
            uint32_t Cells() const { return kPatchCells << level; }     // grid cells across (it may reach past the ground's far edge)
        };

        struct Settings
        {
            float firstRange = 64.0f;           // metres: how far level 0 reaches. At least kMinRangeFactor leaf widths (Sanitize)
            float morphFraction = 0.3f;         // the part of a level's range over which it morphs: (0, 0.5]
            float displacement = 0.0f;          // metres the vertex shader may move the ground up or down (the layers' displacement):
                                                // every box grows by it, so culling never loses displaced ground
        };
        static constexpr uint32_t kMaxFine = 3;
        static constexpr float kMinRangeFactor = 2.0f;

        // Builds the nodes' height ranges from 'ground', with a grid 2^fine times finer than its samples (fine <= kMaxFine). Call again
        // when the heights change (Version()).
        void Build(const Heightfield& ground, uint32_t fine = 0);
        // Only SAMPLES [column0, column1] x [row0, row1] (inclusive) changed since: the leaves holding them and the nodes above, nothing else
        // (a brush stroke on the largest ground costs a few leaves instead of a million samples). A ground of another size is built whole.
        void Refit(const Heightfield& ground, uint32_t column0, uint32_t row0, uint32_t column1, uint32_t row1);
        uint32_t Fine() const { return m_Fine; }
        float Spacing() const { return m_Spacing; }     // metres between grid points: the samples' spacing / 2^Fine()
        bool Empty() const { return m_Levels == 0; }
        uint32_t Levels() const { return m_Levels; }    // level count: the biggest node is level Levels() - 1
        uint64_t BuiltFrom() const { return m_Version; }

        // The settings brought inside their limits for this ground (the first range at least kMinRangeFactor leaf widths).
        Settings Sanitize(const Settings& settings) const;

        // The level of detail every level reaches to: range(L) = 2^L * firstRange (Sanitize first).
        float Range(const Settings& settings, uint32_t level) const;

        // The slide of 'level' at 'distance' from the camera: 0 = on its own grid, 1 = on the grid of the level above. The biggest level
        // (Levels() - 1) never slides.
        float MorphFactor(const Settings& settings, uint32_t level, float distance) const;
        float MorphStart(const Settings& settings, uint32_t level) const;       // FLT_MAX for the biggest level
        float MorphEnd(const Settings& settings, uint32_t level) const;

        // Where vertex (gx, gz) of 'node's patch (0..kPatchCells each) is drawn for a camera at 'eye': terrain space, the slide cascaded
        // through the levels above, the height read (bilinear) where the vertex ends up, clamped to the ground. What the vertex shader does.
        DirectX::XMFLOAT3 VertexPosition(const Heightfield& ground, const Node& node, uint32_t gx, uint32_t gz, const DirectX::XMFLOAT3& eye,
                                         const Settings& settings) const;

        // The nodes to draw for a camera at 'eye' (terrain space). 'frustum' (terrain space), when given, leaves out the nodes it cannot see.
        // Nodes come in no particular order. Ground past every range (very far away) is drawn by the biggest nodes.
        void Select(const DirectX::XMFLOAT3& eye, const Settings& settings, const ViewVolume* frustum, std::vector<Node>& out) const;

    private:
        struct Range2 { float lo, hi; };
        Range2 HeightsOf(uint32_t level, uint32_t column0, uint32_t row0) const;
        DirectX::BoundingBox BoxOf(uint32_t level, uint32_t column0, uint32_t row0, float displacement) const;
        bool SelectNode(uint32_t level, uint32_t column0, uint32_t row0, const DirectX::XMFLOAT3& eye, const Settings& s,
                        const ViewVolume* frustum, std::vector<Node>& out) const;
        void Emit(uint32_t level, uint32_t column0, uint32_t row0, const Settings& s, std::vector<Node>& out) const;
        uint32_t LeafSamples() const { return kPatchCells >> m_Fine; }     // samples across a leaf
        Range2 LeafHeights(const Heightfield& ground, uint32_t i, uint32_t j) const;

        uint32_t m_Columns = 0, m_Rows = 0;             // grid points (the samples when m_Fine = 0)
        float m_Spacing = 1.0f;                         // metres between grid points
        uint32_t m_Fine = 0;
        uint32_t m_SampleColumns = 0, m_SampleRows = 0;
        float m_SampleSpacing = 1.0f;
        uint32_t m_Levels = 0;
        uint64_t m_Version = 0;
        // per level, per node (row-major, nodesX(level) across): the lowest and highest height of its samples
        std::vector<std::vector<Range2>> m_Heights;
        std::vector<uint32_t> m_NodesX, m_NodesZ;
    };
}
