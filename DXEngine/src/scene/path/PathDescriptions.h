#pragma once

namespace DXEngine
{
    class ComponentRegistry;

    // Registers paths and what uses them: Path, Ground shape, Ground paint, Follow path.
    void DescribePaths(ComponentRegistry& registry);
}
