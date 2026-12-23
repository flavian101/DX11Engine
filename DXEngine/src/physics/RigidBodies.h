#pragma once
// ============================================================================
// RigidBodies: which entities fall, and what each is made of: the Colliders on it and under it, as one shape.
// ============================================================================
#include "physics/ColliderShapes.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Scene.h"
#include <vector>

namespace DXEngine
{
    namespace RigidBodies
    {
        // It has a Rigid body, and nothing else says where it is (a Mover or a Rotator on it, a character it hangs on; it is no terrain).
        bool Falls(Scene& scene, Entity entity);
        // What the Collider of 'entity' is a part of: itself or the nearest above it that falls. Invalid: it stands still or is moved.
        Entity Over(Scene& scene, Entity entity);
        // The entities whose Colliders make up 'body' (which falls).
        std::vector<Entity> PartsOf(Scene& scene, Entity body);

        // How to make its shape, its world matrices being current.
        struct Part { ColliderShapes::Plan plan; DirectX::XMFLOAT3 position; DirectX::XMFLOAT4 rotation; };       // from the body's place
        std::vector<Part> PlanFor(Scene& scene, Entity body, const std::vector<Entity>& parts, const ColliderShapes::Pose& pose);
        // From the shapes of its parts, in the same order.
        PhysicsShapePtr Together(const std::vector<Part>& parts, const PhysicsShapePtr* shapes);

        PhysicsWorld::Falls HowItFalls(const RigidBodyComponent& body);

        // Puts the entity where its body is, whatever hangs above it: 'own' is from RotationOf when the body stood at 'pose' last.
        DirectX::XMFLOAT4 RotationOf(Scene& scene, Entity entity, const DirectX::XMFLOAT4& body);
        void Place(Scene& scene, Entity entity, const DirectX::XMFLOAT4& own, const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT4& rotation);
    }
}
