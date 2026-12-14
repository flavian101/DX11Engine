#include "dxpch.h"
#include "TerrainBuilder.h"
#include "TerrainData.h"
#include "TerrainSplatGpu.h"
#include "Heightfield.h"
#include "FoliageModels.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageDecode.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace DXEngine::TerrainBuilder
{
    namespace
    {
        std::string LowerExtension(const std::string& name)
        {
            const size_t dot = name.find_last_of('.');
            if (dot == std::string::npos) return {};
            std::string ext = name.substr(dot);
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return ext;
        }

        void Fail(std::string* error, const std::string& message)
        {
            if (error) *error = message;
        }
    }

    bool ReadFile(const std::string& path, std::vector<uint8_t>& bytes)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) return false;
        const std::streamsize size = file.tellg();
        if (size < 0) return false;
        bytes.resize(static_cast<size_t>(size));
        file.seekg(0);
        return size == 0 || static_cast<bool>(file.read(reinterpret_cast<char*>(bytes.data()), size));
    }

    bool WriteFile(const std::string& path, const std::vector<uint8_t>& bytes, std::string* error)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path target(path);
        if (target.has_parent_path()) fs::create_directories(target.parent_path(), ec);
        if (ec) { Fail(error, "could not create the folder '" + target.parent_path().string() + "': " + ec.message()); return false; }

        const fs::path temp = fs::path(path + ".tmp");
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) { Fail(error, "could not write '" + temp.string() + "'"); return false; }
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            out.flush();
            if (!out) { fs::remove(temp, ec); Fail(error, "could not write '" + temp.string() + "' (disk full?)"); return false; }
        }
        fs::rename(temp, target, ec);                         // replaces an existing file
        if (ec)
        {
            fs::remove(target, ec);                           // (some systems refuse to rename over a file)
            ec.clear();
            fs::rename(temp, target, ec);
            if (ec) { fs::remove(temp, ec); Fail(error, "could not replace '" + path + "': " + ec.message()); return false; }
        }
        return true;
    }

    bool PeekTerrainRevision(const std::string& path, uint32_t& revision, uint32_t* fileVersion)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        uint8_t header[12] = {};
        in.read(reinterpret_cast<char*>(header), sizeof header);
        if (in.gcount() != static_cast<std::streamsize>(sizeof header)) return false;
        const auto u32 = [&](int at) { return uint32_t(header[at]) | uint32_t(header[at + 1]) << 8 | uint32_t(header[at + 2]) << 16 | uint32_t(header[at + 3]) << 24; };
        if (u32(0) != 0x52545844u) return false;               // "DXTR"
        revision = u32(8);
        if (fileVersion) *fileVersion = u32(4);
        return true;
    }

    bool DecodeHeightmap(const std::string& name, const std::vector<uint8_t>& bytes, Heightmap& out, std::string* error)
    {
        out = Heightmap{};
        if (bytes.empty()) { Fail(error, "the heightmap '" + name + "' is empty"); return false; }

        const std::string ext = LowerExtension(name);
        if (ext == ".r16" || ext == ".raw")
        {
            // raw 16-bit, little endian, square: the side is what the byte count allows
            const size_t count = bytes.size() / 2;
            const size_t side = static_cast<size_t>(std::llround(std::sqrt(static_cast<double>(count))));
            if (bytes.size() % 2 != 0 || side * side != count || side < 2)
            {
                Fail(error, "the heightmap '" + name + "' is not a square 16-bit raw file (" + std::to_string(bytes.size()) + " bytes)");
                return false;
            }
            out.width = out.height = static_cast<uint32_t>(side);
            out.samples.resize(count);
            for (size_t i = 0; i < count; ++i)
                out.samples[i] = static_cast<uint16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8));      // little endian, on any machine
            return true;
        }

        const ImageDecode::Gray16Image image = ImageDecode::DecodeGray16Memory(bytes.data(), bytes.size(), name);
        if (!image.ok()) { Fail(error, image.error.empty() ? "could not decode '" + name + "'" : image.error); return false; }
        if (image.width < 2 || image.height < 2)
        {
            Fail(error, "the heightmap '" + name + "' is " + std::to_string(image.width) + " x " + std::to_string(image.height) + ": it needs at least 2 x 2");
            return false;
        }
        out.width = static_cast<uint32_t>(image.width);
        out.height = static_cast<uint32_t>(image.height);
        out.samples = image.samples;
        return true;
    }

    std::shared_ptr<Heightfield> BuildHeightfield(TerrainSettings settings, const FileReader& reader, std::string* error,
                                                  std::shared_ptr<Splatmap>* splat, std::shared_ptr<FoliageMap>* foliage)
    {
        settings.Sanitize();
        if (splat) splat->reset();
        if (foliage) foliage->reset();

        if (settings.source == TerrainSettings::Source::Noise)
        {
            auto field = std::make_shared<Heightfield>(settings.columns, settings.rows, settings.spacing);
            field->FillNoise(settings.seed, settings.amplitude, settings.featureSize, settings.octaves);
            return field;
        }

        if (settings.source == TerrainSettings::Source::Data)
        {
            if (settings.dataId == 0) { Fail(error, "the sculpted terrain has no ground (no data id)"); return nullptr; }
            TerrainDataStore& store = TerrainDataStore::Instance();
            if (const auto kept = store.Get(settings.dataId, settings.revision))
            {
                if (splat)
                    if (const auto layers = store.GetSplat(settings.dataId, settings.revision)) *splat = std::make_shared<Splatmap>(*layers);
                if (foliage)
                    if (const auto plants = store.GetFoliage(settings.dataId, settings.revision)) *foliage = std::make_shared<FoliageMap>(*plants);
                return std::make_shared<Heightfield>(*kept);                         // a copy that shares every tile: cheap
            }

            // not in memory (a new session): the file the last save wrote
            const std::string file = TerrainFile::PathFor(settings.dataId);
            std::vector<uint8_t> bytes;
            if (!reader || !reader(file, bytes)) { Fail(error, "the sculpted ground '" + file + "' is not in memory and could not be read"); return nullptr; }
            TerrainFile::Loaded loaded = TerrainFile::Read(bytes);
            if (!loaded.ok()) { Fail(error, "'" + file + "': " + loaded.error); return nullptr; }
            store.Put(settings.dataId, settings.revision, *loaded.ground, loaded.splat.get(), loaded.foliage.get());   // under the revision the scene names
            if (foliage) *foliage = loaded.foliage;
            if (splat) *splat = loaded.splat;
            return loaded.ground;
        }

        if (settings.heightmap.empty()) { Fail(error, "the terrain has no heightmap file"); return nullptr; }
        if (!reader) { Fail(error, "the heightmap '" + settings.heightmap + "' cannot be read here"); return nullptr; }

        std::vector<uint8_t> bytes;
        if (!reader(settings.heightmap, bytes)) { Fail(error, "the heightmap '" + settings.heightmap + "' could not be read"); return nullptr; }

        Heightmap picture;
        if (!DecodeHeightmap(settings.heightmap, bytes, picture, error)) return nullptr;

        // 0 = as many samples as the picture has (within the limits: a bigger picture is sampled down)
        const uint32_t columns = settings.columns != 0 ? settings.columns : std::clamp(picture.width,  TerrainSettings::kMinSamples, TerrainSettings::kMaxSamples);
        const uint32_t rows    = settings.rows    != 0 ? settings.rows    : std::clamp(picture.height, TerrainSettings::kMinSamples, TerrainSettings::kMaxSamples);
        auto field = std::make_shared<Heightfield>(columns, rows, settings.spacing);
        field->FillFromGrid16(picture.samples.data(), picture.width, picture.height, settings.baseHeight, settings.heightScale);
        return field;
    }

    void BuildLods(std::vector<ChunkMesh>& chunks, const Heightfield& ground, float uvRepeat,
                   const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        for (ChunkMesh& chunk : chunks)
        {
            if (chunk.lods[0].mesh) continue;
            // a coarse level would cover up a hole: a chunk with one is always drawn in full
            const TerrainChunk& c = chunk.chunk;
            if (ground.HasHolesIn(c.firstColumn, c.firstRow, c.firstColumn + c.columns - 2, c.firstRow + c.rows - 2)) continue;
            float error = 0.0f;
            for (uint32_t level = 0; level < kTerrainCoarseLevels; ++level)
            {
                const std::vector<uint32_t> triangles = TerrainChunks::LodTriangles(chunk.chunk.columns, chunk.chunk.rows, 2u << level);
                if (triangles.empty()) break;                 // too small for this level, and so for the coarser ones
                auto resource = MeshResource::CreateTerrainChunk("Terrain chunk, coarse", ground, chunk.chunk, uvRepeat, triangles);
                error = std::max(error, TerrainChunks::LodError(ground, chunk.chunk, triangles));    // never less than the finer level's
                chunk.lods[level] = TerrainLod{ std::make_shared<Mesh>(std::move(resource), device), error };
            }
        }
    }

    std::vector<ChunkMesh> BuildChunkMeshes(const Heightfield& ground, uint32_t chunkCells, float uvRepeat,
                                            const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        std::vector<ChunkMesh> meshes;
        const std::vector<TerrainChunk> chunks = TerrainChunks::Split(ground, chunkCells);
        meshes.reserve(chunks.size());
        for (const TerrainChunk& chunk : chunks)
        {
            std::shared_ptr<Mesh> mesh = Mesh::CreateTerrainChunk(device, ground, chunk, uvRepeat);
            if (!mesh) return {};                       // all or nothing: a terrain with a hole in it is worse than none
            meshes.push_back(ChunkMesh{ chunk, std::move(mesh) });
        }
        BuildLods(meshes, ground, uvRepeat, device);
        return meshes;
    }

    namespace
    {
        // The chunk meshes of 'ground', taking over those of a previous terrain where the ground under them did not change.
        std::vector<ChunkMesh> MeshesFor(const Heightfield& ground, const TerrainSettings& clean, const std::vector<TerrainPrevious>* previous,
                                         const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            std::vector<const TerrainPrevious*> usable;      // same grid and same mesh settings; the same data first
            if (previous)
                for (const TerrainPrevious& p : *previous)
                    if (p.built.heightfield && p.settings.uvRepeat == clean.uvRepeat
                        && TerrainChunks::ClampCells(p.settings.chunkCells) == TerrainChunks::ClampCells(clean.chunkCells))
                        usable.push_back(&p);
            if (usable.empty()) return BuildChunkMeshes(ground, clean.chunkCells, clean.uvRepeat, device);
            std::stable_partition(usable.begin(), usable.end(), [&](const TerrainPrevious* p) { return p->settings.dataId == clean.dataId; });

            std::vector<ChunkMesh> meshes;
            const std::vector<TerrainChunk> chunks = TerrainChunks::Split(ground, clean.chunkCells);
            meshes.reserve(chunks.size());
            for (size_t i = 0; i < chunks.size(); ++i)
            {
                const TerrainChunk& chunk = chunks[i];
                // its own samples and one around them: a normal looks at its neighbours
                const uint32_t column0 = chunk.firstColumn > 0 ? chunk.firstColumn - 1 : 0, row0 = chunk.firstRow > 0 ? chunk.firstRow - 1 : 0;
                const uint32_t column1 = chunk.firstColumn + chunk.columns, row1 = chunk.firstRow + chunk.rows;
                ChunkMesh made{ chunk, nullptr };
                for (const TerrainPrevious* p : usable)
                    if (i < p->built.chunks.size() && p->built.chunks[i].mesh && ground.SameIn(*p->built.heightfield, column0, row0, column1, row1))
                    {
                        made = p->built.chunks[i];                  // the same ground: its meshes, all levels
                        break;
                    }
                if (!made.mesh) made.mesh = Mesh::CreateTerrainChunk(device, ground, chunk, clean.uvRepeat);
                if (!made.mesh) return {};
                meshes.push_back(std::move(made));
            }
            BuildLods(meshes, ground, clean.uvRepeat, device);          // those taken over have theirs already
            return meshes;
        }
    }

    TerrainBuild Build(const TerrainSettings& settings, const FileReader& reader, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                       const std::vector<TerrainPrevious>* previous)
    {
        TerrainBuild result;
        TerrainSettings clean = settings;
        clean.Sanitize();
        result.heightfield = BuildHeightfield(clean, reader, &result.error, &result.splat, &result.foliage);
        if (!result.heightfield) return result;
        if (result.splat && (result.splat->Columns() != result.heightfield->Columns() || result.splat->Rows() != result.heightfield->Rows()))
            result.splat.reset();                                  // not this ground's grid: never trust it
        result.chunks = MeshesFor(*result.heightfield, clean, previous, device);
        if (result.chunks.empty()) { result.error = "the terrain mesh could not be created"; result.heightfield.reset(); result.splat.reset(); return result; }
        if (result.foliage)
        {
            if (previous)
                for (const TerrainPrevious& p : *previous)
                    if (p.built.foliageModels) { result.foliageModels = p.built.foliageModels; break; }      // they are all the same four
            if (!result.foliageModels) result.foliageModels = CreateFoliageModels(device);
        }
        if (result.splat)
        {
            if (previous)
                for (const TerrainPrevious& p : *previous)
                    if (p.built.splat && p.built.splatTextures[0] && p.built.splatTextures[1] && result.splat->SameAs(*p.built.splat))
                    {
                        result.splatTextures = p.built.splatTextures;       // the same paint: the same images
                        break;
                    }
            if (!result.splatTextures[0]) TerrainSplatGpu::Upload(*result.splat, device, result.splatTextures);
        }
        return result;
    }
}
