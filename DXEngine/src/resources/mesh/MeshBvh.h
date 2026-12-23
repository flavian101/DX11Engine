#pragma once
// ============================================================================
// MeshBvh: a mesh's triangles sorted into a tree of boxes (a bounding volume hierarchy), so that a ray finds the triangle it meets
// by opening a few dozen boxes instead of testing every triangle. Picking (the hover under the mouse, a click) and placing things on
// surfaces ask a mesh this many times a frame: over a model of a few hundred thousand triangles that was seconds a frame, and it is
// now well under a millisecond.
//
// Built once per mesh, the first time a ray needs it (MeshResource::GetBvh), from the positions of the mesh's own space; giving the
// mesh new vertices or indices drops it. It keeps a copy of the triangles' corners (36 bytes a triangle), so a ray reads them
// side by side in memory.
// ============================================================================
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class MeshResource;

    class MeshBvh
    {
    public:
        struct Triangle
        {
            DirectX::XMFLOAT3 a, b, c;           // the mesh's own space, in the order of the index buffer (the winding)
            uint32_t submesh = 0;                // which submesh it belongs to (0 for a mesh without submeshes)
        };

        struct Hit
        {
            float t = 0.0f;                      // along the ray, in the ray's own units: origin + t * direction
            uint32_t triangle = 0;               // TriangleAt(triangle)
        };

        // The triangles of a mesh: the submeshes' ranges, or all of the index buffer / vertices when it has none (its finer levels
        // left out). Empty when the mesh has no positions.
        static std::vector<Triangle> Gather(const MeshResource& mesh);
        // The same triangles as numbers of vertices (for a mesh whose vertices are moved before they are drawn: a posed character).
        struct Corners { uint32_t a, b, c, submesh; };
        static std::vector<Corners> GatherCorners(const MeshResource& mesh);
        // The tree of a mesh's triangles. Null when the mesh has no positions.
        static std::shared_ptr<const MeshBvh> Build(const MeshResource& mesh);
        // The same from a list of triangles (tests, tools).
        static std::shared_ptr<const MeshBvh> Build(std::vector<Triangle> triangles);

        // The nearest triangle the ray meets with 0 < t < maxT. 'sides' (one per submesh, or null = both sides of everything): bit 1 =
        // a triangle facing the ray may be hit, bit 2 = one facing away (its back) may. Facing the ray: cross(b - a, c - a) points
        // against the direction. A hair of slack on the edges, so a ray along the edge two triangles share hits one of them.
        bool Raycast(DirectX::FXMVECTOR origin, DirectX::FXMVECTOR direction, float maxT, const uint8_t* sides, size_t sideCount, Hit& hit) const;

        // The corner (in the mesh's own space) that lies nearest to 'target' IN THE WORLD, among the triangles seen from along 'direction'
        // (the ray's, in the mesh's own space; 'sides' as for Raycast). So a vertex on the far side of a thin wall is never the answer.
        bool NearestCorner(DirectX::FXMVECTOR target, DirectX::CXMMATRIX toWorld, DirectX::FXMVECTOR direction,
                           const uint8_t* sides, size_t sideCount, DirectX::XMFLOAT3& corner) const;

        size_t TriangleCount() const { return m_Triangles.size(); }
        const Triangle& TriangleAt(size_t i) const { return m_Triangles[i]; }
        size_t NodeCount() const { return m_Nodes.size(); }

    private:
        struct Node
        {
            float min[3], max[3];
            uint32_t first = 0;                  // a leaf: its first triangle; an inner node: its first child (the second is next to it)
            uint32_t count = 0;                  // a leaf: how many triangles (0: an inner node)
        };

        std::vector<Node> m_Nodes;
        std::vector<Triangle> m_Triangles;       // in leaf order
    };
}
