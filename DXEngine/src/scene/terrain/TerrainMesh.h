#pragma once
#include <memory>

namespace DXEngine
{
    class Heightfield;
    class Mesh;
    struct TerrainChunk;
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // TerrainMesh: ground as an ordinary mesh. (A terrain is drawn by the GPU from its height image: TerrainGpu. This is for ground without a
    // TerrainComponent, and the reference that the GPU terrain is tested against.)
    //
    // Neither mesh has a source name (no name a scene file could use), so a scene that holds one is saved with a warning.
    // ==================================================================
    namespace TerrainMesh
    {
        // All of it: one vertex per height sample, normals from the slope, texture coordinates repeated 'uvRepeat' times across the whole
        // terrain (the grass texture tiles instead of stretching over 200 m).
        std::shared_ptr<Mesh> Create(const std::shared_ptr<RHI::IGraphicsDevice>& device, const Heightfield& heightfield, float uvRepeat = 1.0f);

        // ONE CHUNK of it (see TerrainChunks; TerrainPatch.vs.hlsl computes every vertex exactly as this does, which is what
        // terrain_gpu_render_tests compares): only the samples of 'chunk', but positions, texture coordinates and normals
        // are those of the WHOLE terrain, so every chunk lives in the terrain's own space (the entity's transform places them all
        // alike) and two neighbours give the very same vertex on their shared border: no crack, no lighting seam, no texture jump.
        // Tangents come from the same slope as the normals instead of from the triangles inside the chunk, because a border vertex
        // would otherwise average only the triangles on its own side and light a normal map differently from its neighbour.
        std::shared_ptr<Mesh> CreateChunk(const std::shared_ptr<RHI::IGraphicsDevice>& device, const Heightfield& heightfield,
                                          const TerrainChunk& chunk, float uvRepeat = 1.0f);
    }
}
