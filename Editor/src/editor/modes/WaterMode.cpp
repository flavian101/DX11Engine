#include "dxpch.h"
#include "editor/modes/WaterMode.h"
#include "editor/modes/EditorModes.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "camera/Camera.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/water/TerrainWater.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kGrab = 11.0f;          // pixels: how near the mouse must be to a handle
        constexpr ImU32 kLine = IM_COL32(90, 190, 255, 255);
        constexpr ImU32 kEdge = IM_COL32(90, 190, 255, 110);
        constexpr ImU32 kHandle = IM_COL32(235, 245, 255, 255);
        constexpr ImU32 kChosen = IM_COL32(255, 176, 40, 255);

        Entity SelectedRiver(EditorContext& ctx)
        {
            const Entity e = ctx.selection.Get();
            return e.IsValid() && e.Has<RiverComponent>() ? e : Entity();
        }

        struct Screen
        {
            XMFLOAT4X4 view, proj;
            const ViewportInput& at;
            bool Project(const XMFLOAT3& world, ImVec2& out) const
            {
                XMFLOAT2 s;
                if (!ViewportMath::ProjectToViewport(world, view, proj, at.imageW, at.imageH, s)) return false;
                out = ImVec2(at.imageX + s.x, at.imageY + s.y);
                return true;
            }
        };

        // The place of the ground under the mouse.
        bool Under(EditorContext& ctx, const ViewportInput& in, XMFLOAT3& hit)
        {
            XMFLOAT3 origin, direction;
            if (!in.MouseRay(ctx, origin, direction)) return false;
            TerrainHit ground;
            if (!TerrainQuery::Raycast(*ctx.scene, origin, direction, ground)) return false;
            hit = ground.point;
            return true;
        }

        bool Near(const ImVec2& a, const ImVec2& b, float reach)
        {
            return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) <= reach * reach;
        }
    }

    void WaterMode::Lake(EditorContext& ctx, const ViewportInput& in, ImDrawList* dl)
    {
        Camera& camera = *ctx.camera->GetCamera();
        const Screen screen{ camera.GetViewMatrix4X4(), camera.GetProjection4X4(), in };
        XMFLOAT3 hit{};
        const bool onGround = ctx.viewportHovered && Under(ctx, in, hit);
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
        char text[192];
        std::snprintf(text, sizeof text, m_NoHollow ? "Lake: no hollow there, the water would run down the slope: click lower ground   |   [ ] depth   |   Esc cancel"
                                                    : "Lake: click in a hollow to fill it, up to %.1f m deep   |   [ ] depth   |   Esc cancel", m_LakeDepth);
        in.Hint(dl, text);
        if (onGround && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            // no higher than its hollow holds: deeper, and the water would run on over the land
            const float level = TerrainWater::LakeLevel(*ctx.scene, hit.x, hit.z, hit.y + m_LakeDepth, LakeComponent{}.reach);
            m_NoHollow = level < hit.y + 0.1f;
            if (m_NoHollow) return;
            const Entity lake = TerrainWater::CreateLake(*ctx.scene, hit.x, hit.z, level, ctx.device);
            ctx.selection.Set(lake);
            ctx.revealSelection = true;
            ctx.MarkEdited();
            Stop(ctx);
        }
    }

    void WaterMode::Sea(EditorContext& ctx, const ViewportInput& in, ImDrawList* dl)
    {
        Camera& camera = *ctx.camera->GetCamera();
        const Screen screen{ camera.GetViewMatrix4X4(), camera.GetProjection4X4(), in };
        XMFLOAT3 hit{};
        const bool onGround = ctx.viewportHovered && Under(ctx, in, hit);
        if (onGround)           // a level line through the point: where the shore will be
        {
            ImVec2 a, b;
            if (screen.Project({ hit.x - 6.0f, hit.y, hit.z }, a) && screen.Project({ hit.x + 6.0f, hit.y, hit.z }, b)) dl->AddLine(a, b, kLine, 2.0f);
            if (screen.Project({ hit.x, hit.y, hit.z - 6.0f }, a) && screen.Project({ hit.x, hit.y, hit.z + 6.0f }, b)) dl->AddLine(a, b, kLine, 2.0f);
        }
        char text[128];
        std::snprintf(text, sizeof text, onGround ? "Sea: click where the shore should be: the water stands at %.1f m   |   Esc cancel"
                                                  : "Sea: click where the shore should be   |   Esc cancel", hit.y);
        in.Hint(dl, text);
        if (onGround && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            Entity sea = SceneEditing::CreateWater(*ctx.scene, ctx.device, Entity());
            if (sea.IsValid())
            {
                TransformComponent& transform = sea.Get<TransformComponent>();
                transform.position.y = hit.y;
                transform.MarkDirty();
                ctx.selection.Set(sea);
                ctx.revealSelection = true;
                ctx.MarkEdited();
            }
            Stop(ctx);
        }
    }

    void WaterMode::River(EditorContext& ctx, Entity river, const ViewportInput& in, ImDrawList* dl)
    {
        Camera& camera = *ctx.camera->GetCamera();
        const Screen screen{ camera.GetViewMatrix4X4(), camera.GetProjection4X4(), in };
        const RiverShape shape = TerrainWater::ShapeOf(*ctx.scene, river);
        const XMFLOAT3 origin = river.Get<TransformComponent>().WorldPosition();
        std::vector<RiverPoint>& points = river.Get<RiverComponent>().points;
        if (m_Point >= static_cast<int>(points.size())) m_Point = -1;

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
            const bool chosen = m_Point == static_cast<int>(i), hovered = onPoint == static_cast<int>(i);
            dl->AddCircleFilled(handles[i], chosen || hovered ? 7.5f : 6.0f, chosen ? kChosen : kHandle);
            dl->AddCircle(handles[i], chosen || hovered ? 7.5f : 6.0f, IM_COL32(0, 0, 0, 200), 0, 1.5f);
        }

        XMFLOAT3 hit{};
        const bool onGround = (over || m_Dragging) && Under(ctx, in, hit);

        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            if (onPoint >= 0)
            {
                m_Point = onPoint;
                m_Dragging = true;
            }
            else if (onBetween >= 0)
            {
                const RiverNode& middle = nodes[(shape.pointNode[onBetween] + shape.pointNode[onBetween + 1]) / 2];
                const float width = 0.5f * (points[onBetween].width + points[onBetween + 1].width);
                points.insert(points.begin() + onBetween + 1, { middle.centre.x - origin.x, middle.centre.z - origin.z, width });
                m_Point = onBetween + 1;
                m_Dragging = true;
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
                    m_Point = 0;
                }
                else
                {
                    const bool atStart = m_Point == 0 && points.size() > 1;
                    const float width = points.empty() ? 1.0f : (atStart ? points.front() : points.back()).width;
                    const int at = atStart ? 0 : static_cast<int>(points.size());
                    points.insert(points.begin() + at, { hit.x - origin.x, hit.z - origin.z, width });
                    m_Point = at;
                    m_Dragging = true;
                }
                ctx.MarkEdited();
            }
        }
        else if (m_Dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const ImVec2 delta = ImGui::GetIO().MouseDelta;
            if (onGround && m_Point >= 0 && (delta.x != 0.0f || delta.y != 0.0f))
            {
                points[m_Point].x = hit.x - origin.x;
                points[m_Point].z = hit.z - origin.z;
                ctx.MarkEdited();
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_Dragging = false;

        in.Hint(dl, points.size() < 2
                ? "River: click the ground to place its course, from where it starts to where it ends   |   Enter done"
                : "River: drag a point   |   click: add, small dot: insert   |   Del remove   |   [ ] width here   |   Enter done");
    }

    bool WaterMode::OnViewport(EditorContext& ctx, const ViewportInput& in)
    {
        // selecting a river here starts editing its course; selecting something else ends it
        const Entity river = SelectedRiver(ctx);
        if (m_Tool == Tool::None && river.IsValid()) EditCourse(ctx);
        if (m_Tool == Tool::EditRiver && !river.IsValid()) { m_Tool = Tool::None; m_Point = -1; }
        if (m_Tool == Tool::None && !ctx.flying)
        {
            in.Hint(ImGui::GetWindowDrawList(), "Water: make a River, Lake or Sea in the Tools window   |   select a river to shape its course   |   Esc: Select");
            return false;
        }
        if (m_Tool == Tool::None || !ctx.scene || !ctx.camera || ctx.flying) { m_Dragging = false; return m_Tool != Tool::None; }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(in.imageX, in.imageY), ImVec2(in.imageX + in.imageW, in.imageY + in.imageH), true);
        if (m_Tool == Tool::PlaceLake) Lake(ctx, in, dl);
        else if (m_Tool == Tool::PlaceSea) Sea(ctx, in, dl);
        else River(ctx, river, in, dl);
        dl->PopClipRect();
        return true;
    }

    bool WaterMode::HandleKeys(EditorContext& ctx)
    {
        if (m_Tool == Tool::None) return false;
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) { Stop(ctx); return false; }
        const bool narrower = ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true), wider = ImGui::IsKeyPressed(ImGuiKey_RightBracket, true);
        if (m_Tool == Tool::PlaceSea) return false;
        if (m_Tool == Tool::PlaceLake)
        {
            if (narrower) m_LakeDepth = std::max(m_LakeDepth * 0.85f, 0.2f);
            if (wider)    m_LakeDepth = std::min(m_LakeDepth * 1.18f, 200.0f);
            return false;
        }
        Entity river = SelectedRiver(ctx);
        if (!river.IsValid()) return false;
        std::vector<RiverPoint>& points = river.Get<RiverComponent>().points;
        if (m_Point >= 0 && m_Point < static_cast<int>(points.size()))
        {
            if (narrower || wider)
            {
                points[m_Point].width = std::clamp(points[m_Point].width * (wider ? 1.12f : 0.89f), 0.1f, 10.0f);
                ctx.MarkEdited();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))
            {
                points.erase(points.begin() + m_Point);
                m_Point = std::min(m_Point, static_cast<int>(points.size()) - 1);
                m_Dragging = false;
                ctx.MarkEdited();
            }
        }
        return true;
    }

    bool WaterMode::DrawPanel(EditorContext& ctx)
    {
        bool changed = false;
        if (PropertyGrid::Section("Make water"))
        {
            ImGui::BeginDisabled(!ctx.scene || !ctx.device);
            const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
            if (ImGui::Button("River", ImVec2(width, 0)) && ctx.scene)
            {
                XMFLOAT3 at = ctx.SpawnPoint();
                TerrainQuery::HeightAt(*ctx.scene, at.x, at.z, at.y);
                Entity river = TerrainWater::CreateRiver(*ctx.scene, {}, ctx.device);
                if (river.IsValid())
                {
                    river.Get<TransformComponent>().position = at;
                    river.Get<TransformComponent>().MarkDirty();
                    ctx.selection.Set(river);
                    ctx.revealSelection = true;
                    ctx.MarkEdited();
                    changed = true;
                    EditCourse(ctx);
                }
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Then click the ground in the viewport, from where it starts to where it ends.");
            ImGui::SameLine();
            const bool anyGround = ctx.scene && !ctx.scene->Registry().view<TerrainComponent>().empty();
            ImGui::BeginDisabled(!anyGround);
            if (ImGui::Button("Lake", ImVec2(width, 0))) PlaceLake(ctx);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(anyGround ? "Then click a hollow in the ground: the water fills it." : "A lake fills a hollow in a terrain: make a terrain first.");
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Sea", ImVec2(width, 0)) && ctx.scene)
            {
                if (anyGround) PlaceSea(ctx);           // the level is where the shore is clicked
                else
                {
                    Entity sea = SceneEditing::CreateWater(*ctx.scene, ctx.device, Entity());
                    if (sea.IsValid())
                    {
                        ctx.selection.Set(sea);
                        ctx.revealSelection = true;
                        ctx.MarkEdited();
                        changed = true;
                    }
                }
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(anyGround ? "Then click the ground where the shore should be: the water stands at that height, as far as you can see."
                                            : "A level of water as far as you can see. Move it up or down with the gizmo in Select mode.");
            ImGui::EndDisabled();
        }

        ImGui::Spacing();
        switch (m_Tool)
        {
        case Tool::PlaceLake:
            if (PropertyGrid::Begin("lake"))
            {
                PropertyGrid::Float("Depth", m_LakeDepth, 0.05f, 0.2f, 200.0f, "%.1f m", "Metres of water over the place you click. [ ] in the viewport.");
                PropertyGrid::End();
            }
            PropertyGrid::Note("Click a hollow in the ground in the viewport. Deeper than the hollow holds, it fills it to the rim. Esc cancels.");
            break;
        case Tool::PlaceSea:
            PropertyGrid::Note("Click the ground in the viewport where the shore should be: the water stands at that height. Esc cancels.");
            break;
        case Tool::EditRiver:
            PropertyGrid::Note("Editing the selected river's course in the viewport. Its shape and look are in the Inspector. Enter when done.");
            if (ImGui::Button("Done", ImVec2(-FLT_MIN, 0))) Stop(ctx);
            break;
        case Tool::None:
            PropertyGrid::Note("Select a river to edit its course here, or make one above.");
            break;
        }
        return changed;
    }

    void WaterMode::OnExit(EditorContext&)
    {
        m_Tool = Tool::None;
        m_Point = -1;
        m_Dragging = false;
    }

    void WaterMode::EditCourse(EditorContext& ctx)
    {
        ctx.Modes().Enter(ctx, EditorModeId::Water);
        m_Tool = Tool::EditRiver;
        m_Point = -1;
        m_Dragging = false;
    }

    void WaterMode::PlaceLake(EditorContext& ctx)
    {
        ctx.Modes().Enter(ctx, EditorModeId::Water);
        m_Tool = Tool::PlaceLake;
        m_NoHollow = false;
        m_Dragging = false;
    }

    void WaterMode::PlaceSea(EditorContext& ctx)
    {
        ctx.Modes().Enter(ctx, EditorModeId::Water);
        m_Tool = Tool::PlaceSea;
        m_Dragging = false;
    }

    void WaterMode::Stop(EditorContext& ctx)
    {
        if (ctx.Modes().Active() == EditorModeId::Water) ctx.Modes().Enter(ctx, EditorModeId::Select);
        OnExit(ctx);
    }
}
