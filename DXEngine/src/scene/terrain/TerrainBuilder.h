#pragma once
#include "scene/terrain/TerrainSettings.h"
#include "scene/terrain/TerrainChunks.h"
#include "scene/terrain/Splatmap.h"
#include "scene/foliage/TerrainFoliage.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }
    struct FoliageModels;

    // ==================================================================
    // TerrainBuilder: TerrainSettings -> the ground. No window, no GPU: the Heightfield is plain numbers, and the mesh is made
    // by Mesh::CreateTerrain (which, like every mesh here, also works without a device, for tests).
    //
    // Files are read through a callback, so the SAME code serves the engine (a path in the project, see EngineAssetBridge),
    // the editor and the tests (bytes from memory).
    // ==================================================================
    namespace TerrainBuilder
    {
        // "the bytes of this stored path" -> false when it cannot be read
        using FileReader = std::function<bool(const std::string& storedPath, std::vector<uint8_t>& bytes)>;

        // Reads a file exactly as named (relative to the working directory). A FileReader for code that has no project root.
        bool ReadFile(const std::string& path, std::vector<uint8_t>& bytes);

        // Writes a file exactly as named, creating its folder. It writes "<path>.tmp" first and only when that is complete replaces the
        // target, so a crash or a full disk costs the new file, never the old one. False (with 'error') when it fails.
        bool WriteFile(const std::string& path, const std::vector<uint8_t>& bytes, std::string* error);

        // The 24-byte header of a file written by TerrainFile::Write: false when there is no such file or it is not ours.
        bool PeekTerrainRevision(const std::string& path, uint32_t& revision, uint32_t* fileVersion = nullptr);

        // A heightmap picture. Raw ".r16" / ".raw" (16-bit little endian, square: what terrain tools export) is read here; every
        // other name is an image file (PNG ...) and goes through ImageDecode::DecodeGray16Memory.
        struct Heightmap
        {
            uint32_t width = 0, height = 0;
            std::vector<uint16_t> samples;     // width * height, row 0 = the top of the picture
        };
        bool DecodeHeightmap(const std::string& name, const std::vector<uint8_t>& bytes, Heightmap& out, std::string* error);

        // The ground as a heightmap picture: DecodeHeightmap and Heightfield::FillFromGrid16 in reverse, for terrain tools and for
        // other projects. One 16-bit value per sample, row 0 = the far side (+z), 0 = the lowest ground and 65535 the highest. The
        // picture holds no metres: 'baseHeight' and 'heightScale' are the "Black is" / "White is" that bring the ground back. Holes,
        // paint and plants are not in it.
        struct ExportedHeightmap
        {
            std::vector<uint8_t> bytes;                     // the whole file
            float baseHeight = 0.0f, heightScale = 0.0f;    // metres: of value 0, and from there to 65535
        };
        // 'name' decides the format: ".r16" / ".raw" (16-bit little endian; only a square ground, since the file says no size) or
        // else a 16-bit grey PNG. False with 'error' filled when the ground cannot be written in that format.
        bool EncodeHeightmap(const std::string& name, const Heightfield& ground, ExportedHeightmap& out, std::string* error);

        // The ground for 'settings' (sanitised first: see TerrainSettings::Sanitize). null, with 'error' filled, when it cannot
        // be built: no heightmap named, a file that cannot be read or decoded, a picture smaller than 2 x 2.
        // 'splat' (optional) receives the texture layers painted on a Source::Data ground (a copy of its own, null when there are none); it is
        // always null for the other sources.
        // 'foliage' (optional) receives what was scattered on it, in the same way.
        std::shared_ptr<Heightfield> BuildHeightfield(TerrainSettings settings, const FileReader& reader, std::string* error,
                                                      std::shared_ptr<Splatmap>* splat = nullptr, std::shared_ptr<FoliageMap>* foliage = nullptr);

        // The ground and its chunk meshes (settings.chunkCells wide), and its painted texture layers with the two images they are drawn from
        // (see TerrainBuild). 'device' may be null (meshes and images with no GPU: what tests use).
        // 'previous' (optional) are terrains that are about to be replaced (undo, the end of a play session): a chunk mesh whose ground did
        // not change and paint images whose weights did not change are taken over from them, not made again.
        TerrainBuild Build(const TerrainSettings& settings, const FileReader& reader, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                           const std::vector<TerrainPrevious>* previous = nullptr);

        // A ground cut into chunks (TerrainChunks::Split) with one mesh per chunk. Together the meshes cover exactly the ground that
        // Mesh::CreateTerrain would draw as one, with no overlap and, because neighbours build their shared border from the same
        // numbers, no seam. 'device' may be null.
        using ChunkMesh = TerrainChunkMesh;
        // Gives every chunk that has none its coarser meshes (TerrainLod). BuildChunkMeshes does this itself; a sculpt stroke drops
        // them for the chunks it touches (the ground is changing) and calls this when it ends.
        void BuildLods(std::vector<ChunkMesh>& chunks, const Heightfield& ground, float uvRepeat,
                       const std::shared_ptr<RHI::IGraphicsDevice>& device);

        std::vector<ChunkMesh> BuildChunkMeshes(const Heightfield& ground, uint32_t chunkCells, float uvRepeat,
                                                const std::shared_ptr<RHI::IGraphicsDevice>& device);
    }
}
