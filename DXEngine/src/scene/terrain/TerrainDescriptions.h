#pragma once

namespace DXEngine
{
    class ComponentRegistry;

    // Registers the ground: Terrain (saved as its settings, built again when it is loaded), Cliffs.
    void DescribeTerrain(ComponentRegistry& registry);
}
