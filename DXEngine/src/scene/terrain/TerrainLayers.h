#pragma once
#include "scene/terrain/TerrainRules.h"
#include <DirectXMath.h>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace DXEngine
{
    class Material;
    namespace RHI { class ITexture; }

    // ==================================================================
    // A terrain's TEXTURE LAYERS, as data on the terrain (TerrainComponent::layers): what each layer is called, its flat colour (what it
    // shows with no image, so a terrain can be painted the moment it is made), how many metres one repeat of its images covers, the images,
    // and the rule that lets the ground ask for it (rock on cliffs, snow up high).
    //
    // The terrain's Terrain-model material is DERIVED from them (SyncMaterial): the shader's layer colours, tile sizes and layer textures are
    // written there and nowhere else. Layer 0 is the ground everywhere (its rule is never read); a terrain has 1 to kMaxLayers of them, and
    // an empty list means "no texture layers" (an ordinary material). Paint weights (Splatmap) refer to layers by their index.
    // ==================================================================
    struct TerrainLayer
    {
        std::string name;
        DirectX::XMFLOAT3 color{ 0.5f, 0.5f, 0.5f };      // LINEAR (the shader's numbers)
        float tile = 4.0f;                               // metres of ground per repeat of its images
        std::shared_ptr<RHI::ITexture> albedo;           // sRGB colour image (null = the flat colour)
        std::shared_ptr<RHI::ITexture> normal;           // tangent-space normal map (null = flat)
        // The layer as a whole SURFACE, the way scanned ground materials come (Poly Haven, Quixel ...): grey maps, all optional.
        std::shared_ptr<RHI::ITexture> roughnessMap;     // multiplied by 'roughness' (null = 'roughness' everywhere)
        std::shared_ptr<RHI::ITexture> occlusionMap;     // ambient occlusion: the cracks between stones (null = none)
        std::shared_ptr<RHI::ITexture> heightMap;        // what stands out (white) and what lies low: decides where layers give way to each other
        static constexpr float kUsualRoughness = 0.9f;   // (a new material starts with it too, DefaultTerrainColor: both show the same ground)
        float roughness = kUsualRoughness;               // 0 = a mirror, 1 = fully rough
        // Metres between the height map's black and its white when the ground is DISPLACED by it (0 = not displaced: the height map only
        // decides where layers give way). Mid-grey stays where the ground is, so the ground's own height (picking, foliage, water) is its
        // average. Only with a height map; the GPU terrain adds vertices finer than the samples up close for it (TerrainGpu).
        float displacement = 0.0f;
        TerrainLayerRule rule;
        // The files of images that could not be loaded, by the image's key in the scene file ("albedo", "normal", "roughnessMap", "occlusion",
        // "height"): saving writes them again. An image that is set counts, not what is here.
        std::map<std::string, std::string> missing;

        bool operator==(const TerrainLayer& o) const
        {
            return name == o.name && color.x == o.color.x && color.y == o.color.y && color.z == o.color.z && tile == o.tile
                && albedo == o.albedo && normal == o.normal && roughnessMap == o.roughnessMap && occlusionMap == o.occlusionMap
                && heightMap == o.heightMap && roughness == o.roughness && displacement == o.displacement && rule == o.rule && missing == o.missing;
        }
        bool operator!=(const TerrainLayer& o) const { return !(*this == o); }
    };

    namespace TerrainLayers
    {
        constexpr uint32_t kMaxLayers = 8;               // the shader's (kTerrainLayers)
        constexpr float kMinTile = 0.1f;
        constexpr float kMaxDisplacement = 4.0f;         // metres

        // What a layer looks like before anybody chose: layer 0 is grass, 1 dirt, 2 rock ...
        struct LayerDefault
        {
            const char* name;
            float r, g, b;          // LINEAR; two decimals, so the shader text can be compared with them
        };
        inline const LayerDefault& Default(uint32_t layer)
        {
            static const LayerDefault kDefaults[kMaxLayers] = {
                { "Grass",     0.12f, 0.25f, 0.07f },
                { "Dirt",      0.30f, 0.20f, 0.10f },
                { "Rock",      0.30f, 0.30f, 0.30f },
                { "Sand",      0.55f, 0.45f, 0.28f },
                { "Snow",      0.80f, 0.82f, 0.85f },
                { "Mud",       0.10f, 0.10f, 0.08f },
                { "Dry grass", 0.35f, 0.30f, 0.12f },
                { "Clay",      0.45f, 0.15f, 0.10f },
            };
            return kDefaults[layer < kMaxLayers ? layer : kMaxLayers - 1];
        }

        // The layer at 'index' as the engine starts it: its default name and colour, 4 m tiles, no images, no rule.
        TerrainLayer MakeDefault(uint32_t index);

        // Adds default layers until there are 'count' (at most kMaxLayers). True when it added any.
        bool Grow(std::vector<TerrainLayer>& layers, uint32_t count);

        // The rules as the rule functions take them (TerrainRules::Fill): one per layer index, off past the last layer.
        TerrainLayerRules RulesOf(const std::vector<TerrainLayer>& layers);
        // Puts 'rules' on the layers, adding default layers where a rule that is on needs one.
        void SetRules(std::vector<TerrainLayer>& layers, const TerrainLayerRules& rules);
        // True when a rule that is read (layers 1 and up) is on.
        bool AnyRule(const std::vector<TerrainLayer>& layers);

        // Brings every value inside its limits (finite colour, tile size of kMinTile or more, displacement 0 to kMaxDisplacement, the rule's
        // own limits, at most kMaxLayers).
        void Sanitize(std::vector<TerrainLayer>& layers);

        // Writes the layers into a Terrain-model material: colours, roughness and tile sizes; past the last layer, the defaults. The layers'
        // images are not bound here: they reach the shader as the layer arrays (TerrainLayerArrays::Bind, every frame from WorldSystems).
        // Nothing else of the material is touched (the paint weight images belong to the terrain's data).
        void SyncMaterial(const std::vector<TerrainLayer>& layers, Material& material);

        // The layers an older scene described through its Terrain material, its rules and its biome preset's names (before layers were
        // data): every layer up to the last that has an image, a rule, a colour or a tile size that is not the default; at least one, and a
        // preset's five.
        std::vector<TerrainLayer> FromMaterial(const Material& material, const TerrainLayerRules& rules, std::string_view biome);
    }
}
