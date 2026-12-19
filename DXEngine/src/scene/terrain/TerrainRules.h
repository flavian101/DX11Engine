#pragma once
#include <array>
#include <cstdint>

namespace DXEngine
{
    class Heightfield;
    class Splatmap;
    struct SampleRect;

    // ==================================================================
    // Layer rules: which texture layer the GROUND ITSELF asks for. Rock where it is steep, snow above a height, sand below one. A rule
    // fills the same paint weights the brush writes (Splatmap), so what it lays down can be painted over afterwards.
    //
    // Layer 0 is the ground everywhere, so its rule is not read. The rules of layers 1..7 are laid over it in that order: where two
    // cover the same spot the later layer is on top. Heights are metres above the terrain's own zero and slopes are degrees from flat,
    // both of the heightfield itself (the entity's transform does not count).
    //
    // Plain numbers, no GPU.
    // ==================================================================
    struct TerrainLayerRule
    {
        bool  enabled = false;

        // Degrees from flat. 0 as the minimum and 90 as the maximum mean "no limit on that side", with no soft edge there.
        float minSlope = 0.0f;
        float maxSlope = 90.0f;
        float slopeFade = 8.0f;           // how many degrees the edge is spread over

        bool  useMinHeight = false;
        float minHeight = 0.0f;
        bool  useMaxHeight = false;
        float maxHeight = 0.0f;
        float heightFade = 4.0f;          // how many metres the edge is spread over

        // Breaks the edges up: noise moves them by up to ragged * kRaggedDegrees and ragged * kRaggedMetres, in patches 'raggedSize' wide.
        float ragged = 0.4f;              // 0..1
        float raggedSize = 24.0f;         // metres

        static constexpr float kRaggedDegrees = 10.0f;
        static constexpr float kRaggedMetres = 10.0f;

        void Sanitize();                  // finite and inside its limits

        bool operator==(const TerrainLayerRule& o) const
        {
            return enabled == o.enabled && minSlope == o.minSlope && maxSlope == o.maxSlope && slopeFade == o.slopeFade
                && useMinHeight == o.useMinHeight && minHeight == o.minHeight && useMaxHeight == o.useMaxHeight && maxHeight == o.maxHeight
                && heightFade == o.heightFade && ragged == o.ragged && raggedSize == o.raggedSize;
        }
        bool operator!=(const TerrainLayerRule& o) const { return !(*this == o); }
    };

    // One rule per texture layer (Splatmap::kLayers).
    using TerrainLayerRules = std::array<TerrainLayerRule, 8>;

    // Where a ground lies in the world, for the rules: the x and z of its centre (the entity's position). The ragged edges are noise laid
    // out in the WORLD, so two terrains side by side carry each other's edges on across the join instead of each starting a pattern of its own.
    struct RulePlace
    {
        float x = 0.0f, z = 0.0f;
        bool operator==(const RulePlace&) const = default;
    };

    namespace TerrainRules
    {
        // True when a rule that is read (layers 1..7) is switched on.
        bool Any(const TerrainLayerRules& rules);

        // How much of a spot the rule claims (0..1). 'noise' is -1..1 (0 = none) and only moves the edges. 'enabled' is not looked at.
        float Coverage(const TerrainLayerRule& rule, float slopeDegrees, float height, float noise);

        // The slope at a sample of the ground, in degrees from flat. At an edge joined to another terrain the height one sample beyond it
        // (the ground's apron, Heightfield::Apron) counts, so both terrains find the same slope at the samples they share; at an open edge
        // only the inner side is there.
        float SlopeDegrees(const Heightfield& ground, uint32_t column, uint32_t row);

        // The weights the rules give one sample, adding up to 1 (what Fill writes there): layer 0 under what the later layers claim.
        std::array<float, 8> WeightsAt(const Heightfield& ground, const TerrainLayerRules& rules, uint32_t column, uint32_t row, const RulePlace& place = {});

        // Writes every sample of 'splat' from the rules: what was painted there is replaced. 'splat' must have the ground's grid
        // (nothing happens otherwise). The same ground, rules and place always give the same weights. Where the result is what 'like'
        // already holds, its tiles are shared (a version kept for undo then costs only what changed). Runs on all cores.
        // With 'region' only the tiles that hold some of it are written (what a sculpt stroke needs while the mouse is held); the rest of
        // 'splat' stays as it was. Returns the samples that were written (whole tiles, so more than 'region').
        // 'place' is where the ground lies (RulePlace): only the ragged edges depend on it.
        SampleRect Fill(const Heightfield& ground, const TerrainLayerRules& rules, Splatmap& splat, const Splatmap* like = nullptr,
                        const SampleRect* region = nullptr, const RulePlace& place = {});

        // A starting point for a ground whose heights run from 'lowest' to 'highest', for the default layer order: rock (the 3rd layer)
        // on steep ground, sand (4th) on the low gentle ground, snow (5th) on the high ground that is not too steep to hold it.
        TerrainLayerRules Suggested(float lowest, float highest);
    }
}
