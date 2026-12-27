#pragma once
// ============================================================================
// TextLayout: where each letter of a text stands: lines, words that go on in the next line, left, middle and right. No device.
// ============================================================================
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace DXEngine
{
    class Font;

    enum class TextAlign : uint8_t { Left, Centre, Right };

    struct TextShape
    {
        float size = 40.0f;                      // of the font, in the units the result is wanted in
        float width = 0.0f;                      // a line is at most this long, and stands left, in the middle or right in it. 0: as long as it is, from 0
        bool  wrap = true;                       // words that do not fit go on in the next line (with a width)
        TextAlign align = TextAlign::Left;
        float lineSpacing = 1.0f;                // of the font's own
        float letterSpacing = 0.0f;              // more between two letters, in parts of the size
    };

    struct LaidLetter
    {
        uint32_t letter = 0;
        float x = 0.0f, y = 0.0f;                // where it stands: its left end, and the line it stands on (y down)
    };

    struct LaidText
    {
        std::vector<LaidLetter> letters;         // the ones to draw, in reading order (no spaces or line ends)
        std::vector<uint32_t> order;             // of each, how many of the text's letters come before it (spaces count, for text that appears letter by letter)
        float width = 0.0f;                      // of the longest line
        float height = 0.0f;                     // of all lines
        int   lines = 0;
        uint32_t count = 0;                      // letters of the text, spaces and all
    };

    namespace TextLayout
    {
        // UTF-8 -> letters. What is not UTF-8 becomes U+FFFD.
        std::vector<uint32_t> Letters(std::string_view utf8);
        LaidText Lay(Font& font, std::string_view utf8, const TextShape& shape);
    }
}
