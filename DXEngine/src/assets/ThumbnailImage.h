#pragma once
// ============================================================================
// ThumbnailImage: the CPU side of thumbnails. Pure functions over RGBA8 bytes (no GPU, no engine types, no ImGui), so they are
// tested natively (tests/assets/asset_index_tests.cpp).
//
//   FitInside / Downscale   a picture of any size -> at most 'maxDimension' on its longer side, aspect kept, never enlarged
//   EncodeTga               RGBA8 -> an uncompressed 32-bit TGA (what the disk cache stores: stb_image, which ImageDecode
//                           uses, reads it back; no extra library to write it)
//   ThumbnailFileName       the cache file for one source file: changes when the file's size or time changes
// ============================================================================
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine::Assets
{
    struct Pixels8
    {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> rgba;       // width * height * 4

        bool ok() const { return width > 0 && height > 0 && rgba.size() == size_t(width) * size_t(height) * 4; }
    };

    // The size a width x height picture gets when its longer side may be at most maxDimension: aspect kept, never larger than
    // the original, at least 1 x 1. maxDimension <= 0 gives 1 x 1.
    void FitInside(int width, int height, int maxDimension, int& outWidth, int& outHeight);

    // Area-average (box) downscale. A picture that already fits is returned as it is. Bad input (null, zero size) gives an
    // empty result (ok() is false).
    Pixels8 Downscale(const uint8_t* rgba, int width, int height, int maxDimension);

    // An uncompressed 32-bit TGA, top-left origin. 'idField' (at most 255 bytes) is stored in the file's ID field: the cache keeps
    // the original picture's size there. Empty for bad input.
    std::vector<uint8_t> EncodeTga(const uint8_t* rgba, int width, int height, const std::string& idField = std::string());

    // Reads what EncodeTga wrote (uncompressed 32-bit true colour, either vertical origin). Anything else gives an empty result.
    // 'idField', when given, receives the file's ID field.
    Pixels8 DecodeTga32(const uint8_t* data, size_t size, std::string* idField = nullptr);

    // "<16 hex digits>.tga": a hash of the (normalised) source path, its size, its modification time (any integer that changes
    // when the file does) and the thumbnail size. Different inputs give different names; the same inputs always the same one.
    std::string ThumbnailFileName(const std::string& normalizedPath, uint64_t sizeBytes, int64_t modifiedTicks, int maxDimension);
}
