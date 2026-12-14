#pragma once
#include "scene/foliage/TerrainFoliage.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    class Mesh;
    class Material;
    class ModelAsset;
    namespace RHI { class IGraphicsDevice; }

    // The rock, pine, bush and grass tuft the foliage brush scatters: made here from triangles, so a new project needs no asset.
    // Each stands with its foot at y = 0 (a little below, so it does not float on a slope). A kind is one or more parts, a part
    // being a mesh with one material (a pine is a trunk and its needles), and every part of an instance has the same matrix.
    struct FoliagePart
    {
        std::shared_ptr<Mesh> mesh;
        std::shared_ptr<Material> material;
        uint32_t submesh = 0;
        DirectX::XMFLOAT4X4 local{ 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 };    // the part within the model
        bool moved = false;              // 'local' is not the identity: the part needs matrices of its own
    };

    // One kind's model when it is not the built-in one.
    struct FoliageModel
    {
        std::vector<FoliagePart> parts;
        float radius = 0.0f;             // of a sphere around the foot that holds it, at scale 1
        float height = 0.0f;             // metres at scale 1, after 'fitted'
        float fitted = 1.0f;             // not 1: the file's units were far off for this kind (centimetres ...) and it was resized
    };

    struct FoliageModels
    {
        std::array<std::vector<FoliagePart>, kFoliageKinds> kinds;
        std::array<float, kFoliageKinds> radius{};      // of a sphere around the foot that holds the whole model, at scale 1
    };

    // An imported model standing on its foot, ready to be scattered as 'kind'. Null when it has nothing that can be: no meshes,
    // or only animated (skinned) ones.
    std::shared_ptr<const FoliageModel> FoliageModelFrom(const ModelAsset& asset, FoliageKind kind);

    // 'device' may be null (tests): the meshes then have their triangles but nothing on a GPU.
    std::shared_ptr<const FoliageModels> CreateFoliageModels(const std::shared_ptr<RHI::IGraphicsDevice>& device);
}
