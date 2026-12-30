#pragma once

namespace DXEngine
{
    class ComponentRegistry;

    // The engine's own components, in the order they are saved and loaded.
    void RegisterBuiltinComponents(ComponentRegistry& registry);

    // ComponentRegistry::Get() has them from here on. Once, as the program starts, before a scene is made: the Application does it. A test that saves,
    // loads or copies entities without one calls it first.
    void UseBuiltinComponents();
}
