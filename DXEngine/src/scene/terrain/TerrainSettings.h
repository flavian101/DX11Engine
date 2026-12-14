#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "scene/terrain/TerrainChunks.h"

namespace DXEngine
{
    class Heightfield;
    class Splatmap;
    namespace RHI { class ITexture; }

    // ==================================================================
    // TerrainSettings: everything that makes a terrain, as plain data. A scene file stores THIS, not the ground itself: the
    // Heightfield and the mesh are built from it when the scene is loaded (TerrainBuilder), so a terrain is a few numbers (and a
    // heightmap file name) instead of a mesh nothing can name. Change a number, build again: the same settings always give the
    // same ground, on every machine.
    //
    // Three sources of ground:
    //   Noise      rolling hills from a seed (Heightfield::FillNoise).
    //   Heightmap  a picture of the ground (Heightfield::FillFromGrid16): a 16-bit PNG, or a raw .r16 file (what terrain tools
    //              export). 16 bits, because 8 bits are 256 steps: over a 50 m hill that is 20 cm terraces.
    //   Data       ground SCULPTED by hand: no numbers rebuild it, so the heights are kept as data (TerrainData.h) under 'dataId', one
    //              version per 'revision'. The scene stores the two numbers; the heights live in the TerrainDataStore and in the
    //              project's "terrains/<id>.terrain" file. Sculpting a Noise or Heightmap terrain turns it into Data.
    // ==================================================================
    struct TerrainSettings
    {
        enum class Source { Noise, Heightmap, Data };

        // Limits, so a typo cannot ask for a terrain that never finishes building or does not fit in memory. The ground is drawn in
        // chunks (TerrainChunks) and only the chunks in view are drawn. 1025 x 1025 samples is a million vertices (about 100 MB of
        // meshes) and 256 chunks: 2 km a side at 2 m spacing, 4 km at 4 m. A bigger WORLD is several terrains side by side.
        static constexpr uint32_t kMinSamples = 2;
        static constexpr uint32_t kMaxSamples = 1025;

        Source   source   = Source::Noise;

        // the grid: 'columns' x 'rows' samples, 'spacing' metres apart (see Heightfield). 0 = as many as the heightmap has.
        uint32_t columns  = 129;
        uint32_t rows     = 129;
        float    spacing  = 1.5f;
        float    uvRepeat = 1.0f;        // how many times a texture repeats over the whole terrain

        // Source::Noise
        uint32_t seed        = 3;
        float    amplitude   = 12.0f;    // the highest hill, in metres
        float    featureSize = 60.0f;    // the width of the biggest hill, in metres
        uint32_t octaves     = 4;

        // Source::Heightmap
        std::string heightmap;           // the file, as the scene stores asset paths (relative to the project)
        float    baseHeight  = 0.0f;     // black, in metres
        float    heightScale = 50.0f;    // white minus black, in metres

        // Source::Data: which sculpted ground, and which version of it (0 = none yet). See TerrainDataStore.
        uint64_t dataId   = 0;
        uint32_t revision = 0;

        // How many cells one drawn chunk is wide (TerrainChunks::ClampCells brings it inside its limits).
        uint32_t chunkCells = 64;

        // Brings every value into the range the rest of the engine relies on (finite, inside the limits). True when something
        // had to change. 0 columns / rows mean "from the heightmap" and are only kept for that source.
        bool Sanitize();

        bool operator==(const TerrainSettings& o) const
        {
            return source == o.source && columns == o.columns && rows == o.rows && spacing == o.spacing && uvRepeat == o.uvRepeat
                && seed == o.seed && amplitude == o.amplitude && featureSize == o.featureSize && octaves == o.octaves
                && heightmap == o.heightmap && baseHeight == o.baseHeight && heightScale == o.heightScale
                && dataId == o.dataId && revision == o.revision && chunkCells == o.chunkCells;
        }
        bool operator!=(const TerrainSettings& o) const { return !(*this == o); }
    };

    // What building a terrain gives: the ground as data (gameplay asks it for heights, scatter places trees on it) and the chunk
    // meshes made from the same data. 'error' says why there is nothing when it could not be built.
    class FoliageMap;
    struct FoliageModels;

    struct TerrainBuild
    {
        std::shared_ptr<Heightfield>  heightfield;
        std::vector<TerrainChunkMesh> chunks;       // every chunk of the ground, row by row (TerrainChunks::Split order)
        // The texture layers painted on the ground (Source::Data only; null when nobody painted yet) and, when a device was given, the two
        // RGBA8 images the shader reads them from (layers 0..3 and 4..7).
        std::shared_ptr<Splatmap>     splat;
        std::array<std::shared_ptr<RHI::ITexture>, 2> splatTextures;
        std::string                   error;
        // What was scattered on the ground (null when nothing was) and, only then, the four models that draw it.
        std::shared_ptr<FoliageMap>   foliage;
        std::shared_ptr<const FoliageModels> foliageModels;

        bool ok() const { return heightfield != nullptr && !chunks.empty(); }
    };

    // A terrain that is about to be replaced, with the settings it was built from: what TerrainBuilder::Build may take over.
    struct TerrainPrevious
    {
        TerrainSettings settings;
        TerrainBuild    built;
    };
}
