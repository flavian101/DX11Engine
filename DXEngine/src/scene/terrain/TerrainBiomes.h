#pragma once
#include "scene/terrain/TerrainLayers.h"
#include <array>
#include <cstdint>
#include <string_view>

namespace DXEngine
{
    // ==================================================================
    // Biome presets: a named set of texture layers (name, flat colour, tile size, image files where the project has them) and the layer
    // rules that go with them. TerrainEditing::ApplyBiome puts one on a terrain; everything it puts there is edited like anything else.
    //
    // Every preset gives its layers the SAME ROLES in the same order, so ground painted by hand still means the same after another preset:
    //   layer 1  the ground everywhere          layer 3  cliffs            layer 5  high ground
    //   layer 2  patches and paths (no rule:    layer 4  low ground
    //            painted by hand)
    //
    // Heights in a preset are SHARES of the ground's height range (a ground has no fixed metres), slopes are degrees. Plain numbers, no GPU.
    // ==================================================================
    struct TerrainBiomeLayer
    {
        const char* name;
        float r, g, b;                       // the flat colour, LINEAR
        float tile;                          // metres of ground per repeat of its texture
        const char* albedo = nullptr;        // stored names (AssetNames): the engine's own content, "engine:content/terrain/..."; null (or a missing file) = the flat colour
        const char* normal = nullptr;

        // ---- where the ground itself asks for this layer (never read for the first layer)
        bool  rule = false;
        float minSlope = 0.0f, maxSlope = 90.0f;
        float below = -1.0f;                 // only below this share of the height range (less than 0 = no limit)
        float above = -1.0f;                 // only above this share (less than 0 = no limit)
        float ragged = 0.4f;
    };

    struct TerrainBiome
    {
        static constexpr uint32_t kLayers = 5;

        const char* name;                    // shown, and saved with the terrain
        const char* hint;
        std::array<TerrainBiomeLayer, kLayers> layers;
    };

    namespace TerrainBiomes
    {
        constexpr uint32_t kCount = 5;
        const std::array<TerrainBiome, kCount>& All();

        // null when no preset has that name (an empty name, or a scene from a newer build).
        const TerrainBiome* Find(std::string_view name);

        // The preset's layers (names, colours, tile sizes and rules, no images: TerrainBiomeLayer has their files) for a ground whose
        // heights run from 'lowest' to 'highest'.
        std::vector<TerrainLayer> Layers(const TerrainBiome& biome, float lowest, float highest);

        // The preset's rules for a ground whose heights run from 'lowest' to 'highest'.
        TerrainLayerRules Rules(const TerrainBiome& biome, float lowest, float highest);
    }
}
