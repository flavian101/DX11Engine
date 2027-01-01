#include "dxpch.h"
#include "editor/modes/PathMode.h"
#include "editor/modes/EditorModes.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "editor/ScenePlacement.h"
#include "camera/Camera.h"
#include "scene/Components.h"
#include "scene/path/PathLine.h"
#include "scene/Ray.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/TerrainQuery.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kGrab = 11.0f;          // pixels: how near the mouse must be to a handle
        constexpr ImU32 kLine = IM_COL32(255, 214, 110, 255);
        constexpr ImU32 kEdge = IM_COL32(255, 214, 110, 120);
        constexpr ImU32 kFaint = IM_COL32(255, 214, 110, 150);
        constexpr ImU32 kHandle = IM_COL32(255, 250, 235, 255);
        constexpr ImU32 kChosen = IM_COL32(255, 140, 40, 255);

        Entity SelectedPath(const EditorContext& ctx)
        {
            const Entity e = ctx.selection.Get();
            return ctx.scene && e.IsValid() && ctx.scene->Registry().all_of<PathComponent>(e.Id()) ? e : Entity();
        }

        bool Near(const ImVec2& a, const ImVec2& b, float reach) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) <= reach * reach; }

        // What a point may lie on under the mouse: the ground; for a path that does nothing to the ground also what stands on it (a floor, stairs).
        bool Under(EditorContext& ctx, Entity path, const XMFLOAT3& origin, const XMFLOAT3& direction, XMFLOAT3& hit)
        {
            if (path.Has<GroundShapeComponent>() || path.Has<GroundPaintComponent>())
            {
                TerrainHit ground;
                if (!TerrainQuery::Raycast(*ctx.scene, origin, direction, ground)) return false;
                hit = ground.point;
                return true;
            }
            const PickResult on = ScenePlacement::Cast(*ctx.scene, Ray(XMLoadFloat3(&origin), XMLoadFloat3(&direction)), {});
            if (on) hit = on.point;
            return static_cast<bool>(on);
        }

        // Where the ray goes through the level 'y'. False when it does not within a kilometre or two.
        bool OnLevel(const XMFLOAT3& origin, const XMFLOAT3& direction, float y, XMFLOAT3& hit)
        {
            if (std::fabs(direction.y) < 1e-4f) return false;
            const float t = (y - origin.y) / direction.y;
            if (!(t > 0.0f) || t > 2000.0f) return false;
            hit = { origin.x + direction.x * t, y, origin.z + direction.z * t };
            return true;
        }
    }

    void PathMode::Draw(EditorContext& ctx, const PathLine& line, float imageX, float imageY, float imageW, float imageH, bool strong)
    {
        if (!ctx.camera || line.Empty()) return;
        Camera& camera = *ctx.camera->GetCamera();
        const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const auto project = [&](const XMFLOAT3& world, ImVec2& out)
        {
            XMFLOAT2 s;
            if (!ViewportMath::ProjectToViewport(world, view, proj, imageW, imageH, s)) return false;
            out = ImVec2(imageX + s.x, imageY + s.y);
            return true;
        };
        // (a little above, so that a path on the ground does not lie in it)
        const std::vector<PathNode>& nodes = line.Nodes();
        const auto place = [&](size_t i, float side)
        {
            const PathLine::Place p = line.At(nodes[i].along);
            const float across = std::hypot(p.direction.x, p.direction.z), much = across > 1e-5f ? nodes[i].half * side / across : 0.0f;
            return XMFLOAT3{ nodes[i].at.x + p.direction.z * much, nodes[i].at.y + 0.1f, nodes[i].at.z - p.direction.x * much };
        };
        const size_t stride = std::max<size_t>(1, nodes.size() / 600);
        for (const float side : { 0.0f, -1.0f, 1.0f })
        {
            if (side != 0.0f && line.Widest() < 0.05f) continue;
            ImVec2 previous; bool has = false;
            for (size_t i = 0;; i += stride)
            {
                i = std::min(i, nodes.size() - 1);
                ImVec2 p;
                const bool ok = project(place(i, side), p);
                if (ok && has) dl->AddLine(previous, p, side == 0.0f ? (strong ? kLine : kFaint) : kEdge, side == 0.0f && strong ? 2.0f : 1.0f);
                previous = p; has = ok;
                if (i + 1 >= nodes.size()) break;
            }
        }
        // which way it runs: an arrow every so often
        const float length = line.Length(), step = std::max(length / 24.0f, 4.0f);
        for (float along = std::min(step, length) * 0.5f; along < length; along += step)
        {
            const PathLine::Place at = line.At(along), on = line.At(std::min(along + 0.3f, length));
            ImVec2 a, b;
            if (!project({ at.at.x, at.at.y + 0.1f, at.at.z }, a) || !project({ on.at.x, on.at.y + 0.1f, on.at.z }, b)) continue;
            const float dx = b.x - a.x, dy = b.y - a.y, d = std::sqrt(dx * dx + dy * dy);
            if (d < 1e-3f) continue;
            const ImVec2 u(dx / d, dy / d), n(-u.y, u.x);
            const float s = strong ? 1.0f : 0.75f;
            dl->AddTriangleFilled(ImVec2(a.x + u.x * 8 * s, a.y + u.y * 8 * s), ImVec2(a.x + (n.x * 5 - u.x * 4) * s, a.y + (n.y * 5 - u.y * 4) * s),
                                  ImVec2(a.x - (n.x * 5 + u.x * 4) * s, a.y - (n.y * 5 + u.y * 4) * s), strong ? kLine : kFaint);
        }
    }

    void PathMode::Shape(EditorContext& ctx, Entity e, const ViewportInput& in, ImDrawList* dl)
    {
        Camera& camera = *ctx.camera->GetCamera();
        const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
        const auto project = [&](const XMFLOAT3& world, ImVec2& out)
        {
            XMFLOAT2 s;
            if (!ViewportMath::ProjectToViewport(world, view, proj, in.imageW, in.imageH, s)) return false;
            out = ImVec2(in.imageX + s.x, in.imageY + s.y);
            return true;
        };
        PathComponent& path = e.Get<PathComponent>();
        std::vector<PathPoint>& points = path.points;
        TransformSystem::Update(*ctx.scene);
        const XMMATRIX world = e.Get<TransformComponent>().World();
        XMVECTOR determinant;
        const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
        if (std::fabs(XMVectorGetX(determinant)) < 1e-12f) return;
        const auto out = [&](const XMFLOAT3& p) { XMFLOAT3 w; XMStoreFloat3(&w, XMVector3TransformCoord(XMLoadFloat3(&p), world)); return w; };
        const auto into = [&](const XMFLOAT3& w) { XMFLOAT3 p; XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&w), inverse)); return p; };
        if (m_Point >= static_cast<int>(points.size())) m_Point = -1;

        const std::shared_ptr<const PathLine> line = Paths::LineOf(e);
        if (line) Draw(ctx, *line, in.imageX, in.imageY, in.imageW, in.imageH, true);

        // the handles
        const ImVec2 mouse = ImGui::GetMousePos();
        const bool over = ctx.viewportHovered;
        int onPoint = -1, onBetween = -1;
        std::vector<ImVec2> handles(points.size(), ImVec2(-1e6f, -1e6f));
        for (size_t i = 0; i < points.size(); ++i)
        {
            XMFLOAT3 at = out(points[i].at);
            at.y += 0.1f;
            if (project(at, handles[i]) && over && Near(handles[i], mouse, kGrab) && (onPoint < 0 || static_cast<int>(i) == m_Point)) onPoint = static_cast<int>(i);
        }
        std::vector<XMFLOAT3> between;
        if (line && line->PointNodes().size() == points.size() && points.size() > 1)
        {
            const std::vector<PathNode>& nodes = line->Nodes();
            const size_t pieces = path.closed && points.size() > 2 ? points.size() : points.size() - 1;
            for (size_t i = 0; i < pieces; ++i)
            {
                const float from = nodes[line->PointNodes()[i]].along, to = i + 1 < points.size() ? nodes[line->PointNodes()[i + 1]].along : line->Length();
                between.push_back(line->At((from + to) * 0.5f).at);
                ImVec2 p;
                if (!project({ between.back().x, between.back().y + 0.1f, between.back().z }, p)) continue;
                const bool hovered = over && onPoint < 0 && Near(p, mouse, kGrab * 0.8f);
                if (hovered) onBetween = static_cast<int>(i);
                dl->AddCircleFilled(p, hovered ? 5.0f : 3.0f, hovered ? kChosen : kHandle);
            }
        }
        for (size_t i = 0; i < points.size(); ++i)
        {
            const bool chosen = m_Point == static_cast<int>(i), hovered = onPoint == static_cast<int>(i);
            const float size = chosen || hovered ? 7.5f : 6.0f;
            const ImU32 colour = chosen ? kChosen : kHandle;
            if (points[i].corner)                              // (a corner is one)
            {
                dl->AddRectFilled(ImVec2(handles[i].x - size, handles[i].y - size), ImVec2(handles[i].x + size, handles[i].y + size), colour);
                dl->AddRect(ImVec2(handles[i].x - size, handles[i].y - size), ImVec2(handles[i].x + size, handles[i].y + size), IM_COL32(0, 0, 0, 200), 0.0f, 0, 1.5f);
            }
            else
            {
                dl->AddCircleFilled(handles[i], size, colour);
                dl->AddCircle(handles[i], size, IM_COL32(0, 0, 0, 200), 0, 1.5f);
            }
        }

        XMFLOAT3 origin, direction;
        const bool ray = (over || m_Drag != Drag::None) && in.MouseRay(ctx, origin, direction);
        const GroundShapeComponent* shape = e.TryGet<GroundShapeComponent>();
        const bool level = shape && shape->area && path.closed;

        if (over && ray && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const auto grab = [&](int which)
            {
                m_Point = which;
                if (ImGui::GetIO().KeyCtrl) { m_Drag = Drag::Up; return; }
                // on something it goes along it; free in the air it keeps its height
                const XMFLOAT3 at = out(points[which].at);
                XMFLOAT3 under;
                const bool rests = Under(ctx, e, { at.x, at.y + 0.5f, at.z }, { 0.0f, -1.0f, 0.0f }, under) && at.y - under.y < 0.5f;
                m_Drag = rests && !level && !ImGui::GetIO().KeyShift ? Drag::Along : Drag::Level;
            };
            if (onPoint >= 0) grab(onPoint);
            else if (onBetween >= 0)
            {
                const size_t next = (static_cast<size_t>(onBetween) + 1) % points.size();
                PathPoint made;
                made.at = into(between[onBetween]);
                made.width = 0.5f * (points[onBetween].width + points[next].width);
                made.corner = points[onBetween].corner && points[next].corner;
                points.insert(points.begin() + onBetween + 1, made);
                ctx.MarkEdited();
                grab(onBetween + 1);
            }
            else if (points.size() < PathComponent::kMostPoints)
            {
                const bool atStart = m_Point == 0 && points.size() > 1 && !path.closed;
                const PathPoint* last = points.empty() ? nullptr : atStart ? &points.front() : &points.back();
                XMFLOAT3 hit;
                bool found = last && level && OnLevel(origin, direction, out(last->at).y, hit);
                if (!found) found = Under(ctx, e, origin, direction, hit);
                if (!found) found = OnLevel(origin, direction, last ? out(last->at).y : 0.0f, hit);       // where there is no ground: level with the last
                if (found)
                {
                    if (points.empty() && !ctx.scene->GetParent(e).IsValid())
                    {
                        TransformComponent& t = e.Get<TransformComponent>();       // its first point is where it is
                        t.position = hit;
                        t.MarkDirty();
                        points.push_back({});
                        m_Point = 0;
                    }
                    else
                    {
                        PathPoint made;
                        made.at = into(hit);
                        if (last) { made.width = last->width; made.corner = last->corner; }
                        const int at = atStart ? 0 : static_cast<int>(points.size());
                        points.insert(points.begin() + at, made);
                        m_Point = at;
                        m_Drag = level ? Drag::Level : Drag::Along;
                    }
                    ctx.MarkEdited();
                }
            }
        }
        else if (m_Drag != Drag::None && ray && m_Point >= 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const ImVec2 delta = ImGui::GetIO().MouseDelta;
            if (delta.x != 0.0f || delta.y != 0.0f)
            {
                XMFLOAT3 at = out(points[m_Point].at), hit;
                bool moved = false;
                if (m_Drag == Drag::Up)
                {
                    // on the upright plane through it that faces the camera
                    const float across = direction.x * direction.x + direction.z * direction.z;
                    if (across > 1e-6f)
                    {
                        const float t = ((at.x - origin.x) * direction.x + (at.z - origin.z) * direction.z) / across;
                        if (t > 0.0f) { at.y = origin.y + direction.y * t - 0.1f; moved = true; }
                    }
                }
                else if (m_Drag == Drag::Level) { if (OnLevel(origin, direction, at.y, hit)) { at = hit; moved = true; } }
                else if (Under(ctx, e, origin, direction, hit)) { at = hit; moved = true; }
                if (moved) { points[m_Point].at = into(at); ctx.MarkEdited(); }
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_Drag = Drag::None;

        in.Hint(dl, points.size() < 2
                ? "Path: click where it should go, one point after the other   |   Enter done"
                : "Path: drag a point (Ctrl: up and down, Shift: level)   |   click: add, small dot: insert   |   Del remove   |   [ ] width   |   C corner   |   O ring   |   Enter done");
    }

    bool PathMode::ShowsGizmo(const EditorContext& ctx) const { return !SelectedPath(ctx).IsValid(); }

    bool PathMode::OnViewport(EditorContext& ctx, const ViewportInput& in)
    {
        const Entity path = SelectedPath(ctx);
        if (!path.IsValid() || !(path == m_Path) || m_PutBack != ctx.putBack) { m_Point = -1; m_Drag = Drag::None; m_Path = path; m_PutBack = ctx.putBack; }
        if (ctx.flying || !ctx.scene || !ctx.camera) { m_Drag = Drag::None; return path.IsValid(); }
        if (!path.IsValid())
        {
            in.Hint(ImGui::GetWindowDrawList(), "Path: make a Path, Road or Terrace in the Tools window   |   select a path to move its points   |   Esc: Select");
            return false;
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(in.imageX, in.imageY), ImVec2(in.imageX + in.imageW, in.imageY + in.imageH), true);
        Shape(ctx, path, in, dl);
        dl->PopClipRect();
        return true;
    }

    bool PathMode::HandleKeys(EditorContext& ctx)
    {
        const Entity e = SelectedPath(ctx);
        if (!e.IsValid()) return false;
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) { Stop(ctx); return false; }
        PathComponent& path = ctx.scene->Registry().get<PathComponent>(e.Id());
        std::vector<PathPoint>& points = path.points;
        const bool plain = !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt;
        if (plain && ImGui::IsKeyPressed(ImGuiKey_O, false)) { path.closed = !path.closed; ctx.MarkEdited(); }
        if (m_Point >= 0 && m_Point < static_cast<int>(points.size()))
        {
            const bool narrower = ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true), wider = ImGui::IsKeyPressed(ImGuiKey_RightBracket, true);
            if (narrower || wider)
            {
                points[m_Point].width = std::clamp(points[m_Point].width * (wider ? 1.12f : 0.89f), 0.05f, 20.0f);
                ctx.MarkEdited();
            }
            if (plain && ImGui::IsKeyPressed(ImGuiKey_C, false)) { points[m_Point].corner = !points[m_Point].corner; ctx.MarkEdited(); }
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))
            {
                points.erase(points.begin() + m_Point);
                m_Point = std::min(m_Point, static_cast<int>(points.size()) - 1);
                m_Drag = Drag::None;
                ctx.MarkEdited();
            }
        }
        return true;
    }

    bool PathMode::DrawPanel(EditorContext& ctx)
    {
        bool changed = false;
        if (PropertyGrid::Section("Make a path"))
        {
            ImGui::BeginDisabled(!ctx.scene);
            const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
            const auto make = [&](const char* label, SceneEditing::PathKind kind, const char* tooltip)
            {
                if (ImGui::Button(label, ImVec2(width, 0)) && ctx.scene)
                {
                    ctx.selection.Set(SceneEditing::CreatePath(*ctx.scene, kind));
                    ctx.revealSelection = true;
                    ctx.MarkEdited();
                    changed = true;
                    Edit(ctx);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nThen click in the viewport, one point after the other.", tooltip);
            };
            make("Path", SceneEditing::PathKind::Line, "Only a line: for something to follow, or for plants to keep off.");
            ImGui::SameLine();
            make("Road", SceneEditing::PathKind::Road, "The ground is made even along it, and painted.");
            ImGui::SameLine();
            make("Terrace", SceneEditing::PathKind::Terrace, "A ring: the ground inside it is brought to its height, with a slope or a cliff round it.");
            ImGui::EndDisabled();
        }
        ImGui::Spacing();
        const Entity e = SelectedPath(ctx);
        if (!e.IsValid())
        {
            PropertyGrid::Note("Select a path to move its points here, or make one above.");
            return changed;
        }
        std::vector<PathPoint>& points = ctx.scene->Registry().get<PathComponent>(e.Id()).points;
        if (m_Path == e && m_Point >= 0 && m_Point < static_cast<int>(points.size()) && PropertyGrid::Section("Point"))
        {
            PathPoint& p = points[m_Point];
            if (PropertyGrid::Begin("point"))
            {
                PropertyGrid::Text("Which", "%d of %zu", m_Point + 1, points.size());
                float height = SceneEditing::PathPointHeight(e, m_Point);
                if (PropertyGrid::Float("Height", height, 0.05f, 0.0f, 0.0f, "%.2f m", "In the world, as the ground's. In the viewport: Ctrl + drag."))
                    SceneEditing::SetPathHeight(e, m_Point, height);
                PropertyGrid::Slider("Width", p.width, 0.05f, 4.0f, "x %.2f", "Of the path's width. [ ] in the viewport.");
                PropertyGrid::Checkbox("Corner", p.corner, "The path turns sharply here. Off: it goes through in a curve. C in the viewport.");
                PropertyGrid::End();
            }
            if (points.size() > 1 && ImGui::Button("All points at this height", ImVec2(-FLT_MIN, 0)))
            {
                const float height = SceneEditing::PathPointHeight(e, m_Point);
                for (int i = 0; i < static_cast<int>(points.size()); ++i) SceneEditing::SetPathHeight(e, i, height);
                ctx.MarkEdited();
                changed = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("A level road, a flat terrace.");
        }
        PropertyGrid::Note("What the path does is in the Inspector. Enter when done.");
        if (ImGui::Button("Done", ImVec2(-FLT_MIN, 0))) Stop(ctx);
        return changed;
    }

    void PathMode::OnExit(EditorContext&)
    {
        m_Point = -1;
        m_Path = {};
        m_Drag = Drag::None;
    }

    void PathMode::Edit(EditorContext& ctx) { ctx.Modes().Enter(ctx, EditorModeId::Path); }

    void PathMode::Stop(EditorContext& ctx)
    {
        if (ctx.Modes().Active() == EditorModeId::Path) ctx.Modes().Enter(ctx, EditorModeId::Select);
        OnExit(ctx);
    }
}
