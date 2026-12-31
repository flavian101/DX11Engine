#pragma once
#include "physics/PhysicsLayers.h"
#include "physics/PhysicsShape.h"
#include <DirectXMath.h>

namespace DXEngine
{
    // How it is doing while the game runs (written by ScenePhysics once a frame; never saved, a copy starts anew).
    struct RigidBodyRuntime
    {
        DirectX::XMFLOAT3 velocity{ 0.0f, 0.0f, 0.0f };      // metres a second
        DirectX::XMFLOAT3 turning{ 0.0f, 0.0f, 0.0f };       // radians a second, about each axis of the world
        bool resting = false;                                // nothing moves it
        // For a game to write: a push through its middle in kg metres a second, given to it in the next frame and then zero again.
        DirectX::XMFLOAT3 push{ 0.0f, 0.0f, 0.0f };

        // what it is made of (null: it has no Collider, so it does not fall) and where that is, for who asks whether something touches it
        PhysicsShapePtr shape;
        DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
        DirectX::XMFLOAT4 rotation{ 0.0f, 0.0f, 0.0f, 1.0f };
        int layer = PhysicsLayers::kThings;                  // the one it is on, in the table of the game that runs

        void Clear()
        {
            velocity = turning = push = position = { 0.0f, 0.0f, 0.0f };
            rotation = { 0.0f, 0.0f, 0.0f, 1.0f };
            resting = false;
            shape = nullptr;
            layer = PhysicsLayers::kThings;
        }
    };

    // ------------------------------------------------------------------
    // Rigid body: the entity falls, is pushed and comes to rest while the game runs. It needs a Collider, on itself or under it: all the
    // Colliders under it are parts of the one body. Exact triangles cannot fall: their hull does, with hollows filled in.
    //
    // Something that a Mover or a Rotator moves goes where that says and does not fall.
    // ------------------------------------------------------------------
    struct RigidBodyComponent
    {
        using Runtime = RigidBodyRuntime;

        float mass = 0.0f;                                   // kg; 0: from its size, as if it were of light wood (300 kg a cubic metre)
        float gravity = 1.0f;                                // times the usual one; 0: it floats
        float damping = 0.05f;                               // how much of its speed it loses in a second, by itself
        float turnDamping = 0.05f;                           // the same for turning
        bool  lockX = false, lockY = false, lockZ = false;   // does not move along this axis of the world
        bool  lockTurnX = false, lockTurnY = false, lockTurnZ = false;    // does not turn about it
        bool  fast = false;                                  // never goes through a thin wall, however fast (costs more)

        bool SameSettings(const RigidBodyComponent& o) const
        {
            return mass == o.mass && gravity == o.gravity && damping == o.damping && turnDamping == o.turnDamping && fast == o.fast && lockX == o.lockX && lockY == o.lockY
                && lockZ == o.lockZ && lockTurnX == o.lockTurnX && lockTurnY == o.lockTurnY && lockTurnZ == o.lockTurnZ;
        }
    };
}
