#pragma once
// Jolt, for the .cpp files of this folder ONLY: its headers, the start-up it needs once, and the conversions.
#include <Jolt/Jolt.h>
#include <Jolt/Core/JobSystem.h>
#include <Jolt/Core/Reference.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <DirectXMath.h>
#include "physics/PhysicsLayers.h"
#include "physics/PhysicsShape.h"

namespace DXEngine
{
    class PhysicsShape
    {
    public:
        explicit PhysicsShape(const JPH::Shape* s) : shape(s) {}
        JPH::RefConst<JPH::Shape> shape;
    };

    // Allocator, factory and types, made the first time (any thread). Everything that touches Jolt calls it first.
    void StartJolt();
    // The engine's workers, for a step of many bodies (PhysicsJobs.cpp).
    JPH::JobSystem& JoltJobs();

    // Jolt's layers are ours twice: for what never moved, and for what does (two things that never move are not looked at)
    // and once more for the characters on them, which only searches meet: what falls passes through, as it always did
    constexpr JPH::uint kWalkers = 2 * PhysicsLayers::kMost, kLayers = 3 * PhysicsLayers::kMost;
    constexpr JPH::ObjectLayer Still(int layer)  { return static_cast<JPH::ObjectLayer>(2 * layer); }
    constexpr JPH::ObjectLayer Moving(int layer) { return static_cast<JPH::ObjectLayer>(2 * layer + 1); }
    constexpr JPH::ObjectLayer Walking(int layer) { return static_cast<JPH::ObjectLayer>(kWalkers + layer); }
    constexpr int OurLayer(JPH::ObjectLayer layer) { return static_cast<int>(layer < kWalkers ? layer / 2 : layer - kWalkers); }

    inline JPH::Vec3 ToJolt(const DirectX::XMFLOAT3& v) { return JPH::Vec3(v.x, v.y, v.z); }
    inline JPH::Quat ToJolt(const DirectX::XMFLOAT4& q) { return JPH::Quat(q.x, q.y, q.z, q.w).Normalized(); }
    inline DirectX::XMFLOAT3 FromJolt(JPH::Vec3Arg v) { return { v.GetX(), v.GetY(), v.GetZ() }; }
    inline DirectX::XMFLOAT4 FromJolt(JPH::QuatArg q) { return { q.GetX(), q.GetY(), q.GetZ(), q.GetW() }; }
}
