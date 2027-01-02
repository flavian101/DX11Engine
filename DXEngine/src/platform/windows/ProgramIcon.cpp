#include "dxpch.h"
#include "ProgramIcon.h"
#include "resource.h"
#include "resources/texture/ImageDecode.h"
#include "resources/texture/ImageMips.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <windows.h>

namespace DXEngine::ProgramIcon
{
    namespace
    {
        template <class T> void Put(std::vector<uint8_t>& out, T value)
        {
            const size_t at = out.size();
            out.resize(at + sizeof(T));
            std::memcpy(out.data() + at, &value, sizeof(T));
        }
        template <class T> T Get(const std::vector<uint8_t>& in, size_t at)
        {
            T value{};
            if (at + sizeof(T) <= in.size()) std::memcpy(&value, in.data() + at, sizeof(T));
            return value;
        }

        std::vector<Size> FromIco(const std::vector<uint8_t>& file)
        {
            std::vector<Size> sizes;
            const uint16_t count = Get<uint16_t>(file, 4);
            for (size_t i = 0; i < count; ++i)
            {
                const size_t at = 6 + i * 16;
                if (at + 16 > file.size()) return {};
                Size s;
                s.width = file[at] ? file[at] : 256;
                s.height = file[at + 1] ? file[at + 1] : 256;
                s.planes = Get<uint16_t>(file, at + 4);
                s.bits = Get<uint16_t>(file, at + 6);
                const size_t bytes = Get<uint32_t>(file, at + 8), from = Get<uint32_t>(file, at + 12);
                if (bytes == 0 || from > file.size() || bytes > file.size() - from) return {};
                s.data.assign(file.begin() + static_cast<std::ptrdiff_t>(from), file.begin() + static_cast<std::ptrdiff_t>(from + bytes));
                sizes.push_back(std::move(s));
            }
            return sizes;
        }

        // 32 bits, the lowest row first, then a mask of one bit a pixel (all 0: the alpha says what is not there).
        Size Bitmap(const std::vector<uint8_t>& rgba, uint32_t side)
        {
            Size s;
            s.width = s.height = side;
            BITMAPINFOHEADER h{};
            h.biSize = sizeof(h);
            h.biWidth = static_cast<LONG>(side);
            h.biHeight = static_cast<LONG>(side * 2);                          // the picture and its mask
            h.biPlanes = 1;
            h.biBitCount = 32;
            Put(s.data, h);
            for (uint32_t y = side; y-- > 0;)
                for (uint32_t x = 0; x < side; ++x)
                {
                    const uint8_t* p = &rgba[(static_cast<size_t>(y) * side + x) * 4];
                    s.data.insert(s.data.end(), { p[2], p[1], p[0], p[3] });
                }
            s.data.insert(s.data.end(), static_cast<size_t>((side + 31) / 32) * 4 * side, 0);
            return s;
        }
    }

    std::vector<Size> Read(const std::filesystem::path& picture, std::string& error)
    {
        error.clear();
        std::ifstream in(picture, std::ios::binary);
        if (!in) { error = "it cannot be read"; return {}; }
        const std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (Get<uint32_t>(file, 0) == 0x00010000u)                             // an .ico: 0, 1
        {
            std::vector<Size> sizes = FromIco(file);
            if (sizes.empty()) error = "it is not a whole .ico file";
            return sizes;
        }
        ImageDecode::Image image = ImageDecode::DecodeMemory(file.data(), file.size(), picture.filename().string(), TextureColorSpace::SRGB);
        if (!image.ok()) { error = image.error.empty() ? "it is not a picture" : image.error; return {}; }

        // square: what is missing beside the picture is empty
        const uint32_t w = static_cast<uint32_t>(image.width), h = static_cast<uint32_t>(image.height), side = (std::max)(w, h);
        std::vector<uint8_t> square(static_cast<size_t>(side) * side * 4, 0);
        for (uint32_t y = 0; y < h; ++y)
            std::memcpy(&square[(static_cast<size_t>(y + (side - h) / 2) * side + (side - w) / 2) * 4], &image.rgba[static_cast<size_t>(y) * w * 4], static_cast<size_t>(w) * 4);
        std::vector<Size> sizes;
        for (const uint32_t s : { 256u, 128u, 64u, 48u, 32u, 24u, 16u })
            sizes.push_back(Bitmap(s == side ? square : ImageMips::Resize(square, side, side, s, s, TextureColorSpace::SRGB), s));
        return sizes;
    }

    std::vector<uint8_t> OfThisProgram(uint32_t side)
    {
        const int s = static_cast<int>(side);
        const HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON2), IMAGE_ICON, s, s, 0));
        if (!icon) return {};
        ICONINFO parts{};
        std::vector<uint8_t> pixels;
        if (GetIconInfo(icon, &parts))
        {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(info.bmiHeader);
            info.bmiHeader.biWidth = s;
            info.bmiHeader.biHeight = -s;                                      // the upper row first
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            pixels.resize(static_cast<size_t>(side) * side * 4);
            const HDC screen = GetDC(nullptr);
            if (!parts.hbmColor || GetDIBits(screen, parts.hbmColor, 0, side, pixels.data(), &info, DIB_RGB_COLORS) != s) pixels.clear();
            ReleaseDC(nullptr, screen);
            if (parts.hbmColor) DeleteObject(parts.hbmColor);
            if (parts.hbmMask) DeleteObject(parts.hbmMask);
        }
        DestroyIcon(icon);
        for (size_t i = 0; i + 3 < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]);       // (Windows has blue first)
        return pixels;
    }

    std::string Set(const std::filesystem::path& program, const std::vector<Size>& icon)
    {
        if (icon.empty()) return "there is no picture";
        struct Found { LPWSTR type; WORD name; WORD language; };
        struct Search { std::vector<Found> found; } search;
        const auto languages = [](HMODULE, LPCWSTR type, LPCWSTR name, WORD language, LONG_PTR to) -> BOOL
        {
            if (IS_INTRESOURCE(name)) reinterpret_cast<Search*>(to)->found.push_back({ const_cast<LPWSTR>(type), LOWORD(reinterpret_cast<ULONG_PTR>(name)), language });
            return TRUE;
        };
        static constexpr ENUMRESLANGPROCW kLanguages = languages;
        const auto names = [](HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR to) -> BOOL { EnumResourceLanguagesW(module, type, name, kLanguages, to); return TRUE; };
        const HMODULE module = LoadLibraryExW(program.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (!module) return "it is not a program";
        for (const LPWSTR type : { RT_ICON, RT_GROUP_ICON }) EnumResourceNamesW(module, type, names, reinterpret_cast<LONG_PTR>(&search));
        FreeLibrary(module);

        // the number and the language of the icon it has: the window class asks for that one
        WORD number = IDI_ICON2, language = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
        for (const Found& f : search.found) if (f.type == RT_GROUP_ICON) { number = f.name; language = f.language; break; }

        std::vector<uint8_t> group;
        Put<uint16_t>(group, 0);
        Put<uint16_t>(group, 1);
        Put<uint16_t>(group, static_cast<uint16_t>(icon.size()));
        for (size_t i = 0; i < icon.size(); ++i)
        {
            group.insert(group.end(), { static_cast<uint8_t>(icon[i].width & 255), static_cast<uint8_t>(icon[i].height & 255), uint8_t(0), uint8_t(0) });      // 256 is written as 0
            Put<uint16_t>(group, icon[i].planes);
            Put<uint16_t>(group, icon[i].bits);
            Put<uint32_t>(group, static_cast<uint32_t>(icon[i].data.size()));
            Put<uint16_t>(group, static_cast<uint16_t>(i + 1));
        }

        // (a virus scanner may hold a file that was just written for a moment)
        for (int attempt = 0; attempt < 10; ++attempt)
        {
            if (attempt > 0) Sleep(200);
            const HANDLE update = BeginUpdateResourceW(program.c_str(), FALSE);
            if (!update) continue;
            bool ok = true;
            for (const Found& f : search.found) ok &= UpdateResourceW(update, f.type, MAKEINTRESOURCEW(f.name), f.language, nullptr, 0) != 0;
            for (size_t i = 0; i < icon.size(); ++i)
                ok &= UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(i + 1), language, const_cast<uint8_t*>(icon[i].data.data()), static_cast<DWORD>(icon[i].data.size())) != 0;
            ok &= UpdateResourceW(update, RT_GROUP_ICON, MAKEINTRESOURCEW(number), language, group.data(), static_cast<DWORD>(group.size())) != 0;
            if (EndUpdateResourceW(update, ok ? FALSE : TRUE) && ok) return {};
        }
        return "Windows does not let it be changed";
    }
}
