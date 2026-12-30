#pragma once
// ============================================================================
// ColliderShapes: from what is in the scene (a Collider, the meshes under it, a terrain) to a PhysicsShape. World matrices must be current
// (TransformSystem::Update). Planning reads the scene, on its thread; Make is the slow part and may run on a worker (ShapeCache does that,
// and keeps what was made).
// ============================================================================
#include "physics/ColliderComponent.h"
#include "physics/PhysicsShape.h"
#include "scene/Scene.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Heightfield;
    struct CliffTile;
    class MeshResource;

    namespace ColliderShapes
    {
        // Where a body stands: a place and a turn. Size, mirroring and shear are worked into its shape. False: the entity has no size at all.
        struct Pose
        {
            DirectX::XMFLOAT3 position{ 0, 0, 0 };
            DirectX::XMFLOAT4 rotation{ 0, 0, 0, 1 };
            DirectX::XMFLOAT4X4 toBody;          // from the entity's space into the body's (what the pose leaves out)
        };
        bool PoseOf(const DirectX::XMFLOAT4X4& world, Pose& pose);

        // What Automatic stands for on this entity, and Triangles on something that falls (Pieces); any other shape is itself.
        ColliderShape Resolve(Entity entity, ColliderShape shape);

        // It has a mesh that can be solid: no terrain, water or sky.
        bool HasSolidMesh(Entity entity);
        // Hull, Pieces and Triangles: made of the meshes, not of a size.
        bool OfTheModel(ColliderShape shape);

        struct Piece
        {
            std::shared_ptr<const MeshResource> mesh;
            DirectX::XMFLOAT4X4 to;              // from the mesh's space
            Entity entity;                       // whose mesh it is
        };
        // The meshes that count for a Collider on 'entity', moved into the entity's space.
        std::vector<Piece> PiecesOf(Scene& scene, Entity entity);

        struct Plan
        {
            ColliderComponent collider;          // its shape resolved
            DirectX::XMFLOAT4X4 toBody;
            std::vector<Piece> pieces;           // into the body's space; only for shapes of the model
            // Plans with the same key make the same shape (a hundred copies of a rock share one).
            std::string Key() const;
        };
        Plan PlanFor(Scene& scene, Entity entity, const ColliderComponent& collider, const Pose& pose);
        // Fewer triangles that lie within about 'tolerance' of these; of a small thing, within a hundredth of its size. (Corners in and out, three by three.)
        std::vector<DirectX::XMFLOAT3> Simplified(const std::vector<DirectX::XMFLOAT3>& corners, float tolerance);

        // The corners of the pieces' triangles in the body's space, three by three. (None for a box, a sphere or a capsule.)
        std::vector<DirectX::XMFLOAT3> Corners(const Plan& plan);
        PhysicsShapePtr Make(const Plan& plan, const std::vector<DirectX::XMFLOAT3>& corners);

        // A box, sphere or capsule as it stands in the body's space: its middle there and its size, scale worked in.
        struct Sized { DirectX::XMFLOAT3 centre, halfSize; float radius, height; int axis; };
        Sized SizedOf(const ColliderComponent& collider, const DirectX::XMFLOAT4X4& toBody);

        // Puts a box, sphere or capsule round the entity's meshes, a capsule upright as it stands now, whichever way the model was made
        // (or along it, when it is clearly longer another way: a log). A model with bones is measured standing at rest. False (nothing changed) when it has none.
        bool Fit(Scene& scene, Entity entity, ColliderComponent& collider);

        // ---- terrain: one shape per tile of the height grid (Heightfield::kTile squares along each side). A tile with holes is made of the
        // triangles that are left; one that is all hole gives null.
        PhysicsShapePtr GroundTile(const Heightfield& ground, uint32_t tileX, uint32_t tileZ, const DirectX::XMFLOAT4X4& toBody);
        // A piece of the rock on its steep ground (CliffSkin), as it is drawn up close to within a few centimetres.
        PhysicsShapePtr CliffPiece(const CliffTile& piece, const DirectX::XMFLOAT4X4& toBody);
    }
}
