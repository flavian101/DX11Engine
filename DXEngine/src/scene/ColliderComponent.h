#pragma once
#include <DirectXMath.h>
#include <cstdint>
#include <string>

namespace DXEngine
{
    enum class ColliderShape : uint8_t { Automatic, Box, Sphere, Capsule, Hull, Pieces, Triangles };

    // ------------------------------------------------------------------
    // Collider: the entity is solid while the game runs. The player is stopped by it and stands on it; the camera of a spring arm stays in
    // front of it. A Mover, a Rotator or a parent that moves it carries the player along (a lift, a door).
    //
    // Hull, Pieces and Triangles are taken from the meshes of the entity and of everything under it (a model's parts), except what has a
    // Collider of its own: one tight wrap, up to 16 of them that follow the model (ConvexPieces.h), or exactly what is drawn. Automatic
    // picks one: a rock is a hull, everything else its exact triangles.
    // With a Rigid body, on it or above it, it falls and is pushed (physics/RigidBodyComponent.h). Triangles cannot: they become Pieces.
    // A terrain has a switch of its own instead (TerrainComponent::solid); a character is its own capsule (CharacterControllerComponent).
    // ------------------------------------------------------------------
    struct ColliderComponent
    {
        ColliderShape shape = ColliderShape::Automatic;

        // Box, sphere and capsule, in the entity's own space (its scale makes them larger or smaller):
        DirectX::XMFLOAT3 offset{ 0.0f, 0.0f, 0.0f };    // the middle of the shape
        DirectX::XMFLOAT3 size{ 1.0f, 1.0f, 1.0f };      // box: from side to side
        float radius = 0.5f;                             // sphere and capsule
        float height = 2.0f;                             // capsule: from end to end
        uint8_t axis = 1;                                // capsule: along the entity's own x (0), y (1) or z (2)

        // How closely the model is followed. Pieces: at most so many wraps. Triangles: they may lie up to this far (metres) from the drawn ones, which
        // makes few of many (a character that walks against a dense model costs milliseconds); 0 = exactly the drawn ones.
        uint8_t mostPieces = 16;
        float tolerance = 0.01f;

        float friction = 0.5f;                           // 0 = ice
        float bounce = 0.0f;                             // 0 = none, 1 = all of it
        std::string layer;                               // who meets it (the id of one of the project's: physics/PhysicsLayers.h). "": World, or Things if it falls

        bool operator==(const ColliderComponent& o) const
        {
            return shape == o.shape && offset.x == o.offset.x && offset.y == o.offset.y && offset.z == o.offset.z
                && size.x == o.size.x && size.y == o.size.y && size.z == o.size.z
                && radius == o.radius && height == o.height && axis == o.axis && mostPieces == o.mostPieces && tolerance == o.tolerance && friction == o.friction && bounce == o.bounce
                && layer == o.layer;
        }
    };
}
