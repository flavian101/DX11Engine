// Text on the screen without a device: reading a font (ui/Font), its letters as distance fields, and where each letter of a text stands (ui/TextLayout).
#include "assets/EngineRoot.h"
#include "ui/Font.h"
#include "ui/TextLayout.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

static std::vector<uint8_t> Bytes(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}

static void Reading()
{
    const std::vector<uint8_t> good = Bytes(DX_ENGINE_ROOT "/assets/content/fonts/Roboto-Medium.ttf");
    CHECK(good.size() > 100000);
    std::string why;
    const std::shared_ptr<Font> font = Font::Make(good, "Roboto", &why);
    CHECK(font && why.empty());
    if (!font) return;
    CHECK(font->Ascent() > 0.7f && font->Ascent() < 1.2f && font->Descent() > 0.1f && font->Descent() < 0.4f && font->LineHeight() >= font->Ascent() + font->Descent() - 1e-3f);
    CHECK(font->Has('A') && font->Has(0xE9) && !font->Has(0x4E00));

    // ---- what is no font
    CHECK(!Font::Make({}, "x", &why) && !why.empty());
    CHECK(!Font::Make(std::vector<uint8_t>(5000, 7), "x", &why) && !why.empty());
    for (const size_t keep : { size_t(13), size_t(100), good.size() / 2, good.size() - 1000 })
    {
        why.clear();
        CHECK(!Font::Make({ good.begin(), good.begin() + static_cast<std::ptrdiff_t>(keep) }, "cut", &why) && !why.empty());
    }

    // ---- a letter: more than half is inside it, the space is nothing, one the font lacks is a box
    const uint32_t before = font->GetVersion();
    const Font::Glyph i = font->Get('I');
    CHECK(i.drawn && i.advance > 0.1f && i.y1 > -0.2f && i.y0 < -0.6f && font->GetVersion() != before);
    const auto at = [&](float u, float v) { return font->Pixels()[static_cast<size_t>(v) * Font::kAtlasWidth + static_cast<size_t>(u)]; };
    CHECK(at(0.5f * (i.u0 + i.u1), 0.5f * (i.v0 + i.v1)) > 150);                       // the middle of its stroke
    CHECK(at(i.u0, i.v0) < 20 && at(i.u1 - 1, i.v1 - 1) < 20);                          // and its corners far outside
    const uint32_t same = font->GetVersion();
    font->Get('I');
    CHECK(font->GetVersion() == same);
    CHECK(!font->Get(' ').drawn && font->Get(' ').advance > 0.1f);
    CHECK(font->Get(0x4E00).drawn);
    CHECK(font->Get('W').advance > font->Get('i').advance);

    // ---- many letters: the atlas grows, and no two overlap
    std::vector<Font::Glyph> all;
    for (uint32_t c = 0x21; c < 0x500; ++c) if (font->Has(c) && font->Get(c).drawn) all.push_back(font->Get(c));
    CHECK(all.size() > 400 && font->AtlasHeight() > 256 && font->Pixels().size() == size_t(font->AtlasHeight()) * Font::kAtlasWidth);
    bool apart = true;
    for (size_t a = 0; a < all.size(); ++a)
    {
        apart = apart && all[a].v1 <= static_cast<float>(font->AtlasHeight()) && all[a].u1 <= static_cast<float>(Font::kAtlasWidth);
        for (size_t b = a + 1; b < all.size(); ++b)
            apart = apart && (all[a].u1 < all[b].u0 || all[b].u1 < all[a].u0 || all[a].v1 < all[b].v0 || all[b].v1 < all[a].v0);
    }
    CHECK(apart);
}

static void Unicode()
{
    using TextLayout::Letters;
    CHECK((Letters("Aé€😀") == std::vector<uint32_t>{ 'A', 0xE9, 0x20AC, 0x1F600 }));
    CHECK((Letters("a\xFF" "b") == std::vector<uint32_t>{ 'a', 0xFFFD, 'b' }));
    CHECK((Letters("a\xC3") == std::vector<uint32_t>{ 'a', 0xFFFD }));                  // cut short
    CHECK((Letters("\xE2\x82z") == std::vector<uint32_t>{ 0xFFFD, 'z' }));
    CHECK(Letters("\xC0\xAF").front() == 0xFFFD);                                      // a longer way to write '/'
    CHECK(Letters("").empty());
}

static void Lines()
{
    const std::shared_ptr<Font> font = Font::Make(Bytes(DX_ENGINE_ROOT "/assets/content/fonts/Roboto-Medium.ttf"), "Roboto");
    if (!font) { CHECK(false); return; }
    TextShape s;
    s.size = 100.0f;
    const LaidText one = TextLayout::Lay(*font, "Bonfire lit", s);
    CHECK(one.lines == 1 && one.letters.size() == 10 && one.count == 11 && one.order[7] == 8);
    CHECK(Near(one.height, font->LineHeight() * 100.0f, 0.01f) && one.letters[0].x == 0.0f && one.letters[0].y > 50.0f && one.letters[0].y < one.height);
    for (size_t i = 1; i < one.letters.size(); ++i) CHECK(one.letters[i].x > one.letters[i - 1].x);

    // twice the size, twice everything
    s.size = 200.0f;
    CHECK(Near(TextLayout::Lay(*font, "Bonfire lit", s).width, 2.0f * one.width, 0.01f));
    s.size = 100.0f;

    // ---- left, middle and right in a width
    s.width = 1000.0f;
    s.align = TextAlign::Centre;
    const LaidText middle = TextLayout::Lay(*font, "Bonfire lit", s);
    CHECK(Near(middle.letters[0].x, 0.5f * (1000.0f - one.width), 0.01f));
    s.align = TextAlign::Right;
    CHECK(Near(TextLayout::Lay(*font, "Bonfire lit", s).letters[0].x, 1000.0f - one.width, 0.01f));
    s.align = TextAlign::Left;

    // ---- words go on in the next line; the space it breaks at takes no room; no line is longer than it may be
    s.width = one.width * 0.9f;
    const LaidText two = TextLayout::Lay(*font, "Bonfire lit", s);
    CHECK(two.lines == 2 && two.letters[7].x == 0.0f && Near(two.letters[7].y - two.letters[0].y, font->LineHeight() * 100.0f, 0.01f) && two.width <= s.width);
    s.wrap = false;
    CHECK(TextLayout::Lay(*font, "Bonfire lit", s).lines == 1);
    s.wrap = true;
    s.width = 300.0f;
    const LaidText many = TextLayout::Lay(*font, "The fire fades and the lords go without thrones", s);
    CHECK(many.lines > 4 && many.width <= 300.01f);
    const LaidText cut = TextLayout::Lay(*font, "Unforgettableness", s);                 // a word that fits in no line is cut
    CHECK(cut.lines >= 2 && cut.letters.size() == 17 && cut.width <= 300.01f);
    s.width = 1.0f;
    CHECK(TextLayout::Lay(*font, "abc", s).lines == 3);                                  // (and one letter a line at worst: it ends)

    // ---- lines of its own
    s.width = 0.0f;
    const LaidText own = TextLayout::Lay(*font, "a\n\nb\r\nc", s);
    CHECK(own.lines == 4 && own.letters.size() == 3 && Near(own.height, 4.0f * font->LineHeight() * 100.0f, 0.01f));
    CHECK(TextLayout::Lay(*font, "a\n", s).lines == 2 && TextLayout::Lay(*font, "", s).lines == 0);
    s.lineSpacing = 2.0f;
    CHECK(Near(TextLayout::Lay(*font, "a\nb", s).letters[1].y - TextLayout::Lay(*font, "a\nb", s).letters[0].y, 2.0f * font->LineHeight() * 100.0f, 0.01f));
    s.lineSpacing = 1.0f;
    s.letterSpacing = 0.5f;
    CHECK(Near(TextLayout::Lay(*font, "ab", s).width - TextLayout::Lay(*font, "a", s).width - font->Get('b').advance * 100.0f - font->Kerning('a', 'b') * 100.0f, 50.0f, 0.01f));
}

static void Known()
{
    CHECK(Fonts::Get("") && Fonts::Get("") == Fonts::Get(Fonts::kDefault) && Fonts::ProblemOf("").empty());
    CHECK(Fonts::Get("assets/fonts/none.ttf") == Fonts::Get("") && !Fonts::ProblemOf("assets/fonts/none.ttf").empty());     // the engine's own stands in
    const auto kept = Fonts::Get("");
    Fonts::Forget();
    CHECK(Fonts::Get("") != kept);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    EngineRoot::Set(DX_ENGINE_ROOT);
    if (!Fonts::Get("")) { std::printf("FAILED: the engine's font is not there\n"); return 1; }
    Reading();
    Unicode();
    Lines();
    Known();
    Fonts::Forget();
    const auto from = std::chrono::steady_clock::now();
    for (uint32_t c = 0x21; c < 0x7F; ++c) Fonts::Get("")->Get(c);
    std::printf("reading the font and making its 94 usual letters: %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
