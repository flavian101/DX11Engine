#pragma once
// ============================================================================
// TerrainLayerArrays: a terrain's texture layers as the Terrain shader reads them. Two texture ARRAYS, one slice per layer, every slice the
// same size, so the shader picks a layer by number instead of needing a texture slot per image (a material has 32 slots; 8 layers of five
// maps each would need 40). It is the way large engines pack terrain layers:
//
//   color    (TextureSlot::TerrainLayerColor)    RGB the layer's colour image (sRGB), A its height map (alpha is never converted)
//   surface  (TextureSlot::TerrainLayerSurface)  RG the normal map's x and y (z is rebuilt in the shader), B the roughness map, A the occlusion
//
// A map a layer does not have is filled with the neutral value (flat normal, roughness 1 and occlusion 1, which the layer's roughness then
// scales, and height one half), so the shader never has to ask; the masks say which layers have which images only so it can skip work.
// The slices are made on the CPU from the images' FILES (a layer image is loaded from a file, and its texture is named after it), decoded
// side by side on the job system, brought to one size and mipped. Terrains whose layers name the same files share one set (a stitched world).
//
// WorldSystems calls Update every frame: it only compares a key until a layer's images change.
// ============================================================================
#include "resources/texture/ImageDecode.h"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Scene;
    class Material;
    struct TerrainLayer;
    struct TerrainComponent;
    struct TerrainRuntime;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    struct TerrainLayerArraySet
    {
        std::shared_ptr<RHI::ITexture> color;
        std::shared_ptr<RHI::ITexture> surface;
        uint32_t slices = 0;               // = the layer count (of every biome the terrain draws: TerrainLayerArrays::AllLayers)
        uint32_t size = 0;                 // pixels across one slice
        uint32_t colorMask = 0;            // bit i: layer i has a colour image (else the shader shows its flat colour)
        uint32_t surfaceMask = 0;          // bit i: layer i has a normal, roughness or occlusion map
        uint32_t heightMask = 0;           // bit i: layer i has a height map
        std::vector<std::string> problems; // images that could not be read (they count as missing)

        bool Lost() const;                 // the graphics card was reset: made once more (TerrainLayerArrays::Get)
    };

    namespace TerrainLayerArrays
    {
        constexpr uint32_t kDefaultSize = 1024;      // pixels across a slice at most: smaller when no layer image is that big
        constexpr uint32_t kMaxSlices = 32;          // 8 layers of each of the 4 biomes a terrain can draw (TerrainBlend)

        // Where a biome's layers lie in the arrays: slices first .. first + count - 1 are its layers 0 .. count - 1. Count 0: it has no
        // image at all, so it has no slices and the shader shows its layers' flat colours (an image-less biome costs no memory).
        struct SliceRange { uint32_t first = 0, count = 0; };
        // Per biome of the terrain: [0] its own layers, [s] blends[s - 1] (TerrainComponent::blends).
        std::array<SliceRange, 4> Ranges(const TerrainComponent& terrain);
        // What the terrain's arrays are made from: the layers of every biome that has slices, in the order of Ranges.
        std::vector<TerrainLayer> AllLayers(const TerrainComponent& terrain);

        // Reads an image file (a texture's name: the path it was loaded from) into RGBA8 pixels. The engine's is ImageDecode::DecodeFile.
        using Reader = std::function<ImageDecode::Image(const std::string& path, TextureColorSpace colorSpace)>;

        // The pixels of both arrays: every level of every slice back to back, slice after slice (what a texture's initial data takes).
        struct Slices
        {
            uint32_t size = 0, mips = 0, count = 0;
            std::vector<uint8_t> color, surface;
            uint32_t colorMask = 0, surfaceMask = 0, heightMask = 0;
            std::vector<std::string> problems;
        };
        // No layer with an image: an empty result (count 0) - the shader then shows every layer's flat colour.
        Slices Prepare(const std::vector<TerrainLayer>& layers, uint32_t maxSize, const Reader& read);

        // Prepare, kept: the finished pixels lie in the texture cache's folder, named by the images (name, size, time of change), so they are
        // decoded and shrunk once and only read afterwards. Without that folder, or when an image is missing: made every time.
        Slices PrepareKept(const std::vector<TerrainLayer>& layers, uint32_t maxSize);

        // What the arrays are made from: each layer's image names, and the size. Equal keys share one set.
        std::string KeyOf(const std::vector<TerrainLayer>& layers, uint32_t maxSize);

        // The set for these layers: one a terrain already uses, else made now. Null when no layer has an image, or there is no device.
        std::shared_ptr<const TerrainLayerArraySet> Get(const std::vector<TerrainLayer>& layers, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                                                        uint32_t maxSize = kDefaultSize);

        // Makes the terrain's set current (when its layers' images changed) and puts it, the height blending and the masks into the material.
        void Bind(const TerrainComponent& terrain, TerrainRuntime& now, Material& material, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Bind for every terrain of the scene that draws texture layers (the Terrain shading model).
        void Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
    }
}
