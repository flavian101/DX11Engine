#include "MaterialSlots.h"
#include <cstring>

namespace DXEngine
{
    namespace MaterialSlots
    {
        namespace
        {
            // ----------------------------------------------------------------------------------------------
            // THE TABLE. One row per TextureSlot, in slot order (row i == slot i, register t<i>).
            // (A function-local static: safe to call from any other static initialiser.)
            // ----------------------------------------------------------------------------------------------
            const std::vector<SlotInfo>& Table()
            {
                static const std::vector<SlotInfo> kTable = {
                //  slot                          name                hlsl type      hlsl name              define                      colour space                 cube
                { TextureSlot::Diffuse,          "Diffuse",          "Texture2D",   "diffuseTexture",       "HAS_DIFFUSE_TEXTURE",      TextureColorSpace::SRGB,     false },
                { TextureSlot::Normal,           "Normal",           "Texture2D",   "normalTexture",        "HAS_NORMAL_MAP",           TextureColorSpace::Linear,   false },
                { TextureSlot::Specular,         "Specular",         "Texture2D",   "specularTexture",      "HAS_SPECULAR_MAP",         TextureColorSpace::Linear,   false },
                { TextureSlot::Emissive,         "Emissive",         "Texture2D",   "emissiveTexture",      "HAS_EMISSIVE_MAP",         TextureColorSpace::SRGB,     false },
                { TextureSlot::Roughness,        "Roughness",        "Texture2D",   "roughnessTexture",     "HAS_ROUGHNESS_MAP",        TextureColorSpace::Linear,   false },
                { TextureSlot::Metallic,         "Metallic",         "Texture2D",   "metallicTexture",      "HAS_METALLIC_MAP",         TextureColorSpace::Linear,   false },
                { TextureSlot::AmbientOcclusion, "AmbientOcclusion", "Texture2D",   "aoTexture",            "HAS_AO_MAP",               TextureColorSpace::Linear,   false },
                { TextureSlot::Height,           "Height",           "Texture2D",   "heightTexture",        "HAS_HEIGHT_MAP",           TextureColorSpace::Linear,   false },
                { TextureSlot::Opacity,          "Opacity",          "Texture2D",   "opacityTexture",       "HAS_OPACITY_MAP",          TextureColorSpace::Linear,   false },
                { TextureSlot::DetailDiffuse,    "DetailDiffuse",    "Texture2D",   "detailDiffuseTexture", "HAS_DETAIL_DIFFUSE_MAP",   TextureColorSpace::SRGB,     false },
                { TextureSlot::DetailNormal,     "DetailNormal",     "Texture2D",   "detailNormalTexture",  "HAS_DETAIL_NORMAL_MAP",    TextureColorSpace::Linear,   false },
                { TextureSlot::Environment,      "Environment",      "TextureCube", "environmentTexture",   "HAS_ENVIRONMENT_MAP",      TextureColorSpace::SRGB,     true  },
                { TextureSlot::TerrainSplat0,    "TerrainSplat0",    "Texture2D",   "terrainSplat0",        "HAS_TERRAIN_SPLAT_0",      TextureColorSpace::Linear,   false, false },
                { TextureSlot::TerrainSplat1,    "TerrainSplat1",    "Texture2D",   "terrainSplat1",        "HAS_TERRAIN_SPLAT_1",      TextureColorSpace::Linear,   false, false },
                { TextureSlot::TerrainAlbedo0,   "TerrainAlbedo0",   "Texture2D",   "terrainAlbedo0",       "HAS_TERRAIN_ALBEDO_0",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainAlbedo1,   "TerrainAlbedo1",   "Texture2D",   "terrainAlbedo1",       "HAS_TERRAIN_ALBEDO_1",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainAlbedo2,   "TerrainAlbedo2",   "Texture2D",   "terrainAlbedo2",       "HAS_TERRAIN_ALBEDO_2",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainAlbedo3,   "TerrainAlbedo3",   "Texture2D",   "terrainAlbedo3",       "HAS_TERRAIN_ALBEDO_3",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainAlbedo4,   "TerrainAlbedo4",   "Texture2D",   "terrainAlbedo4",       "HAS_TERRAIN_ALBEDO_4",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainAlbedo5,   "TerrainAlbedo5",   "Texture2D",   "terrainAlbedo5",       "HAS_TERRAIN_ALBEDO_5",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainAlbedo6,   "TerrainAlbedo6",   "Texture2D",   "terrainAlbedo6",       "HAS_TERRAIN_ALBEDO_6",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainAlbedo7,   "TerrainAlbedo7",   "Texture2D",   "terrainAlbedo7",       "HAS_TERRAIN_ALBEDO_7",     TextureColorSpace::SRGB,     false },
                { TextureSlot::TerrainNormal0,   "TerrainNormal0",   "Texture2D",   "terrainNormal0",       "HAS_TERRAIN_NORMAL_0",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainNormal1,   "TerrainNormal1",   "Texture2D",   "terrainNormal1",       "HAS_TERRAIN_NORMAL_1",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainNormal2,   "TerrainNormal2",   "Texture2D",   "terrainNormal2",       "HAS_TERRAIN_NORMAL_2",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainNormal3,   "TerrainNormal3",   "Texture2D",   "terrainNormal3",       "HAS_TERRAIN_NORMAL_3",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainNormal4,   "TerrainNormal4",   "Texture2D",   "terrainNormal4",       "HAS_TERRAIN_NORMAL_4",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainNormal5,   "TerrainNormal5",   "Texture2D",   "terrainNormal5",       "HAS_TERRAIN_NORMAL_5",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainNormal6,   "TerrainNormal6",   "Texture2D",   "terrainNormal6",       "HAS_TERRAIN_NORMAL_6",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainNormal7,   "TerrainNormal7",   "Texture2D",   "terrainNormal7",       "HAS_TERRAIN_NORMAL_7",     TextureColorSpace::Linear,   false },
                { TextureSlot::TerrainLayerColor,   "TerrainLayerColor",   "Texture2DArray", "terrainLayerColor",   "HAS_TERRAIN_LAYER_ARRAYS", TextureColorSpace::SRGB,   false, false },
                { TextureSlot::TerrainLayerSurface, "TerrainLayerSurface", "Texture2DArray", "terrainLayerSurface", "HAS_TERRAIN_LAYER_SURFACE", TextureColorSpace::Linear, false, false },
                { TextureSlot::Transmission,        "Transmission",        "Texture2D",      "transmissionTexture", "HAS_TRANSMISSION_MAP",     TextureColorSpace::Linear, false },
                { TextureSlot::GraphColor0,         "GraphColor0",         "Texture2D",      "graphColor0",         "HAS_GRAPH_COLOR_0",        TextureColorSpace::SRGB,   false },
                { TextureSlot::GraphColor1,         "GraphColor1",         "Texture2D",      "graphColor1",         "HAS_GRAPH_COLOR_1",        TextureColorSpace::SRGB,   false },
                { TextureSlot::GraphColor2,         "GraphColor2",         "Texture2D",      "graphColor2",         "HAS_GRAPH_COLOR_2",        TextureColorSpace::SRGB,   false },
                { TextureSlot::GraphColor3,         "GraphColor3",         "Texture2D",      "graphColor3",         "HAS_GRAPH_COLOR_3",        TextureColorSpace::SRGB,   false },
                { TextureSlot::GraphData0,         "GraphData0",         "Texture2D",      "graphData0",         "HAS_GRAPH_DATA_0",        TextureColorSpace::Linear, false },
                { TextureSlot::GraphData1,         "GraphData1",         "Texture2D",      "graphData1",         "HAS_GRAPH_DATA_1",        TextureColorSpace::Linear, false },
                { TextureSlot::GraphData2,         "GraphData2",         "Texture2D",      "graphData2",         "HAS_GRAPH_DATA_2",        TextureColorSpace::Linear, false },
                { TextureSlot::GraphData3,         "GraphData3",         "Texture2D",      "graphData3",         "HAS_GRAPH_DATA_3",        TextureColorSpace::Linear, false },
                };
                return kTable;
            }
            static_assert(static_cast<uint32_t>(TextureSlot::GraphData3) + 1 == kTextureSlotCount, "the last row must be the last slot");
        }

        const std::vector<SlotInfo>& All() { return Table(); }

        bool IsValid(TextureSlot slot) { return static_cast<uint32_t>(slot) < kTextureSlotCount; }

        const SlotInfo& Info(TextureSlot slot)
        {
            return Table()[IsValid(slot) ? static_cast<size_t>(slot) : 0];   // an invalid slot is a bug; do not read out of bounds
        }

        const char* Name(TextureSlot slot) { return IsValid(slot) ? Info(slot).name : "?"; }

        std::string GenerateTextureDefines(uint64_t mask)
        {
            std::string out;
            for (const SlotInfo& info : Table())
                if (Has(mask, info.slot))
                {
                    out += "#define ";
                    out += info.define;
                    out += " 1\n";
                }

            // derived switches (not slots, but fully decided by which slots are bound)
            if (Has(mask, TextureSlot::DetailDiffuse) || Has(mask, TextureSlot::DetailNormal))
                out += "#define HAS_DETAIL_TEXTURES 1\n";
            if (Has(mask, TextureSlot::Height))
                out += "#define ENABLE_PARALLAX_MAPPING 1\n";
            return out;
        }

        std::string GenerateHlslDeclarations()
        {
            std::string out;
            for (const SlotInfo& info : Table())
            {
                out += info.hlslType;
                out += ' ';
                out += info.hlslName;
                out += " : register(t";
                out += std::to_string(Register(static_cast<uint32_t>(info.slot)));
                out += ");   // TextureSlot::";
                out += info.name;
                out += '\n';
            }
            return out;
        }

        std::string MaskToString(uint64_t mask)
        {
            std::string out;
            for (const SlotInfo& info : Table())
                if (Has(mask, info.slot))
                {
                    if (!out.empty()) out += '+';
                    out += info.name;
                }
            return out.empty() ? "none" : out;
        }
    }
}
