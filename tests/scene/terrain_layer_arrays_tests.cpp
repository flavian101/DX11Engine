// TerrainLayerArrays: a terrain's layers packed into two texture arrays (colour + height, normal + roughness + occlusion). The pixels are made
// on the CPU (Prepare), so this needs no GPU and no files: the layers' textures are stand-ins with a name and a size, the reader is a map.
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageMips.h"
#include "resources/texture/TextureCache.h"
#include "scene/Components.h"
#include "scene/terrain/TerrainLayerArrays.h"
#include "scene/terrain/TerrainLayers.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// A texture that is only a name and a size: what the arrays need to know of a layer image before reading its file.
struct NamedTexture : RHI::ITexture
{
    NamedTexture(std::string n, uint32_t s) : name(std::move(n)), size(s) {}
    std::string name;
    uint32_t size;
    const std::string& GetDebugName() const override { return name; }
    void SetDebugName(const std::string& n) override { name = n; }
    uint64_t GetGPUHandle() const override { return 0; }
    size_t GetMemoryUsage() const override { return 0; }
    bool IsValid() const override { return true; }
    RHI::TextureType GetType() const override { return RHI::TextureType::Texture2D; }
    RHI::TextureFormat GetFormat() const override { return RHI::TextureFormat::RGBA8_UNORM; }
    uint32_t GetWidth() const override { return size; }
    uint32_t GetHeight() const override { return size; }
    uint32_t GetDepth() const override { return 1; }
    uint32_t GetMipLevels() const override { return 1; }
    uint32_t GetArraySize() const override { return 1; }
    uint32_t GetSampleCount() const override { return 1; }
    bool Update(const void*, uint32_t, uint32_t) override { return true; }
    bool GenerateMips() override { return true; }
    bool ReadPixels(void*, uint32_t, uint32_t) override { return false; }
    void* GetNativeHandle() const override { return nullptr; }
};

static ImageDecode::Image Solid(int size, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255)
{
    ImageDecode::Image image;
    image.width = image.height = size;
    for (int i = 0; i < size * size; ++i) image.rgba.insert(image.rgba.end(), { r, g, b, a });
    return image;
}

static std::shared_ptr<RHI::ITexture> Named(const char* name, uint32_t size) { return std::make_shared<NamedTexture>(name, size); }

// The bytes of one slice's level 0 in an array of 'size' with 'mips' levels.
static size_t SliceBytes(uint32_t size, uint32_t mips)
{
    size_t bytes = 0;
    for (uint32_t m = 0, s = size; m < mips; ++m, s = std::max(1u, s / 2)) bytes += static_cast<size_t>(s) * s * 4;
    return bytes;
}

static void TestNoImagesNoArrays()
{
    std::vector<TerrainLayer> layers = { TerrainLayers::MakeDefault(0), TerrainLayers::MakeDefault(1) };
    CHECK(TerrainLayerArrays::KeyOf(layers, 1024).empty());
    const auto slices = TerrainLayerArrays::Prepare(layers, 1024, [](const std::string&, TextureColorSpace) { return ImageDecode::Image(); });
    CHECK(slices.count == 0 && slices.color.empty());
}

static void TestTheSlicesArePacked()
{
    std::map<std::string, ImageDecode::Image> files = {
        { "grass.png",  Solid(4, 200, 10, 10) },            // red-ish colour
        { "height.png", Solid(4, 230, 230, 230) },          // the height map: its red channel
        { "normal.png", Solid(8, 40, 220, 255) },           // a tilted normal (its x and y are kept, z is rebuilt)
        { "rough.png",  Solid(8, 70, 70, 70) },
    };
    std::vector<TerrainLayer> layers = { TerrainLayers::MakeDefault(0), TerrainLayers::MakeDefault(1), TerrainLayers::MakeDefault(2) };
    layers[0].albedo = Named("grass.png", 4);
    layers[0].heightMap = Named("height.png", 4);
    layers[1].normal = Named("normal.png", 8);
    layers[1].roughnessMap = Named("rough.png", 8);
    layers[2].albedo = Named("missing.png", 2);              // a file that cannot be read: it counts as no image
    const auto read = [&](const std::string& path, TextureColorSpace) { const auto it = files.find(path); return it != files.end() ? it->second : ImageDecode::Image{}; };

    const auto s = TerrainLayerArrays::Prepare(layers, 1024, read);
    CHECK(s.count == 3 && s.size == 8 && s.mips == 4);                    // the largest image, 8 px: 8, 4, 2, 1
    CHECK(s.colorMask == 1u && s.surfaceMask == 2u && s.heightMask == 1u);
    CHECK(s.problems.size() == 1 && s.problems[0].find("missing.png") != std::string::npos);
    const size_t slice = SliceBytes(8, 4);
    CHECK(s.color.size() == slice * 3 && s.surface.size() == slice * 3);
    if (s.color.size() != slice * 3 || s.surface.size() != slice * 3) return;

    // layer 0: its colour, and its height in alpha (a solid image stays solid however it is resized)
    CHECK(s.color[0] == 200 && s.color[1] == 10 && s.color[3] == 230);
    // layer 1: no colour image (grey, the shader shows its flat colour) and the neutral height; its normal's x / y and roughness map
    CHECK(s.color[slice + 0] == 128 && s.color[slice + 3] == 128);
    CHECK(s.surface[slice + 0] == 40 && s.surface[slice + 1] == 220 && s.surface[slice + 2] == 70 && s.surface[slice + 3] == 255);
    // layer 0's surface is neutral: a flat normal, roughness and occlusion 1
    CHECK(s.surface[0] == 128 && s.surface[1] == 128 && s.surface[2] == 255 && s.surface[3] == 255);

    // the same images: the same key; another image: another key (and a smaller cap is part of it)
    CHECK(TerrainLayerArrays::KeyOf(layers, 1024) == TerrainLayerArrays::KeyOf(layers, 1024));
    const std::string before = TerrainLayerArrays::KeyOf(layers, 1024);
    layers[1].occlusionMap = Named("ao.png", 8);
    CHECK(TerrainLayerArrays::KeyOf(layers, 1024) != before && TerrainLayerArrays::KeyOf(layers, 512) != TerrainLayerArrays::KeyOf(layers, 1024));

    // a size cap: bigger images are brought down to it
    files["big.png"] = Solid(64, 1, 2, 3);
    layers[2].albedo = Named("big.png", 64);
    CHECK(TerrainLayerArrays::Prepare(layers, 16, read).size == 16);
}

static void TestResize()
{
    const ImageDecode::Image four = Solid(4, 10, 20, 30, 40);
    const auto two = ImageMips::Resize(four.rgba, 4, 4, 2, 2, TextureColorSpace::Linear);       // halving
    CHECK(two.size() == 16 && two[0] == 10 && two[3] == 40);
    const auto up = ImageMips::Resize(four.rgba, 4, 4, 6, 6, TextureColorSpace::SRGB);          // bilinear, up
    CHECK(up.size() == 6 * 6 * 4 && up[1] == 20 && up[3] == 40);
    CHECK(ImageMips::Resize({}, 0, 0, 2, 2, TextureColorSpace::Linear).empty());
}

// Without a device there are no arrays, but the material still gets the terrain's numbers: its blending and no images.
static void TestBindWithoutAGpu()
{
    TerrainComponent terrain;
    TerrainRuntime now;
    terrain.layers = { TerrainLayers::MakeDefault(0) };
    terrain.layers[0].albedo = Named("grass.png", 4);
    terrain.heightBlend = 0.8f;
    Material material("ground", ShadingModel::Terrain);
    TerrainLayerArrays::Bind(terrain, now, material, nullptr);
    CHECK(!material.GetTexture(TextureSlot::TerrainLayerColor) && !material.GetTexture(TextureSlot::TerrainLayerSurface));
    CHECK(material.GetProperties().terrainLayers.x == 0.8f && material.GetProperties().terrainLayers.w == 0.0f);
    CHECK(now.layerArraysKey == TerrainLayerArrays::KeyOf(terrain.layers, TerrainLayerArrays::kDefaultSize));    // not tried every frame

    // natural variation travels as the fraction beside the bits of the layers with maps of their own, and never becomes one of them
    terrain.variation = 0.6f;
    TerrainLayerArrays::Bind(terrain, now, material, nullptr);
    CHECK(std::fabs(material.GetProperties().terrainLayers.w - 0.3f) < 1e-5f);
    terrain.variation = 1.0f;
    TerrainLayerArrays::Bind(terrain, now, material, nullptr);
    CHECK(material.GetProperties().terrainLayers.w < 0.5f);
    terrain.variation = 0.0f;
    TerrainLayerArrays::Bind(terrain, now, material, nullptr);
    CHECK(material.GetProperties().terrainLayers.w == 0.0f);

    // the layer's roughness reaches the material (SyncMaterial), the old per-layer image slots stay empty
    terrain.layers[0].roughness = 0.4f;
    TerrainLayers::SyncMaterial(terrain.layers, material);
    CHECK(material.GetProperties().terrainColor[0].w == 0.4f && !material.GetTexture(TerrainAlbedoSlot(0)));
}

// The finished pixels are kept on disk: made once, read after that, made again when an image changes or the file is damaged
static void TestKept()
{
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dxengine_layer_arrays_tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "src");
    const auto tga = [&](const char* name, uint8_t shade, int size)
    {
        std::vector<char> file(18, 0);
        file[2] = 2; file[12] = file[14] = static_cast<char>(size); file[16] = 32; file[17] = 0x28;
        for (int i = 0; i < size * size; ++i) file.insert(file.end(), { static_cast<char>(shade), static_cast<char>(i), 10, static_cast<char>(255) });
        std::ofstream(root / "src" / name, std::ios::binary | std::ios::trunc).write(file.data(), static_cast<std::streamsize>(file.size()));
        return (root / "src" / name).generic_string();
    };
    const std::string grass = tga("grass.tga", 200, 16), bump = tga("bump.tga", 90, 16);
    std::vector<TerrainLayer> layers = { TerrainLayers::MakeDefault(0), TerrainLayers::MakeDefault(1) };
    layers[0].albedo = Named(grass.c_str(), 16);
    layers[1].normal = Named(bump.c_str(), 16);
    const auto keptFiles = [&]
    {
        std::vector<fs::path> files;
        for (fs::directory_iterator it(root / "cache", ec), end; !ec && it != end; it.increment(ec)) files.push_back(it->path());
        return files;
    };

    const auto plain = TerrainLayerArrays::PrepareKept(layers, 1024);           // no folder: made, nothing written
    CHECK(plain.count == 2 && plain.problems.empty() && keptFiles().empty());
    TextureCache::SetDirectory((root / "cache").generic_string());
    const auto same = [&](const TerrainLayerArrays::Slices& s)
    {
        return s.count == plain.count && s.size == plain.size && s.mips == plain.mips && s.color == plain.color && s.surface == plain.surface
            && s.colorMask == plain.colorMask && s.surfaceMask == plain.surfaceMask && s.heightMask == plain.heightMask;
    };
    CHECK(same(TerrainLayerArrays::PrepareKept(layers, 1024)) && keptFiles().size() == 1);
    // it is read: a mark put into the file comes back
    {
        const fs::path file = keptFiles().at(0);
        const auto length = static_cast<std::streamoff>(fs::file_size(file));
        { std::fstream f(file, std::ios::binary | std::ios::in | std::ios::out); f.seekp(length - 1); f.put(77); }
        const auto marked = TerrainLayerArrays::PrepareKept(layers, 1024);
        CHECK(marked.color == plain.color && marked.surface.back() == 77);
        fs::resize_file(file, static_cast<uintmax_t>(length) - 5);               // cut off: made again
        CHECK(same(TerrainLayerArrays::PrepareKept(layers, 1024)) && static_cast<std::streamoff>(fs::file_size(file)) == length);
    }
    // a changed image; one that is gone; and only the last few stay
    tga("grass.tga", 40, 8);
    CHECK(TerrainLayerArrays::PrepareKept(layers, 1024).color != plain.color && keptFiles().size() == 2);
    for (int i = 0; i < 6; ++i) { tga("grass.tga", static_cast<uint8_t>(i), 9 + i); TerrainLayerArrays::PrepareKept(layers, 1024); }
    CHECK(keptFiles().size() == 4);
    fs::remove(root / "src" / "grass.tga");
    CHECK(TerrainLayerArrays::PrepareKept(layers, 1024).problems.size() == 1 && keptFiles().size() == 4);

    TextureCache::SetDirectory("");
    fs::remove_all(root, ec);
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "no images: no arrays",                 TestNoImagesNoArrays },
        { "the slices are packed",                TestTheSlicesArePacked },
        { "images are resized",                   TestResize },
        { "bind without a GPU",                   TestBindWithoutAGpu },
        { "kept on disk",                         TestKept },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
