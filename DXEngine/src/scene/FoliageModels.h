#pragma once
#include "TerrainFoliage.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    class Mesh;
    class Material;
    namespace RHI { class IGraphicsDevice; }

    // The rock, pine, bush and grass tuft the foliage brush scatters: made here from triangles, so a new project needs no asset.
    // Each stands with its foot at y = 0 (a little below, so it does not float on a slope). A kind is one or more parts, a part
    // being a mesh with one material (a pine is a trunk and its needles), and every part of an instance has the same matrix.
    struct FoliagePart
    {
        std::shared_ptr<Mesh> mesh;
        std::shared_ptr<Material> material;
    };

    struct FoliageModels
    {
        std::array<std::vector<FoliagePart>, kFoliageKinds> kinds;
        std::array<float, kFoliageKinds> radius{};      // of a sphere around the foot that holds the whole model, at scale 1
    };

    // 'device' may be null (tests): the meshes then have their triangles but nothing on a GPU.
    std::shared_ptr<const FoliageModels> CreateFoliageModels(const std::shared_ptr<RHI::IGraphicsDevice>& device);
}
