#include "dxpch.h"
#include "scene/terrain/TerrainBlend.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/terrain/TerrainParallel.h"
#include "RHI/GraphicsDevice.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::TerrainBlend
{
    bool SameLayers(const std::vector<TerrainLayer>& a, const std::vector<TerrainLayer>& b)
    {
        if (a.size() != b.size()) return false;
        const auto same = [](const std::shared_ptr<RHI::ITexture>& x, const std::shared_ptr<RHI::ITexture>& y)
        {
            return x == y || (x && y && !x->GetDebugName().empty() && x->GetDebugName() == y->GetDebugName());
        };
        for (size_t i = 0; i < a.size(); ++i)
        {
            const TerrainLayer& p = a[i];
            const TerrainLayer& q = b[i];
            if (p.name != q.name || p.color.x != q.color.x || p.color.y != q.color.y || p.color.z != q.color.z || p.tile != q.tile
                || p.roughness != q.roughness || p.displacement != q.displacement || p.rule != q.rule || p.missing != q.missing
                || !same(p.albedo, q.albedo) || !same(p.normal, q.normal) || !same(p.roughnessMap, q.roughnessMap)
                || !same(p.occlusionMap, q.occlusionMap) || !same(p.heightMap, q.heightMap))
                return false;
        }
        return true;
    }

    float Share(const Splatmap* mix, uint32_t column, uint32_t row, uint32_t set)
    {
        if (!mix) return set == 0 ? 1.0f : 0.0f;
        return static_cast<float>(mix->Weight(column, row, set)) / static_cast<float>(Splatmap::kOne);
    }

    bool Blends(const Splatmap* mix)
    {
        return mix && !mix->IsBlank();
    }

    uint32_t SetsUsed(const Splatmap& mix, const SampleRect* region)
    {
        const uint32_t column0 = region ? std::min(region->column0, mix.Columns() - 1) : 0;
        const uint32_t row0 = region ? std::min(region->row0, mix.Rows() - 1) : 0;
        const uint32_t column1 = region ? std::min(region->column1, mix.Columns() - 1) : mix.Columns() - 1;
        const uint32_t row1 = region ? std::min(region->row1, mix.Rows() - 1) : mix.Rows() - 1;
        uint32_t used = 0;
        for (uint32_t row = row0; row <= row1; ++row)
            for (uint32_t column = column0; column <= column1; ++column)
            {
                const Splatmap::Weights w = mix.At(column, row);
                for (uint32_t s = 0; s < kChannels; ++s)
                    if (w[s] > 0) used |= 1u << s;
                if (used == (1u << kChannels) - 1u) return used;
            }
        return used;
    }

    SampleRect FillMixed(const Heightfield& ground, const std::vector<TerrainLayerRules>& rules, const Splatmap* mix, Splatmap& splat,
                         const Splatmap* like, const SampleRect* region, const RulePlace& place)
    {
        const TerrainLayerRules none{};
        const TerrainLayerRules& own = rules.empty() ? none : rules[0];
        // what is written is whole tiles: whether another biome has a share is asked of them, not of the region alone
        constexpr uint32_t kTile = Splatmap::kTile;
        SampleRect tiled;
        if (region && !region->empty())
            tiled = SampleRect{ region->column0 / kTile * kTile, region->row0 / kTile * kTile,
                                std::min((region->column1 / kTile + 1) * kTile, ground.Columns()) - 1,
                                std::min((region->row1 / kTile + 1) * kTile, ground.Rows()) - 1 };
        const bool mixed = mix && mix->Columns() == ground.Columns() && mix->Rows() == ground.Rows()
                        && (SetsUsed(*mix, region ? &tiled : nullptr) & ~1u) != 0;
        if (!mixed) return TerrainRules::Fill(ground, own, splat, like, region, place);

        SampleRect written;
        if (splat.Columns() != ground.Columns() || splat.Rows() != ground.Rows() || (region && region->empty())) return written;
        const auto rulesOf = [&](uint32_t set) -> const TerrainLayerRules& { return set < rules.size() ? rules[set] : own; };

        std::vector<uint32_t> tiles;
        for (uint32_t tile = 0; tile < splat.TileCount(); ++tile)
        {
            SampleRect area;
            area.column0 = (tile % splat.TilesAcross()) * kTile;
            area.row0 = (tile / splat.TilesAcross()) * kTile;
            area.column1 = std::min(area.column0 + kTile, ground.Columns()) - 1;
            area.row1 = std::min(area.row0 + kTile, ground.Rows()) - 1;
            if (region && (area.column1 < region->column0 || area.column0 > region->column1
                        || area.row1 < region->row0 || area.row0 > region->row1)) continue;
            tiles.push_back(tile);
            written.Include(area);
        }
        ForEachPart(tiles.begin(), tiles.end(), [&](uint32_t tile)
            {
                const uint32_t firstColumn = (tile % splat.TilesAcross()) * kTile, firstRow = (tile / splat.TilesAcross()) * kTile;
                std::vector<Splatmap::Weights> samples(static_cast<size_t>(kTile) * kTile, Splatmap::Single(0));
                for (uint32_t row = firstRow; row < std::min(firstRow + kTile, ground.Rows()); ++row)
                    for (uint32_t column = firstColumn; column < std::min(firstColumn + kTile, ground.Columns()); ++column)
                    {
                        const Splatmap::Weights shares = mix->At(column, row);
                        std::array<float, Splatmap::kLayers> sum{};
                        for (uint32_t s = 0; s < kChannels; ++s)
                        {
                            if (shares[s] == 0) continue;
                            const float share = static_cast<float>(shares[s]) / static_cast<float>(Splatmap::kOne);
                            const std::array<float, 8> w = TerrainRules::WeightsAt(ground, rulesOf(s), column, row, place);
                            for (uint32_t l = 0; l < Splatmap::kLayers; ++l) sum[l] += share * w[l];
                        }
                        samples[static_cast<size_t>(row - firstRow) * kTile + column - firstColumn] = Splatmap::FromFloats(sum);
                    }
                splat.WriteTile(tile, samples.data(), like);
            });
        return written;
    }

    void CopyOut(const Splatmap& mix, std::vector<uint8_t>& out)
    {
        std::vector<uint8_t> all;
        mix.CopyOut(all);                                         // 8 bytes a sample; channels 4..7 are never used
        const size_t samples = static_cast<size_t>(mix.Columns()) * mix.Rows();
        out.resize(samples * kChannels);
        for (size_t i = 0; i < samples; ++i)
            std::copy_n(&all[i * Splatmap::kLayers], kChannels, &out[i * kChannels]);
    }

    void CopyIn(Splatmap& mix, const uint8_t* bytes)
    {
        if (!bytes) return;
        const size_t samples = static_cast<size_t>(mix.Columns()) * mix.Rows();
        std::vector<uint8_t> all(samples * Splatmap::kLayers, 0);
        for (size_t i = 0; i < samples; ++i)
            std::copy_n(bytes + i * kChannels, kChannels, &all[i * Splatmap::kLayers]);
        mix.CopyIn(all.data());
    }

    void Pack(const Splatmap& mix, uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<uint8_t>& out)
    {
        std::vector<uint8_t> rest;
        mix.Pack(column0, row0, columns, rows, out, rest);        // sets 0..3 are the first image's RGBA
    }

    Splatmap::Weights WithShare(const Splatmap::Weights& weights, uint32_t set, float share)
    {
        if (set >= kChannels || !std::isfinite(share)) return weights;
        share = std::clamp(share, 0.0f, 1.0f);
        std::array<float, Splatmap::kLayers> out{};
        float others = 0.0f;
        for (uint32_t s = 0; s < kChannels; ++s)
            if (s != set) others += static_cast<float>(weights[s]);
        for (uint32_t s = 0; s < kChannels; ++s)
            if (s != set) out[s] = others > 0.0f ? (1.0f - share) * static_cast<float>(weights[s]) / others : 0.0f;
        if (!(others > 0.0f) && set != 0) out[0] = 1.0f - share;
        out[set] = share;
        if (!(others > 0.0f) && set == 0) out[0] = 1.0f;          // nothing else to give the rest to
        return Splatmap::FromFloats(out);
    }

    float AcrossJoin(float d, float band, float x, float z)
    {
        band = std::max(band, 0.01f);
        const float u = std::clamp(d / band, -1.0f, 1.0f);
        // the edge of the band wanders (world noise, in patches about a band wide), and not at all at its two ends
        const float noise = 0.7f * Heightfield::ValueNoise(x / band, z / band, 4241u)
                          + 0.3f * Heightfield::ValueNoise(x * 3.0f / band, z * 3.0f / band, 4242u);
        const float v = std::clamp(u + 0.6f * (noise * 2.0f - 1.0f) * (1.0f - u * u), -1.0f, 1.0f);
        const float t = (v + 1.0f) * 0.5f;
        return t * t * (3.0f - 2.0f * t);
    }
}
