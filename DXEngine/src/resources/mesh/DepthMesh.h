#pragma once
// ============================================================================
// DepthMesh: a mesh's SHAPE alone, for the passes that only draw depth (the shadow maps). A shadow needs where the surface is, not how it is
// lit: but a mesh's vertex is 48 bytes and more, and one point of the surface is several vertices wherever its normal or its texture has a
// seam. The copy keeps the position (and the texture coordinate, for a cut-out, whose picture says where the holes are) and makes points
// that are the same ONE vertex: the graphics card reads a quarter of the memory and works out fewer vertices. The triangles are the mesh's
// own, in the same order: index ranges (submeshes, levels of detail) mean the same in both.
//
// Plain data, no GPU: any thread. Mesh keeps the buffers (Mesh::BindForDepth).
// ============================================================================
#include "IndexData.h"
#include <optional>

namespace DXEngine
{
    class MeshResource;

    struct DepthMesh
    {
        VertexData vertices;
        IndexData indices;

        // Null when the mesh has no copy worth having: a skinned one (its bones move the points), a terrain patch, one without indices, or
        // one whose position is not three floats in its first stream. 'texCoords': keep the first texture coordinate too.
        static std::optional<DepthMesh> Build(const MeshResource& mesh, bool texCoords);
        // What Build would say no to without looking at a vertex.
        static bool Suits(const MeshResource& mesh, bool texCoords);
        // The layout the copy has: a position, and a texture coordinate or not.
        static const VertexLayout& Layout(bool texCoords);
    };
}
