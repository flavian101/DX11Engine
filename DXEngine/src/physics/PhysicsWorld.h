#pragma once
// ============================================================================
// PhysicsWorld: solid bodies, characters that move among them, and rays. It knows nothing of scenes (ScenePhysics joins the two) and hides
// the library it is built on (Jolt). Units are metres, seconds and degrees. One thread at a time.
//
//     PhysicsWorld world;
//     world.Add({ .shape = PhysicsShapes::Box({ 10, 0.5f, 10 }) });
//     world.OptimizeAfterAdding();
//     PhysicsWorld::Character who = world.AddCharacter({}, { 0, 3, 0 });
//     every frame:   CharacterState now = world.MoveCharacter(who, { .walk = { 0, 0, 4 } }, dt);
// ============================================================================
#include "physics/PhysicsShape.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    // The upright capsule a character is, and what it can walk on.
    struct CharacterShape
    {
        float radius = 0.3f;                 // metres
        float height = 1.8f;                 // metres, feet to top
        float stepHeight = 0.4f;             // metres: a step no higher than this is walked up
        float maxSlope = 50.0f;              // degrees: steeper ground is slid down, not walked on
        bool operator==(const CharacterShape&) const = default;
    };

    struct CharacterMove
    {
        DirectX::XMFLOAT3 walk{ 0, 0, 0 };   // metres a second; only x and z are used
        float jumpSpeed = 0.0f;              // more than 0: leaves the ground upwards with it, when it stands on some
        float gravity = 18.0f;               // metres a second squared
    };

    struct CharacterState
    {
        DirectX::XMFLOAT3 feet{ 0, 0, 0 };
        float verticalSpeed = 0.0f;          // while in the air
        bool  grounded = false;
        float stepped = 0.0f;                // metres it was put up (or down) by a step in this move, not by walking a slope
    };

    struct PhysicsHit
    {
        float distance = 0.0f;               // metres from the origin (for a sphere: that its middle went)
        DirectX::XMFLOAT3 point{ 0, 0, 0 };
        DirectX::XMFLOAT3 normal{ 0, 1, 0 };
        uint64_t user = 0;                   // the body's
    };

    class PhysicsWorld
    {
    public:
        using Body = uint32_t;
        using Character = uint32_t;
        static constexpr uint32_t kNone = 0xffffffffu;

        struct BodyDesc
        {
            PhysicsShapePtr shape;
            DirectX::XMFLOAT3 position{ 0, 0, 0 };
            DirectX::XMFLOAT4 rotation{ 0, 0, 0, 1 };
            float friction = 0.5f;
            float bounce = 0.0f;
            uint64_t user = 0;               // handed back by what hits the body
        };

        PhysicsWorld();
        ~PhysicsWorld();
        PhysicsWorld(const PhysicsWorld&) = delete;
        PhysicsWorld& operator=(const PhysicsWorld&) = delete;

        // ---- bodies: solid, and still until MoveTo moves them
        Body Add(const BodyDesc& desc);                                  // kNone without a shape, or when the world is full
        std::vector<Body> AddMany(const std::vector<BodyDesc>& descs);       // many at once: much quicker than one by one
        void Remove(Body body);
        // Sorts the world for quick searches. Call it once after the first many bodies, not every frame.
        void OptimizeAfterAdding();
        size_t BodyCount() const;

        // The body is somewhere else this frame (a lift, a door). A character that stands on it goes along by as much at its next
        // MoveCharacter, up to FinishMoves, which ends the frame: what moved is still again.
        void MoveTo(Body body, const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT4& rotation);
        void FinishMoves();

        // ---- the nearest solid thing along a line, from either side of its surface. 'direction' need not be a unit vector.
        bool Raycast(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, float maxDistance, PhysicsHit& hit) const;
        // The same for a sphere: how far it can go before it touches (distance 0: it touches where it is).
        bool SweepSphere(const DirectX::XMFLOAT3& origin, float radius, const DirectX::XMFLOAT3& direction, float maxDistance, PhysicsHit& hit) const;

        // ---- characters: they are stopped by bodies and carried by moving ones, but not by each other
        Character AddCharacter(const CharacterShape& shape, const DirectX::XMFLOAT3& feet);
        void RemoveCharacter(Character character);
        void PlaceCharacter(Character character, const DirectX::XMFLOAT3& feet);     // put elsewhere, not walked there; it stands still
        // One step: walks (along a slope as fast as on the flat), climbs steps, slides along walls, falls. Where nothing solid is
        // under it at any depth, the height it last stood at is the floor.
        CharacterState MoveCharacter(Character character, const CharacterMove& move, float seconds);

    private:
        struct Impl;
        std::unique_ptr<Impl> m;
    };
}
