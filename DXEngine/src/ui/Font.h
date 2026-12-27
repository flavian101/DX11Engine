#pragma once
// ============================================================================
// Font: the letters of a font file (.ttf, .otf), for text on the screen.
//
// Each letter is kept once, as a picture of how far every place is from its outline (a signed distance field), whatever size it is drawn in:
// sharp at every size, and an outline or a soft shadow is only another distance. All of them are in one picture (the atlas), which grows
// as letters are asked for: a font with thousands of them costs what is really written.
//
// Measures are in parts of the font's size: a text of size 40 multiplies them by 40. y goes down.
// No device: the pixels are here, who draws makes the texture of them (ScreenPass) and looks at GetVersion for when they changed.
// One thread, the one that draws.
// ============================================================================
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    class Font
    {
    public:
        static constexpr int kPixels = 64;               // the size letters are kept in
        static constexpr int kReach = 10;                // pixels round each: how far a distance reaches, so an outline is at most kReach / kPixels of the size
        static constexpr uint32_t kAtlasWidth = 1024;
        static constexpr uint32_t kAtlasHeightMax = 4096;

        // Null, with a reason, when these are not the bytes of a font.
        static std::shared_ptr<Font> Make(std::vector<uint8_t> bytes, std::string name, std::string* error = nullptr);
        ~Font();
        Font(const Font&) = delete;
        Font& operator=(const Font&) = delete;

        const std::string& GetName() const { return m_Name; }

        float Ascent() const { return m_Ascent; }        // from the line the letters stand on up to the tallest
        float Descent() const { return m_Descent; }      // down to the lowest
        float LineHeight() const { return m_LineHeight; }

        struct Glyph
        {
            float advance = 0.0f;                        // to the next letter
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0;        // its picture, from where it stands (y down)
            float u0 = 0, v0 = 0, u1 = 0, v1 = 0;        // ... in the atlas, in pixels
            bool  drawn = false;                         // false: nothing to see (a space)
        };
        // A letter the font does not have is its box for "no such letter".
        const Glyph& Get(uint32_t letter);
        bool Has(uint32_t letter) const;
        // How much closer (negative) or further the second letter stands
        float Kerning(uint32_t first, uint32_t second);

        const std::vector<uint8_t>& Pixels() const { return m_Pixels; }      // one byte each, kAtlasWidth x AtlasHeight: 128 = on the outline, more = inside
        uint32_t AtlasHeight() const { return m_Height; }
        uint32_t GetVersion() const { return m_Version; }                    // another number: other pixels

    private:
        struct Face;
        Font() = default;
        bool Place(int width, int height, int& x, int& y);

        std::string m_Name;
        std::vector<uint8_t> m_Bytes;
        std::unique_ptr<Face> m_Face;
        float m_Scale = 1.0f;                            // font units -> kPixels
        float m_Ascent = 0.8f, m_Descent = 0.2f, m_LineHeight = 1.2f;
        std::unordered_map<uint32_t, Glyph> m_Glyphs;
        std::unordered_map<uint64_t, float> m_Kerning;
        std::vector<uint8_t> m_Pixels;
        uint32_t m_Height = 0;
        uint32_t m_Version = 0;
        int m_RowX = 1, m_RowY = 1, m_RowHeight = 0;
        bool m_Full = false;
    };

    // The fonts in use, by the name of their file as the project stores it ("assets/fonts/Garamond.ttf"; "" = the engine's own).
    namespace Fonts
    {
        constexpr const char* kDefault = "engine:content/fonts/Roboto-Medium.ttf";
        // Never null while the engine's own font is there: a file that cannot be used is said once in the log, and the engine's own stands in.
        std::shared_ptr<Font> Get(const std::string& name);
        // The file could not be used, and why ("" = it could, or was not asked for yet).
        std::string ProblemOf(const std::string& name);
        // Files were changed, renamed or deleted: read again when asked for.
        void Forget();
        bool IsFontExtension(const std::string& lowerCaseExtension);         // ".ttf", ".otf"
    }
}
