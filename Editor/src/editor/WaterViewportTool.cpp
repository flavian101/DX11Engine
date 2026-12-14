#include "dxpch.h"
#include "WaterViewportTool.h"
#include "camera/Camera.h"
#include "scene/Ray.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/water/TerrainWater.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace DXEngine
{
    namespace WaterViewportTool
    {
        using namespace DirectX;
        using Mode = EditorContext::WaterToolState::Mode;

        namespace
        {
            constexpr float kGrab = 11.0f;          // pixels: how near the mouse must be to a handle
            constexpr ImU32 kLine = IM_COL32(90, 190, 255, 255);
            constexpr ImU32 kEdge = IM_COL32(90, 190, 255, 110);
            constexpr ImU32 kHandle = IM_COL32(235, 245, 255, 255);
            constexpr ImU32 kChosen = IM_COL32(255, 176, 40, 255);

            Entity EditedRiver(EditorContext& ctx)
            {
                const Entity e = ctx.selection.Get();
                return e.IsValid() && e.Has<RiverComponent>() ? e : Entity();
            }

            struct Screen
            {
                XMFLOAT4X4 view, proj;
                const View& at;
                bool Project(const XMFLOAT3& world, ImVec2& out) const
                {
                    XMFLOAT2 s;
                    if (!ViewportMath::ProjectToViewport(world, view, proj, at.imageW, at.imageH, s)) return false;
                    out = ImVec2(at.imageX + s.x, at.imageY + s.y);
                    return true;
                }
            };

            // The place of the ground under the mouse.
            bool Under(EditorContext& ctx, const View& view, XMFLOAT3& hit)
            {
                const ImVec2 mouse = ImGui::GetMousePos();
                float x = 0, y = 0;
                if (!ViewportMath::ScreenToTarget(mouse.x, mouse.y, view.imageX, view.imageY, view.imageW, view.imageH, view.target.width, view.target.height, x, y))
                    return false;
                const Ray ray = RayIntersection::ProjectRay(*ctx.camera->GetCamera(), x, y, view.target.width, view.target.height);
                XMFLOAT3 origin, direction;
                XMStoreFloat3(&origin, ray.Origin);
                XMStoreFloat3(&direction, ray.Direction);
                TerrainHit ground;
                if (!TerrainQuery::Raycast(*ctx.scene, origin, direction, ground)) return false;
                hit = ground.point;
                return true;
            }

            void Hint(ImDrawList* dl, const View& view, const char* text)
            {
                const ImVec2 size = ImGui::CalcTextSize(text);
                const ImVec2 at(view.imageX + 10.0f, view.imageY + view.imageH - size.y - 12.0f);
                dl->AddRectFilled(ImVec2(at.x - 6, at.y - 4), ImVec2(at.x + size.x + 6, at.y + size.y + 4), IM_COL32(0, 0, 0, 170), 4.0f);
                dl->AddText(at, IM_COL32(255, 255, 255, 235), text);
            }

            bool Near(const ImVec2& a, const ImVec2& b, float reach)
            {
                return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) <= reach * reach;
            }

            void Lake(EditorContext& ctx, const View& view, const Screen& screen, ImDrawList* dl)
            {
                auto& tool = ctx.waterTools;
                XMFLOAT3 hit{};
                const bool onGround = ctx.viewportHovered && Under(ctx, view, hit);
                if (onGround)
                {
                    ImVec2 previous; bool has = false;
                    for (int i = 0; i <= 32; ++i)
                    {
                        const float a = 6.2831853f * static_cast<float>(i) / 32.0f;
                        ImVec2 p;
                        const bool ok = screen.Project({ hit.x + 2.0f * std::cos(a), hit.y, hit.z + 2.0f * std::sin(a) }, p);
                        if (ok && has) dl->AddLine(previous, p, kLine, 2.0f);
                        previous = p; has = ok;
                    }
                }
                char text[128];
                std::snprintf(text, sizeof text, "Lake: click in a hollow to fill it, %.1f m deep   |   [ ] depth   |   Esc cancel", tool.lakeDepth);
                Hint(dl, view, text);
                if (onGround && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    const Entity lake = TerrainWater::CreateLake(*ctx.scene, hit.x, hit.z, hit.y + tool.lakeDepth, ctx.device);
                    ctx.selection.Set(lake);
                    ctx.revealSelection = true;
                    ctx.MarkEdited();
                    Stop(ctx);
                }
            }

            void River(EditorContext& ctx, Entity river, const View& view, const Screen& screen, ImDrawList* dl)
            {
                auto& tool = ctx.waterTools;
                const RiverShape shape = TerrainWater::ShapeOf(*ctx.scene, river);
                const XMFLOAT3 origin = river.Get<TransformComponent>().WorldPosition();
                std::vector<RiverPoint>& points = river.Get<RiverComponent>().points;
                if (tool.point >= static_cast<int>(points.size())) tool.point = -1;

                // a little over the water or the ground, whichever is higher, so a handle is never buried
                const auto lifted = [&](float x, float z, float water)
                {
                    float ground = water;
                    TerrainQuery::HeightAt(*ctx.scene, x, z, ground);
                    return XMFLOAT3{ x, std::max(water, ground) + 0.15f, z };
                };

                // the course: its middle, its edges and which way it runs
                const std::vector<RiverNode>& nodes = shape.nodes;
                const auto edge = [&](const RiverNode& n, float side)
                { return lifted(n.centre.x + n.side.x * n.half * side, n.centre.z + n.side.y * n.half * side, n.centre.y); };
                const size_t stride = std::max<size_t>(1, nodes.size() / 400);
                for (const float side : { 0.0f, -1.0f, 1.0f })
                {
                    ImVec2 previous; bool has = false;
                    for (size_t i = 0; i < nodes.size(); i += stride)
                    {
                        ImVec2 p;
                        const bool ok = screen.Project(edge(nodes[std::min(i, nodes.size() - 1)], side), p);
                        if (ok && has) dl->AddLine(previous, p, side == 0.0f ? kLine : kEdge, side == 0.0f ? 2.0f : 1.0f);
                        previous = p; has = ok;
                    }
                }
                for (size_t i = 12; i + 1 < nodes.size(); i += 24)
                {
                    ImVec2 a, b;
                    if (!screen.Project(edge(nodes[i], 0.0f), a) || !screen.Project(edge(nodes[i + 1], 0.0f), b)) continue;
                    const float dx = b.x - a.x, dy = b.y - a.y, d = std::sqrt(dx * dx + dy * dy);
                    if (d < 1e-3f) continue;
                    const ImVec2 u(dx / d, dy / d), n(-u.y, u.x);
                    dl->AddTriangleFilled(ImVec2(a.x + u.x * 8, a.y + u.y * 8), ImVec2(a.x - u.x * 4 + n.x * 5, a.y - u.y * 4 + n.y * 5),
                                          ImVec2(a.x - u.x * 4 - n.x * 5, a.y - u.y * 4 - n.y * 5), kLine);
                }

                // the handles
                const bool shaped = shape.pointNode.size() == points.size() && !nodes.empty();
                const ImVec2 mouse = ImGui::GetMousePos();
                const bool over = ctx.viewportHovered;
                int onPoint = -1, onBetween = -1;
                std::vector<ImVec2> handles(points.size(), ImVec2(-1e6f, -1e6f));
                for (size_t i = 0; i < points.size(); ++i)
                {
                    const float x = origin.x + points[i].x, z = origin.z + points[i].z;
                    float water = -1.0e9f;
                    if (shaped) water = nodes[shape.pointNode[i]].centre.y;
                    else TerrainQuery::HeightAt(*ctx.scene, x, z, water);
                    if (water <= -1.0e9f) water = origin.y;
                    if (screen.Project(lifted(x, z, water), handles[i]) && over && Near(handles[i], mouse, kGrab)) onPoint = static_cast<int>(i);
                }
                for (size_t i = 0; shaped && i + 1 < points.size(); ++i)
                {
                    const RiverNode& middle = nodes[(shape.pointNode[i] + shape.pointNode[i + 1]) / 2];
                    ImVec2 p;
                    if (!screen.Project(edge(middle, 0.0f), p)) continue;
                    const bool hovered = over && onPoint < 0 && Near(p, mouse, kGrab * 0.8f);
                    if (hovered) onBetween = static_cast<int>(i);
                    dl->AddCircleFilled(p, hovered ? 5.0f : 3.0f, hovered ? kChosen : kHandle);
                }
                for (size_t i = 0; i < points.size(); ++i)
                {
                    const bool chosen = tool.point == static_cast<int>(i), hovered = onPoint == static_cast<int>(i);
                    dl->AddCircleFilled(handles[i], chosen || hovered ? 7.5f : 6.0f, chosen ? kChosen : kHandle);
                    dl->AddCircle(handles[i], chosen || hovered ? 7.5f : 6.0f, IM_COL32(0, 0, 0, 200), 0, 1.5f);
                }

                XMFLOAT3 hit{};
                const bool onGround = (over || tool.dragging) && Under(ctx, view, hit);

                if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    if (onPoint >= 0)
                    {
                        tool.point = onPoint;
                        tool.dragging = true;
                    }
                    else if (onBetween >= 0)
                    {
                        const RiverNode& middle = nodes[(shape.pointNode[onBetween] + shape.pointNode[onBetween + 1]) / 2];
                        const float width = 0.5f * (points[onBetween].width + points[onBetween + 1].width);
                        points.insert(points.begin() + onBetween + 1, { middle.centre.x - origin.x, middle.centre.z - origin.z, width });
                        tool.point = onBetween + 1;
                        tool.dragging = true;
                        ctx.MarkEdited();
                    }
                    else if (onGround)
                    {
                        if (points.empty() && !ctx.scene->GetParent(river).IsValid())
                        {
                            TransformComponent& t = river.Get<TransformComponent>();
                            t.position = hit;
                            t.MarkDirty();
                            points.push_back({ 0.0f, 0.0f, 1.0f });
                            tool.point = 0;
                        }
                        else
                        {
                            const bool atStart = tool.point == 0 && points.size() > 1;
                            const float width = points.empty() ? 1.0f : (atStart ? points.front() : points.back()).width;
                            const int at = atStart ? 0 : static_cast<int>(points.size());
                            points.insert(points.begin() + at, { hit.x - origin.x, hit.z - origin.z, width });
                            tool.point = at;
                            tool.dragging = true;
                        }
                        ctx.MarkEdited();
                    }
                }
                else if (tool.dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    const ImVec2 delta = ImGui::GetIO().MouseDelta;
                    if (onGround && tool.point >= 0 && (delta.x != 0.0f || delta.y != 0.0f))
                    {
                        points[tool.point].x = hit.x - origin.x;
                        points[tool.point].z = hit.z - origin.z;
                        ctx.MarkEdited();
                    }
                }
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) tool.dragging = false;

                Hint(dl, view, points.size() < 2
                     ? "River: click the ground to place its course, from where it starts to where it ends   |   Enter done"
                     : "River: drag a point   |   click: add, small dot: insert   |   Del remove   |   [ ] width here   |   Enter done");
            }
        }

        bool Update(EditorContext& ctx, const View& view)
        {
            auto& tool = ctx.waterTools;
            if (tool.mode == Mode::EditRiver && !EditedRiver(ctx).IsValid()) Stop(ctx);
            if (tool.mode == Mode::None || !ctx.scene || !ctx.camera || ctx.flying) { tool.dragging = false; return tool.mode != Mode::None; }

            Camera& camera = *ctx.camera->GetCamera();
            const Screen screen{ camera.GetViewMatrix4X4(), camera.GetProjection4X4(), view };
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(ImVec2(view.imageX, view.imageY), ImVec2(view.imageX + view.imageW, view.imageY + view.imageH), true);
            if (tool.mode == Mode::PlaceLake) Lake(ctx, view, screen, dl);
            else River(ctx, EditedRiver(ctx), view, screen, dl);
            dl->PopClipRect();
            return true;
        }

        bool HandleKeys(EditorContext& ctx)
        {
            auto& tool = ctx.waterTools;
            if (tool.mode == Mode::None) return false;
            const bool done = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)
                           || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
            const bool gizmo = ImGui::IsKeyPressed(ImGuiKey_Q, false) || ImGui::IsKeyPressed(ImGuiKey_W, false)
                            || ImGui::IsKeyPressed(ImGuiKey_E, false) || ImGui::IsKeyPressed(ImGuiKey_R, false);
            if (done || gizmo) { Stop(ctx); return false; }
            const bool narrower = ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true), wider = ImGui::IsKeyPressed(ImGuiKey_RightBracket, true);
            if (tool.mode == Mode::PlaceLake)
            {
                if (narrower) tool.lakeDepth = std::max(tool.lakeDepth * 0.85f, 0.2f);
                if (wider)    tool.lakeDepth = std::min(tool.lakeDepth * 1.18f, 200.0f);
                return false;
            }
            Entity river = EditedRiver(ctx);
            if (!river.IsValid()) return false;
            std::vector<RiverPoint>& points = river.Get<RiverComponent>().points;
            if (tool.point >= 0 && tool.point < static_cast<int>(points.size()))
            {
                if (narrower || wider)
                {
                    points[tool.point].width = std::clamp(points[tool.point].width * (wider ? 1.12f : 0.89f), 0.1f, 10.0f);
                    ctx.MarkEdited();
                }
                if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))
                {
                    points.erase(points.begin() + tool.point);
                    tool.point = std::min(tool.point, static_cast<int>(points.size()) - 1);
                    tool.dragging = false;
                    ctx.MarkEdited();
                }
            }
            return true;
        }

        void EditCourse(EditorContext& ctx)
        {
            ctx.waterTools.mode = Mode::EditRiver;
            ctx.waterTools.point = -1;
            ctx.waterTools.dragging = false;
            ctx.terrainTools.active = false;
        }

        void PlaceLake(EditorContext& ctx)
        {
            ctx.waterTools.mode = Mode::PlaceLake;
            ctx.waterTools.dragging = false;
            ctx.terrainTools.active = false;
        }

        void Stop(EditorContext& ctx)
        {
            ctx.waterTools.mode = Mode::None;
            ctx.waterTools.point = -1;
            ctx.waterTools.dragging = false;
        }
    }
}
