#pragma once
#include "scene/ColliderComponent.h"
#include <entt/entt.hpp>
#include <string>
#include <vector>

namespace DXEngine
{
    // Who is in a Trigger, as of the last frame of the game (physics/Triggers.h). Never saved; a copy starts empty.
    // An entity in 'left' may be gone from the scene by now: that is one way to leave.
    struct TriggerRuntime
    {
        std::vector<entt::entity> inside;                // everybody who is in it now
        std::vector<entt::entity> entered;               // who was not in it a frame ago
        std::vector<entt::entity> left;                  // who was. Somebody quick enough to be through in one frame is in both
    };

    // ------------------------------------------------------------------
    // Trigger: an area that is not solid and notices the characters, the things that fall (Rigid bodies), or both, that enter and leave it while the game runs. A Mover can wait for one
    // (a door that opens when somebody comes near); a game's own systems read its runtime:
    //
    //     for (auto [id, trigger] : scene.Registry().view<TriggerComponent>().each())
    //         for (const entt::entity who : RuntimeOf<TriggerComponent>(scene.Registry(), id).entered) ...
    //
    // Whoever has a Trigger on itself or under it (an area it carries along) is not noticed by that one.
    // ------------------------------------------------------------------
    struct TriggerComponent
    {
        using Runtime = TriggerRuntime;

        ColliderShape shape = ColliderShape::Box;        // Box, Sphere or Capsule
        // in the entity's own space, as a Collider's are
        DirectX::XMFLOAT3 offset{ 0.0f, 1.0f, 0.0f };    // the middle: it stands on the entity
        DirectX::XMFLOAT3 size{ 2.0f, 2.0f, 2.0f };
        float radius = 1.0f;
        float height = 2.0f;

        bool characters = true;                          // whom it notices
        bool things = false;                             // what falls and is pushed: a plate that a crate holds down
        std::vector<std::string> only;                   // of those, only who is on one of these layers (their ids, physics/PhysicsLayers.h); none: all

        // Its shape as a Collider's, for everything that draws, drags or makes one.
        ColliderComponent AsCollider() const
        {
            ColliderComponent c;
            c.shape = shape; c.offset = offset; c.size = size; c.radius = radius; c.height = height;
            return c;
        }
        void TakeShape(const ColliderComponent& c)
        {
            shape = c.shape == ColliderShape::Sphere || c.shape == ColliderShape::Capsule ? c.shape : ColliderShape::Box;
            offset = c.offset; size = c.size; radius = c.radius; height = c.height;
        }
    };
}
