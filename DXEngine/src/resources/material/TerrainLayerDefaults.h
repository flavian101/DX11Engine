#pragma once
#include <cstdint>

namespace DXEngine
{
    // What a terrain's texture layers look like before anybody chose. A new Terrain material starts with it (DefaultTerrainColor) and so does a new
    // layer (scene/terrain/TerrainLayers.h, which has the rest of this namespace): both show the same ground.
    namespace TerrainLayers
    {
        constexpr uint32_t kMaxLayers = 8;               // the shader's (kTerrainLayers)
        constexpr float kUsualRoughness = 0.9f;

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
    }
}
