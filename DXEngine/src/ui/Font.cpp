#include "dxpch.h"
#include "Font.h"
#include "assets/AssetNames.h"
#include "core/Log.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma warning(push, 0)
#pragma warning(disable: 4505)                           // (functions of it that nothing here calls)
#include "stb_truetype.h"
#pragma warning(pop)

namespace DXEngine
{
    struct Font::Face { stbtt_fontinfo info{}; };

    namespace
    {
        // stb_truetype trusts the file: at least every table it is told of has to be in there.
        bool LooksWhole(const std::vector<uint8_t>& bytes, int at)
        {
            const auto u16 = [&](size_t i) { return static_cast<uint32_t>(bytes[i]) << 8 | bytes[i + 1]; };
            const auto u32 = [&](size_t i) { return u16(i) << 16 | u16(i + 2); };
            const size_t start = static_cast<size_t>(at);
            if (at < 0 || start + 12 > bytes.size()) return false;
            const uint32_t tables = u16(start + 4);
            if (tables == 0 || start + 12 + size_t(tables) * 16 > bytes.size()) return false;
            for (uint32_t t = 0; t < tables; ++t)
            {
                const size_t entry = start + 12 + size_t(t) * 16;
                if (uint64_t(u32(entry + 8)) + u32(entry + 12) > bytes.size()) return false;
            }
            return true;
        }
    }

    Font::~Font() = default;

    std::shared_ptr<Font> Font::Make(std::vector<uint8_t> bytes, std::string name, std::string* error)
    {
        const auto fail = [&](const char* why) { if (error) *error = why; return std::shared_ptr<Font>(); };
        if (bytes.size() < 12) return fail("it is empty");
        const int at = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
        if (at < 0) return fail("it is not a font (.ttf or .otf)");
        if (!LooksWhole(bytes, at)) return fail("the file is cut short or damaged");
        std::shared_ptr<Font> font(new Font());
        font->m_Name = std::move(name);
        font->m_Bytes = std::move(bytes);
        font->m_Face = std::make_unique<Face>();
        stbtt_fontinfo& info = font->m_Face->info;
        if (!stbtt_InitFont(&info, font->m_Bytes.data(), at)) return fail("it has no letters that can be read");

        font->m_Scale = stbtt_ScaleForMappingEmToPixels(&info, static_cast<float>(kPixels));
        int ascent = 0, descent = 0, gap = 0;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
        const float toSize = font->m_Scale / kPixels;
        font->m_Ascent = ascent * toSize;
        font->m_Descent = -descent * toSize;
        font->m_LineHeight = std::max((ascent - descent + gap) * toSize, 0.1f);
        font->m_Height = 256;
        font->m_Pixels.assign(size_t(kAtlasWidth) * font->m_Height, 0);
        font->m_Version = 1;
        return font;
    }

    bool Font::Has(uint32_t letter) const { return stbtt_FindGlyphIndex(&m_Face->info, static_cast<int>(letter)) != 0; }

    bool Font::Place(int width, int height, int& x, int& y)
    {
        if (m_RowX + width + 1 > static_cast<int>(kAtlasWidth)) { m_RowY += m_RowHeight + 1; m_RowX = 1; m_RowHeight = 0; }
        while (m_RowY + height + 1 > static_cast<int>(m_Height))
        {
            if (m_Height >= kAtlasHeightMax) return false;
            m_Height *= 2;
            m_Pixels.resize(size_t(kAtlasWidth) * m_Height, 0);
        }
        x = m_RowX;
        y = m_RowY;
        m_RowX += width + 1;
        m_RowHeight = std::max(m_RowHeight, height);
        return true;
    }

    const Font::Glyph& Font::Get(uint32_t letter)
    {
        const auto [place, fresh] = m_Glyphs.try_emplace(letter);
        Glyph& g = place->second;
        if (!fresh) return g;
        const stbtt_fontinfo* info = &m_Face->info;
        const int index = stbtt_FindGlyphIndex(info, static_cast<int>(letter));
        int advance = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(info, index, &advance, &bearing);
        g.advance = advance * m_Scale / kPixels;

        int width = 0, height = 0, offsetX = 0, offsetY = 0;
        unsigned char* field = stbtt_GetGlyphSDF(info, m_Scale, index, kReach, 128, 128.0f / kReach, &width, &height, &offsetX, &offsetY);
        if (!field) return g;
        int x = 0, y = 0;
        if (Place(width, height, x, y))
        {
            for (int row = 0; row < height; ++row)
                std::memcpy(m_Pixels.data() + size_t(y + row) * kAtlasWidth + x, field + size_t(row) * width, static_cast<size_t>(width));
            constexpr float toSize = 1.0f / kPixels;
            g.x0 = offsetX * toSize;
            g.y0 = offsetY * toSize;
            g.x1 = (offsetX + width) * toSize;
            g.y1 = (offsetY + height) * toSize;
            g.u0 = static_cast<float>(x);
            g.v0 = static_cast<float>(y);
            g.u1 = static_cast<float>(x + width);
            g.v1 = static_cast<float>(y + height);
            g.drawn = true;
            ++m_Version;
        }
        else if (!m_Full)
        {
            m_Full = true;
            Log::Warning("Text", "'" + m_Name + "': more different letters are in use than fit; the new ones are left out");
        }
        stbtt_FreeSDF(field, nullptr);
        return g;
    }

    float Font::Kerning(uint32_t first, uint32_t second)
    {
        const auto [place, fresh] = m_Kerning.try_emplace(uint64_t(first) << 32 | second, 0.0f);
        if (fresh) place->second = stbtt_GetCodepointKernAdvance(&m_Face->info, static_cast<int>(first), static_cast<int>(second)) * m_Scale / kPixels;
        return place->second;
    }

    namespace Fonts
    {
        namespace
        {
            struct Entry { std::shared_ptr<Font> font; std::string problem; };
            std::map<std::string, Entry>& All() { static std::map<std::string, Entry> all; return all; }

            Entry Read(const std::string& name)
            {
                Entry e;
                const std::string path = AssetNames::FromStoredPath(name, std::string());
                std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
                if (!in) { e.problem = "there is no such file"; return e; }
                std::vector<uint8_t> bytes{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
                e.font = Font::Make(std::move(bytes), name, &e.problem);
                return e;
            }
        }

        std::shared_ptr<Font> Get(const std::string& name)
        {
            const std::string key = name.empty() ? std::string(kDefault) : name;
            auto it = All().find(key);
            if (it == All().end())
            {
                it = All().emplace(key, Read(key)).first;
                if (!it->second.font) Log::Warning("Text", "the font '" + key + "' is not used: " + it->second.problem);
            }
            if (it->second.font || key == kDefault) return it->second.font;
            return Get(kDefault);
        }

        std::string ProblemOf(const std::string& name)
        {
            const auto it = All().find(name.empty() ? std::string(kDefault) : name);
            return it == All().end() ? std::string() : it->second.problem;
        }

        void Forget() { All().clear(); }
        bool IsFontExtension(const std::string& e) { return e == ".ttf" || e == ".otf"; }
    }
}
