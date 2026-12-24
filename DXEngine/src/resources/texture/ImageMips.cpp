#include "ImageMips.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace DXEngine
{
    namespace ImageMips
    {
        namespace
        {
            const std::array<float, 256>& DecodeTable()
            {
                static const std::array<float, 256> table = []
                {
                    std::array<float, 256> t{};
                    for (int i = 0; i < 256; ++i)
                    {
                        const float c = static_cast<float>(i) / 255.0f;
                        t[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
                    }
                    return t;
                }();
                return table;
            }
        }

        float SrgbToLinear(uint8_t encoded) { return DecodeTable()[encoded]; }

        uint8_t LinearToSrgb(float linear)
        {
            const float l = std::clamp(linear, 0.0f, 1.0f);
            const float c = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
            return static_cast<uint8_t>(std::clamp(c * 255.0f + 0.5f, 0.0f, 255.0f));
        }

        uint32_t MipLevelCount(uint32_t width, uint32_t height)
        {
            uint32_t levels = 1;
            for (uint32_t size = std::max(width, height); size > 1; size /= 2) ++levels;
            return levels;
        }

        namespace
        {
            // One 2x2 box-filter step: the level at 'src' (pw x ph) becomes max(1, pw/2) x max(1, ph/2) pixels at 'dst'. sRGB colour is
            // averaged as light, data and alpha as plain numbers. 'src' and 'dst' may be the same buffer (each output pixel is written
            // after the four it reads, which come at or after it).
            void HalveLevel(const uint8_t* src, uint32_t pw, uint32_t ph, uint8_t* dst, bool srgb, bool cutout = false)
            {
                const uint32_t nw = std::max(1u, pw / 2);
                const uint32_t nh = std::max(1u, ph / 2);
                for (uint32_t y = 0; y < nh; ++y)
                {
                    const uint32_t y0 = std::min(2 * y,     ph - 1);
                    const uint32_t y1 = std::min(2 * y + 1, ph - 1);
                    for (uint32_t x = 0; x < nw; ++x)
                    {
                        const uint32_t x0 = std::min(2 * x,     pw - 1);
                        const uint32_t x1 = std::min(2 * x + 1, pw - 1);
                        uint8_t out[4];
                        const uint8_t* const four[4] = { src + (static_cast<size_t>(y0) * pw + x0) * 4, src + (static_cast<size_t>(y0) * pw + x1) * 4,
                                                         src + (static_cast<size_t>(y1) * pw + x0) * 4, src + (static_cast<size_t>(y1) * pw + x1) * 4 };
                        const uint32_t there = cutout ? four[0][3] + four[1][3] + four[2][3] + four[3][3] : 0;
                        for (uint32_t c = 0; c < 4; ++c)
                        {
                            if (there > 0 && c < 3)  // a cut-out: the colour of what is there
                            {
                                float sum = 0.0f;
                                for (const uint8_t* p : four) sum += static_cast<float>(p[3]) * (srgb ? SrgbToLinear(p[c]) : static_cast<float>(p[c]));
                                sum /= static_cast<float>(there);
                                out[c] = srgb ? LinearToSrgb(sum) : static_cast<uint8_t>(sum + 0.5f);
                                continue;
                            }
                            auto at = [&](uint32_t sx, uint32_t sy) -> uint8_t { return src[(static_cast<size_t>(sy) * pw + sx) * 4 + c]; };
                            if (srgb && c < 3)       // colour channels of an sRGB image: average the LIGHT, not the code values
                                out[c] = LinearToSrgb(0.25f * (SrgbToLinear(at(x0, y0)) + SrgbToLinear(at(x1, y0)) +
                                                               SrgbToLinear(at(x0, y1)) + SrgbToLinear(at(x1, y1))));
                            else                     // data, and alpha of everything: the plain average (rounded)
                                out[c] = static_cast<uint8_t>((static_cast<uint32_t>(at(x0, y0)) + at(x1, y0) + at(x0, y1) + at(x1, y1) + 2) / 4);
                        }
                        std::copy(out, out + 4, dst + (static_cast<size_t>(y) * nw + x) * 4);
                    }
                }
            }
        }

        uint32_t AppendMipChain(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, TextureColorSpace colorSpace, bool cutout)
        {
            const bool srgb = colorSpace == TextureColorSpace::SRGB;
            uint32_t levels = 1;
            size_t prevOffset = 0;
            uint32_t pw = width, ph = height;
            while (pw > 1 || ph > 1)
            {
                const uint32_t nw = std::max(1u, pw / 2);
                const uint32_t nh = std::max(1u, ph / 2);
                const size_t newOffset = pixels.size();
                pixels.resize(newOffset + static_cast<size_t>(nw) * nh * 4);   // may reallocate: take the pointers after it
                HalveLevel(pixels.data() + prevOffset, pw, ph, pixels.data() + newOffset, srgb, cutout);
                prevOffset = newOffset;
                pw = nw;
                ph = nh;
                ++levels;
            }
            return levels;
        }

        RHI::TextureAlpha AlphaOf(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height)
        {
            const size_t count = static_cast<size_t>(width) * height;
            if (count == 0 || pixels.size() < count * 4) return RHI::TextureAlpha::Unknown;
            constexpr int kHole = 26, kSolid = 230, kAll = 250;            // 0.1 and 0.9; nothing below kAll: no alpha to speak of
            const auto alpha = [&](size_t i) { return static_cast<int>(pixels[i * 4 + 3]); };
            size_t holes = 0, some = 0;
            for (size_t i = 0; i < count; ++i)
            {
                if (alpha(i) < kAll) ++some;
                if (alpha(i) < kHole) ++holes;
            }
            if (some == 0) return RHI::TextureAlpha::Opaque;
            const size_t there = count - holes;
            if (holes * 100 < count || there == 0) return RHI::TextureAlpha::Soft;      // (hardly a hole: not cut out of anything)

            // Half see-through with only half see-through pixels two steps away on every side: an area, not an edge.
            const auto between = [&](uint32_t x, uint32_t y) { const int a = alpha(static_cast<size_t>(y) * width + x); return a >= kHole && a < kSolid; };
            size_t area = 0;
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                    if (between(x, y) && between(x >= 2 ? x - 2 : 0, y) && between(std::min(x + 2, width - 1), y)
                        && between(x, y >= 2 ? y - 2 : 0) && between(x, std::min(y + 2, height - 1))) ++area;
            return area * 50 <= there ? RHI::TextureAlpha::Cutout : RHI::TextureAlpha::Soft;
        }

        void KeepCoverage(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, uint32_t levels)
        {
            constexpr int kPass = 128;                                     // the shaders' 0.5
            double share = 0.0;
            size_t offset = 0;
            for (uint32_t level = 0; level < levels; ++level)
            {
                const size_t count = static_cast<size_t>(width) * height;
                if (offset + count * 4 > pixels.size()) return;
                uint8_t* const at = pixels.data() + offset;
                std::array<size_t, 256> histogram{};
                for (size_t i = 0; i < count; ++i) ++histogram[at[i * 4 + 3]];
                if (level == 0)
                {
                    size_t passing = 0;
                    for (int a = kPass; a < 256; ++a) passing += histogram[a];
                    if (passing == 0) return;
                    share = static_cast<double>(passing) / static_cast<double>(count);
                }
                else
                {
                    // the alpha that as many pixels have as should pass: it becomes 0.5
                    const size_t wanted = std::max<size_t>(1, static_cast<size_t>(share * static_cast<double>(count) + 0.5));
                    int cut = 255;
                    for (size_t passing = histogram[255]; passing < wanted && cut > 1; ) passing += histogram[--cut];
                    if (cut != kPass)
                        for (size_t i = 0; i < count; ++i)
                            at[i * 4 + 3] = static_cast<uint8_t>(std::min(255, (at[i * 4 + 3] * kPass + cut - 1) / cut));
                }
                offset += count * 4;
                width = std::max(1u, width / 2);
                height = std::max(1u, height / 2);
            }
        }

        uint32_t ShrinkToFit(std::vector<uint8_t>& pixels, uint32_t& width, uint32_t& height, uint32_t maxSize, TextureColorSpace colorSpace, bool cutout)
        {
            if (maxSize == 0) return 0;
            const bool srgb = colorSpace == TextureColorSpace::SRGB;
            uint32_t halvings = 0;
            while (width > maxSize || height > maxSize)
            {
                HalveLevel(pixels.data(), width, height, pixels.data(), srgb, cutout);       // in place: the smaller level overwrites the front
                width = std::max(1u, width / 2);
                height = std::max(1u, height / 2);
                ++halvings;
            }
            pixels.resize(static_cast<size_t>(width) * height * 4);
            return halvings;
        }

        std::vector<uint8_t> Resize(std::vector<uint8_t> pixels, uint32_t width, uint32_t height, uint32_t newWidth, uint32_t newHeight,
                                    TextureColorSpace colorSpace)
        {
            if (width == 0 || height == 0 || newWidth == 0 || newHeight == 0 || pixels.size() < static_cast<size_t>(width) * height * 4) return {};
            const bool srgb = colorSpace == TextureColorSpace::SRGB;
            while (width >= newWidth * 2 && height >= newHeight * 2)          // a big step down: the box filter first, so nothing aliases
            {
                HalveLevel(pixels.data(), width, height, pixels.data(), srgb);
                width /= 2;
                height /= 2;
            }
            if (width == newWidth && height == newHeight) { pixels.resize(static_cast<size_t>(width) * height * 4); return pixels; }

            std::vector<uint8_t> out(static_cast<size_t>(newWidth) * newHeight * 4);
            const auto at = [&](uint32_t x, uint32_t y, uint32_t c) { return pixels[(static_cast<size_t>(y % height) * width + x % width) * 4 + c]; };
            for (uint32_t y = 0; y < newHeight; ++y)
            {
                const float sy = (y + 0.5f) * height / newHeight - 0.5f + height;        // (+ height: never negative before the wrap)
                const uint32_t y0 = static_cast<uint32_t>(sy);
                const float fy = sy - y0;
                for (uint32_t x = 0; x < newWidth; ++x)
                {
                    const float sx = (x + 0.5f) * width / newWidth - 0.5f + width;
                    const uint32_t x0 = static_cast<uint32_t>(sx);
                    const float fx = sx - x0;
                    for (uint32_t c = 0; c < 4; ++c)
                    {
                        const bool light = srgb && c < 3;
                        const auto v = [&](uint32_t px, uint32_t py) { const uint8_t b = at(px, py, c); return light ? SrgbToLinear(b) : b / 255.0f; };
                        const float top = v(x0, y0) * (1.0f - fx) + v(x0 + 1, y0) * fx;
                        const float bottom = v(x0, y0 + 1) * (1.0f - fx) + v(x0 + 1, y0 + 1) * fx;
                        const float value = top * (1.0f - fy) + bottom * fy;
                        out[(static_cast<size_t>(y) * newWidth + x) * 4 + c] = light ? LinearToSrgb(value)
                            : static_cast<uint8_t>(std::clamp(value * 255.0f + 0.5f, 0.0f, 255.0f));
                    }
                }
            }
            return out;
        }
    }
}
