#pragma once
// ============================================================================
// PhysicsWorld: solid bodies, characters that move among them, and rays. It knows nothing of scenes (ScenePhysics joins the two) and hides
// the library it is built on (Jolt). Units are metres, seconds and degrees. One thread at a time.
//
//     PhysicsWorld world;
//     world.Add({ .shape = PhysicsShapes::Box({ 10, 0.5f, 10 }) });
//     world.OptimizeAfterAdding();
//     PhysicsWorld::Character who = world.AddCharacter({}, { 0, 3, 0 });
//     PhysicsWorld::Body crate = world.Add({ .shape = PhysicsShapes::Box({ 0.5f, 0.5f, 0.5f }), .position = { 0, 5, 3 }, .falls = PhysicsWorld::Falls{} });
//     every frame:   world.Step(dt);
//                    BodyState there = world.StateOf(crate);
//                    CharacterState now = world.MoveCharacter(who, { .walk = { 0, 0, 4 } }, dt);
//
// What falls moves in steps of a 60th of a second, however long a frame is, so it does the same at any frame rate. The world keeps a
// little ahead of the game, less than a step, and shows where things are between the last two: after Step everything (rays, characters)
// meets the bodies where they are seen.
//
// Bodies and characters are on layers, and only what the table lets meet does (PhysicsLayers). A ray or a sweep says which layers it is stopped by; characters
// it finds only when it names their layer.
// ============================================================================
#include "physics/PhysicsLayers.h"
#include "physics/PhysicsShape.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <optional>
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
        float strength = 500.0f;             // newtons: how hard it pushes what is in its way
        bool operator==(const CharacterShape&) const = default;
    };

    struct CharacterMove
    {
        DirectX::XMFLOAT3 walk{ 0, 0, 0 };   // metres a second; only x and z are used
        float jumpSpeed = 0.0f;              // more than 0: leaves the ground upwards with it, when it stands on some
        bool  jumpInAir = false;             // ... or does not (it has only just left it)
        float gravity = 18.0f;               // metres a second squared
    };

    struct CharacterState
    {
        DirectX::XMFLOAT3 feet{ 0, 0, 0 };
        float verticalSpeed = 0.0f;          // while in the air
        bool  grounded = false;
        float stepped = 0.0f;                // metres it was put up (or down) by a step in this move, not by walking a slope
        DirectX::XMFLOAT3 velocity{ 0, 0, 0 };   // metres a second it went by itself (y: 0): not what carried it, and 0 against a wall
    };

    struct BodyState
    {
        DirectX::XMFLOAT3 position{ 0, 0, 0 };
        DirectX::XMFLOAT4 rotation{ 0, 0, 0, 1 };
        DirectX::XMFLOAT3 velocity{ 0, 0, 0 };   // metres a second
        DirectX::XMFLOAT3 turning{ 0, 0, 0 };    // radians a second, about each axis of the world
        bool resting = true;                     // nothing moves it, and it costs nothing
    };

    struct PhysicsHit
    {
        float distance = 0.0f;               // metres from the origin (for a sphere: that its middle went)
        DirectX::XMFLOAT3 point{ 0, 0, 0 };
        DirectX::XMFLOAT3 normal{ 0, 1, 0 };
        uint64_t user = 0;                   // the body's, or the character's
    };

    // What came of two that touch, in one step (a 60th of a second), however many corners and triangles they touch with. Two that only lie on each other, slide or roll
    // make none.
    struct ContactFacts
    {
        enum What : uint8_t
        {
            Began,                               // they touch now and did not before
            Again,                               // they touched until just now, and one struck the other once more: a crate tips over and slams down. Not for characters
            Ended                                // they have been apart for a twentieth of a second, or one of them is gone. Only a and b and their layers count
        };
        What what = Began;
        DirectX::XMFLOAT3 point{ 0, 0, 0 };      // the middle of where they struck
        DirectX::XMFLOAT3 normal{ 0, 1, 0 };     // from a to b
        float speed = 0.0f;                      // metres a second towards each other there, before they held each other up. Laid down gently: up to 0.2
        float push = 0.0f;                       // kg metres a second (RigidBodyRuntime::push): about what it took to stop them. It knows of no third one that is in the way
        int layerA = 0, layerB = 0;              // PhysicsLayers: the one each is on
    };

    struct BodyContact : ContactFacts
    {
        uint32_t a = 0xffffffffu, b = 0xffffffffu;       // PhysicsWorld::Body; a character's: BodyOf
        uint64_t userA = 0, userB = 0;
    };

    class PhysicsWorld
    {
    public:
        using Body = uint32_t;
        using Character = uint32_t;
        static constexpr uint32_t kNone = 0xffffffffu;

        static constexpr float kStep = 1.0f / 60.0f;                 // seconds
        static constexpr float kDensity = 300.0f;                    // kg a cubic metre, of what has no mass of its own: light wood

        // How a body moves that falls and is pushed.
        struct Falls
        {
            float mass = 0.0f;               // kg; 0: from its size (kDensity)
            float gravity = 1.0f;            // times the usual 9.81 metres a second squared
            float damping = 0.05f;           // how much of its speed it loses in a second, by itself
            float turnDamping = 0.05f;       // the same for turning
            bool  lockMove[3] = {};          // not along x, y, z of the world
            bool  lockTurn[3] = {};          // not about them
            bool  fast = false;              // never through a thin wall, however fast (costs more)
        };

        struct BodyDesc
        {
            PhysicsShapePtr shape;
            DirectX::XMFLOAT3 position{ 0, 0, 0 };
            DirectX::XMFLOAT4 rotation{ 0, 0, 0, 1 };
            float friction = 0.5f;
            float bounce = 0.0f;
            uint64_t user = 0;               // handed back by what hits the body
            std::optional<Falls> falls;      // none: it stands still. Not for Triangles and Ground
            std::optional<int> layer;        // none: Things if it falls, else World
        };

        explicit PhysicsWorld(const PhysicsLayers& layers = {});         // who meets whom, for as long as it is there
        ~PhysicsWorld();
        PhysicsWorld(const PhysicsWorld&) = delete;
        PhysicsWorld& operator=(const PhysicsWorld&) = delete;

        // ---- bodies: solid, and still until MoveTo moves them
        Body Add(const BodyDesc& desc);                                  // kNone without a shape, or when the world is full
        std::vector<Body> AddMany(const std::vector<BodyDesc>& descs);       // many at once: much quicker than one by one
        void Remove(Body body);
        // Sorts the world for quick searches. Call it once after the first many bodies, not every frame.
        void OptimizeAfterAdding();
        size_t BodyCount() const;                                        // (characters are none)

        // The body is somewhere else this frame (a lift, a door). A character that stands on it goes along by as much at its next
        // MoveCharacter, up to FinishMoves, which ends the frame: what moved is still again.
        void MoveTo(Body body, const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT4& rotation);
        void FinishMoves();

        // ---- what falls and is pushed. Once a frame, after the MoveTos (they carry and push things) and before the characters.
        // More than a tenth of a second counts as a tenth.
        void Step(float seconds);
        BodyState StateOf(Body body) const;
        bool AnyMoving() const;                                          // something that falls is not at rest
        // Put elsewhere, not moved there: it stands still and falls from there.
        void PlaceBody(Body body, const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT4& rotation);
        void Push(Body body, const DirectX::XMFLOAT3& push);             // through its middle, in kg metres a second; wakes it
        void SetDamping(Body body, float damping, float turnDamping);    // Falls::damping and turnDamping, from now on
        // It is inside something else where it is, deeper than a hair. 'still': only what does not fall counts.
        bool Overlaps(Body body, bool still = false) const;

        // ---- who touches whom. Nothing is noted before it is asked for, and at best that is before the first body falls: what sleeps already is not seen.
        void NoteContacts();
        // What came of it since the last FinishMoves: first of what was removed, then of each step, then of the characters.
        const std::vector<BodyContact>& Contacts() const;
        std::vector<Body> Touching(Body body) const;                     // now, also what lies on it asleep. (Not two that both never fell)
        uint64_t UserOf(Body body) const;

        // ---- the nearest solid thing along a line, from either side of its surface. 'direction' need not be a unit vector; 'except': one that
        // it goes through (of a character: BodyOf). 'what': the layers that stop it.
        bool Raycast(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what = {}, Body except = kNone) const;
        // The same for a sphere: how far it can go before it touches (distance 0: it touches where it is).
        bool SweepSphere(const DirectX::XMFLOAT3& origin, float radius, const DirectX::XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what = {}, Body except = kNone) const;

        // ---- characters: they are stopped by bodies, push the ones that fall and are carried by moving ones. Two whose layers meet stop each other, and neither
        // pushes the other. What falls is not stopped by them. 'user': handed back by what hits it.
        Character AddCharacter(const CharacterShape& shape, const DirectX::XMFLOAT3& feet, int layer = PhysicsLayers::kCharacters, uint64_t user = 0);
        Body BodyOf(Character character) const;                                      // what rays and sweeps find of it; only for their 'except'
        void RemoveCharacter(Character character);
        void PlaceCharacter(Character character, const DirectX::XMFLOAT3& feet);     // put elsewhere, not walked there; it stands still
        // One step: walks (along a slope as fast as on the flat), climbs steps, slides along walls, falls. Where nothing that its layer meets is
        // under it at any depth, the height it last stood at is the floor.
        CharacterState MoveCharacter(Character character, const CharacterMove& move, float seconds);

    private:
        struct Impl;
        std::unique_ptr<Impl> m;
    };
}
