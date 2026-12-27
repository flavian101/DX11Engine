#pragma once
#include "RHI/GraphicsTypes.h"
#include "resources/material/MaterialSlots.h"   // TextureColorSpace
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // A 2D texture made ready on the CPU, every mip level back to back (what RHI::TextureDesc::initialData takes): decoded and
    // mipped from its file, or read from the cooked cache. Making one needs no device, so many can be made at once on worker
    // threads; ImageLoader::CreatePrepared then compresses (on the GPU), stores the cooked copy and uploads it.
    struct PreparedImage
    {
        std::string        name;                 // the texture's debug name: the source file (scene files name textures by it)
        TextureColorSpace  colorSpace = TextureColorSpace::Linear;
        RHI::TextureFormat format = RHI::TextureFormat::RGBA8_UNORM;
        uint32_t           width = 0;
        uint32_t           height = 0;
        uint32_t           mipLevels = 0;
        RHI::TextureAlpha  alpha = RHI::TextureAlpha::Unknown;      // of a colour picture (sRGB): kept in its cooked copy too
        uint32_t           firstLevel = 0;       // 'data' begins at this level (width, height and mipLevels are the whole picture's): TextureStreaming
        std::vector<uint8_t> data;

        // How it was asked for, to read it again another time
        uint32_t           sizeCap = 0;          // the caller's (a model's import setting), without the picture's own (TextureSettings)
        bool               mips = true;
        bool               streams = false;      // only a part of it needs to be there

        std::string cookedFile;                  // where its cooked copy belongs ("" = the cache is off, or the source has no file)
        bool        fromCache = false;           // read from 'cookedFile': nothing is left to do but upload it
        std::string error;                       // why there is no image

        bool ok() const { return error.empty() && !data.empty() && width > 0 && height > 0 && mipLevels > 0; }
    };
}
