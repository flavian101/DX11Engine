#include "dxpch.h"
#include "TextLayout.h"
#include "Font.h"
#include <algorithm>

namespace DXEngine::TextLayout
{
    std::vector<uint32_t> Letters(std::string_view text)
    {
        std::vector<uint32_t> letters;
        letters.reserve(text.size());
        for (size_t i = 0; i < text.size();)
        {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            const int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
            uint32_t letter = more < 0 ? 0xFFFD : more == 0 ? c : c & (0x3Fu >> more);
            size_t used = 1;
            for (int k = 0; k < more; ++k, ++used)
            {
                const unsigned char next = i + used < text.size() ? static_cast<unsigned char>(text[i + used]) : 0;
                if ((next >> 6) != 2) { letter = 0xFFFD; break; }
                letter = letter << 6 | (next & 0x3F);
            }
            constexpr uint32_t shortest[] = { 0, 0x80, 0x800, 0x10000 };
            if (more > 0 && (letter < shortest[more] || letter > 0x10FFFF || (letter >= 0xD800 && letter < 0xE000))) letter = 0xFFFD;
            letters.push_back(letter);
            i += used;
        }
        return letters;
    }

    LaidText Lay(Font& font, std::string_view utf8, const TextShape& shape)
    {
        LaidText laid;
        const std::vector<uint32_t> text = Letters(utf8);
        laid.count = static_cast<uint32_t>(text.size());
        if (text.empty() || !(shape.size > 0.0f)) return laid;
        const float lineHeight = font.LineHeight() * shape.size * shape.lineSpacing;
        const float firstLine = 0.5f * (font.LineHeight() * shape.size - (font.Ascent() + font.Descent()) * shape.size) + font.Ascent() * shape.size;
        const bool wrap = shape.wrap && shape.width > 0.0f;
        const auto isSpace = [](uint32_t c) { return c == ' ' || c == '\t'; };
        const auto advance = [&](size_t i, size_t lineStart)                 // how far letter i moves the pen, with what comes before it
        {
            const uint32_t c = text[i];
            float a = (c == '\t' ? 4.0f * font.Get(' ').advance : font.Get(c).advance) + shape.letterSpacing;
            if (i > lineStart) a += font.Kerning(text[i - 1], c);
            return a * shape.size;
        };

        size_t start = 0;
        while (start <= text.size())
        {
            // ---- one line: [start, end), the next begins at 'next'
            size_t end = start, next = text.size() + 1, word = start;       // 'word': where the last word began
            float pen = 0.0f;
            for (;; ++end)
            {
                if (end == text.size()) break;
                const uint32_t c = text[end];
                if (c == '\r') continue;
                if (c == '\n') { next = end + 1; break; }
                const float a = advance(end, start);
                if (wrap && !isSpace(c) && pen + a - shape.letterSpacing * shape.size > shape.width + 0.01f && end > start)
                {
                    if (word > start) end = word;                            // the whole word goes down; one that fills a line by itself is cut
                    next = end;
                    break;
                }
                pen += a;
                if (isSpace(c)) word = end + 1;
            }
            size_t last = end;
            if (next <= text.size() && next == end) while (last > start && isSpace(text[last - 1])) --last;      // the space a line was broken at

            // ---- its letters
            float width = 0.0f;
            for (size_t i = start; i < last; ++i) if (text[i] != '\r') width += advance(i, start);
            if (last > start) width -= shape.letterSpacing * shape.size;
            float x = shape.width > 0.0f ? (shape.align == TextAlign::Centre ? 0.5f * (shape.width - width) : shape.align == TextAlign::Right ? shape.width - width : 0.0f)
                                         : (shape.align == TextAlign::Centre ? -0.5f * width : shape.align == TextAlign::Right ? -width : 0.0f);
            const float y = firstLine + static_cast<float>(laid.lines) * lineHeight;
            for (size_t i = start; i < last; ++i)
            {
                const uint32_t c = text[i];
                if (c == '\r') continue;
                if (i > start) x += font.Kerning(text[i - 1], c) * shape.size;
                if (font.Get(c).drawn) { laid.letters.push_back({ c, x, y }); laid.order.push_back(static_cast<uint32_t>(i)); }
                x += ((c == '\t' ? 4.0f * font.Get(' ').advance : font.Get(c).advance) + shape.letterSpacing) * shape.size;
            }
            laid.width = std::max(laid.width, width);
            ++laid.lines;
            start = next;
        }
        laid.height = font.LineHeight() * shape.size + static_cast<float>(laid.lines - 1) * lineHeight;
        return laid;
    }
}
