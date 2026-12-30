#pragma once

namespace DXEngine
{
    class ComponentRegistry;

    // Registers what a game shows over its picture, the settings of each described (scene/ComponentFields.h): Screen rect, text, image, button, menu.
    void DescribeScreen(ComponentRegistry& registry);
}
