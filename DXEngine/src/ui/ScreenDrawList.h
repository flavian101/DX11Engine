#pragma once
// ============================================================================
// ScreenDrawList: what a view has over its finished picture, made of rectangles: each a plain colour, a part of a picture, or a letter. Made anew for
// every picture (Build) and drawn by ScreenPass (RenderView::SetScreen). No device: a picture is only named here.
// ============================================================================
#include "ui/ScreenComponents.h"
#include "ui/ScreenLayout.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Font;

    // One element of SRV_ScreenQuads. MIRRORED by struct ScreenQuad in Screen.hlsli.
    struct ScreenQuad
    {
        float rect[4];                                   // pixels of the picture: left, top, right, bottom
        float uv[4];                                     // ... of the texture, 0..1 (a letter: of its atlas, in pixels)
        float colour[4];
        float edge[4];                                   // a letter: the outline's colour, and how thick in pixels. Otherwise: the whole rect, for the corners
        float kind;                                      // 0 a plain colour, 1 a picture, 2 a letter
        float a;                                         // a letter: pixels of the screen to one of the atlas. Otherwise: the corners' radius in pixels
        float b;                                         // a letter: how soft its edge is, in pixels (a shadow)
        float unused;
    };
    static_assert(sizeof(ScreenQuad) == 80, "ScreenQuad must match Screen.hlsli");

    struct ScreenDraw
    {
        std::vector<ScreenQuad> quads;                   // letters
        std::shared_ptr<Font> font;                      // ... whose
        // or a picture (or plain colour), whose quads are made once its size is known (ScreenDrawing::Quads)
        std::string picture;
        ScreenImageComponent image;
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0, scale = 1.0f;
        float colour[4]{ 1, 1, 1, 1 };
    };

    struct ScreenDrawList
    {
        std::vector<ScreenDraw> draws;                   // the later ones over the earlier ones
        std::vector<std::string> pictures;               // of all there is in the scene, also what is not seen now: loaded before it is
        bool Empty() const { return draws.empty() && pictures.empty(); }
    };

    namespace ScreenDrawing
    {
        ScreenDrawList Build(Scene& scene, float width, float height, const ScreenLayout::Options& options);

        // Reads the fonts and draws the letters of every text there is, seen or not (about a millisecond a letter, the first time): while the screen is
        // covered, or a text that appears in the middle of the game would hold it up.
        void Prepare(Scene& scene);

        // The rectangles of an image: fitted, framed, filled up to its amount. The picture's size in pixels; 0 0: a plain colour.
        std::vector<ScreenQuad> Quads(const ScreenDraw& draw, float pictureWidth, float pictureHeight);
    }
}
