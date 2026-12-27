#include "dxpch.h"
#include "ScreenDrawList.h"
#include "Font.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        void AddText(Scene& scene, const ScreenElement& e, const ScreenTextComponent& t, float scale, bool playing, ScreenDrawList& list)
        {
            const std::shared_ptr<Font> font = t.text.empty() ? nullptr : Fonts::Get(t.font);
            const float size = t.size * scale;
            if (!font || !(size > 0.5f)) return;
            TextShape shape;
            shape.size = size;
            shape.width = std::max(e.x1 - e.x0, 1.0f);
            shape.wrap = t.wrap;
            shape.align = t.align;
            shape.lineSpacing = t.lineSpacing;
            shape.letterSpacing = t.letterSpacing;
            const LaidText laid = TextLayout::Lay(*font, t.text, shape);
            const float room = (e.y1 - e.y0) - laid.height;
            const float top = e.y0 + (t.place == TextPlace::Top ? 0.0f : t.place == TextPlace::Middle ? 0.5f * room : room);

            uint32_t shown = laid.count;
            if (playing && t.lettersPerSecond > 0.0f)
                shown = static_cast<uint32_t>(std::clamp(scene.Registry().get<ScreenRectComponent>(e.entity).runtime.time * t.lettersPerSecond, 0.0f, static_cast<float>(laid.count)));

            ScreenDraw draw;
            draw.font = font;
            const float reach = static_cast<float>(Font::kReach) / Font::kPixels;
            const auto add = [&](float dx, float dy, const float (&colour)[4], const float (&edge)[4], float soft)
            {
                for (size_t i = 0; i < laid.letters.size(); ++i)
                {
                    if (laid.order[i] >= shown) break;
                    const LaidLetter& l = laid.letters[i];
                    const Font::Glyph& g = font->Get(l.letter);
                    ScreenQuad q{};
                    const float x = e.x0 + l.x + dx, y = top + l.y + dy;
                    q.rect[0] = x + g.x0 * size; q.rect[1] = y + g.y0 * size; q.rect[2] = x + g.x1 * size; q.rect[3] = y + g.y1 * size;
                    q.uv[0] = g.u0; q.uv[1] = g.v0; q.uv[2] = g.u1; q.uv[3] = g.v1;
                    std::copy_n(colour, 4, q.colour);
                    std::copy_n(edge, 4, q.edge);
                    q.kind = 2.0f;
                    q.a = size / Font::kPixels;
                    q.b = soft;
                    draw.quads.push_back(q);
                }
            };
            const float opacity = std::clamp(t.colour.w, 0.0f, 1.0f) * e.opacity;
            const float outline = std::clamp(t.outline, 0.0f, 0.12f) * size;
            if (t.shadow > 0.0f)
            {
                const float black[4] = { 0.0f, 0.0f, 0.0f, std::min(t.shadow, 1.0f) * opacity }, none[4] = { 0.0f, 0.0f, 0.0f, outline };
                add(0.04f * size, 0.05f * size, black, none, std::max(0.5f * reach * size, 1.0f));
            }
            const float colour[4] = { t.colour.x * e.tint.x, t.colour.y * e.tint.y, t.colour.z * e.tint.z, opacity };
            const float edge[4] = { t.outlineColour.x * e.tint.x, t.outlineColour.y * e.tint.y, t.outlineColour.z * e.tint.z, outline };
            add(0.0f, 0.0f, colour, edge, 0.0f);
            if (!draw.quads.empty()) list.draws.push_back(std::move(draw));
        }

        void AddImage(const ScreenElement& e, const ScreenImageComponent& image, float scale, ScreenDrawList& list)
        {
            if (!(image.amount > 0.0f) || !(image.colour.w > 0.0f)) return;
            ScreenDraw draw;
            draw.picture = image.picture;
            draw.image = image;
            draw.x0 = e.x0; draw.y0 = e.y0; draw.x1 = e.x1; draw.y1 = e.y1;
            draw.scale = scale;
            draw.colour[0] = image.colour.x * e.tint.x;
            draw.colour[1] = image.colour.y * e.tint.y;
            draw.colour[2] = image.colour.z * e.tint.z;
            draw.colour[3] = std::min(image.colour.w, 1.0f) * e.opacity;
            list.draws.push_back(std::move(draw));
        }
    }

    void ScreenDrawing::Prepare(Scene& scene)
    {
        for (auto [id, t] : scene.Registry().view<ScreenTextComponent>().each())
            if (const std::shared_ptr<Font> font = t.text.empty() ? nullptr : Fonts::Get(t.font))
                for (const uint32_t letter : TextLayout::Letters(t.text)) font->Get(letter);
    }

    ScreenDrawList ScreenDrawing::Build(Scene& scene, float width, float height, const ScreenLayout::Options& options)
    {
        ScreenDrawList list;
        const float scale = ScreenLayout::Scale(width, height);
        for (const ScreenElement& e : ScreenLayout::Place(scene, width, height, options))
        {
            const entt::registry& registry = scene.Registry();
            if (const ScreenImageComponent* image = registry.try_get<ScreenImageComponent>(e.entity)) AddImage(e, *image, scale, list);
            if (const ScreenTextComponent* text = registry.try_get<ScreenTextComponent>(e.entity)) AddText(scene, e, *text, scale, options.playing, list);
        }
        for (auto [id, image] : scene.Registry().view<ScreenImageComponent>().each())
            if (!image.picture.empty() && std::find(list.pictures.begin(), list.pictures.end(), image.picture) == list.pictures.end()) list.pictures.push_back(image.picture);
        return list;
    }

    std::vector<ScreenQuad> ScreenDrawing::Quads(const ScreenDraw& d, float pictureWidth, float pictureHeight)
    {
        std::vector<ScreenQuad> quads;
        float x0 = d.x0, y0 = d.y0, x1 = d.x1, y1 = d.y1, u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
        if (!(x1 > x0) || !(y1 > y0)) return quads;
        const bool picture = pictureWidth > 0.0f && pictureHeight > 0.0f;
        const float border = picture && d.image.fit == ImageFit::Stretch ? std::max(d.image.border, 0.0f) : 0.0f;
        if (picture && d.image.fit != ImageFit::Stretch)
        {
            const float w = x1 - x0, h = y1 - y0, shape = pictureWidth / pictureHeight;
            const bool wider = w / h > shape;                                    // the rect is wider than the picture
            if (d.image.fit == ImageFit::Whole)
            {
                if (wider) { const float cut = 0.5f * (w - h * shape); x0 += cut; x1 -= cut; }
                else       { const float cut = 0.5f * (h - w / shape); y0 += cut; y1 -= cut; }
            }
            else if (wider) { const float part = 0.5f * (1.0f - shape * h / w); v0 = part; v1 = 1.0f - part; }
            else            { const float part = 0.5f * (1.0f - w / (h * shape)); u0 = part; u1 = 1.0f - part; }
        }
        const float whole[4] = { x0, y0, x1, y1 };

        // what is there of it: a bar is cut, not squeezed
        const float amount = std::clamp(d.image.amount, 0.0f, 1.0f);
        float cx0 = x0, cy0 = y0, cx1 = x1, cy1 = y1;
        switch (d.image.from)
        {
        case FillFrom::Left:   cx1 = x0 + (x1 - x0) * amount; break;
        case FillFrom::Right:  cx0 = x1 - (x1 - x0) * amount; break;
        case FillFrom::Top:    cy1 = y0 + (y1 - y0) * amount; break;
        case FillFrom::Bottom: cy0 = y1 - (y1 - y0) * amount; break;
        }

        const auto add = [&](float ax0, float ay0, float ax1, float ay1, float au0, float av0, float au1, float av1)
        {
            const float bx0 = std::max(ax0, cx0), by0 = std::max(ay0, cy0), bx1 = std::min(ax1, cx1), by1 = std::min(ay1, cy1);
            if (!(bx1 > bx0) || !(by1 > by0)) return;
            const auto at = [](float v, float a, float b, float ta, float tb) { return ta + (tb - ta) * (v - a) / (b - a); };
            ScreenQuad q{};
            q.rect[0] = bx0; q.rect[1] = by0; q.rect[2] = bx1; q.rect[3] = by1;
            q.uv[0] = at(bx0, ax0, ax1, au0, au1); q.uv[1] = at(by0, ay0, ay1, av0, av1);
            q.uv[2] = at(bx1, ax0, ax1, au0, au1); q.uv[3] = at(by1, ay0, ay1, av0, av1);
            std::copy_n(d.colour, 4, q.colour);
            std::copy_n(whole, 4, q.edge);
            q.kind = picture ? 1.0f : 0.0f;
            q.a = std::min(std::max(d.image.rounding, 0.0f) * d.scale, 0.5f * std::min(x1 - x0, y1 - y0));
            quads.push_back(q);
        };
        if (border <= 0.0f) { add(x0, y0, x1, y1, u0, v0, u1, v1); return quads; }

        // a frame: nine parts
        const float bu = std::min(border / pictureWidth, 0.5f), bv = std::min(border / pictureHeight, 0.5f);
        const float edge = std::min(border * d.scale, 0.5f * std::min(x1 - x0, y1 - y0));
        const float xs[4] = { x0, x0 + edge, x1 - edge, x1 }, ys[4] = { y0, y0 + edge, y1 - edge, y1 };
        const float us[4] = { 0.0f, bu, 1.0f - bu, 1.0f }, vs[4] = { 0.0f, bv, 1.0f - bv, 1.0f };
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                add(xs[column], ys[row], xs[column + 1], ys[row + 1], us[column], vs[row], us[column + 1], vs[row + 1]);
        return quads;
    }
}
