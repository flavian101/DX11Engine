#pragma once
// ============================================================================
// TextureCache: cooked copies of image files, so a texture is decoded, mipped and compressed once, not on every load.
//
// A cooked copy is a DDS file in the cache folder (the app sets it: the editor uses "<project>/.cache/textures"). Its name
// carries a hash of everything the result depends on: the source's file name, its size and time of change, the colour space,
// the size cap, whether it has mips, BC7 or not, and kCookVersion. Not its folder: a built game (GameBuild) moves the textures, and a
// copy that keeps its time of change still finds its cooked copy there. A changed source or setting therefore simply finds no copy and cooks a new
// one; nothing is ever read stale. (Copies of old versions stay until the folder is emptied.)
//
// What is stored: BC7 (sRGB for colours) when compression is on and the image's sides are multiples of 4, which D3D11 needs for
// a compressed texture; otherwise the RGBA8 levels, which still saves decoding and building the mips. BC7 is used for normal and
// data maps too: one byte a pixel like BC5, every channel kept, and the shaders read them unchanged. And what a colour picture's alpha
// says (PreparedImage::alpha), as the file's alpha mode.
// ============================================================================
#include "PreparedImage.h"
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    namespace TextureCache
    {
        constexpr uint32_t kCookVersion = 2;     // raise it when what a cooked file holds changes (2: the name no longer has the folder)

        // "" turns the cache off (the default). The folder is made when the first copy is written.
        void SetDirectory(const std::string& directory);
        std::string Directory();

        // BC7 for cooked copies (on by default). Off: cooked copies keep RGBA8.
        void SetCompression(bool enabled);
        bool Compression();

        // Where the cooked copy of 'source' would be. "" when the cache is off or 'source' is not a readable file.
        std::string CookedFileFor(const std::string& source, TextureColorSpace colorSpace, uint32_t maxSize, bool mips);

        // The same for an image that is not a file (a picture inside a .glb): named by its bytes, whatever model it is in.
        std::string CookedFileForBytes(const void* data, size_t size, TextureColorSpace colorSpace, uint32_t maxSize, bool mips);

        // The cooked file's name alone (no folder), for these settings. "" when 'source' is not a readable file.
        std::string CookedNameFor(const std::string& source, TextureColorSpace colorSpace, uint32_t maxSize, bool mips, bool compressed);
        // Every name 'source' may have been cooked under: both colour spaces, each of 'sizeCaps', with and without mips and BC7 (what a
        // build copies along with the texture: it cannot know which material reads it how).
        std::vector<std::string> CookedNamesFor(const std::string& source, const std::vector<uint32_t>& sizeCaps);

        // Reads a cooked copy into 'image' (format, size, levels, data; the name and colour space are left alone). False when it is
        // missing or unreadable (then 'image' is unchanged). Also for a colour picture (image.colorSpace) whose copy does not say what its alpha
        // is: made before that was looked at, so its mips let leaves go thin; it is cooked again, under the same name.
        bool Read(const std::string& file, PreparedImage& image, std::string* error = nullptr);

        // Only the levels from one on, reading no more of the file than those: from the finest that is at most 'largestSide' large
        // (ReadSmall), or from 'firstLevel' (ReadLevels). A little finer when a texture cannot begin there (StartFor).
        bool ReadSmall(const std::string& file, uint32_t largestSide, PreparedImage& image, std::string* error = nullptr);
        bool ReadLevels(const std::string& file, uint32_t firstLevel, PreparedImage& image, std::string* error = nullptr);

        // The level a texture that need not begin before 'level' begins with: a compressed one can only where both sides are multiples of 4.
        uint32_t StartFor(RHI::TextureFormat format, uint32_t width, uint32_t height, uint32_t mipLevels, uint32_t level);
        // The finest level at most 'largestSide' large (the last one when none is).
        uint32_t LevelWithin(uint32_t width, uint32_t height, uint32_t mipLevels, uint32_t largestSide);
        // The bytes of a picture's levels from 'firstLevel' on.
        uint64_t BytesFrom(RHI::TextureFormat format, uint32_t width, uint32_t height, uint32_t mipLevels, uint32_t firstLevel);

        // Writes 'image' as a cooked copy (to a temporary name first, so a half-written file is never read).
        bool Write(const std::string& file, const PreparedImage& image, std::string* error = nullptr);

        // RGBA8 levels -> BC7. 'd3d11Device' (an ID3D11Device*) says which GPU does it; null: the CPU encoder (much slower: small images,
        // tests). False leaves 'image' as it was: also when its sides are not multiples of 4.
        // Any thread. The encoder draws on a device of its own on that GPU, never on the one it is given (whose immediate context belongs
        // to the thread that renders), one image at a time: a second caller waits for the first one's image.
        bool CompressBC7(PreparedImage& image, void* d3d11Device, std::string* error = nullptr);
        // Lets go of that device (the program ends). It is made again when it is needed.
        void ReleaseEncoder();

        // What this run did, for the Statistics panel and the import report.
        struct Stats
        {
            uint32_t read = 0;            // cooked copies used
            uint32_t written = 0;         // cooked copies made
            uint32_t compressed = 0;      // images compressed to BC7
            uint32_t onGpu = 0;           // of those, by the GPU encoder
            long     gpuError = 0;        // the last HRESULT of a GPU encoder that failed (0: none did)
            double   compressSeconds = 0; // time spent compressing
        };
        Stats GetStats();
        void ResetStats();
    }
}
