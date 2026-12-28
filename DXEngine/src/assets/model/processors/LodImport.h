#pragma once
// ============================================================================
// LodImport: levels of detail an artist made. Modelling tools and the stores keep them as objects of their own beside each other, told apart
// by the end of their names: "Rock_LOD0", "Rock_LOD1", ... Here they become the levels of ONE mesh, as the ones the engine makes itself are
// (MeshLod): the coarser objects' vertices are put behind the mesh's own, and each level is a range of its index buffer.
// No assimp, no GPU (model_parts_tests).
// ============================================================================
#include <DirectXMath.h>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class MeshResource;

    // "Rock_LOD2" -> "Rock", 2. Also "rock.lod2", "Rock LOD 2", "LOD2" and "Rock_LOD2.001" (Blender's copy: "Rock.001"). False for any other name.
    bool ParseLodName(const std::string& name, std::string& base, int& level);

    struct LodPiece
    {
        std::shared_ptr<const MeshResource> mesh;
        DirectX::XMFLOAT4X4 toBase;                    // from its vertices' space to the full mesh's (row vectors)
    };
    // Gives 'mesh' the levels, finest first. One with no fewer triangles than the one before is left out. Returns how many it got. When each
    // is shown follows from its error, as for every mesh: what a level of so many triangles, made of this mesh, would be off by.
    uint32_t AddLodLevels(MeshResource& mesh, const std::vector<LodPiece>& levels);
}
