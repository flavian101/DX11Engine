#include "ThumbnailImage.h"
#include <algorithm>
#include <cstdio>

namespace DXEngine::Assets
{
    void FitInside(int width, int height, int maxDimension, int& outWidth, int& outHeight)
    {
        outWidth = outHeight = 1;
        if (width <= 0 || height <= 0 || maxDimension <= 0) return;
        if (width <= maxDimension && height <= maxDimension) { outWidth = width; outHeight = height; return; }

        const double scale = static_cast<double>(maxDimension) / static_cast<double>(std::max(width, height));
        outWidth  = std::max(1, static_cast<int>(width  * scale + 0.5));
        outHeight = std::max(1, static_cast<int>(height * scale + 0.5));
        outWidth  = std::min(outWidth, maxDimension);
        outHeight = std::min(outHeight, maxDimension);
    }

    Pixels8 Downscale(const uint8_t* rgba, int width, int height, int maxDimension)
    {
        Pixels8 out;
        if (!rgba || width <= 0 || height <= 0 || maxDimension <= 0) return out;

        int w = 0, h = 0;
        FitInside(width, height, maxDimension, w, h);
        out.width = w;
        out.height = h;
        out.rgba.resize(size_t(w) * size_t(h) * 4);

        if (w == width && h == height)
        {
            std::copy(rgba, rgba + out.rgba.size(), out.rgba.begin());
            return out;
        }

        for (int y = 0; y < h; ++y)
        {
            // the source rows that land on this row: [y0, y1), at least one
            const int y0 = static_cast<int>(static_cast<int64_t>(y) * height / h);
            const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * height / h));
            for (int x = 0; x < w; ++x)
            {
                const int x0 = static_cast<int>(static_cast<int64_t>(x) * width / w);
                const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<int64_t>(x + 1) * width / w));

                uint64_t sum[4] = { 0, 0, 0, 0 };
                for (int sy = y0; sy < std::min(y1, height); ++sy)
                {
                    const uint8_t* row = rgba + (size_t(sy) * size_t(width) + size_t(x0)) * 4;
                    for (int sx = x0; sx < std::min(x1, width); ++sx, row += 4)
                    {
                        sum[0] += row[0]; sum[1] += row[1]; sum[2] += row[2]; sum[3] += row[3];
                    }
                }
                const uint64_t count = uint64_t(std::min(y1, height) - y0) * uint64_t(std::min(x1, width) - x0);
                uint8_t* dst = &out.rgba[(size_t(y) * size_t(w) + size_t(x)) * 4];
                for (int c = 0; c < 4; ++c)
                    dst[c] = static_cast<uint8_t>((sum[c] + count / 2) / std::max<uint64_t>(count, 1));
            }
        }
        return out;
    }

    std::vector<uint8_t> EncodeTga(const uint8_t* rgba, int width, int height, const std::string& idField)
    {
        if (!rgba || width <= 0 || height <= 0 || width > 65535 || height > 65535 || idField.size() > 255) return {};

        std::vector<uint8_t> out(18 + idField.size() + size_t(width) * size_t(height) * 4, 0);
        out[0]  = static_cast<uint8_t>(idField.size());
        out[2]  = 2;                                       // uncompressed true colour
        out[12] = static_cast<uint8_t>(width & 0xFF);  out[13] = static_cast<uint8_t>(width >> 8);
        out[14] = static_cast<uint8_t>(height & 0xFF); out[15] = static_cast<uint8_t>(height >> 8);
        out[16] = 32;                                      // bits per pixel
        out[17] = 0x28;                                    // 8 alpha bits, origin at the top left

        std::copy(idField.begin(), idField.end(), out.begin() + 18);
        uint8_t* dst = out.data() + 18 + idField.size();
        const size_t pixels = size_t(width) * size_t(height);
        for (size_t i = 0; i < pixels; ++i, rgba += 4, dst += 4)
        {
            dst[0] = rgba[2]; dst[1] = rgba[1]; dst[2] = rgba[0]; dst[3] = rgba[3];      // BGRA
        }
        return out;
    }

    Pixels8 DecodeTga32(const uint8_t* data, size_t size, std::string* idField)
    {
        Pixels8 out;
        if (idField) idField->clear();
        if (!data || size < 18) return out;
        const size_t idLength = data[0];
        const bool trueColour = data[1] == 0 && data[2] == 2 && data[16] == 32;
        const int width  = data[12] | (data[13] << 8);
        const int height = data[14] | (data[15] << 8);
        if (!trueColour || width <= 0 || height <= 0) return out;
        const size_t offset = 18 + idLength;
        const size_t bytes = size_t(width) * size_t(height) * 4;
        if (size < offset + bytes) return out;

        if (idField && size >= 18 + idLength) idField->assign(reinterpret_cast<const char*>(data) + 18, idLength);
        const bool topDown = (data[17] & 0x20) != 0;
        out.width = width;
        out.height = height;
        out.rgba.resize(bytes);
        for (int y = 0; y < height; ++y)
        {
            const uint8_t* src = data + offset + size_t(topDown ? y : height - 1 - y) * size_t(width) * 4;
            uint8_t* dst = &out.rgba[size_t(y) * size_t(width) * 4];
            for (int x = 0; x < width; ++x, src += 4, dst += 4)
            {
                dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = src[3];
            }
        }
        return out;
    }

    std::string ThumbnailFileName(const std::string& normalizedPath, uint64_t sizeBytes, int64_t modifiedTicks, int maxDimension)
    {
        // FNV-1a, 64 bit, over the path and then the numbers (separated, so "a" + 12 and "a1" + 2 differ)
        uint64_t hash = 1469598103934665603ull;
        auto mix = [&hash](const void* data, size_t bytes)
        {
            const uint8_t* p = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < bytes; ++i) { hash ^= p[i]; hash *= 1099511628211ull; }
        };
        mix(normalizedPath.data(), normalizedPath.size());
        const uint8_t separator = 0x1F, drawnAs = 2;             // counted up when pictures are drawn another way: the old ones are not used any more
        mix(&drawnAs, 1);                                        // (2: a model without its collision shapes, as large as what is seen of it)
        mix(&separator, 1);
        mix(&sizeBytes, sizeof(sizeBytes));
        mix(&separator, 1);
        mix(&modifiedTicks, sizeof(modifiedTicks));
        mix(&separator, 1);
        const int32_t dim = maxDimension;
        mix(&dim, sizeof(dim));

        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%016llx.tga", static_cast<unsigned long long>(hash));
        return buffer;
    }
}
