#include "dxpch.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include <cmath>
#include <initializer_list>

namespace DXEngine
{
    namespace EditorIcons
    {
        namespace
        {
            constexpr float kPi = 3.14159265f;

            // unit coordinates (-0.5 .. 0.5) -> pixels
            struct Space
            {
                ImVec2 c; float s;
                ImVec2 operator()(float x, float y) const { return ImVec2(c.x + x * s, c.y + y * s); }
            };

            void Arrow(ImDrawList* l, const Space& sp, float x0, float y0, float x1, float y1, ImU32 col, float th)
            {
                l->AddLine(sp(x0, y0), sp(x1, y1), col, th);
                // head: a small triangle at the tip, pointing along the line
                const float dx = x1 - x0, dy = y1 - y0;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len < 1e-4f) return;
                const float ux = dx / len, uy = dy / len, h = 0.16f, w = 0.10f;
                l->AddTriangleFilled(sp(x1 + ux * 0.02f, y1 + uy * 0.02f),
                                     sp(x1 - ux * h - uy * w, y1 - uy * h + ux * w),
                                     sp(x1 - ux * h + uy * w, y1 - uy * h - ux * w), col);
            }

            void Lines(ImDrawList* l, std::initializer_list<ImVec2> points, ImU32 col, float th)
            {
                l->AddPolyline(points.begin(), static_cast<int>(points.size()), col, ImDrawFlags_None, th);
            }

            void Rays(ImDrawList* l, const Space& sp, float cx, float cy, float r0, float r1, int count, ImU32 col, float th)
            {
                for (int i = 0; i < count; ++i)
                {
                    const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(count);
                    l->AddLine(sp(cx + std::cos(a) * r0, cy + std::sin(a) * r0), sp(cx + std::cos(a) * r1, cy + std::sin(a) * r1), col, th);
                }
            }

            void EyeShape(ImDrawList* l, const Space& sp, ImU32 col, float th)
            {
                ImVec2 pts[24];
                for (int i = 0; i < 12; ++i)                   // upper lid, left to right
                {
                    const float t = -1.0f + 2.0f * static_cast<float>(i) / 11.0f;
                    pts[i] = sp(t * 0.46f, -0.26f * (1.0f - t * t));
                }
                for (int i = 0; i < 12; ++i)                   // lower lid, right to left
                {
                    const float t = 1.0f - 2.0f * static_cast<float>(i) / 11.0f;
                    pts[12 + i] = sp(t * 0.46f, 0.26f * (1.0f - t * t));
                }
                l->AddPolyline(pts, 24, col, ImDrawFlags_Closed, th);
                l->AddCircleFilled(sp(0, 0), sp.s * 0.13f, col);
            }
        }

        void Draw(ImDrawList* l, Icon icon, ImVec2 center, float size, ImU32 col)
        {
            const Space sp{ center, size };
            const float th = std::max(1.0f, size * 0.085f);

            switch (icon)
            {
            case Icon::Entity:       // a dashed-corner square: "an empty thing"
            {
                const float a = 0.34f, k = 0.14f;
                for (int sx : { -1, 1 })
                    for (int sy : { -1, 1 })
                    {
                        l->AddLine(sp(sx * a, sy * a), sp(sx * (a - k), sy * a), col, th);
                        l->AddLine(sp(sx * a, sy * a), sp(sx * a, sy * (a - k)), col, th);
                    }
                l->AddCircleFilled(sp(0, 0), size * 0.07f, col);
                break;
            }
            case Icon::Mesh:         // a cube
            {
                const float r = 0.42f;
                ImVec2 hex[6];
                for (int i = 0; i < 6; ++i)
                {
                    const float a = kPi / 6.0f + 2.0f * kPi * static_cast<float>(i) / 6.0f;
                    hex[i] = sp(std::cos(a) * r, std::sin(a) * r);
                }
                l->AddPolyline(hex, 6, col, ImDrawFlags_Closed, th);
                l->AddLine(sp(0, 0), hex[1], col, th);
                l->AddLine(sp(0, 0), hex[3], col, th);
                l->AddLine(sp(0, 0), hex[5], col, th);
                break;
            }
            case Icon::Light:        // a bulb
                l->AddCircle(sp(0, -0.10f), size * 0.24f, col, 20, th);
                l->AddLine(sp(-0.12f, 0.24f), sp(0.12f, 0.24f), col, th);
                l->AddLine(sp(-0.09f, 0.36f), sp(0.09f, 0.36f), col, th);
                Rays(l, sp, 0.0f, -0.10f, 0.34f, 0.46f, 6, col, th);
                break;
            case Icon::Sun:          // a disc with rays
                l->AddCircleFilled(sp(0, 0), size * 0.17f, col);
                Rays(l, sp, 0.0f, 0.0f, 0.27f, 0.42f, 8, col, th);
                break;
            case Icon::Particles:    // a puff of dots, bigger at the bottom, smaller as they rise
                l->AddCircleFilled(sp(-0.12f, 0.28f), size * 0.13f, col);
                l->AddCircleFilled(sp(0.18f, 0.20f), size * 0.10f, col);
                l->AddCircleFilled(sp(-0.20f, -0.02f), size * 0.085f, col);
                l->AddCircleFilled(sp(0.06f, -0.08f), size * 0.075f, col);
                l->AddCircleFilled(sp(0.28f, -0.22f), size * 0.06f, col);
                l->AddCircleFilled(sp(-0.04f, -0.34f), size * 0.055f, col);
                break;
            case Icon::Camera:       // a box with a lens cone on its right
                l->AddRect(sp(-0.40f, -0.22f), sp(0.14f, 0.24f), col, size * 0.05f, 0, th);
                l->AddTriangle(sp(0.14f, 0.01f), sp(0.40f, -0.18f), sp(0.40f, 0.20f), col, th);
                l->AddCircleFilled(sp(-0.13f, 0.01f), size * 0.08f, col);
                break;
            case Icon::Spot:         // a cone of light
                l->AddTriangle(sp(0, -0.40f), sp(-0.34f, 0.32f), sp(0.34f, 0.32f), col, th);
                l->AddLine(sp(-0.34f, 0.32f), sp(0.34f, 0.32f), col, th);
                l->AddCircleFilled(sp(0, -0.34f), size * 0.07f, col);
                break;
            case Icon::Sky:          // a cloud
                l->AddCircleFilled(sp(-0.16f, 0.06f), size * 0.18f, col);
                l->AddCircleFilled(sp(0.06f, -0.06f), size * 0.23f, col);
                l->AddCircleFilled(sp(0.26f, 0.08f), size * 0.15f, col);
                l->AddRectFilled(sp(-0.16f, 0.08f), sp(0.26f, 0.23f), col);
                break;

            case Icon::Select:       // the pointer
            {
                const ImVec2 poly[7] = { sp(-0.28f, -0.44f), sp(0.34f, 0.10f), sp(0.04f, 0.14f), sp(0.20f, 0.46f),
                                         sp(0.06f, 0.52f), sp(-0.10f, 0.20f), sp(-0.28f, 0.36f) };
                l->AddConvexPolyFilled(poly, 7, col);
                break;
            }
            case Icon::Move:         // four arrows
                Arrow(l, sp, 0, 0, 0, -0.44f, col, th);
                Arrow(l, sp, 0, 0, 0,  0.44f, col, th);
                Arrow(l, sp, 0, 0, -0.44f, 0, col, th);
                Arrow(l, sp, 0, 0,  0.44f, 0, col, th);
                break;
            case Icon::Rotate:       // an arc with a head
            {
                const int n = 18;
                ImVec2 arc[n];
                for (int i = 0; i < n; ++i)
                {
                    const float a = -0.35f * kPi + 1.6f * kPi * static_cast<float>(i) / static_cast<float>(n - 1);
                    arc[i] = sp(std::cos(a) * 0.36f, std::sin(a) * 0.36f);
                }
                l->AddPolyline(arc, n, col, ImDrawFlags_None, th);
                const ImVec2 tip = arc[n - 1];
                l->AddTriangleFilled(ImVec2(tip.x + size * 0.14f, tip.y - size * 0.02f),
                                     ImVec2(tip.x - size * 0.16f, tip.y - size * 0.06f),
                                     ImVec2(tip.x - size * 0.02f, tip.y + size * 0.16f), col);
                break;
            }
            case Icon::Scale:        // a box with an arrow to its corner
                l->AddRect(sp(-0.40f, -0.10f), sp(0.10f, 0.40f), col, 0.0f, 0, th);
                Arrow(l, sp, -0.05f, 0.05f, 0.42f, -0.42f, col, th);
                break;

            case Icon::Play:
                l->AddTriangleFilled(sp(-0.24f, -0.34f), sp(-0.24f, 0.34f), sp(0.36f, 0.0f), col);
                break;
            case Icon::Stop:
                l->AddRectFilled(sp(-0.28f, -0.28f), sp(0.28f, 0.28f), col, size * 0.05f);
                break;

            case Icon::Eye:    EyeShape(l, sp, col, th); break;
            case Icon::EyeOff: EyeShape(l, sp, col, th); l->AddLine(sp(-0.40f, 0.36f), sp(0.40f, -0.36f), col, th * 1.3f); break;
            case Icon::Search:
                l->AddCircle(sp(-0.08f, -0.08f), size * 0.26f, col, 18, th);
                l->AddLine(sp(0.12f, 0.12f), sp(0.40f, 0.40f), col, th * 1.3f);
                break;
            case Icon::Close:
                l->AddLine(sp(-0.26f, -0.26f), sp(0.26f, 0.26f), col, th * 1.2f);
                l->AddLine(sp(-0.26f, 0.26f), sp(0.26f, -0.26f), col, th * 1.2f);
                break;
            case Icon::Plus:
                l->AddLine(sp(-0.30f, 0), sp(0.30f, 0), col, th * 1.2f);
                l->AddLine(sp(0, -0.30f), sp(0, 0.30f), col, th * 1.2f);
                break;
            case Icon::Wireframe:    // a cube drawn as lines only
            {
                l->AddRect(sp(-0.38f, -0.20f), sp(0.14f, 0.32f), col, 0.0f, 0, th);
                l->AddRect(sp(-0.14f, -0.38f), sp(0.38f, 0.14f), col, 0.0f, 0, th);
                for (int sx : { 0, 1 }) for (int sy : { 0, 1 })
                    l->AddLine(sp(-0.38f + sx * 0.52f, -0.20f + sy * 0.52f), sp(-0.14f + sx * 0.52f, -0.38f + sy * 0.52f), col, th);
                break;
            }
            case Icon::Shadow:       // a disc and its shadow
                l->AddCircleFilled(sp(-0.10f, -0.14f), size * 0.20f, col);
                l->AddEllipseFilled(sp(0.06f, 0.30f), ImVec2(size * 0.34f, size * 0.10f), (col & 0x00FFFFFF) | 0x66000000);
                break;

            case Icon::Folder:
            case Icon::FolderOpen:
            {
                // a tab on the top left, then the body; the open folder is drawn as an outline with a slanted front
                const ImVec2 tab[5] = { sp(-0.44f, -0.30f), sp(-0.14f, -0.30f), sp(-0.04f, -0.18f), sp(0.44f, -0.18f), sp(0.44f, 0.34f) };
                if (icon == Icon::Folder)
                {
                    l->AddRectFilled(sp(-0.44f, -0.18f), sp(0.44f, 0.34f), col, size * 0.06f);
                    l->AddRectFilled(sp(-0.44f, -0.30f), sp(-0.10f, -0.14f), col, size * 0.05f);
                }
                else
                {
                    l->AddPolyline(tab, 5, col, ImDrawFlags_None, th);
                    l->AddLine(sp(-0.44f, -0.30f), sp(-0.44f, 0.34f), col, th);
                    const ImVec2 front[4] = { sp(-0.44f, 0.34f), sp(-0.30f, -0.06f), sp(0.56f, -0.06f), sp(0.44f, 0.34f) };
                    l->AddConvexPolyFilled(front, 4, (col & 0x00FFFFFF) | 0xB0000000);
                }
                break;
            }
            case Icon::Image:        // a picture: frame, sun, hills
                l->AddRect(sp(-0.42f, -0.34f), sp(0.42f, 0.34f), col, size * 0.05f, 0, th);
                l->AddCircleFilled(sp(-0.18f, -0.12f), size * 0.07f, col);
                {
                    const ImVec2 hills[4] = { sp(-0.40f, 0.32f), sp(-0.10f, 0.04f), sp(0.10f, 0.20f), sp(0.22f, 0.08f) };
                    l->AddPolyline(hills, 4, col, ImDrawFlags_None, th);
                    l->AddLine(sp(0.22f, 0.08f), sp(0.40f, 0.30f), col, th);
                }
                break;
            case Icon::SceneFile:    // a clapper: a world in a frame
                l->AddRect(sp(-0.40f, -0.26f), sp(0.40f, 0.38f), col, size * 0.04f, 0, th);
                l->AddLine(sp(-0.40f, -0.26f), sp(-0.28f, -0.44f), col, th);
                l->AddLine(sp(-0.14f, -0.26f), sp(-0.02f, -0.44f), col, th);
                l->AddLine(sp(0.12f, -0.26f), sp(0.24f, -0.44f), col, th);
                l->AddCircle(sp(0.0f, 0.06f), size * 0.15f, col, 16, th);
                break;
            case Icon::Code:         // < / >
                Lines(l, { sp(-0.14f, -0.28f), sp(-0.40f, 0.0f), sp(-0.14f, 0.28f) }, col, th);
                Lines(l, { sp(0.14f, -0.28f), sp(0.40f, 0.0f), sp(0.14f, 0.28f) }, col, th);
                l->AddLine(sp(0.06f, -0.34f), sp(-0.06f, 0.34f), col, th);
                break;
            case Icon::File:         // a page with a folded corner
            {
                const ImVec2 page[5] = { sp(-0.30f, -0.42f), sp(0.08f, -0.42f), sp(0.30f, -0.20f), sp(0.30f, 0.42f), sp(-0.30f, 0.42f) };
                l->AddPolyline(page, 5, col, ImDrawFlags_Closed, th);
                l->AddLine(sp(0.08f, -0.42f), sp(0.08f, -0.20f), col, th);
                l->AddLine(sp(0.08f, -0.20f), sp(0.30f, -0.20f), col, th);
                break;
            }

            case Icon::Grid:
                for (int gx = 0; gx < 2; ++gx)
                    for (int gy = 0; gy < 2; ++gy)
                        l->AddRectFilled(sp(-0.38f + gx * 0.42f, -0.38f + gy * 0.42f), sp(-0.04f + gx * 0.42f, -0.04f + gy * 0.42f), col, size * 0.04f);
                break;
            case Icon::List:
                for (int row = 0; row < 3; ++row)
                {
                    const float y = -0.28f + row * 0.28f;
                    l->AddCircleFilled(sp(-0.34f, y), size * 0.045f, col);
                    l->AddLine(sp(-0.20f, y), sp(0.40f, y), col, th);
                }
                break;
            case Icon::Refresh:      // an arc with a head, almost a full circle
            {
                const int n = 20;
                ImVec2 arc[n];
                for (int i = 0; i < n; ++i)
                {
                    const float a = -0.15f * kPi + 1.7f * kPi * static_cast<float>(i) / static_cast<float>(n - 1);
                    arc[i] = sp(std::cos(a) * 0.32f, std::sin(a) * 0.32f);
                }
                l->AddPolyline(arc, n, col, ImDrawFlags_None, th);
                const ImVec2 tip = arc[n - 1];
                l->AddTriangleFilled(ImVec2(tip.x - size * 0.14f, tip.y - size * 0.10f), ImVec2(tip.x + size * 0.10f, tip.y - size * 0.12f),
                                     ImVec2(tip.x + size * 0.02f, tip.y + size * 0.12f), col);
                break;
            }
            case Icon::Download:     // an arrow into a tray
                Arrow(l, sp, 0.0f, -0.40f, 0.0f, 0.12f, col, th);
                Lines(l, { sp(-0.38f, 0.10f), sp(-0.38f, 0.38f), sp(0.38f, 0.38f), sp(0.38f, 0.10f) }, col, th);
                break;

            case Icon::ChevronLeft:
                Lines(l, { sp(0.14f, -0.30f), sp(-0.16f, 0.0f), sp(0.14f, 0.30f) }, col, th * 1.2f);
                break;
            case Icon::ChevronRight:
                Lines(l, { sp(-0.14f, -0.30f), sp(0.16f, 0.0f), sp(-0.14f, 0.30f) }, col, th * 1.2f);
                break;
            case Icon::ChevronDown:
                Lines(l, { sp(-0.30f, -0.12f), sp(0.0f, 0.18f), sp(0.30f, -0.12f) }, col, th * 1.2f);
                break;

            case Icon::Info:
                l->AddCircle(sp(0, 0), size * 0.40f, col, 24, th);
                l->AddCircleFilled(sp(0, -0.18f), size * 0.05f, col);
                l->AddLine(sp(0, -0.04f), sp(0, 0.24f), col, th * 1.3f);
                break;
            case Icon::Warning:
                l->AddTriangle(sp(0, -0.40f), sp(-0.44f, 0.34f), sp(0.44f, 0.34f), col, th);
                l->AddLine(sp(0, -0.12f), sp(0, 0.10f), col, th * 1.3f);
                l->AddCircleFilled(sp(0, 0.24f), size * 0.045f, col);
                break;
            case Icon::Error:
                l->AddCircle(sp(0, 0), size * 0.40f, col, 24, th);
                l->AddLine(sp(-0.16f, -0.16f), sp(0.16f, 0.16f), col, th * 1.2f);
                l->AddLine(sp(-0.16f, 0.16f), sp(0.16f, -0.16f), col, th * 1.2f);
                break;
            case Icon::Star:
            case Icon::StarOutline:
            {
                ImVec2 tips[10];
                for (int i = 0; i < 10; ++i)
                {
                    const float a = kPi * static_cast<float>(i) / 5.0f - 0.5f * kPi, r = i % 2 ? 0.19f : 0.46f;
                    tips[i] = sp(std::cos(a) * r, std::sin(a) * r + 0.03f);
                }
                if (icon == Icon::Star) l->AddConcavePolyFilled(tips, 10, col);
                else l->AddPolyline(tips, 10, col, ImDrawFlags_Closed, th);
                break;
            }
            case Icon::Clock:
                l->AddCircle(sp(0, 0), size * 0.40f, col, 24, th);
                Lines(l, { sp(0, -0.24f), sp(0, 0.02f), sp(0.18f, 0.12f) }, col, th * 1.2f);
                break;
            case Icon::Check:
                Lines(l, { sp(-0.32f, 0.02f), sp(-0.10f, 0.26f), sp(0.34f, -0.24f) }, col, th * 1.4f);
                break;
            case Icon::Cloud:        // an outlined cloud with an arrow: something that lives elsewhere
                l->AddCircle(sp(-0.14f, 0.0f), size * 0.18f, col, 16, th);
                l->AddCircle(sp(0.08f, -0.10f), size * 0.22f, col, 18, th);
                l->AddCircle(sp(0.26f, 0.04f), size * 0.14f, col, 14, th);
                l->AddLine(sp(-0.14f, 0.18f), sp(0.26f, 0.18f), col, th);
                break;
            case Icon::Ruler:        // a ruler on a slant with its marks
            {
                const ImVec2 a = sp(-0.44f, 0.20f), b = sp(0.20f, -0.44f), c = sp(0.44f, -0.20f), d = sp(-0.20f, 0.44f);
                l->AddQuad(a, b, c, d, col, th);
                for (int i = 1; i <= 5; ++i)
                {
                    const float t = i / 6.0f;
                    const ImVec2 p(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
                    const float len = (i % 2 ? 0.12f : 0.20f) * size;
                    l->AddLine(p, ImVec2(p.x + len * 0.7071f, p.y + len * 0.7071f), col, th);
                }
                break;
            }
            case Icon::Lock:         // a padlock, closed
            case Icon::Unlock:       // ... and open: the shackle lifted off its right side
            {
                l->AddRectFilled(sp(-0.30f, -0.02f), sp(0.30f, 0.40f), col, size * 0.06f);
                const float lift = icon == Icon::Unlock ? -0.14f : 0.0f;
                const ImVec2 c = sp(0.0f, -0.10f + lift);
                l->PathArcTo(c, size * 0.19f, 3.14159f, 6.28318f, 12);
                l->PathStroke(col, ImDrawFlags_None, th * 1.2f);
                l->AddLine(sp(-0.19f, -0.10f + lift), sp(-0.19f, -0.02f), col, th * 1.2f);
                if (icon == Icon::Lock) l->AddLine(sp(0.19f, -0.10f), sp(0.19f, -0.02f), col, th * 1.2f);
                break;
            }
            case Icon::Prefab:       // a filled cube: the mesh's, solid
            {
                const float r = 0.42f;
                ImVec2 hex[6];
                for (int i = 0; i < 6; ++i)
                {
                    const float a = kPi / 6.0f + 2.0f * kPi * static_cast<float>(i) / 6.0f;
                    hex[i] = sp(std::cos(a) * r, std::sin(a) * r);
                }
                const ImU32 soft = (col & 0x00FFFFFFu) | (((col >> 24) * 90u / 255u) << 24);
                l->AddConvexPolyFilled(hex, 6, soft);
                l->AddPolyline(hex, 6, col, ImDrawFlags_Closed, th);
                for (const int i : { 1, 3, 5 }) l->AddLine(sp(0, 0), hex[i], col, th);
                break;
            }
            case Icon::Sound:        // a loudspeaker, and what comes out of it
            case Icon::SoundOff:     // ... or does not
            {
                const ImVec2 body[] = { sp(-0.42f, -0.14f), sp(-0.24f, -0.14f), sp(-0.02f, -0.36f), sp(-0.02f, 0.36f), sp(-0.24f, 0.14f), sp(-0.42f, 0.14f) };
                l->AddPolyline(body, IM_ARRAYSIZE(body), col, ImDrawFlags_Closed, th);
                if (icon == Icon::SoundOff)
                {
                    l->AddLine(sp(0.14f, -0.15f), sp(0.42f, 0.15f), col, th);
                    l->AddLine(sp(0.14f, 0.15f), sp(0.42f, -0.15f), col, th);
                    break;
                }
                for (const float r : { 0.20f, 0.38f })
                {
                    l->PathArcTo(sp(0.04f, 0.0f), size * r, -0.85f, 0.85f, 12);
                    l->PathStroke(col, 0, th);
                }
                break;
            }
            case Icon::Trigger:      // the corners of an area, somebody in it
                for (const float x : { -1.0f, 1.0f })
                    for (const float y : { -1.0f, 1.0f })
                    {
                        l->AddLine(sp(x * 0.40f, y * 0.40f), sp(x * 0.16f, y * 0.40f), col, th);
                        l->AddLine(sp(x * 0.40f, y * 0.40f), sp(x * 0.40f, y * 0.16f), col, th);
                    }
                l->AddCircleFilled(sp(0.0f, 0.0f), size * 0.12f, col);
                break;
            case Icon::Path:         // a bent line with its points
                l->AddBezierCubic(sp(-0.36f, 0.34f), sp(0.42f, 0.30f), sp(-0.42f, -0.30f), sp(0.36f, -0.34f), col, th);
                l->AddCircleFilled(sp(-0.36f, 0.34f), size * 0.10f, col);
                l->AddCircleFilled(sp(0.0f, 0.0f), size * 0.10f, col);
                l->AddCircleFilled(sp(0.36f, -0.34f), size * 0.10f, col);
                break;
            case Icon::Door:         // a doorway, and an arrow into it
                l->AddLine(sp(-0.06f, 0.42f), sp(-0.06f, -0.42f), col, th);
                l->AddLine(sp(-0.06f, -0.42f), sp(0.40f, -0.42f), col, th);
                l->AddLine(sp(0.40f, -0.42f), sp(0.40f, 0.42f), col, th);
                l->AddLine(sp(-0.06f, 0.42f), sp(0.40f, 0.42f), col, th);
                l->AddLine(sp(-0.46f, 0.0f), sp(0.20f, 0.0f), col, th);
                l->AddTriangleFilled(sp(0.06f, -0.14f), sp(0.06f, 0.14f), sp(0.26f, 0.0f), col);
                break;
            case Icon::Screen:       // a screen on its foot, a line of text on it
                l->AddRect(sp(-0.44f, -0.34f), sp(0.44f, 0.24f), col, size * 0.05f, 0, th);
                l->AddLine(sp(-0.20f, 0.40f), sp(0.20f, 0.40f), col, th);
                l->AddLine(sp(-0.24f, 0.08f), sp(0.24f, 0.08f), col, th);
                break;
            case Icon::Letters:      // a capital T
                l->AddLine(sp(-0.32f, -0.36f), sp(0.32f, -0.36f), col, th * 1.4f);
                l->AddLine(sp(0.0f, -0.36f), sp(0.0f, 0.38f), col, th * 1.4f);
                l->AddLine(sp(-0.12f, 0.38f), sp(0.12f, 0.38f), col, th);
                l->AddLine(sp(-0.32f, -0.36f), sp(-0.32f, -0.22f), col, th);
                l->AddLine(sp(0.32f, -0.36f), sp(0.32f, -0.22f), col, th);
                break;
            case Icon::Probe:        // a shiny ball: a window in it, and its shadow
                l->AddCircle(sp(0.0f, -0.05f), size * 0.36f, col, 0, th);
                l->AddRectFilled(sp(-0.20f, -0.25f), sp(-0.04f, -0.09f), col);
                l->AddLine(sp(-0.22f, 0.44f), sp(0.22f, 0.44f), col, th);
                break;
            case Icon::Material:     // a ball, its lit side filled
            {
                const float r = size * 0.38f;
                const ImU32 soft = (col & 0x00FFFFFFu) | (((col >> 24) * 90u / 255u) << 24);
                l->AddCircleFilled(sp(0.0f, 0.0f), r, soft);
                l->AddCircle(sp(0.0f, 0.0f), r, col, 0, th);
                l->AddCircleFilled(sp(-0.12f, -0.12f), size * 0.10f, col);
                break;
            }
            case Icon::States:       // two boxes, and a way from one to the other
                l->AddRect(sp(-0.44f, -0.40f), sp(0.06f, -0.10f), col, 0.0f, th);
                l->AddRect(sp(-0.06f, 0.10f), sp(0.44f, 0.40f), col, 0.0f, th);
                l->AddLine(sp(-0.24f, -0.10f), sp(-0.24f, 0.25f), col, th);
                l->AddLine(sp(-0.24f, 0.25f), sp(-0.10f, 0.25f), col, th);
                break;
            case Icon::Keyframe:     // a diamond
                l->AddQuadFilled(sp(0.0f, -0.36f), sp(0.36f, 0.0f), sp(0.0f, 0.36f), sp(-0.36f, 0.0f), col);
                break;
            case Icon::Record:
                l->AddCircleFilled(sp(0.0f, 0.0f), size * 0.30f, col);
                break;
            case Icon::ToStart:
                l->AddRectFilled(sp(-0.34f, -0.30f), sp(-0.22f, 0.30f), col);
                l->AddTriangleFilled(sp(0.30f, -0.32f), sp(-0.16f, 0.0f), sp(0.30f, 0.32f), col);
                break;
            case Icon::Filter:       // a funnel
                l->AddLine(sp(-0.40f, -0.32f), sp(0.40f, -0.32f), col, th);
                l->AddLine(sp(-0.40f, -0.32f), sp(-0.08f, 0.04f), col, th);
                l->AddLine(sp(0.40f, -0.32f), sp(0.08f, 0.04f), col, th);
                l->AddLine(sp(-0.08f, 0.04f), sp(-0.08f, 0.40f), col, th);
                l->AddLine(sp(0.08f, 0.04f), sp(0.08f, 0.32f), col, th);
                l->AddLine(sp(-0.08f, 0.40f), sp(0.08f, 0.32f), col, th);
                break;
            }
        }

        bool Button(const char* id, Icon icon, bool active, const char* tooltip, float size)
        {
            const float side = size > 0.0f ? size : ImGui::GetFrameHeight();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool pressed = ImGui::InvisibleButton(id, ImVec2(side, side));
            const bool hovered = ImGui::IsItemHovered();

            const EditorTheme::Palette& pal = EditorTheme::Colors();
            ImDrawList* list = ImGui::GetWindowDrawList();
            if (active || hovered)
            {
                const ImVec4 bg = active ? ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.85f)
                                         : ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
                list->AddRectFilled(p, ImVec2(p.x + side, p.y + side), ImGui::ColorConvertFloat4ToU32(bg), ImGui::GetStyle().FrameRounding);
            }
            const ImVec4 fg = active ? ImVec4(1, 1, 1, 1) : (hovered ? pal.text : ImVec4(pal.text.x, pal.text.y, pal.text.z, 0.78f));
            Draw(list, icon, ImVec2(p.x + side * 0.5f, p.y + side * 0.5f), side * 0.62f, ImGui::ColorConvertFloat4ToU32(fg));

            if (tooltip && hovered)
                ImGui::SetTooltip("%s", tooltip);
            return pressed;
        }
    }
}
