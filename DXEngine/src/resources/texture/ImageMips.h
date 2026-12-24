#pragma once
#include "RHI/GraphicsTypes.h"                    // TextureAlpha
#include "resources/material/MaterialSlots.h"     // TextureColorSpace
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // CPU mip-chain generation for RGBA8 images, colour-space aware. Pure: no GPU, no files (unit-tested).
    //
    // Why the colour space matters: an sRGB texture stores gamma-encoded values, and the GPU averages the LINEAR values
    // when it filters. A mip level made by averaging the encoded bytes is darker than that (a black/white checkerboard
    // would shrink to 128 instead of the 188 that is half the light), so a distant tiled floor would look too dark.
    // For sRGB data the downsample therefore decodes, averages and re-encodes. Data textures (normals, roughness, ...)
    // are averaged as plain numbers. Alpha is never gamma-encoded and is always averaged directly.
    // ==================================================================
    namespace ImageMips
    {
        float   SrgbToLinear(uint8_t encoded);        // exact sRGB EOTF: 0..255 -> 0..1
        uint8_t LinearToSrgb(float linear);           // exact sRGB OETF, rounded and clamped: 0..1 -> 0..255

        // Number of levels of a full chain: 1 + floor(log2(max(w, h))).
        uint32_t MipLevelCount(uint32_t width, uint32_t height);

        // `pixels` holds level 0 (width * height * 4 bytes). Appends levels 1..N behind it, each max(1, size / 2) in both
        // directions (the rule D3D11Texture uses for the initial data), and returns the level count.
        // 'cutout': the colour of a pixel counts by its alpha. What is not there has a colour too, often black, which would come out of the
        // smaller levels as a dark rim around every leaf.
        uint32_t AppendMipChain(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, TextureColorSpace colorSpace, bool cutout = false);

        // What the alpha of an RGBA8 picture says. Cutout: it has holes, and what is neither hole nor solid is only the line between them, a
        // few pixels wide. A pane of glass in a solid frame has a whole area of it, so it is Soft.
        RHI::TextureAlpha AlphaOf(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height);

        // For a cut-out with its chain (AppendMipChain). Averaging alpha makes a leaf thinner from level to level, until in the distance
        // nothing of it passes the 0.5 test and trees go bald. This scales the alpha of each level so that as much of it passes as of level 0
        // ("alpha to coverage preserving mips", Castano), and something always does.
        void KeepCoverage(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, uint32_t levels);

        // Halves the image (the same filter as the mips) until neither side is larger than maxSize: a 4096 texture capped at 1024 is
        // the 1024 mip of itself. 0 = no limit. Updates width / height, trims the buffer, and returns how many times it halved.
        uint32_t ShrinkToFit(std::vector<uint8_t>& pixels, uint32_t& width, uint32_t& height, uint32_t maxSize, TextureColorSpace colorSpace,
                             bool cutout = false);
        // The image at exactly newWidth x newHeight: first halved (the mip filter) while it is at least twice as big, then sampled bilinearly,
        // wrapping at the edges (it is a texture that tiles). Light is averaged as light for sRGB colour; data and alpha as plain numbers.
        std::vector<uint8_t> Resize(std::vector<uint8_t> pixels, uint32_t width, uint32_t height, uint32_t newWidth, uint32_t newHeight,
                                    TextureColorSpace colorSpace);
    }
}
