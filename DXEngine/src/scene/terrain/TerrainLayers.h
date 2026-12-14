#pragma once
#include <cstdint>

namespace DXEngine
{
    // ==================================================================
    // What a terrain layer looks like before it has a texture: a flat colour, so a terrain can be painted (and read, from the air) the moment it
    // is made, with no image files at all. Layer 0 is grass, 1 dirt, 2 rock ... These are what a material's layer colours
    // (MaterialProperties::terrainColor, which Terrain.ps.hlsl reads) start as; a biome preset or the Terrain window changes them.
    // ==================================================================
    namespace TerrainLayers
    {
        struct LayerDefault
        {
            const char* name;
            float r, g, b;          // LINEAR (the shader's numbers); two decimals, so the shader text can be compared with them
        };

        inline const LayerDefault& Default(uint32_t layer)
        {
            static const LayerDefault kDefaults[8] = {
                { "Grass",     0.12f, 0.25f, 0.07f },
                { "Dirt",      0.30f, 0.20f, 0.10f },
                { "Rock",      0.30f, 0.30f, 0.30f },
                { "Sand",      0.55f, 0.45f, 0.28f },
                { "Snow",      0.80f, 0.82f, 0.85f },
                { "Mud",       0.10f, 0.10f, 0.08f },
                { "Dry grass", 0.35f, 0.30f, 0.12f },
                { "Clay",      0.45f, 0.15f, 0.10f },
            };
            return kDefaults[layer < 8 ? layer : 7];
        }
    }
}
