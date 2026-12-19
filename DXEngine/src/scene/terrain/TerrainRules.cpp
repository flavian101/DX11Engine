#include "dxpch.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainSculpt.h"
#include <algorithm>
#include <cmath>
#include <execution>
#include <limits>
#include <numeric>
#include <vector>

namespace DXEngine
{
    static_assert(std::tuple_size_v<TerrainLayerRules> == Splatmap::kLayers, "one rule per texture layer");

    void TerrainLayerRule::Sanitize()
    {
        const auto fix = [](float& v, float lowest, float highest, float fallback)
        {
            v = std::isfinite(v) ? std::clamp(v, lowest, highest) : fallback;
        };
        const TerrainLayerRule d;
        fix(minSlope, 0.0f, 90.0f, d.minSlope);
        fix(maxSlope, 0.0f, 90.0f, d.maxSlope);
        fix(slopeFade, 0.0f, 45.0f, d.slopeFade);
        fix(minHeight, -100000.0f, 100000.0f, d.minHeight);
        fix(maxHeight, -100000.0f, 100000.0f, d.maxHeight);
        fix(heightFade, 0.0f, 1000.0f, d.heightFade);
        fix(ragged, 0.0f, 1.0f, d.ragged);
        fix(raggedSize, 1.0f, 1000.0f, d.raggedSize);
    }

    namespace TerrainRules
    {
        namespace
        {
            // 0 below the edge, 1 above it, spread smoothly over 'fade' around it (0 = a hard step).
            float Above(float value, float edge, float fade)
            {
                if (fade <= 0.0f) return value >= edge ? 1.0f : 0.0f;
                const float t = std::clamp((value - edge) / fade + 0.5f, 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            }

            // Two octaves of the heightfield's noise, in -1..1.
            float Ragged(float x, float z, float size, uint32_t layer)
            {
                const uint32_t seed = 7919u + layer * 131u;          // each layer's edges wander on their own
                const float n = 0.7f * Heightfield::ValueNoise(x / size, z / size, seed)
                              + 0.3f * Heightfield::ValueNoise(x * 3.0f / size, z * 3.0f / size, seed + 1u);
                return n * 2.0f - 1.0f;
            }

            // Whether noise can change what the rule gives here: only within its reach of one of the rule's edges. Elsewhere the (costly)
            // noise is not worked out.
            bool NearAnEdge(const TerrainLayerRule& rule, float slope, float height)
            {
                const float s = rule.ragged * TerrainLayerRule::kRaggedDegrees + rule.slopeFade * 0.5f;
                const float h = rule.ragged * TerrainLayerRule::kRaggedMetres + rule.heightFade * 0.5f;
                return (rule.minSlope > 0.0f  && std::fabs(slope - rule.minSlope) <= s)
                    || (rule.maxSlope < 90.0f && std::fabs(slope - rule.maxSlope) <= s)
                    || (rule.useMinHeight     && std::fabs(height - rule.minHeight) <= h)
                    || (rule.useMaxHeight     && std::fabs(height - rule.maxHeight) <= h);
            }
        }

        bool Any(const TerrainLayerRules& rules)
        {
            for (size_t i = 1; i < rules.size(); ++i)
                if (rules[i].enabled) return true;
            return false;
        }

        float Coverage(const TerrainLayerRule& rule, float slopeDegrees, float height, float noise)
        {
            const float slope = slopeDegrees + noise * rule.ragged * TerrainLayerRule::kRaggedDegrees;
            const float h = height + noise * rule.ragged * TerrainLayerRule::kRaggedMetres;

            float cover = 1.0f;
            if (rule.minSlope > 0.0f)  cover *= Above(slope, rule.minSlope, rule.slopeFade);
            if (rule.maxSlope < 90.0f) cover *= 1.0f - Above(slope, rule.maxSlope, rule.slopeFade);
            if (rule.useMinHeight)     cover *= Above(h, rule.minHeight, rule.heightFade);
            if (rule.useMaxHeight)     cover *= 1.0f - Above(h, rule.maxHeight, rule.heightFade);
            return cover;
        }

        float SlopeDegrees(const Heightfield& ground, uint32_t column, uint32_t row)
        {
            // the difference across the sample. Past an edge: the apron's height where a terrain carries the ground on (NaN where none),
            // otherwise only the inner side is there.
            const TerrainApron* apron = ground.Apron().get();
            const float none = std::numeric_limits<float>::quiet_NaN();
            const auto beyond = [&](const std::vector<float> TerrainApron::* edge, uint32_t at)
            {
                return apron && at < ((*apron).*edge).size() ? ((*apron).*edge)[at] : none;
            };
            const uint32_t lastColumn = ground.Columns() - 1, lastRow = ground.Rows() - 1;
            const float here = ground.At(column, row);
            const float west  = column > 0 ? ground.At(column - 1, row) : beyond(&TerrainApron::west, row);
            const float east  = column < lastColumn ? ground.At(column + 1, row) : beyond(&TerrainApron::east, row);
            const float south = row > 0 ? ground.At(column, row - 1) : beyond(&TerrainApron::south, column);
            const float north = row < lastRow ? ground.At(column, row + 1) : beyond(&TerrainApron::north, column);
            const auto rise = [&](float before, float after)
            {
                if (!std::isnan(before) && !std::isnan(after)) return (after - before) / (2.0f * ground.Spacing());
                if (!std::isnan(after)) return (after - here) / ground.Spacing();
                if (!std::isnan(before)) return (here - before) / ground.Spacing();
                return 0.0f;
            };
            const float dx = rise(west, east), dz = rise(south, north);
            return std::atan(std::sqrt(dx * dx + dz * dz)) * (180.0f / 3.14159265f);
        }

        std::array<float, 8> WeightsAt(const Heightfield& ground, const TerrainLayerRules& rules, uint32_t column, uint32_t row, const RulePlace& place)
        {
            const float slope = SlopeDegrees(ground, column, row);
            const float height = ground.At(column, row);

            std::array<float, Splatmap::kLayers> weights{};
            weights[0] = 1.0f;
            for (uint32_t layer = 1; layer < Splatmap::kLayers; ++layer)
            {
                const TerrainLayerRule& rule = rules[layer];
                if (!rule.enabled) continue;
                // in the world: a terrain beside this one carries the same pattern on
                const float noise = rule.ragged > 0.0f && NearAnEdge(rule, slope, height)
                                  ? Ragged(place.x + ground.SampleX(column), place.z + ground.SampleZ(row), rule.raggedSize, layer) : 0.0f;
                const float cover = Coverage(rule, slope, height, noise);
                if (cover <= 0.0f) continue;
                for (float& w : weights) w *= 1.0f - cover;
                weights[layer] += cover;
            }
            return weights;
        }

        SampleRect Fill(const Heightfield& ground, const TerrainLayerRules& rules, Splatmap& splat, const Splatmap* like, const SampleRect* region,
                        const RulePlace& place)
        {
            SampleRect written;                                       // starts empty
            if (splat.Columns() != ground.Columns() || splat.Rows() != ground.Rows() || (region && region->empty())) return written;

            const auto at = [&](uint32_t column, uint32_t row)
                {
                    const std::array<float, Splatmap::kLayers> weights = WeightsAt(ground, rules, column, row, place);
                    return weights[0] >= 1.0f ? Splatmap::Single(0) : Splatmap::FromFloats(weights);
                };

            // tile by tile, on every core: no two threads touch the same tile
            std::vector<uint32_t> tiles;
            for (uint32_t tile = 0; tile < splat.TileCount(); ++tile)
            {
                constexpr uint32_t kTile = Splatmap::kTile;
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
            std::for_each(std::execution::par, tiles.begin(), tiles.end(), [&](uint32_t tile)
                {
                    constexpr uint32_t kTile = Splatmap::kTile;
                    const uint32_t firstColumn = (tile % splat.TilesAcross()) * kTile, firstRow = (tile / splat.TilesAcross()) * kTile;
                    std::vector<Splatmap::Weights> samples(static_cast<size_t>(kTile) * kTile, Splatmap::Single(0));
                    for (uint32_t row = firstRow; row < std::min(firstRow + kTile, ground.Rows()); ++row)
                        for (uint32_t column = firstColumn; column < std::min(firstColumn + kTile, ground.Columns()); ++column)
                            samples[static_cast<size_t>(row - firstRow) * kTile + column - firstColumn] = at(column, row);
                    splat.WriteTile(tile, samples.data(), like);
                });
            return written;
        }

        TerrainLayerRules Suggested(float lowest, float highest)
        {
            const float range = std::max(highest - lowest, 0.0f);
            TerrainLayerRules rules;

            TerrainLayerRule& rock = rules[2];
            rock.enabled = true;
            rock.minSlope = 35.0f;

            TerrainLayerRule& sand = rules[3];
            sand.enabled = true;
            sand.maxSlope = 22.0f;
            sand.useMaxHeight = true;
            // on a ground that is about flat there is no "low part" yet: only what is dug below it
            sand.maxHeight = range >= 10.0f ? lowest + range * 0.12f : lowest - 5.0f;      // (clear of the ragged, soft edge)
            sand.heightFade = 2.0f;
            sand.ragged = 0.2f;

            TerrainLayerRule& snow = rules[4];
            snow.enabled = true;
            snow.maxSlope = 42.0f;
            snow.useMinHeight = true;
            snow.minHeight = lowest + std::max(range, 40.0f) * 0.7f;      // a flat or low ground has no snow line yet
            snow.heightFade = 6.0f;
            return rules;
        }
    }
}
