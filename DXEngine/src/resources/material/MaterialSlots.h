#pragma once
#include "resources/texture/TextureColorSpace.h"
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // THE texture slot table: the ONE place that says what a material texture slot is.
    //
    // A slot used to be written down five times (the TextureSlot enum, the ShaderFeature bit, a switch in
    // Material::SetTexture, the feature -> #define chain in ShaderCache, the `register(tN)` line in common.hlsli).
    // Every time one of them drifted, a shader sampled a texture that was never bound (patches 0022 and 0046).
    // Now there is a row per slot and everything else is DERIVED from it:
    //
    //   Material::SetTexture      -> the texture bit mask (bit i = a texture sits in slot i)
    //   ShaderCache               -> "#define HAS_..." lines from that mask      (GenerateTextureDefines)
    //   ShaderCache               -> the `Texture2D x : register(tN)` lines      (GenerateHlslDeclarations)
    //   MeshDrawer                -> binds texture i to its register               (MaterialSlots::Register)
    //   ImageLoader / importers   -> sRGB or linear                               (SlotInfo::colorSpace)
    //
    // To add a slot: add the enumerator (before Count) and ONE row in MaterialSlots.cpp. Nothing else. The tests fail
    // if a row is missing, out of order, or two rows share a name, define or register.
    //
    // Pure logic (no GPU, no engine types): everything here is unit-tested.
    // ==================================================================

    // The value IS the HLSL register number (t0, t1, ...) the texture is bound to, for the first 32 (MaterialSlots::Register for the rest).
    enum class TextureSlot : uint32_t
    {
        // ---- surface ----
        Diffuse = 0,            // base colour / albedo
        Normal = 1,             // tangent-space normal
        Specular = 2,           // packed data: ambient occlusion, roughness and metallic in one image, usually R, G, B (PackedLayout); used when no dedicated maps
        Emissive = 3,

        // ---- PBR parameters ----
        Roughness = 4,
        Metallic = 5,
        AmbientOcclusion = 6,
        Height = 7,             // parallax mapping

        // ---- extras ----
        Opacity = 8,
        DetailDiffuse = 9,
        DetailNormal = 10,

        // ---- the sky's own cube ----
        Environment = 11,       // cube map: the picture a sky dome draws (a sky made of six LDR faces). NOT lighting: the lighting
                                // of the scene (diffuse SH, prefiltered reflections, the BRDF table) is one engine-wide environment,
                                // t37..t39 + b8 (EnvironmentMap), so a material has no Irradiance / BRDF_LUT slot any more.

        // ---- terrain layers (the Terrain shading model; see TerrainSplatGpu.h) ----
        TerrainSplat0 = 12,     // RGBA8: the weights of texture layers 0..3 at every ground sample (made by the editor, never saved as a file)
        TerrainSplat1 = 13,     // RGBA8: layers 4..7
        TerrainAlbedo0 = 14,    // layer i's colour: TerrainAlbedo0 + i (8 layers)
        TerrainAlbedo1, TerrainAlbedo2, TerrainAlbedo3, TerrainAlbedo4, TerrainAlbedo5, TerrainAlbedo6, TerrainAlbedo7,
        TerrainNormal0 = 22,    // layer i's tangent-space normal map: TerrainNormal0 + i
        TerrainNormal1, TerrainNormal2, TerrainNormal3, TerrainNormal4, TerrainNormal5, TerrainNormal6, TerrainNormal7,
        // ---- the terrain layers as the shader reads them: two texture ARRAYS, one slice per layer (TerrainLayerArrays, made from the layers'
        // images; never saved). The per-layer slots above are no longer bound: they name a layer image's colour space, and older scene
        // files that kept layer images in the material.
        TerrainLayerColor = 30,     // RGB the layer's colour (sRGB), A its height map (linear: alpha is never converted)
        TerrainLayerSurface = 31,   // RG its normal map's x and y, B its roughness map, A its ambient occlusion (all linear)

        // ---- from here on the register is not the slot's number (MaterialSlots::Register): t32 up to there belong to the engine ----
        Transmission = 32,      // glass: R = how much of it light goes through (multiplies MaterialProperties::transmission)

        // ---- the pictures of a material's graph (resources/material/graph): the graph says what each is for ----
        GraphColor0 = 33,       // colours
        GraphColor1, GraphColor2, GraphColor3,
        GraphData0 = 37,        // numbers: masks, noises, heights
        GraphData1, GraphData2, GraphData3,

        Count                   // number of slots; not a slot. (Shadow = 14, Irradiance = 12 and BRDF_LUT = 13 are gone: engine-wide resources.)
    };

    constexpr uint32_t kTextureSlotCount = static_cast<uint32_t>(TextureSlot::Count);

    // Registers t0..t31 belong to the material textures; the engine's own resources (lights, clusters, shadows)
    // start above (SRV_Lights in ConstantBufferTypes.h). The slots after the first 32 have t96 and up: far above the engine's.
    constexpr uint32_t kMaterialRegisterLimit = 32;
    constexpr uint32_t kMaterialRegisterMore = 96;
    static_assert(kTextureSlotCount <= kMaterialRegisterLimit + 32, "more texture slots than material registers (t0..t31, t96..t127)");

    // How the texel values are meant to be read.
    //   SRGB   : colours (albedo, emissive). Stored gamma-encoded; the GPU converts to linear when sampling.
    //   Linear : data (normals, roughness, AO, ...). The numbers ARE the values; converting them would corrupt them.

    struct SlotInfo
    {
        TextureSlot       slot;
        const char*       name;          // "Diffuse"    (logs, editors)
        const char*       hlslType;      // "Texture2D" | "TextureCube"
        const char*       hlslName;      // "diffuseTexture"   (the variable the sampling helpers in common.hlsli use)
        const char*       define;        // "HAS_DIFFUSE_TEXTURE": set when a texture is bound in this slot
        TextureColorSpace colorSpace;
        bool              isCube;
        bool              saved = true;  // false: the engine makes this texture itself (a terrain's paint weights); a scene file does not name it
    };

    // The terrain layer slots, by layer number (0..7).
    constexpr uint32_t kTerrainLayers = 8;
    constexpr TextureSlot TerrainAlbedoSlot(uint32_t layer) { return static_cast<TextureSlot>(static_cast<uint32_t>(TextureSlot::TerrainAlbedo0) + layer); }
    constexpr TextureSlot TerrainNormalSlot(uint32_t layer) { return static_cast<TextureSlot>(static_cast<uint32_t>(TextureSlot::TerrainNormal0) + layer); }
    // The pictures of a material graph: GraphNode::picture of its kind.
    constexpr TextureSlot GraphPictureSlot(int place, bool data) { return static_cast<TextureSlot>(static_cast<uint32_t>(data ? TextureSlot::GraphData0 : TextureSlot::GraphColor0) + static_cast<uint32_t>(place)); }

    namespace MaterialSlots
    {
        const std::vector<SlotInfo>& All();                    // row i describes slot i (the tests check it)
        const SlotInfo&              Info(TextureSlot slot);   // slot must be < Count
        bool                         IsValid(TextureSlot slot);
        const char*                  Name(TextureSlot slot);   // "?" for an invalid slot
        constexpr uint32_t           Register(uint32_t slot) { return slot < kMaterialRegisterLimit ? slot : kMaterialRegisterMore + slot - kMaterialRegisterLimit; }

        // ---- the texture mask: bit i set = a texture is bound in slot i ----
        constexpr uint64_t MaskBit(TextureSlot slot) { return uint64_t{ 1 } << static_cast<uint32_t>(slot); }
        constexpr bool     Has(uint64_t mask, TextureSlot slot) { return (mask & MaskBit(slot)) != 0; }

        // "#define HAS_DIFFUSE_TEXTURE 1\n" for every set bit, in slot order, plus the two DERIVED switches:
        //   HAS_DETAIL_TEXTURES      when a detail diffuse or detail normal map is bound
        //   ENABLE_PARALLAX_MAPPING  when a height map is bound
        // Bits at or above Count are ignored. mask 0 -> "".
        std::string GenerateTextureDefines(uint64_t mask);

        // One line per slot, e.g. "Texture2D diffuseTexture : register(t0);". Prepended to every shader, so common.hlsli
        // no longer declares textures by hand and a register can never disagree with the C++ side.
        std::string GenerateHlslDeclarations();

        // Names of the set bits, "Diffuse+Normal" (stats, logs). mask 0 -> "none".
        std::string MaskToString(uint64_t mask);
    }
}
