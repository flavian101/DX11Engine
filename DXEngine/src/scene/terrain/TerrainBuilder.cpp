#include "dxpch.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainSplatGpu.h"
#include "scene/terrain/Heightfield.h"
#include "scene/foliage/FoliageModels.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageDecode.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include "scene/terrain/TerrainParallel.h"
#include <filesystem>
#include <fstream>
#include <numeric>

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

        // ---- the little of PNG that a 16-bit grey picture needs (the image library here only writes 8 bits) ----
        uint32_t Crc32(const uint8_t* data, size_t size)
        {
            uint32_t crc = 0xFFFFFFFFu;
            for (size_t i = 0; i < size; ++i)
            {
                crc ^= data[i];
                for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
            }
            return ~crc;
        }

        void PutBig32(std::vector<uint8_t>& out, uint32_t v)
        {
            for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(v >> shift));
        }

        void PutChunk(std::vector<uint8_t>& png, const char* type, const std::vector<uint8_t>& data)
        {
            PutBig32(png, static_cast<uint32_t>(data.size()));
            const size_t start = png.size();                        // the check sum covers the type and the data
            png.insert(png.end(), type, type + 4);
            png.insert(png.end(), data.begin(), data.end());
            PutBig32(png, Crc32(png.data() + start, png.size() - start));
        }

        std::vector<uint8_t> Png16(uint32_t width, uint32_t height, const std::vector<uint16_t>& samples)
        {
            std::vector<uint8_t> rows;                              // each row: filter 0 (none), then the values, high byte first
            rows.reserve(height * (1 + static_cast<size_t>(width) * 2));
            for (uint32_t y = 0; y < height; ++y)
            {
                rows.push_back(0);
                for (uint32_t x = 0; x < width; ++x)
                {
                    const uint16_t v = samples[static_cast<size_t>(y) * width + x];
                    rows.push_back(static_cast<uint8_t>(v >> 8));
                    rows.push_back(static_cast<uint8_t>(v & 0xFF));
                }
            }

            // a zlib stream of stored (not compressed) blocks: a heightmap is at most a few megabytes
            std::vector<uint8_t> stream{ 0x78, 0x01 };
            for (size_t at = 0; at < rows.size();)
            {
                const size_t length = std::min<size_t>(rows.size() - at, 65535);
                stream.push_back(at + length == rows.size() ? 1 : 0);         // the last block says so
                for (const size_t v : { length, ~length })
                {
                    stream.push_back(static_cast<uint8_t>(v & 0xFF));
                    stream.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
                }
                stream.insert(stream.end(), rows.begin() + at, rows.begin() + at + length);
                at += length;
            }
            uint32_t a = 1, b = 0;                                  // Adler-32 of the rows
            for (const uint8_t byte : rows)
            {
                a = (a + byte) % 65521u;
                b = (b + a) % 65521u;
            }
            PutBig32(stream, (b << 16) | a);

            std::vector<uint8_t> header;
            PutBig32(header, width);
            PutBig32(header, height);
            header.insert(header.end(), { 16, 0, 0, 0, 0 });        // 16 bits, grey, the standard compression / filter, not interlaced

            std::vector<uint8_t> png{ 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
            PutChunk(png, "IHDR", header);
            PutChunk(png, "IDAT", stream);
            PutChunk(png, "IEND", {});
            return png;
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

    bool EncodeHeightmap(const std::string& name, const Heightfield& ground, ExportedHeightmap& out, std::string* error)
    {
        out = ExportedHeightmap{};
        const uint32_t columns = ground.Columns(), rows = ground.Rows();
        const std::string ext = LowerExtension(name);
        const bool raw = ext == ".r16" || ext == ".raw";
        if (raw && columns != rows)
        {
            Fail(error, "a raw file cannot say its size, so it takes only a square ground (this one is " + std::to_string(columns) + " x "
                        + std::to_string(rows) + "): export a .png");
            return false;
        }

        float lowest = 0.0f, highest = 0.0f;
        ground.RangeIn(0, 0, columns - 1, rows - 1, lowest, highest);
        out.baseHeight = lowest;
        out.heightScale = highest - lowest;

        std::vector<uint16_t> samples(static_cast<size_t>(columns) * rows, 0);
        if (out.heightScale > 0.0f)
            for (uint32_t row = 0; row < rows; ++row)
                for (uint32_t column = 0; column < columns; ++column)
                {
                    const float share = std::clamp((ground.At(column, row) - lowest) / out.heightScale, 0.0f, 1.0f);
                    // the picture's top row is the far side: rows run against it
                    samples[static_cast<size_t>(rows - 1 - row) * columns + column] = static_cast<uint16_t>(std::lround(share * 65535.0f));
                }

        if (!raw)
        {
            out.bytes = Png16(columns, rows, samples);
            return true;
        }
        out.bytes.reserve(samples.size() * 2);
        for (const uint16_t v : samples)
        {
            out.bytes.push_back(static_cast<uint8_t>(v & 0xFF));
            out.bytes.push_back(static_cast<uint8_t>(v >> 8));
        }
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
        ForEachPart(chunks.begin(), chunks.end(), [&](ChunkMesh& chunk)
        {
            if (chunk.lods[0].mesh) return;
            // a coarse level would cover up a hole: a chunk with one is always drawn in full
            const TerrainChunk& c = chunk.chunk;
            if (ground.HasHolesIn(c.firstColumn, c.firstRow, c.firstColumn + c.columns - 2, c.firstRow + c.rows - 2)) return;
            float error = 0.0f;
            for (uint32_t level = 0; level < kTerrainCoarseLevels; ++level)
            {
                const std::vector<uint32_t> triangles = TerrainChunks::LodTriangles(chunk.chunk.columns, chunk.chunk.rows, 2u << level);
                if (triangles.empty()) break;                 // too small for this level, and so for the coarser ones
                auto resource = MeshResource::CreateTerrainChunk("Terrain chunk, coarse", ground, chunk.chunk, uvRepeat, triangles);
                error = std::max(error, TerrainChunks::LodError(ground, chunk.chunk, triangles));    // never less than the finer level's
                chunk.lods[level] = TerrainLod{ std::make_shared<Mesh>(std::move(resource), device), error };
            }
        });
    }

    std::vector<ChunkMesh> BuildChunkMeshes(const Heightfield& ground, uint32_t chunkCells, float uvRepeat,
                                            const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        std::vector<ChunkMesh> meshes;
        const std::vector<TerrainChunk> chunks = TerrainChunks::Split(ground, chunkCells);
        meshes.resize(chunks.size());
        std::vector<size_t> order(chunks.size());
        std::iota(order.begin(), order.end(), size_t{ 0 });
        ForEachPart(order.begin(), order.end(), [&](size_t i)
        {
            meshes[i] = ChunkMesh{ chunks[i], Mesh::CreateTerrainChunk(device, ground, chunks[i], uvRepeat) };
        });
        for (const ChunkMesh& made : meshes)
            if (!made.mesh) return {};                  // all or nothing: a terrain with a hole in it is worse than none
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
