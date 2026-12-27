// The cooked texture cache, without a GPU (the CPU's BC7 encoder): a texture is prepared from its file the first time and from
// its cooked copy after that; a changed file or setting finds no copy; BC7 levels have the right size; what cannot be
// compressed stays RGBA8; a broken cooked file is not used.
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureSettings.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

// an uncompressed 32-bit TGA, top-left origin; 'shade' changes the pixels
static void WriteTga(const fs::path& path, int width, int height, int shade)
{
    std::vector<uint8_t> file(18, 0);
    file[2] = 2;                                   // uncompressed true colour
    file[12] = uint8_t(width & 0xff);  file[13] = uint8_t(width >> 8);
    file[14] = uint8_t(height & 0xff); file[15] = uint8_t(height >> 8);
    file[16] = 32;                                 // bits per pixel
    file[17] = 0x28;                               // 8 alpha bits, top-left origin
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            file.push_back(uint8_t((x * 4 + shade) & 0xff));       // B
            file.push_back(uint8_t((y * 4) & 0xff));               // G
            file.push_back(uint8_t((shade * 3) & 0xff));           // R
            file.push_back(255);                                   // A
        }
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
}

static size_t Bc7Bytes(uint32_t w, uint32_t h, uint32_t mips)
{
    size_t total = 0;
    for (uint32_t i = 0; i < mips; ++i)
    {
        total += size_t((std::max)(1u, (w + 3) / 4)) * (std::max)(1u, (h + 3) / 4) * 16;
        w = (std::max)(1u, w / 2);
        h = (std::max)(1u, h / 2);
    }
    return total;
}

// Only the end of a cooked file: the levels are the ones of the whole, and a file that is cut short is not used
static void TestParts(const fs::path& root)
{
    const fs::path image = root / "src" / "wide.tga";
    WriteTga(image, 256, 128, 40);
    const PreparedImage made = ImageLoader::PrepareTexture2D(image.string(), TextureColorSpace::SRGB);
    const std::string file = (root / "cache" / "wide.dds").string();
    PreparedImage packed = made;
    CHECK(TextureCache::CompressBC7(packed, nullptr) && TextureCache::Write(file, packed));
    for (const PreparedImage* whole : { &packed })
        for (uint32_t level = 0; level < whole->mipLevels; ++level)
        {
            PreparedImage part;
            part.colorSpace = TextureColorSpace::SRGB;
            CHECK(TextureCache::ReadLevels(file, level, part));
            CHECK(part.width == 256 && part.height == 128 && part.mipLevels == 9 && part.format == whole->format && part.alpha == whole->alpha && part.fromCache);
            CHECK(part.firstLevel == (std::min)(level, 5u));                        // 8 x 4 is the last a compressed texture can begin with
            const uint64_t bytes = TextureCache::BytesFrom(part.format, 256, 128, 9, part.firstLevel);
            CHECK(part.data.size() == bytes && std::equal(part.data.begin(), part.data.end(), whole->data.end() - static_cast<ptrdiff_t>(bytes)));
        }
    PreparedImage part;
    part.colorSpace = TextureColorSpace::SRGB;
    CHECK(TextureCache::ReadSmall(file, 64, part) && part.firstLevel == 2 && TextureCache::ReadSmall(file, 4096, part) && part.firstLevel == 0);
    CHECK(TextureCache::BytesFrom(packed.format, 256, 128, 9, 0) == packed.data.size() && Bc7Bytes(256, 128, 9) == packed.data.size());
    fs::resize_file(file, fs::file_size(file) - 16);
    CHECK(!TextureCache::ReadLevels(file, 3, part) && part.firstLevel == 0);
    CHECK(!TextureCache::ReadLevels((root / "cache" / "none.dds").string(), 3, part) && !TextureCache::ReadLevels(image.string(), 0, part));
}

// The size a picture's own settings give it (TextureSettings), beside what a model asks for
static void TestSettings(const fs::path& root)
{
    std::vector<std::string> problems;
    CHECK(TextureSettings::Parse("# x\nmax_size = 512\r\n\n", &problems).maxSize == 512 && problems.empty());
    CHECK(TextureSettings::Parse("max_size=500\ncolour=red\nnothing\n", &problems).IsDefault() && problems.size() == 3);
    CHECK(TextureSettings::Parse(TextureSettings{ 2048 }.Format()) == TextureSettings{ 2048 });
    CHECK(TextureSettings::Smaller(0, 0) == 0 && TextureSettings::Smaller(0, 256) == 256 && TextureSettings::Smaller(512, 256) == 256 && TextureSettings::Smaller(128, 0) == 128);

    const std::string image = (root / "src" / "limited.tga").string();
    WriteTga(image, 256, 256, 7);
    CHECK(TextureSettings::LoadFor(image).IsDefault() && TextureSettings::SaveFor(image, { 128 }) && fs::exists(image + ".import") && TextureSettings::LoadFor(image).maxSize == 128);
    CHECK(ImageLoader::PrepareTexture2D(image, TextureColorSpace::SRGB).width == 128);
    CHECK(ImageLoader::PrepareTexture2D(image, TextureColorSpace::SRGB, true, 64).width == 64 && ImageLoader::PrepareTexture2D(image, TextureColorSpace::SRGB, true, 1024).width == 128);
    CHECK(TextureSettings::SaveFor(image, {}) && !fs::exists(image + ".import") && ImageLoader::PrepareTexture2D(image, TextureColorSpace::SRGB).width == 256);
}

int main()
{
    const fs::path root = fs::temp_directory_path() / "dxengine_texture_cache_tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "src");
    const fs::path image = root / "src" / "bricks.tga";
    WriteTga(image, 64, 64, 10);

    // ---- off: nothing is cooked, the file is decoded and mipped
    TextureCache::SetDirectory("");
    CHECK(TextureCache::CookedFileFor(image.string(), TextureColorSpace::SRGB, 0, true).empty());
    PreparedImage plain = ImageLoader::PrepareTexture2D(image.string(), TextureColorSpace::SRGB);
    CHECK(plain.ok() && !plain.fromCache && plain.cookedFile.empty());
    CHECK(plain.format == RHI::TextureFormat::RGBA8_SRGB && plain.width == 64 && plain.mipLevels == 7);

    // ---- on: the cooked file's name depends on everything the result depends on
    TextureCache::SetDirectory((root / "cache").generic_string());
    TextureCache::ResetStats();
    const std::string cooked = TextureCache::CookedFileFor(image.string(), TextureColorSpace::SRGB, 0, true);
    CHECK(!cooked.empty() && cooked.find("bricks-") != std::string::npos);
    CHECK(cooked != TextureCache::CookedFileFor(image.string(), TextureColorSpace::Linear, 0, true));
    CHECK(cooked != TextureCache::CookedFileFor(image.string(), TextureColorSpace::SRGB, 32, true));
    CHECK(cooked != TextureCache::CookedFileFor(image.string(), TextureColorSpace::SRGB, 0, false));
    CHECK(TextureCache::CookedFileFor((root / "src" / "missing.tga").string(), TextureColorSpace::SRGB, 0, true).empty());

    // ---- the first time: decoded, then compressed (CPU) and written
    PreparedImage first = ImageLoader::PrepareTexture2D(image.string(), TextureColorSpace::SRGB);
    CHECK(first.ok() && !first.fromCache && first.cookedFile == cooked);
    CHECK(TextureCache::CompressBC7(first, nullptr));
    CHECK(first.format == RHI::TextureFormat::BC7_SRGB && first.width == 64 && first.height == 64 && first.mipLevels == 7);
    CHECK(first.data.size() == Bc7Bytes(64, 64, 7));                    // every level, down to 1x1 (one block each)
    CHECK(TextureCache::Write(first.cookedFile, first));
    CHECK(fs::is_regular_file(cooked) && std::none_of(fs::directory_iterator(fs::path(cooked).parent_path()), fs::directory_iterator(), [](const fs::directory_entry& e) { return e.path().extension() == ".tmp"; }));

    // ---- several threads that cook the same picture at once: every one of them has it, and one good file is left
    {
        const TextureCache::Stats soFar = TextureCache::GetStats();
        const std::string same = (root / "cache" / "same.dds").generic_string();
        std::atomic<int> had{ 0 };
        std::vector<std::thread> writers;
        for (int t = 0; t < 4; ++t)
            writers.emplace_back([&] { for (int i = 0; i < 25; ++i) { std::string why; if (TextureCache::Write(same, first, &why)) ++had; else std::printf("%s\n", why.c_str()); } });
        for (std::thread& t : writers) t.join();
        PreparedImage back;
        CHECK(had == 100 && TextureCache::Read(same, back) && back.data == first.data);
        CHECK(std::distance(fs::directory_iterator(root / "cache"), fs::directory_iterator()) == 2);
        fs::remove(same);
        TextureCache::ResetStats();
        CHECK(soFar.written == 1 && soFar.compressed == 1 && soFar.onGpu == 0);
    }

    // ---- the second time: read back as it was written, nothing decoded
    PreparedImage second = ImageLoader::PrepareTexture2D(image.string(), TextureColorSpace::SRGB);
    CHECK(second.ok() && second.fromCache && second.name == image.string());
    CHECK(second.format == first.format && second.width == 64 && second.mipLevels == 7 && second.data == first.data);
    const TextureCache::Stats stats = TextureCache::GetStats();
    CHECK(stats.read == 1 && stats.written == 0 && stats.compressed == 0);

    // ---- a changed file has another cooked name: it is decoded again (the old copy is never read stale)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    WriteTga(image, 64, 32, 99);
    PreparedImage changed = ImageLoader::PrepareTexture2D(image.string(), TextureColorSpace::SRGB);
    CHECK(changed.ok() && !changed.fromCache && changed.cookedFile != cooked && changed.height == 32);

    // ---- linear data: BC7 without sRGB
    PreparedImage data = ImageLoader::PrepareTexture2D(image.string(), TextureColorSpace::Linear);
    CHECK(TextureCache::CompressBC7(data, nullptr) && data.format == RHI::TextureFormat::BC7_UNORM);

    // ---- sides that are not multiples of 4: not compressed (D3D11 would refuse the texture), stored as RGBA8
    const fs::path odd = root / "src" / "odd.tga";
    WriteTga(odd, 30, 18, 5);
    PreparedImage oddImage = ImageLoader::PrepareTexture2D(odd.string(), TextureColorSpace::SRGB);
    std::string why;
    CHECK(oddImage.ok() && !TextureCache::CompressBC7(oddImage, nullptr, &why) && !why.empty());
    CHECK(oddImage.format == RHI::TextureFormat::RGBA8_SRGB);
    CHECK(TextureCache::Write(oddImage.cookedFile, oddImage));
    PreparedImage oddAgain = ImageLoader::PrepareTexture2D(odd.string(), TextureColorSpace::SRGB);
    CHECK(oddAgain.fromCache && oddAgain.format == RHI::TextureFormat::RGBA8_SRGB && oddAgain.data == oddImage.data);

    // ---- a broken cooked file is not used: the source is decoded instead
    { std::ofstream(oddAgain.cookedFile, std::ios::binary | std::ios::trunc) << "not a dds file"; }
    PreparedImage afterBreak = ImageLoader::PrepareTexture2D(odd.string(), TextureColorSpace::SRGB);
    CHECK(afterBreak.ok() && !afterBreak.fromCache);

    // ---- a picture inside a model file: named by its bytes, not by the model
    {
        std::ifstream in(odd, std::ios::binary);
        const std::string held((std::istreambuf_iterator<char>(in)), {});
        const auto* data8 = reinterpret_cast<const uint8_t*>(held.data());
        PreparedImage inside = ImageLoader::PrepareFromMemory(data8, held.size(), "ship.glb*0", TextureColorSpace::SRGB);
        CHECK(inside.ok() && !inside.fromCache && inside.width == 30 && inside.cookedFile.find("embedded-") != std::string::npos);
        CHECK(TextureCache::Write(inside.cookedFile, inside));
        PreparedImage again = ImageLoader::PrepareFromMemory(data8, held.size(), "boat.glb*3", TextureColorSpace::SRGB);
        CHECK(again.ok() && again.fromCache && again.name == "boat.glb*3" && again.data == inside.data);
        CHECK(!ImageLoader::PrepareFromMemory(data8, held.size(), "ship.glb*0", TextureColorSpace::Linear).fromCache);
        CHECK(!ImageLoader::PrepareFromMemory(data8, held.size(), "ship.glb*0", TextureColorSpace::SRGB, true, 16).fromCache);
        CHECK(!ImageLoader::PrepareFromMemory(reinterpret_cast<const uint8_t*>("no picture at all"), 17, "bad", TextureColorSpace::SRGB).ok());
        PreparedImage raw = ImageLoader::PrepareFromRGBA8(std::vector<uint8_t>(8 * 8 * 4, 120), 8, 8, "raw", TextureColorSpace::SRGB);
        CHECK(raw.ok() && raw.mipLevels == 4 && !raw.cookedFile.empty());
    }

    // ---- what a colour picture's alpha says is in its cooked copy, compressed or not; a copy that does not say it is cooked again
    for (const uint32_t side : { 64u, 30u })
    {
        CHECK(second.alpha == RHI::TextureAlpha::Opaque && data.alpha == RHI::TextureAlpha::Unknown);
        std::vector<uint8_t> leaf(size_t(side) * side * 4, 200);
        for (uint32_t y = 0; y < side; ++y)
            for (uint32_t x = 0; x < side; ++x) leaf[(size_t(y) * side + x) * 4 + 3] = x < side / 2 ? 255 : 0;
        PreparedImage made = ImageLoader::PrepareFromRGBA8(leaf, side, side, "leaf", TextureColorSpace::SRGB);
        CHECK(made.ok() && !made.fromCache && made.alpha == RHI::TextureAlpha::Cutout);
        CHECK(TextureCache::CompressBC7(made, nullptr) == (side == 64) && made.alpha == RHI::TextureAlpha::Cutout);
        CHECK(TextureCache::Write(made.cookedFile, made));
        CHECK(ImageLoader::PrepareFromRGBA8(leaf, side, side, "leaf", TextureColorSpace::SRGB).alpha == RHI::TextureAlpha::Cutout);
        PreparedImage old = made;
        old.alpha = RHI::TextureAlpha::Unknown;                       // as they were written before
        CHECK(TextureCache::Write(made.cookedFile, old));
        const PreparedImage again = ImageLoader::PrepareFromRGBA8(leaf, side, side, "leaf", TextureColorSpace::SRGB);
        CHECK(again.ok() && !again.fromCache && again.alpha == RHI::TextureAlpha::Cutout && again.cookedFile == made.cookedFile);
    }

    // ---- a missing source: an error, not an exception
    TestParts(root);
    TestSettings(root);

    PreparedImage missing = ImageLoader::PrepareTexture2D((root / "src" / "missing.tga").string(), TextureColorSpace::SRGB);
    CHECK(!missing.ok() && !missing.error.empty());

    TextureCache::SetDirectory("");
    fs::remove_all(root, ec);
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return 1; }
    std::printf("texture_cache_tests: all passed\n");
    return 0;
}
