#pragma once
// ============================================================================
// PhysicsShape: what a body is made of, as the physics library keeps it. Making one can take a while (a hull, many triangles), using
// it is free, and any number of bodies share one. Shapes are in the body's own space: a size or a mirroring is worked into the points
// before the shape is made. Every function may be called from any thread and returns null when no shape can be made of what it got.
//
// Only the .cpp files of this folder include Jolt (JoltCommon.h); everyone else sees these names.
// ============================================================================
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class PhysicsShape;                                          // holds the library's shape (JoltCommon.h)
    using PhysicsShapePtr = std::shared_ptr<const PhysicsShape>;

    namespace PhysicsShapes
    {
        PhysicsShapePtr Box(const DirectX::XMFLOAT3& halfSize, const DirectX::XMFLOAT3& centre = {});
        PhysicsShapePtr Sphere(float radius, const DirectX::XMFLOAT3& centre = {});
        // Upright; 'height' from end to end (one no higher than it is wide is a sphere).
        PhysicsShapePtr Capsule(float radius, float height, const DirectX::XMFLOAT3& centre = {}, int axis = 1);     // axis: 0 = along x, 1 = y, 2 = z
        // The tight wrapping of the points. Flat or too few points: null.
        PhysicsShapePtr Hull(const std::vector<DirectX::XMFLOAT3>& points);
        // The volume of that wrapping, without making a shape of it (0: flat).
        float HullVolume(const DirectX::XMFLOAT3* points, size_t count);
        // Exactly these triangles, three corners each; only for what is not pushed about. The front of one is the side
        // cross(b - a, c - a) points to.
        PhysicsShapePtr Triangles(const std::vector<DirectX::XMFLOAT3>& corners);
        // The same shape in another size (it is not made again: a thousand rocks of one kind share one). Null for null.
        PhysicsShapePtr Scaled(const PhysicsShapePtr& shape, const DirectX::XMFLOAT3& scale);
        // Ground: columns x rows heights, row by row (at [row * columns + column]), one every 'spacingX' metres along +X
        // (columns) and 'spacingZ' along +Z (rows) from 'corner'. Its squares are split into triangles the way the terrain's drawn mesh is
        // (MeshResource::CreateTerrainChunk), so what one stands on is what one sees.
        PhysicsShapePtr Ground(const std::vector<float>& heights, uint32_t columns, uint32_t rows, float spacingX, float spacingZ,
                               const DirectX::XMFLOAT3& corner);

        // Several as one, each where 'position' and 'rotation' put it. Null without any.
        struct Part { PhysicsShapePtr shape; DirectX::XMFLOAT3 position{ 0, 0, 0 }; DirectX::XMFLOAT4 rotation{ 0, 0, 0, 1 }; };
        PhysicsShapePtr Together(const std::vector<Part>& parts);
        // How far it reaches from the body's own place, at most (metres).
        float Reach(const PhysicsShape& shape);
        // The box round it, along the body's own axes.
        void Bounds(const PhysicsShape& shape, DirectX::XMFLOAT3& low, DirectX::XMFLOAT3& high);

        // What it takes: 'bytes' of memory, the triangles it is tested against (of a wrap: its faces), and how many wraps, boxes and the like it is
        // made of (0: triangles). 'crowd': of triangles, how many there are in the cubic metre with the most. That, not their number, is what a
        // character that walks there pays for: it is tested against each one near it, and what it touches against each other.
        struct Cost
        {
            size_t bytes = 0, triangles = 0, pieces = 0, crowd = 0;
            static constexpr size_t kCrowded = 2'500;            // a step beside so many takes about half a millisecond and more; 10'000 several, 100'000 half a second
            bool Heavy() const { return crowd >= kCrowded; }
        };
        Cost CostOf(const PhysicsShape& shape);

        // Whether the two overlap, where they stand. (Not for Triangles or Ground against each other.)
        bool Touch(const PhysicsShape& a, const DirectX::XMFLOAT3& positionA, const DirectX::XMFLOAT4& rotationA,
                   const PhysicsShape& b, const DirectX::XMFLOAT3& positionB, const DirectX::XMFLOAT4& rotationB);

        // The shape to look at: the edges of what things really bump into, as pairs of points, without the ones that only divide a flat
        // face. Of a very fine shape only the sharper edges, so that it can be drawn.
        std::vector<DirectX::XMFLOAT3> Lines(const PhysicsShape& shape);
    }
}
