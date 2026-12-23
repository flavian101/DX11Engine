#pragma once
#include "scene/foliage/TerrainFoliage.h"
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace DXEngine
{
    class Mesh;
    class Material;
    class ModelAsset;
    namespace RHI { class IGraphicsDevice; }

    // The rock, pine, bush and grass tuft (FoliageTypes::kShapes) a Scatter's item draws when it has no model of its own: made here from
    // triangles, so a new project needs no asset. Each stands with its foot at y = 0 (a little below, so it does not float on a slope).
    // A model is one or more parts, a part being a mesh with one material (a pine is a trunk and its needles), and every part of an
    // instance has the same matrix.
    struct FoliagePart
    {
        std::shared_ptr<Mesh> mesh;
        std::shared_ptr<Material> material;
        uint32_t submesh = 0;
        DirectX::XMFLOAT4X4 local{ 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 };    // the part within the model
        bool moved = false;              // 'local' is not the identity: the part needs matrices of its own
        uint32_t slot = 0;               // which of the model's materials (FoliageModel::materials) 'material' is
    };

    // What one variant of a Scatter's item draws.
    struct FoliageModel
    {
        std::vector<FoliagePart> parts;
        float radius = 0.0f;             // of a sphere around the foot that holds it, at scale 1
        float height = 0.0f;             // metres at scale 1, after 'fitted'
        float fitted = 1.0f;             // not 1: the file's units were far off for its shape (centimetres ...) and it was resized
        // The asset's own space -> this model (its foot in the middle, resized, a rock sunk a little): where the asset itself has to be put to
        // look as the model does (one scattered thing made an object). The identity for a built-in shape.
        DirectX::XMFLOAT4X4 stand{ 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 };
        // Its distinct materials, in the order the parts first use them: what an item can override (ScatterVariant::materials).
        // Filled by IndexMaterials, which every maker of a model calls last.
        std::vector<std::shared_ptr<Material>> materials;
    };

    // Fills model.materials and each part's slot from the parts' materials.
    void IndexMaterials(FoliageModel& model);

    // The built-in models, by shape name ("rock" ...).
    struct FoliageModels
    {
        std::map<std::string, std::shared_ptr<const FoliageModel>, std::less<>> shapes;
        const FoliageModel* Shape(std::string_view shape) const;      // a bush for a name that is not a shape
    };

    // An imported model standing on its foot, ready to be scattered in place of 'shape' (a model far off that shape's size is brought
    // to it). Null when it has nothing that can be: no meshes, or only animated (skinned) ones.
    std::shared_ptr<const FoliageModel> FoliageModelFrom(const ModelAsset& asset, std::string_view shape);

    // 'device' may be null (tests): the meshes then have their triangles but nothing on a GPU.
    std::shared_ptr<const FoliageModels> CreateFoliageModels(const std::shared_ptr<RHI::IGraphicsDevice>& device);
}
