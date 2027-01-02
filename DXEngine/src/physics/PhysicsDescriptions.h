#pragma once

namespace DXEngine
{
    class ComponentRegistry;

    // Register what the physics moves, holds up and notices, the settings of each described (scene/ComponentFields.h). One by one: others stand between
    // them in a scene file (game/BuiltinComponents.cpp).
    void DescribeCharacter(ComponentRegistry& registry);
    void DescribeCollider(ComponentRegistry& registry);
    void DescribeRigidBody(ComponentRegistry& registry);
    void DescribeTrigger(ComponentRegistry& registry);
}
