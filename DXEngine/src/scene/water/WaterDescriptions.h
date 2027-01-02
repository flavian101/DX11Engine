#pragma once

namespace DXEngine
{
    class ComponentRegistry;

    // Registers what water is made of: Water (its look), its shape (River, Lake, Sea), Water ripples, Water waves, Water disturber.
    void DescribeWater(ComponentRegistry& registry);
}
