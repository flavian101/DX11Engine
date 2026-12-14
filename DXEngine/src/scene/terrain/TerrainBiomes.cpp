#include "dxpch.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/terrain/TerrainLayers.h"
#include <algorithm>

namespace DXEngine::TerrainBiomes
{
    namespace
    {
        // name, colour, tile, albedo, normal, rule, minSlope, maxSlope, below, above, ragged
        const std::array<TerrainBiome, kCount> kBiomes = { {
            { "Temperate", "Grass, rock cliffs, sand in the low parts, snow on the heights.", { {
                { "Grass",  0.12f, 0.25f, 0.07f, 4.0f, "assets/textures/grass.jpg", "assets/textures/grassNormal.jpg" },
                { "Dirt",   0.30f, 0.20f, 0.10f, 4.0f },
                { "Rock",   0.30f, 0.30f, 0.30f, 6.0f, nullptr, nullptr, true, 35.0f, 90.0f, -1.0f, -1.0f, 0.4f },
                { "Sand",   0.55f, 0.45f, 0.28f, 4.0f, nullptr, nullptr, true,  0.0f, 22.0f, 0.12f, -1.0f, 0.2f },
                { "Snow",   0.80f, 0.82f, 0.85f, 6.0f, nullptr, nullptr, true,  0.0f, 42.0f, -1.0f, 0.7f, 0.4f },
            } } },
            { "Desert", "Sand, red sandstone, salt pans in the hollows, sun-bleached rock up high.", { {
                { "Sand",            0.62f, 0.44f, 0.22f, 4.0f },
                { "Packed earth",    0.42f, 0.24f, 0.12f, 4.0f },
                { "Sandstone",       0.40f, 0.17f, 0.08f, 8.0f, nullptr, nullptr, true, 28.0f, 90.0f, -1.0f, -1.0f, 0.5f },
                { "Salt pan",        0.70f, 0.62f, 0.48f, 6.0f, nullptr, nullptr, true,  0.0f, 10.0f, 0.10f, -1.0f, 0.6f },
                { "Bleached rock",   0.52f, 0.36f, 0.22f, 6.0f, nullptr, nullptr, true,  0.0f, 90.0f, -1.0f, 0.65f, 0.6f },
            } } },
            { "Snowfield", "Snow, dark rock, ice in the low flats, fresh powder up high.", { {
                { "Snow",            0.80f, 0.82f, 0.85f, 6.0f },
                { "Frozen earth",    0.20f, 0.17f, 0.14f, 4.0f },
                { "Dark rock",       0.14f, 0.15f, 0.17f, 6.0f, nullptr, nullptr, true, 38.0f, 90.0f, -1.0f, -1.0f, 0.6f },
                { "Ice",             0.35f, 0.55f, 0.68f, 8.0f, nullptr, nullptr, true,  0.0f,  8.0f, 0.12f, -1.0f, 0.3f },
                { "Powder",          0.92f, 0.94f, 0.97f, 6.0f, nullptr, nullptr, true,  0.0f, 35.0f, -1.0f, 0.6f, 0.5f },
            } } },
            { "Swamp", "Marsh ground, mossy rock, mud in the dips, dry grass on the rises.", { {
                { "Marsh",           0.06f, 0.10f, 0.03f, 6.0f, "assets/textures/grass/grass_with_mud_and_stones_39_46_diffuse.jpg" },
                { "Peat",            0.09f, 0.06f, 0.03f, 4.0f },
                { "Mossy rock",      0.10f, 0.13f, 0.08f, 6.0f, nullptr, nullptr, true, 35.0f, 90.0f, -1.0f, -1.0f, 0.6f },
                { "Mud",             0.055f, 0.045f, 0.025f, 4.0f, nullptr, nullptr, true, 0.0f, 20.0f, 0.35f, -1.0f, 0.8f },
                { "Dry grass",       0.24f, 0.20f, 0.07f, 4.0f, nullptr, nullptr, true,  0.0f, 30.0f, -1.0f, 0.65f, 0.8f },
            } } },
            { "Volcanic", "Ash, black basalt cliffs, molten rock in the deepest parts, pale ash up high.", { {
                { "Ash",             0.075f, 0.068f, 0.065f, 4.0f },
                { "Cinder",          0.16f, 0.06f, 0.035f, 4.0f },
                { "Basalt",          0.022f, 0.020f, 0.022f, 6.0f, nullptr, nullptr, true, 30.0f, 90.0f, -1.0f, -1.0f, 0.5f },
                { "Molten rock",     0.60f, 0.09f, 0.01f, 8.0f, nullptr, nullptr, true,  0.0f, 12.0f, 0.08f, -1.0f, 0.6f },
                { "Pale ash",        0.24f, 0.22f, 0.21f, 6.0f, nullptr, nullptr, true,  0.0f, 35.0f, -1.0f, 0.7f, 0.6f },
            } } },
        } };
    }

    const std::array<TerrainBiome, kCount>& All() { return kBiomes; }

    const TerrainBiome* Find(std::string_view name)
    {
        for (const TerrainBiome& biome : kBiomes)
            if (name == biome.name) return &biome;
        return nullptr;
    }

    std::vector<TerrainLayer> Layers(const TerrainBiome& biome, float lowest, float highest)
    {
        const TerrainLayerRules rules = Rules(biome, lowest, highest);
        std::vector<TerrainLayer> layers;
        for (uint32_t i = 0; i < TerrainBiome::kLayers; ++i)
        {
            const TerrainBiomeLayer& from = biome.layers[i];
            TerrainLayer layer;
            layer.name = from.name;
            layer.color = { from.r, from.g, from.b };
            layer.tile = from.tile;
            layer.rule = rules[i];
            layers.push_back(std::move(layer));
        }
        return layers;
    }

    TerrainLayerRules Rules(const TerrainBiome& biome, float lowest, float highest)
    {
        const float range = std::max(highest - lowest, 0.0f);
        TerrainLayerRules rules;
        for (uint32_t i = 1; i < TerrainBiome::kLayers; ++i)
        {
            const TerrainBiomeLayer& layer = biome.layers[i];
            if (!layer.rule) continue;
            TerrainLayerRule& rule = rules[i];
            rule.enabled = true;
            rule.minSlope = layer.minSlope;
            rule.maxSlope = layer.maxSlope;
            rule.ragged = layer.ragged;
            // the same heights TerrainRules::Suggested takes: a ground that is about flat has no "low part" yet (only what is dug
            // below it) and no high one
            if (layer.below >= 0.0f)
            {
                rule.useMaxHeight = true;
                rule.maxHeight = range >= 10.0f ? lowest + range * layer.below : lowest - 5.0f;
                rule.heightFade = 2.0f;
            }
            if (layer.above >= 0.0f)
            {
                rule.useMinHeight = true;
                rule.minHeight = lowest + std::max(range, 40.0f) * layer.above;
                rule.heightFade = 6.0f;
            }
        }
        return rules;
    }
}
