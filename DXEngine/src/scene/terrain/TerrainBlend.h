#pragma once
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/terrain/Splatmap.h"
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    class Heightfield;

    // ==================================================================
    // Biome blending: one terrain drawn as more than one biome, so two terrains of different biomes meet in a soft band instead of a line,
    // and one terrain can turn from grassland into desert half way across.
    //
    // The way large engines blend biomes: the paint weights stay what they are (one weight per layer ROLE: the ground, patches, cliffs, low
    // ground, high ground ... TerrainBiomes), and a second map, the BIOME MIX, says whose layers fill each role at each sample:
    //
    //   set 0       the terrain's own layers (TerrainComponent::layers)
    //   set 1..3    TerrainComponent::blends: other biomes' layers, each standing in for the own layer of the same number
    //
    // The mix is a Splatmap of its own (the same grid, tiles shared between versions, the same brush maths) whose channel s is the share of
    // set s: 0..3 are used. Where it is all set 0 (or there is no mix at all) the terrain is exactly what it was before biomes blended.
    // The shader draws each set that has a share at a pixel and mixes them by share (Terrain.ps.hlsl), and the layer rules fill the paint
    // with every set's rules mixed the same way (FillMixed), so cliffs and snow lines move smoothly from one biome's to the other's.
    //
    // Joined terrains blend across the join (BlendAcross): each takes the other's layers as a set and both write the SAME world-space band
    // into their mix, half and half on the samples they share, so the two terrains stay one surface.
    //
    // Plain numbers, no GPU.
    // ==================================================================
    struct TerrainBlendSet
    {
        std::string biome;                       // the preset these layers came from (TerrainBiomes), empty for none
        std::vector<TerrainLayer> layers;        // layer i stands in for the terrain's own layer i
        bool operator==(const TerrainBlendSet& o) const { return biome == o.biome && layers == o.layers; }
        bool operator!=(const TerrainBlendSet& o) const { return !(*this == o); }
    };

    namespace TerrainBlend
    {
        constexpr uint32_t kMaxSets = 3;                 // besides the terrain's own layers
        constexpr uint32_t kChannels = kMaxSets + 1;     // channels of the mix that are used (0 = own)
        constexpr float kDefaultBand = 32.0f;            // metres the blend reaches into each terrain from a join

        // Whether two lists of layers draw the same ground: equal in everything, an image counting as equal when it is the same object or
        // loaded from the same file (a preset put on two terrains loads its images twice).
        bool SameLayers(const std::vector<TerrainLayer>& a, const std::vector<TerrainLayer>& b);

        // The share (0..1) of set 'set' at a sample. Null mix: set 0 everywhere.
        float Share(const Splatmap* mix, uint32_t column, uint32_t row, uint32_t set);

        // True when some sample has a share of a set other than 0.
        bool Blends(const Splatmap* mix);

        // The sets with a share somewhere (bit s = set s), within 'region' (null = everywhere).
        uint32_t SetsUsed(const Splatmap& mix, const SampleRect* region = nullptr);

        // The rules fill, with the biomes mixed: where set s has share m_s the weights are sum m_s * Fill(rules of set s). Without a mix (or
        // a mix that is all set 0 in the tiles written) it is exactly TerrainRules::Fill with the own rules. 'rules' has one entry per set
        // (index 0 = the own layers'); a set past its end counts as the own. The rest as TerrainRules::Fill.
        SampleRect FillMixed(const Heightfield& ground, const std::vector<TerrainLayerRules>& rules, const Splatmap* mix, Splatmap& splat,
                             const Splatmap* like = nullptr, const SampleRect* region = nullptr, const RulePlace& place = {});

        // The mix's sets 0..3 as 4 bytes a sample (each sample adding up to 255): what the .terrain file and the shader's image hold.
        void CopyOut(const Splatmap& mix, std::vector<uint8_t>& out);
        void CopyIn(Splatmap& mix, const uint8_t* bytes);
        // The same for a rectangle (clipped to the grid), row 0 first: what an upload of part of it takes.
        void Pack(const Splatmap& mix, uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<uint8_t>& out);

        // Sets 'share' of a sample to set 'set' exactly; what is left is shared by the others in the proportions they had (all set 0 when
        // they had none). Returns the new weights.
        Splatmap::Weights WithShare(const Splatmap::Weights& weights, uint32_t set, float share);

        // How much of the far side's biome a place 'd' metres from a join takes (d < 0 on the near side, > 0 past it), for a band reaching
        // 'band' metres each way whose middle wanders with world noise at (x, z): 0 at -band, 1 at +band, smooth in between. A function of
        // the world place alone, so the two terrains of a join, each asking about its own samples, agree where they meet (one gives the
        // far side t, the other keeps 1 - t of its own).
        float AcrossJoin(float d, float band, float x, float z);
    }
}
