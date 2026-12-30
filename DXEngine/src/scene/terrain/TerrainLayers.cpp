#include "dxpch.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainBiomes.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::TerrainLayers
{
    static_assert(kMaxLayers == kTerrainLayers, "the layer list and the shader must agree on how many layers there are");

    TerrainLayer MakeDefault(uint32_t index)
    {
        const LayerDefault& d = Default(index);
        TerrainLayer layer;
        layer.name = d.name;
        layer.color = { d.r, d.g, d.b };
        return layer;
    }

    bool Grow(std::vector<TerrainLayer>& layers, uint32_t count)
    {
        count = std::min(count, kMaxLayers);
        bool added = false;
        while (layers.size() < count)
        {
            layers.push_back(MakeDefault(static_cast<uint32_t>(layers.size())));
            added = true;
        }
        return added;
    }

    TerrainLayerRules RulesOf(const std::vector<TerrainLayer>& layers)
    {
        TerrainLayerRules rules{};
        for (size_t i = 0; i < layers.size() && i < rules.size(); ++i) rules[i] = layers[i].rule;
        return rules;
    }

    void SetRules(std::vector<TerrainLayer>& layers, const TerrainLayerRules& rules)
    {
        for (uint32_t i = 1; i < rules.size(); ++i)
            if (rules[i].enabled) Grow(layers, i + 1);
        for (size_t i = 0; i < layers.size() && i < rules.size(); ++i) layers[i].rule = rules[i];
    }

    bool AnyRule(const std::vector<TerrainLayer>& layers)
    {
        return TerrainRules::Any(RulesOf(layers));
    }

    void Sanitize(std::vector<TerrainLayer>& layers)
    {
        if (layers.size() > kMaxLayers) layers.resize(kMaxLayers);
        for (size_t i = 0; i < layers.size(); ++i)
        {
            TerrainLayer& l = layers[i];
            const LayerDefault& d = Default(static_cast<uint32_t>(i));
            const auto unit = [](float v, float fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback; };
            l.color = { unit(l.color.x, d.r), unit(l.color.y, d.g), unit(l.color.z, d.b) };
            l.tile = std::isfinite(l.tile) ? std::clamp(l.tile, kMinTile, 100000.0f) : 4.0f;
            l.roughness = unit(l.roughness, TerrainLayers::kUsualRoughness);
            l.displacement = std::isfinite(l.displacement) ? std::clamp(l.displacement, 0.0f, kMaxDisplacement) : 0.0f;
            l.rule.Sanitize();
        }
    }

    void SyncMaterial(const std::vector<TerrainLayer>& layers, Material& material)
    {
        DirectX::XMFLOAT4 tileA{ 4.0f, 4.0f, 4.0f, 4.0f }, tileB{ 4.0f, 4.0f, 4.0f, 4.0f };
        for (uint32_t i = 0; i < kMaxLayers; ++i)
        {
            const TerrainLayer* layer = i < layers.size() ? &layers[i] : nullptr;
            const LayerDefault& d = Default(i);
            const DirectX::XMFLOAT3 color = layer ? layer->color : DirectX::XMFLOAT3{ d.r, d.g, d.b };
            const DirectX::XMFLOAT4 shown = material.GetProperties().terrainColor[i];
            if (shown.x != color.x || shown.y != color.y || shown.z != color.z) material.SetTerrainColor(i, color);
            (i < 4 ? (&tileA.x)[i] : (&tileB.x)[i - 4]) = layer ? layer->tile : 4.0f;

            const float roughness = layer ? layer->roughness : TerrainLayers::kUsualRoughness;
            if (material.GetProperties().terrainColor[i].w != roughness) material.SetTerrainRoughness(i, roughness);

            // The images reach the shader through the layer arrays (TerrainLayerArrays), not one slot each: a material that still has them
            // bound (made before the arrays) lets them go.
            for (const TextureSlot slot : { TerrainAlbedoSlot(i), TerrainNormalSlot(i) })
                if (material.GetTexture(slot)) material.SetTexture(slot, nullptr);
        }
        const MaterialProperties& p = material.GetProperties();
        if (std::memcmp(&p.terrainTileA, &tileA, sizeof tileA) != 0 || std::memcmp(&p.terrainTileB, &tileB, sizeof tileB) != 0)
            material.SetTerrainTiling(tileA, tileB);
    }

    std::vector<TerrainLayer> FromMaterial(const Material& material, const TerrainLayerRules& rules, std::string_view biome)
    {
        const MaterialProperties& p = material.GetProperties();
        const TerrainBiome* preset = TerrainBiomes::Find(biome);
        uint32_t count = preset ? TerrainBiome::kLayers : 1;
        for (uint32_t i = 0; i < kMaxLayers; ++i)
        {
            const DirectX::XMFLOAT4 usual = DefaultTerrainColor(i);
            const bool coloured = std::memcmp(&p.terrainColor[i], &usual, sizeof(float) * 3) != 0;     // (not w: layers read from a material have the usual roughness)
            const bool images = material.GetTexture(TerrainAlbedoSlot(i)) || material.GetTexture(TerrainNormalSlot(i))
                             || !material.GetMissingTexture(TerrainAlbedoSlot(i)).empty() || !material.GetMissingTexture(TerrainNormalSlot(i)).empty();
            const bool tiled = (i < 4 ? (&p.terrainTileA.x)[i] : (&p.terrainTileB.x)[i - 4]) != 4.0f;
            if (coloured || images || tiled || (i > 0 && rules[i].enabled)) count = std::max(count, i + 1);
        }

        std::vector<TerrainLayer> layers;
        for (uint32_t i = 0; i < count; ++i)
        {
            TerrainLayer l = MakeDefault(i);
            if (preset && i < TerrainBiome::kLayers) l.name = preset->layers[i].name;
            l.color = { p.terrainColor[i].x, p.terrainColor[i].y, p.terrainColor[i].z };
            l.tile = i < 4 ? (&p.terrainTileA.x)[i] : (&p.terrainTileB.x)[i - 4];
            l.albedo = material.GetTexture(TerrainAlbedoSlot(i));
            l.normal = material.GetTexture(TerrainNormalSlot(i));
            if (const std::string& file = material.GetMissingTexture(TerrainAlbedoSlot(i)); !file.empty()) l.missing["albedo"] = file;
            if (const std::string& file = material.GetMissingTexture(TerrainNormalSlot(i)); !file.empty()) l.missing["normal"] = file;
            l.rule = rules[i];
            layers.push_back(std::move(l));
        }
        Sanitize(layers);
        return layers;
    }
}
