#include "dxpch.h"
#include "TerrainLayerArrays.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include "core/Log.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageMips.h"
#include "resources/texture/TextureCache.h"
#include "scene/Scene.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>

bool DXEngine::TerrainLayerArraySet::Lost() const { return (color && color->ContentsLost()) || (surface && surface->ContentsLost()); }

namespace DXEngine::TerrainLayerArrays
{
    namespace
    {
        // A layer image's file: the name its texture was loaded under. "" when there is no image.
        std::string FileOf(const std::shared_ptr<RHI::ITexture>& texture) { return texture ? texture->GetDebugName() : std::string(); }

        uint32_t PowerOfTwoAtLeast(uint32_t v)
        {
            uint32_t p = 1;
            while (p < v && p < (1u << 15)) p <<= 1;
            return p;
        }

        // One slice of one array: the level-0 pixels (size x size), mipped afterwards.
        struct Slice
        {
            std::vector<uint8_t> color, surface;
            bool hasColor = false, hasSurface = false, hasHeight = false;
            std::vector<std::string> problems;
        };

        // 'file' decoded and brought to size x size; empty when there is no file or it cannot be read (said in 'problems').
        std::vector<uint8_t> Load(const std::string& file, uint32_t size, TextureColorSpace space, const Reader& read, std::vector<std::string>& problems)
        {
            if (file.empty()) return {};
            ImageDecode::Image image = read(file, space);
            if (!image.ok())
            {
                problems.push_back("'" + file + "': " + (image.error.empty() ? std::string("cannot be read") : image.error));
                return {};
            }
            return ImageMips::Resize(std::move(image.rgba), static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height), size, size, space);
        }

        Slice MakeSlice(const TerrainLayer& layer, uint32_t size, const Reader& read)
        {
            Slice s;
            const size_t pixels = static_cast<size_t>(size) * size;
            s.color.assign(pixels * 4, 128);                         // grey, height one half
            s.surface.resize(pixels * 4);
            for (size_t p = 0; p < pixels; ++p)                      // flat normal, roughness and occlusion 1 (the layer's numbers decide)
            {
                s.surface[p * 4 + 0] = 128; s.surface[p * 4 + 1] = 128; s.surface[p * 4 + 2] = 255; s.surface[p * 4 + 3] = 255;
            }
            // one channel of a map into one channel of the slice ('from' 0..3 of the decoded image)
            const auto put = [&](std::vector<uint8_t>& into, const std::vector<uint8_t>& image, uint32_t from, uint32_t to)
            {
                for (size_t p = 0; p < pixels; ++p) into[p * 4 + to] = image[p * 4 + from];
            };
            if (const auto colour = Load(FileOf(layer.albedo), size, TextureColorSpace::SRGB, read, s.problems); !colour.empty())
            {
                for (uint32_t c = 0; c < 3; ++c) put(s.color, colour, c, c);
                s.hasColor = true;
            }
            if (const auto height = Load(FileOf(layer.heightMap), size, TextureColorSpace::Linear, read, s.problems); !height.empty())
            {
                put(s.color, height, 0, 3);
                s.hasHeight = true;
            }
            if (const auto normal = Load(FileOf(layer.normal), size, TextureColorSpace::Linear, read, s.problems); !normal.empty())
            {
                put(s.surface, normal, 0, 0);
                put(s.surface, normal, 1, 1);
                s.hasSurface = true;
            }
            if (const auto rough = Load(FileOf(layer.roughnessMap), size, TextureColorSpace::Linear, read, s.problems); !rough.empty())
            {
                put(s.surface, rough, 0, 2);
                s.hasSurface = true;
            }
            if (const auto occlusion = Load(FileOf(layer.occlusionMap), size, TextureColorSpace::Linear, read, s.problems); !occlusion.empty())
            {
                put(s.surface, occlusion, 0, 3);
                s.hasSurface = true;
            }
            return s;
        }

        bool AnyImage(const TerrainLayer& l)
        {
            return l.albedo || l.normal || l.roughnessMap || l.occlusionMap || l.heightMap;
        }

        // The largest side of any layer image (their textures know it without reading a file), as a power of two, at most 'maxSize'.
        uint32_t SliceSize(const std::vector<TerrainLayer>& layers, uint32_t maxSize)
        {
            uint32_t largest = 0;
            for (const TerrainLayer& l : layers)
                for (const auto* t : { &l.albedo, &l.normal, &l.roughnessMap, &l.occlusionMap, &l.heightMap })
                    if (*t) largest = std::max({ largest, (*t)->GetWidth(), (*t)->GetHeight() });
            return std::min(PowerOfTwoAtLeast(std::max(largest, 4u)), std::max(maxSize, 4u));
        }

        std::map<std::string, std::weak_ptr<const TerrainLayerArraySet>>& Shared()
        {
            static std::map<std::string, std::weak_ptr<const TerrainLayerArraySet>> sets;   // (the main thread's: WorldSystems)
            return sets;
        }
    }

    std::array<SliceRange, 4> Ranges(const TerrainComponent& terrain)
    {
        std::array<SliceRange, 4> ranges{};
        uint32_t next = 0;
        const auto place = [&](uint32_t set, const std::vector<TerrainLayer>& layers)
        {
            if (!std::any_of(layers.begin(), layers.end(), AnyImage)) return;
            ranges[set] = SliceRange{ next, static_cast<uint32_t>(std::min<size_t>(layers.size(), TerrainLayers::kMaxLayers)) };
            next += ranges[set].count;
        };
        place(0, terrain.layers);
        for (size_t s = 0; s < terrain.blends.size() && s < TerrainBlend::kMaxSets; ++s) place(static_cast<uint32_t>(s + 1), terrain.blends[s].layers);
        return ranges;
    }

    std::vector<TerrainLayer> AllLayers(const TerrainComponent& terrain)
    {
        const std::array<SliceRange, 4> ranges = Ranges(terrain);
        std::vector<TerrainLayer> all;
        for (uint32_t s = 0; s < ranges.size(); ++s)
        {
            if (ranges[s].count == 0) continue;
            const std::vector<TerrainLayer>& layers = s == 0 ? terrain.layers : terrain.blends[s - 1].layers;
            all.insert(all.end(), layers.begin(), layers.begin() + ranges[s].count);
        }
        return all;
    }

    Slices Prepare(const std::vector<TerrainLayer>& layers, uint32_t maxSize, const Reader& read)
    {
        Slices out;
        if (layers.empty() || !std::any_of(layers.begin(), layers.end(), AnyImage)) return out;
        out.count = static_cast<uint32_t>(std::min<size_t>(layers.size(), kMaxSlices));
        out.size = SliceSize(layers, maxSize);

        std::vector<Slice> slices(out.count);
        JobSystem::Get().ParallelFor(out.count, [&](size_t i) { slices[i] = MakeSlice(layers[i], out.size, read); });

        for (uint32_t i = 0; i < out.count; ++i)
        {
            Slice& s = slices[i];
            out.mips = ImageMips::AppendMipChain(s.color, out.size, out.size, TextureColorSpace::SRGB);     // (alpha, the height, as numbers)
            ImageMips::AppendMipChain(s.surface, out.size, out.size, TextureColorSpace::Linear);
            out.color.insert(out.color.end(), s.color.begin(), s.color.end());
            out.surface.insert(out.surface.end(), s.surface.begin(), s.surface.end());
            if (s.hasColor) out.colorMask |= 1u << i;
            if (s.hasSurface) out.surfaceMask |= 1u << i;
            if (s.hasHeight) out.heightMask |= 1u << i;
            out.problems.insert(out.problems.end(), s.problems.begin(), s.problems.end());
        }
        return out;
    }

    namespace
    {
        struct KeptHeader
        {
            uint32_t magic = 0x414C5844, version = 1;            // "DXLA"
            uint32_t size = 0, mips = 0, count = 0, colorMask = 0, surfaceMask = 0, heightMask = 0;
            uint64_t bytes = 0;                                  // of each of the two arrays
        };
        constexpr const char* kKeptExtension = ".layers";

        // "" when they are not kept
        std::string KeptFile(const std::vector<TerrainLayer>& layers, uint32_t maxSize)
        {
            const std::string folder = TextureCache::Directory();
            if (folder.empty()) return {};
            std::string all = std::to_string(SliceSize(layers, maxSize));
            for (const TerrainLayer& l : layers)
                for (const auto* t : { &l.albedo, &l.normal, &l.roughnessMap, &l.occlusionMap, &l.heightMap })
                {
                    const std::string file = FileOf(*t);
                    const std::string name = file.empty() ? std::string() : TextureCache::CookedNameFor(file, TextureColorSpace::Linear, 0, true, false);
                    if (!file.empty() && name.empty()) return {};          // it is not there
                    all += "|" + name;
                }
            uint64_t a = 0xcbf29ce484222325ull, b = 0x9ae16a3b2f90404full;
            for (const char c : all) { a = (a ^ static_cast<uint8_t>(c)) * 0x100000001b3ull; b = (b ^ static_cast<uint8_t>(c)) * 0x880355f21e6d1965ull; b ^= b >> 47; }
            char name[48];
            std::snprintf(name, sizeof name, "terrain-%016llx%016llx", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
            return folder + "/" + name + kKeptExtension;
        }

        bool ReadKept(const std::string& file, Slices& out)
        {
            std::ifstream in(std::filesystem::path(file), std::ios::binary | std::ios::ate);
            if (!in) return false;
            const uint64_t length = static_cast<uint64_t>(in.tellg());
            in.seekg(0);
            KeptHeader h;
            const KeptHeader right;
            if (length < sizeof h || !in.read(reinterpret_cast<char*>(&h), sizeof h)) return false;
            uint64_t slice = 0;
            for (uint32_t s = h.size, m = 0; m < h.mips && m < 16; ++m, s = std::max(s / 2, 1u)) slice += static_cast<uint64_t>(s) * s * 4;
            if (h.magic != right.magic || h.version != right.version || h.size == 0 || h.size > (1u << 15) || h.mips == 0 || h.mips > 16 || h.count == 0 || h.count > kMaxSlices
                || h.bytes != slice * h.count || length != sizeof h + 2 * h.bytes) return false;
            Slices s;
            s.size = h.size; s.mips = h.mips; s.count = h.count;
            s.colorMask = h.colorMask; s.surfaceMask = h.surfaceMask; s.heightMask = h.heightMask;
            s.color.resize(h.bytes);
            s.surface.resize(h.bytes);
            if (!in.read(reinterpret_cast<char*>(s.color.data()), static_cast<std::streamsize>(h.bytes))
                || !in.read(reinterpret_cast<char*>(s.surface.data()), static_cast<std::streamsize>(h.bytes))) return false;
            out = std::move(s);
            return true;
        }

        void WriteKept(const std::string& file, const Slices& s)
        {
            namespace fs = std::filesystem;
            const fs::path to(file);
            fs::path half = to;
            half += ".tmp";
            std::error_code ec;
            fs::create_directories(to.parent_path(), ec);
            // They are large, and every change of a layer's image makes another: only the last few stay.
            constexpr size_t kStay = 4;
            std::vector<std::pair<fs::file_time_type, fs::path>> old;
            for (fs::directory_iterator it(to.parent_path(), ec), end; !ec && it != end; it.increment(ec))
                if (it->path().extension() == kKeptExtension) { std::error_code e; old.push_back({ it->last_write_time(e), it->path() }); }
            std::sort(old.begin(), old.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            for (size_t i = kStay - 1; i < old.size(); ++i) fs::remove(old[i].second, ec);

            KeptHeader h;
            h.size = s.size; h.mips = s.mips; h.count = s.count;
            h.colorMask = s.colorMask; h.surfaceMask = s.surfaceMask; h.heightMask = s.heightMask;
            h.bytes = s.color.size();
            bool good = false;
            {
                std::ofstream out(half, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(&h), sizeof h);
                out.write(reinterpret_cast<const char*>(s.color.data()), static_cast<std::streamsize>(s.color.size()));
                out.write(reinterpret_cast<const char*>(s.surface.data()), static_cast<std::streamsize>(s.surface.size()));
                out.close();
                good = !out.fail();
            }
            if (good) fs::rename(half, to, ec);
            if (!good || ec) fs::remove(half, ec);               // (they are made again next time)
        }
    }

    Slices PrepareKept(const std::vector<TerrainLayer>& layers, uint32_t maxSize)
    {
        if (!std::any_of(layers.begin(), layers.end(), AnyImage)) return {};
        const std::string file = KeptFile(layers, maxSize);
        Slices slices;
        if (!file.empty() && ReadKept(file, slices)) return slices;
        const LoadProgress::Scope progress("preparing the ground's layers");
        slices = Prepare(layers, maxSize, [](const std::string& path, TextureColorSpace space) { return ImageDecode::DecodeFile(path, space); });
        if (!file.empty() && slices.count > 0 && slices.problems.empty()) WriteKept(file, slices);
        return slices;
    }

    std::string KeyOf(const std::vector<TerrainLayer>& layers, uint32_t maxSize)
    {
        if (!std::any_of(layers.begin(), layers.end(), AnyImage)) return {};
        std::string key = std::to_string(maxSize);
        for (const TerrainLayer& l : layers)
            for (const auto* t : { &l.albedo, &l.normal, &l.roughnessMap, &l.occlusionMap, &l.heightMap })
                if (key += "|" + FileOf(*t); *t) key += "@" + std::to_string((*t)->GetWidth()) + "x" + std::to_string((*t)->GetHeight());      // (its settings may change)
        return key;
    }

    std::shared_ptr<const TerrainLayerArraySet> Get(const std::vector<TerrainLayer>& layers, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                                                    uint32_t maxSize)
    {
        const std::string key = KeyOf(layers, maxSize);
        if (key.empty() || !device) return nullptr;
        if (auto shared = Shared()[key].lock(); shared && !shared->Lost()) return shared;

        const Slices slices = PrepareKept(layers, maxSize);
        if (slices.count == 0) return nullptr;
        auto set = std::make_shared<TerrainLayerArraySet>();
        set->slices = slices.count;
        set->size = slices.size;
        set->colorMask = slices.colorMask;
        set->surfaceMask = slices.surfaceMask;
        set->heightMask = slices.heightMask;
        set->problems = slices.problems;
        for (const std::string& p : slices.problems) Log::Warning("Terrain", "a layer image " + p + ": the layer shows without it");

        const auto make = [&](const std::vector<uint8_t>& pixels, RHI::TextureFormat format, const char* name)
        {
            RHI::TextureDesc desc;
            desc.type = RHI::TextureType::Texture2DArray;
            desc.format = format;
            desc.width = desc.height = slices.size;
            desc.mipLevels = slices.mips;
            desc.arraySize = slices.count;
            desc.initialData = pixels.data();
            desc.makerRefills = true;                            // (a hundred megabytes, and kept in a file)
            desc.debugName = name;
            try { return device->CreateTexture(desc); }
            catch (const std::exception& e) { Log::Error("Terrain", std::string("the layer textures could not be made: ") + e.what()); return std::shared_ptr<RHI::ITexture>(); }
        };
        set->color = make(slices.color, RHI::TextureFormat::RGBA8_SRGB, "Terrain layer colour + height");
        set->surface = make(slices.surface, RHI::TextureFormat::RGBA8_UNORM, "Terrain layer normal + roughness + occlusion");
        if (!set->color || !set->surface) return nullptr;
        Log::Trace("Terrain", "made the layer arrays: " + std::to_string(set->slices) + " slices of " + std::to_string(set->size) + " px");

        Shared()[key] = set;
        std::erase_if(Shared(), [](const auto& entry) { return entry.second.expired(); });     // sets nobody holds any more
        return set;
    }

    void Bind(const TerrainComponent& terrain, TerrainRuntime& now, Material& material, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        const std::vector<TerrainLayer> all = AllLayers(terrain);
        const std::string key = KeyOf(all, kDefaultSize);
        if (key != now.layerArraysKey || (now.layerArrays && now.layerArrays->Lost()))
        {
            now.layerArrays = Get(all, device, kDefaultSize);
            now.layerArraysKey = key;            // also when it failed: tried again when the layers change, not every frame
        }
        const TerrainLayerArraySet* set = now.layerArrays.get();
        const std::shared_ptr<RHI::ITexture> color = set ? set->color : nullptr, surface = set ? set->surface : nullptr;
        if (material.GetTexture(TextureSlot::TerrainLayerColor) != color) material.SetTexture(TextureSlot::TerrainLayerColor, color);
        if (material.GetTexture(TextureSlot::TerrainLayerSurface) != surface) material.SetTexture(TextureSlot::TerrainLayerSurface, surface);

        // the material carries the terrain's OWN layers' part (the other biomes' is in the terrain's draw: SceneExtraction)
        const uint32_t own = set ? Ranges(terrain)[0].count : 0;
        const uint32_t ownBits = (1u << own) - 1u;
        const DirectX::XMFLOAT4 info{ terrain.heightBlend, set ? static_cast<float>(set->colorMask & ownBits) : 0.0f,
                                      set ? static_cast<float>(set->surfaceMask & ownBits) : 0.0f, static_cast<float>(own) + 0.5f * std::clamp(terrain.variation, 0.0f, 0.99f) };
        const DirectX::XMFLOAT4& shown = material.GetProperties().terrainLayers;
        if (shown.x != info.x || shown.y != info.y || shown.z != info.z || shown.w != info.w) material.SetTerrainLayers(info);
    }

    void Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        for (auto [entity, terrain, renderer] : scene.Registry().view<TerrainComponent, MeshRendererComponent>().each())
            if (!terrain.layers.empty() && !renderer.materials.empty() && renderer.materials[0]
                && renderer.materials[0]->GetShadingModel() == ShadingModel::Terrain)
                Bind(terrain, RuntimeOf<TerrainComponent>(scene.Registry(), entity), *renderer.materials[0], device);
    }
}
