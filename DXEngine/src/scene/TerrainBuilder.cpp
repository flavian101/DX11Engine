#include "dxpch.h"
#include "TerrainBuilder.h"
#include "Heightfield.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageDecode.h"
#include <algorithm>
#include <cctype>
#include <cmath>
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

    std::shared_ptr<Heightfield> BuildHeightfield(TerrainSettings settings, const FileReader& reader, std::string* error)
    {
        settings.Sanitize();

        if (settings.source == TerrainSettings::Source::Noise)
        {
            auto field = std::make_shared<Heightfield>(settings.columns, settings.rows, settings.spacing);
            field->FillNoise(settings.seed, settings.amplitude, settings.featureSize, settings.octaves);
            return field;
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
        return meshes;
    }

    TerrainBuild Build(const TerrainSettings& settings, const FileReader& reader, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        TerrainBuild result;
        TerrainSettings clean = settings;
        clean.Sanitize();
        result.heightfield = BuildHeightfield(clean, reader, &result.error);
        if (!result.heightfield) return result;
        result.mesh = Mesh::CreateTerrain(device, *result.heightfield, clean.uvRepeat);
        if (!result.mesh) { result.error = "the terrain mesh could not be created"; result.heightfield.reset(); }
        return result;
    }
}
