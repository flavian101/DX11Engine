#pragma once
#include "scene/terrain/TerrainQuadtree.h"
#include <memory>

namespace DXEngine
{
    class Heightfield;
    class Mesh;
    class Scene;
    struct TerrainApron;
    struct TerrainComponent;
    struct TerrainRuntime;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // A terrain's ground as the GPU terrain draws it (ROADMAP T5): no mesh of the ground itself, only
    //   heights  the Heightfield as an R32F image of (columns + 2) x (rows + 2) texels: texel (c + 1, r + 1) is sample (c, r), and the outer
    //            ring is the RIM, the height one sample past each edge (Heightfield::CopyWithRim: the neighbour's where another terrain carries
    //            the ground on, the edge's own otherwise). So the vertex shader computes the slope at an edge exactly as the chunk meshes did.
    //   holes    an R8 image of (columns - 1) x (rows - 1) texels, one per cell, 1 = cut away (the pixel shader discards it). Null when the
    //            ground has no hole.
    //   tree     the level-of-detail quadtree (which patches, how fine)
    //   patch    the one grid every node draws: (kPatchCells + 1)^2 vertices at (gx, 0, gz), nothing else. Its vertex layout marks it as a
    //            patch (VertexLayout::CreateTerrainPatch), which is how the shader cache picks TerrainPatch.vs.hlsl for it.
    //
    // A brush stroke uploads only the tiles it wrote: the images are kept beside a COPY of the Heightfield they were made from, and copies
    // share the tiles nothing wrote to (Heightfield::SharesTileWith).
    // ==================================================================
    struct TerrainGpuGround
    {
        std::shared_ptr<RHI::ITexture> heights;
        std::shared_ptr<RHI::ITexture> holes;
        TerrainQuadtree tree;
        std::shared_ptr<Mesh> patch;

        // what the images hold now
        std::unique_ptr<Heightfield> uploaded;
        const Heightfield* source = nullptr;
        uint64_t version = 0;
        const TerrainApron* apron = nullptr;
        uint32_t uploads = 0, partialUploads = 0;     // how often the images were written whole / in part (tests, stats)

        TerrainGpuGround();
        ~TerrainGpuGround();
    };

    namespace TerrainGpu
    {
        // The height image's texels for samples [column0, column0 + columns) x [row0, row0 + rows) with the rim around them: what
        // Heightfield::CopyWithRim gives, which is (columns + 2) x (rows + 2) floats. Pure (tested).
        void HeightTexels(const Heightfield& ground, uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<float>& out);
        // The hole image's texels for cells [column0, ..) x [row0, ..): 255 where the cell is cut away.
        void HoleTexels(const Heightfield& ground, uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<uint8_t>& out);

        // DISPLACEMENT (TerrainLayer::displacement): a layer with a height map and a displacement moves the ground up and down in the
        // vertex shader, by its height map blended with the paint. Detail smaller than the samples needs vertices between them: the quadtree
        // is then built 2^FineLevels finer (TerrainQuadtree), for a vertex about every kDisplacedVertexSpacing metres up close.
        constexpr float kDisplacedVertexSpacing = 0.25f;
        // 0 when no layer displaces; else enough levels for kDisplacedVertexSpacing (at most TerrainQuadtree::kMaxFine).
        uint32_t FineLevels(const TerrainComponent& terrain);
        // The most the ground moves up or down (half the largest displacement): what the nodes' boxes grow by.
        float MaxDisplacement(const TerrainComponent& terrain);

        // The patch every node draws (TerrainGpuGround::patch). 'device' may be null (no GPU buffers: tests).
        std::shared_ptr<Mesh> MakePatch(const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Brings 'now.gpu' up to date with its Heightfield: made the first time, written again where the heights changed. A terrain
        // that shares its ground with a duplicate shares the images too; one whose ground went its own way (or whose layers want another
        // FineLevels) gets its own. The quadtree is built FineLevels finer. False (and the
        // terrain keeps no images) when there is no device or no ground.
        bool Sync(const TerrainComponent& terrain, TerrainRuntime& now, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Every terrain of the scene (WorldSystems, once a frame).
        void Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
    }
}
