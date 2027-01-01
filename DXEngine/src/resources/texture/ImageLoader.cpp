#include "dxpch.h"
#include "core/Log.h"
#include "ImageLoader.h"
#include "assets/AssetNames.h"
#include "ImageMips.h"

#include "ImageDecode.h"       // the decoding (stb_image, Radiance HDR, OpenEXR) lives there, away from the GPU
#include "TextureCache.h"
#include "TextureSettings.h"
#include "TextureStreaming.h"

#include <algorithm>
#include <filesystem>
#include <vector>

namespace DXEngine
{
    namespace
    {
        void Say(const std::string& msg) { Log::Warning("Texture", msg); }      // (every message here is a texture that could not be read or made)

        // sRGB data is stored in an RGBA8_SRGB texture: the GPU then converts to linear when it samples (and filters in
        // linear). Everything else is plain RGBA8_UNORM.
        RHI::TextureFormat FormatFor(TextureColorSpace colorSpace)
        {
            return colorSpace == TextureColorSpace::SRGB ? RHI::TextureFormat::RGBA8_SRGB : RHI::TextureFormat::RGBA8_UNORM;
        }

        std::shared_ptr<RHI::ITexture> CreateTexture(RHI::IGraphicsDevice& device, const RHI::TextureDesc& desc)
        {
            try
            {
                auto texture = device.CreateTexture(desc);
                if (!texture) Say("device failed to create texture '" + desc.debugName + "'");
                return texture;
            }
            catch (const std::exception& e)      // D3D11Texture reports failure by throwing
            {
                Say("creating '" + desc.debugName + "' failed: " + e.what());
                return nullptr;
            }
        }
    }

    namespace
    {
        // `pixels` holds level 0 (RGBA8). Builds the mip chain in place and creates the texture.
        std::shared_ptr<RHI::ITexture> CreateFromRGBA8(RHI::IGraphicsDevice& device,
                                                       std::vector<uint8_t>& pixels,
                                                       uint32_t width, uint32_t height,
                                                       const std::string& debugName, TextureColorSpace colorSpace,
                                                       bool generateMipChain, uint32_t maxSize = 0)
        {
            ImageMips::ShrinkToFit(pixels, width, height, maxSize, colorSpace);    // a capped texture is its own smaller mip
            RHI::TextureDesc desc;
            desc.type      = RHI::TextureType::Texture2D;
            desc.format    = FormatFor(colorSpace);
            desc.width     = width;
            desc.height    = height;
            desc.mipLevels = generateMipChain ? ImageMips::AppendMipChain(pixels, width, height, colorSpace) : 1;
            desc.initialData = pixels.data();    // complete chain, contiguous: exactly what D3D11Texture expects
            desc.debugName = debugName;
            return CreateTexture(device, desc);
        }

        // Level 0 (RGBA8) -> shrunk to the cap, with its mips, in 'prepared'. Any thread.
        void FillLevels(PreparedImage& prepared, std::vector<uint8_t>& rgba, uint32_t width, uint32_t height, bool generateMipChain, uint32_t maxSize)
        {
            if (prepared.colorSpace == TextureColorSpace::SRGB) prepared.alpha = ImageMips::AlphaOf(rgba, width, height);
            const bool cutout = prepared.alpha == RHI::TextureAlpha::Cutout;
            ImageMips::ShrinkToFit(rgba, width, height, maxSize, prepared.colorSpace, cutout);
            prepared.format = FormatFor(prepared.colorSpace);
            prepared.width = width;
            prepared.height = height;
            prepared.mipLevels = generateMipChain ? ImageMips::AppendMipChain(rgba, width, height, prepared.colorSpace, cutout) : 1;
            if (cutout) ImageMips::KeepCoverage(rgba, width, height, prepared.mipLevels);
            prepared.data = std::move(rgba);
        }
    }

    bool ImageLoader::ReadCooked(PreparedImage& image, std::string* error)
    {
        const TextureStreaming::Settings streaming = TextureStreaming::GetSettings();
        return image.streams && streaming.enabled ? TextureCache::ReadSmall(image.cookedFile, streaming.startSize, image, error)
                                                  : TextureCache::Read(image.cookedFile, image, error);
    }

    PreparedImage ImageLoader::PrepareTexture2D(const std::string& path, TextureColorSpace colorSpace, bool generateMipChain, uint32_t maxSize, bool streams)
    {
        PreparedImage prepared;
        prepared.name = path;
        prepared.colorSpace = colorSpace;
        prepared.sizeCap = maxSize;
        prepared.mips = generateMipChain;
        prepared.streams = streams && generateMipChain;
        maxSize = TextureSettings::Smaller(maxSize, TextureSettings::LoadFor(path).maxSize);
        prepared.cookedFile = TextureCache::CookedFileFor(path, colorSpace, maxSize, generateMipChain);
        if (!prepared.cookedFile.empty() && ReadCooked(prepared))
            return prepared;                                            // cooked before: nothing to decode

        try
        {
            ImageDecode::Image image = ImageDecode::DecodeFile(path, colorSpace);
            if (!image.ok())
            {
                prepared.error = image.error.empty() ? "'" + path + "' could not be decoded" : image.error;
                return prepared;
            }
            FillLevels(prepared, image.rgba, static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height), generateMipChain, maxSize);
        }
        catch (const std::exception& e)                                 // (out of memory on a huge image, say: a job must not throw)
        {
            prepared.error = "'" + path + "': " + e.what();
        }
        return prepared;
    }

    PreparedImage ImageLoader::PrepareFromMemory(const uint8_t* data, size_t sizeBytes, const std::string& debugName, TextureColorSpace colorSpace,
                                                 bool generateMipChain, uint32_t maxSize, bool streams)
    {
        PreparedImage prepared;
        prepared.name = debugName;
        prepared.colorSpace = colorSpace;
        prepared.sizeCap = maxSize;
        prepared.mips = generateMipChain;
        prepared.streams = streams && generateMipChain;
        prepared.cookedFile = TextureCache::CookedFileForBytes(data, sizeBytes, colorSpace, maxSize, generateMipChain);
        if (!prepared.cookedFile.empty() && ReadCooked(prepared))
            return prepared;
        try
        {
            ImageDecode::Image image = ImageDecode::DecodeMemory(data, sizeBytes, debugName, colorSpace);
            if (!image.ok()) { prepared.error = image.error.empty() ? "'" + debugName + "' could not be decoded" : image.error; return prepared; }
            FillLevels(prepared, image.rgba, static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height), generateMipChain, maxSize);
        }
        catch (const std::exception& e) { prepared.error = "'" + debugName + "': " + e.what(); }
        return prepared;
    }

    PreparedImage ImageLoader::PrepareFromRGBA8(std::vector<uint8_t> rgba, uint32_t width, uint32_t height, const std::string& debugName,
                                                TextureColorSpace colorSpace, bool generateMipChain, uint32_t maxSize, bool streams)
    {
        PreparedImage prepared;
        prepared.name = debugName;
        prepared.colorSpace = colorSpace;
        prepared.sizeCap = maxSize;
        prepared.mips = generateMipChain;
        prepared.streams = streams && generateMipChain;
        if (width == 0 || height == 0 || rgba.size() < static_cast<size_t>(width) * height * 4) { prepared.error = "invalid pixel data for '" + debugName + "'"; return prepared; }
        prepared.cookedFile = TextureCache::CookedFileForBytes(rgba.data(), rgba.size(), colorSpace, maxSize, generateMipChain);
        if (!prepared.cookedFile.empty() && ReadCooked(prepared))
            return prepared;
        try { FillLevels(prepared, rgba, width, height, generateMipChain, maxSize); }
        catch (const std::exception& e) { prepared.error = "'" + debugName + "': " + e.what(); }
        return prepared;
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::CreatePrepared(RHI::IGraphicsDevice& device, PreparedImage& image)
    {
        const TextureStreaming::Settings streaming = TextureStreaming::GetSettings();
        auto texture = CreateLevels(device, image, image.streams && streaming.enabled ? streaming.startSize : 0);
        TextureStreaming::Add(texture, image);
        return texture;
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::CreateLevels(RHI::IGraphicsDevice& device, PreparedImage& image, uint32_t largestSide)
    {
        if (!image.ok())
        {
            Say(image.error.empty() ? "no image for '" + image.name + "'" : image.error);
            return nullptr;
        }
        if (!image.fromCache && !image.cookedFile.empty())
        {
            // the first time: compressed on the GPU (when it can be), then kept, so the next load only reads it
            void* native = device.GetAPI() == RHI::GraphicsAPI::DirectX11 ? device.GetnativeDevice() : nullptr;
            const bool wanted = TextureCache::Compression() && image.width % 4 == 0 && image.height % 4 == 0;      // (other sides stay RGBA8)
            // Kept only when it is what the file's name says: a picture that could not be compressed THIS time must not be read as the
            // compressed one ever after.
            std::string error;
            const bool keep = !wanted || (native && TextureCache::CompressBC7(image, native));
            if (keep && !TextureCache::Write(image.cookedFile, image, &error)) Say(error);
            if (!keep || !error.empty()) image.cookedFile.clear();     // there is none
        }

        // (only what can be read again later may be left out)
        const uint32_t had = image.firstLevel;
        if (largestSide > 0 && !image.cookedFile.empty())
            image.firstLevel = std::max(had, TextureCache::StartFor(image.format, image.width, image.height, image.mipLevels,
                                                                    TextureCache::LevelWithin(image.width, image.height, image.mipLevels, largestSide)));
        const auto bytes = [&](uint32_t from) { return TextureCache::BytesFrom(image.format, image.width, image.height, image.mipLevels, from); };

        RHI::TextureDesc desc;
        desc.type        = RHI::TextureType::Texture2D;
        desc.format      = image.format;
        desc.width       = std::max(1u, image.width >> image.firstLevel);
        desc.height      = std::max(1u, image.height >> image.firstLevel);
        desc.mipLevels   = image.mipLevels - image.firstLevel;
        desc.initialData = image.data.data() + (bytes(had) - bytes(image.firstLevel));
        desc.debugName   = image.name;
        desc.firstLevel  = image.firstLevel;
        desc.wholeWidth  = image.width;
        desc.wholeHeight = image.height;
        // After a reset of the graphics card its file is read again (TextureStreaming::Refill); one that has none is kept by the device.
        std::error_code ec;
        desc.makerRefills = !image.cookedFile.empty() || (!image.name.empty() && image.name[0] != '*' && std::filesystem::is_regular_file(image.name, ec));
        auto texture = CreateTexture(device, desc);
        if (texture) texture->SetAlpha(image.alpha);
        image.data.clear();                                             // the GPU has it now
        image.data.shrink_to_fit();
        return texture;
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::LoadTexture2D(RHI::IGraphicsDevice& device,
                                                              const std::string& path,
                                                              TextureColorSpace colorSpace,
                                                              bool generateMipChain, uint32_t maxSize)
    {
        PreparedImage image = PrepareTexture2D(path, colorSpace, generateMipChain, maxSize);
        return CreatePrepared(device, image);
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::LoadTexture2DFromMemory(RHI::IGraphicsDevice& device,
                                                                        const uint8_t* data, size_t sizeBytes,
                                                                        const std::string& debugName,
                                                                        TextureColorSpace colorSpace,
                                                                        bool generateMipChain, uint32_t maxSize)
    {
        ImageDecode::Image image = ImageDecode::DecodeMemory(data, sizeBytes, debugName, colorSpace);
        if (!image.ok())
        {
            Say(image.error);
            return nullptr;
        }
        return CreateFromRGBA8(device, image.rgba, static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height), debugName, colorSpace, generateMipChain, maxSize);
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::CreateTexture2DFromRGBA8(RHI::IGraphicsDevice& device,
                                                                         const uint8_t* rgba,
                                                                         uint32_t width, uint32_t height,
                                                                         const std::string& debugName,
                                                                         TextureColorSpace colorSpace,
                                                                         bool generateMipChain, uint32_t maxSize)
    {
        if (!rgba || width == 0 || height == 0)
        {
            Say("invalid pixel data for '" + debugName + "'");
            return nullptr;
        }
        std::vector<uint8_t> pixels(rgba, rgba + static_cast<size_t>(width) * height * 4);
        return CreateFromRGBA8(device, pixels, width, height, debugName, colorSpace, generateMipChain, maxSize);
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::LoadCubeMap(RHI::IGraphicsDevice& device,
                                                            const std::array<std::string, 6>& facePaths,
                                                            TextureColorSpace colorSpace)
    {
        std::vector<uint8_t> pixels;
        int width = 0, height = 0;

        for (size_t i = 0; i < 6; ++i)
        {
            ImageDecode::Image face = ImageDecode::DecodeFile(facePaths[i], colorSpace);
            if (!face.ok())
            {
                Say("cube face: " + face.error);
                return nullptr;
            }
            if (i == 0) { width = face.width; height = face.height; pixels.reserve(static_cast<size_t>(width) * height * 4 * 6); }
            if (face.width != width || face.height != height)
            {
                Say("cube face '" + facePaths[i] + "' has a different size than the first face");
                return nullptr;
            }
            pixels.insert(pixels.end(), face.rgba.begin(), face.rgba.end());
        }

        RHI::TextureDesc desc;
        desc.type        = RHI::TextureType::TextureCube;
        desc.format      = FormatFor(colorSpace);
        desc.width       = static_cast<uint32_t>(width);
        desc.height      = static_cast<uint32_t>(height);
        desc.mipLevels   = 1;
        desc.arraySize   = 1;                 // the RHI multiplies by 6 for cube maps
        desc.initialData = pixels.data();     // six faces back to back, face i = array slice i
        desc.debugName   = AssetNames::CubeMapName(facePaths);        // "cube:a|b|c|d|e|f": a scene file can load it again

        return CreateTexture(device, desc);
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::CreateSolidColor(RHI::IGraphicsDevice& device,
                                                                 uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                                                                 TextureColorSpace colorSpace)
    {
        const uint8_t pixel[4] = { r, g, b, a };

        RHI::TextureDesc desc;
        desc.type        = RHI::TextureType::Texture2D;
        desc.format      = FormatFor(colorSpace);
        desc.width       = 1;
        desc.height      = 1;
        desc.mipLevels   = 1;
        desc.initialData = pixel;
        desc.debugName   = "SolidColor";

        return CreateTexture(device, desc);
    }

    // ---- the slot table decides the colour space ----
    std::shared_ptr<RHI::ITexture> ImageLoader::LoadForSlot(RHI::IGraphicsDevice& device, const std::string& path,
                                                            TextureSlot slot, bool generateMipChain, bool streams)
    {
        PreparedImage image = PrepareTexture2D(path, MaterialSlots::Info(slot).colorSpace, generateMipChain, 0, streams);
        return CreatePrepared(device, image);
    }

    std::shared_ptr<RHI::ITexture> ImageLoader::LoadCubeMapForSlot(RHI::IGraphicsDevice& device,
                                                                   const std::array<std::string, 6>& facePaths, TextureSlot slot)
    {
        return LoadCubeMap(device, facePaths, MaterialSlots::Info(slot).colorSpace);
    }
}
