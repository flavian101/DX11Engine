#include "dxpch.h"
#include "MeasureTool.h"
#include "EditorContext.h"
#include "ViewportMath.h"
#include "modes/EditorMode.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/ScenePicking.h"
#include "scene/terrain/TerrainQuery.h"
#include "imgui.h"
#include <cfloat>
#include <cmath>
#include <cstdio>

using namespace DirectX;

namespace DXEngine
{
    namespace
    {
        constexpr ImU32 kLine   = IM_COL32(255, 214, 64, 255);
        constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 170);
        constexpr ImU32 kGhost  = IM_COL32(255, 214, 64, 150);

        void Label(ImDrawList* dl, ImVec2 at, const std::string& text)
        {
            const ImVec2 size = ImGui::CalcTextSize(text.c_str());
            const ImVec2 min(at.x - size.x * 0.5f - 5.0f, at.y - size.y * 0.5f - 3.0f);
            dl->AddRectFilled(min, ImVec2(min.x + size.x + 10.0f, min.y + size.y + 6.0f), IM_COL32(20, 20, 24, 215), 4.0f);
            dl->AddText(ImVec2(min.x + 5.0f, min.y + 3.0f), IM_COL32(255, 240, 190, 255), text.c_str());
        }

        // the vertex of 'entity''s mesh nearest to 'close', in the world
        bool NearestVertex(Entity entity, const XMFLOAT3& close, XMFLOAT3& out)
        {
            if (!entity.IsValid() || !entity.Has<MeshRendererComponent>() || !entity.Has<TransformComponent>() || entity.Has<SkinnedMeshComponent>())
                return false;
            const std::shared_ptr<Mesh>& mesh = entity.Get<MeshRendererComponent>().mesh;
            if (!mesh || !mesh->GetResource() || !mesh->GetResource()->GetVertexData()) return false;
            const VertexData& vertices = *mesh->GetResource()->GetVertexData();
            const XMMATRIX world = XMLoadFloat4x4(&entity.Get<TransformComponent>().world);
            const XMVECTOR target = XMLoadFloat3(&close);
            float best = FLT_MAX;
            for (size_t i = 0; i < vertices.GetVertexCount(); ++i)
            {
                const XMFLOAT3 local = vertices.GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position);
                const XMVECTOR w = XMVector3TransformCoord(XMLoadFloat3(&local), world);
                const float d = XMVectorGetX(XMVector3LengthSq(XMVectorSubtract(w, target)));
                if (d < best) { best = d; XMStoreFloat3(&out, w); }
            }
            return best < FLT_MAX;
        }
    }

    void MeasureTool::SetActive(bool active)
    {
        m_Active = active;
        if (!active) m_Points.clear();
    }

    bool MeasureTool::RemoveLast()
    {
        if (m_Points.empty()) return false;
        m_Points.pop_back();
        return true;
    }

    MeasureTool::Reading MeasureTool::Measure(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
        Reading r;
        r.level = std::sqrt(dx * dx + dz * dz);
        r.rise = dy;
        r.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        return r;
    }

    float MeasureTool::PathLength() const
    {
        float total = 0.0f;
        for (size_t i = 1; i < m_Points.size(); ++i) total += Measure(m_Points[i - 1], m_Points[i]).distance;
        return total;
    }

    std::string MeasureTool::FormatDistance(float metres)
    {
        const float m = std::fabs(metres);
        const char* sign = metres < 0.0f ? "-" : "";
        char text[48];
        if (m >= 1000.0f)     std::snprintf(text, sizeof(text), "%s%.2f km", sign, m / 1000.0f);
        else if (m >= 100.0f) std::snprintf(text, sizeof(text), "%s%.0f m", sign, m);
        else if (m >= 1.0f)   std::snprintf(text, sizeof(text), "%s%.2f m", sign, m);
        else if (m >= 0.01f)  std::snprintf(text, sizeof(text), "%s%.1f cm", sign, m * 100.0f);
        else                  std::snprintf(text, sizeof(text), "%s%.0f mm", sign, m * 1000.0f);
        return text;
    }

    bool MeasureTool::PointUnder(Scene& scene, const XMFLOAT3& origin, const XMFLOAT3& direction, bool snapToVertex, XMFLOAT3& point)
    {
        const XMVECTOR o = XMLoadFloat3(&origin);
        const XMVECTOR d = XMVector3Normalize(XMLoadFloat3(&direction));
        const PickResult model = ScenePicking::Raycast(scene, Ray(o, d));
        TerrainHit ground;
        TerrainQuery::Filter filter;
        filter.throughHoles = true;
        XMFLOAT3 unit;
        XMStoreFloat3(&unit, d);
        const bool onGround = TerrainQuery::Raycast(scene, origin, unit, ground, 1.0e9f, filter);

        if (model && (!onGround || model.distance <= ground.distance))
        {
            XMStoreFloat3(&point, XMVectorAdd(o, XMVectorScale(d, model.distance)));
            if (snapToVertex) NearestVertex(model.entity, point, point);
            return true;
        }
        if (onGround)
        {
            point = ground.point;
            return true;
        }
        return false;
    }

    bool MeasureTool::OnViewport(EditorContext& ctx, const ViewportInput& input)
    {
        if (!m_Active || !ctx.camera || !ctx.scene) return false;
        Camera& camera = *ctx.camera->GetCamera();
        const XMFLOAT4X4 view = camera.GetViewMatrix4X4();
        const XMFLOAT4X4 projection = camera.GetProjection4X4();
        auto toScreen = [&](const XMFLOAT3& p, ImVec2& out) {
            XMFLOAT2 s;
            if (!ViewportMath::ProjectToViewport(p, view, projection, input.imageW, input.imageH, s)) return false;
            out = ImVec2(input.imageX + s.x, input.imageY + s.y);
            return true;
        };

        // ---- the point under the mouse
        bool hovered = false;
        XMFLOAT3 under{};
        if (ctx.viewportHovered && !ctx.flying)
        {
            XMFLOAT3 origin, direction;
            if (input.MouseRay(ctx, origin, direction))
                hovered = PointUnder(*ctx.scene, origin, direction, ImGui::GetIO().KeyCtrl, under);
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_Points.push_back(under);
        }

        // ---- the drawing
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(input.imageX, input.imageY), ImVec2(input.imageX + input.imageW, input.imageY + input.imageH), true);
        auto segment = [&](const XMFLOAT3& a, const XMFLOAT3& b, ImU32 color) {
            ImVec2 sa, sb;
            if (!toScreen(a, sa) || !toScreen(b, sb)) return;
            dl->AddLine(sa, sb, kShadow, 4.0f);
            dl->AddLine(sa, sb, color, 2.0f);
            Label(dl, ImVec2((sa.x + sb.x) * 0.5f, (sa.y + sb.y) * 0.5f), FormatDistance(Measure(a, b).distance));
        };
        for (size_t i = 1; i < m_Points.size(); ++i) segment(m_Points[i - 1], m_Points[i], kLine);
        if (hovered && !m_Points.empty()) segment(m_Points.back(), under, kGhost);
        for (const XMFLOAT3& p : m_Points)
        {
            ImVec2 s;
            if (!toScreen(p, s)) continue;
            dl->AddCircleFilled(s, 5.0f, kShadow);
            dl->AddCircleFilled(s, 3.5f, kLine);
        }
        if (hovered)
        {
            ImVec2 s;
            if (toScreen(under, s))
            {
                dl->AddCircle(s, 7.0f, kShadow, 16, 3.0f);
                dl->AddCircle(s, 7.0f, ImGui::GetIO().KeyCtrl ? IM_COL32(120, 220, 255, 255) : kLine, 16, 1.5f);
            }
        }

        // ---- the reading: the last segment (or the one being drawn), and the path
        std::string lines;
        const bool live = hovered && !m_Points.empty();
        if (m_Points.size() >= 2 || live)
        {
            const XMFLOAT3& a = live ? m_Points.back() : m_Points[m_Points.size() - 2];
            const XMFLOAT3& b = live ? under : m_Points.back();
            const Reading r = Measure(a, b);
            lines = "Distance  " + FormatDistance(r.distance) + "      level  " + FormatDistance(r.level) +
                    "      height  " + (r.rise >= 0.0f ? "+" : "") + FormatDistance(r.rise);
            const size_t segments = m_Points.size() - 1 + (live ? 1 : 0);
            if (segments >= 2)
                lines += "\nPath  " + FormatDistance(PathLength() + (live ? r.distance : 0.0f)) + "  (" + std::to_string(segments) + " segments)";
        }
        else
            lines = m_Points.empty() ? "Measure: click a point" : "Measure: click the next point";
        const ImVec2 size = ImGui::CalcTextSize(lines.c_str());
        const ImVec2 at(input.imageX + 10.0f, input.imageY + input.imageH - size.y - 48.0f);
        dl->AddRectFilled(ImVec2(at.x - 6, at.y - 4), ImVec2(at.x + size.x + 6, at.y + size.y + 4), IM_COL32(20, 20, 24, 215), 4.0f);
        dl->AddText(at, IM_COL32(255, 240, 190, 255), lines.c_str());
        dl->PopClipRect();
        input.Hint(dl, "Click  add a point      Ctrl  snap to a vertex      Backspace  take one back      Esc  clear (again: put away)      M  measure on / off");

        return ctx.viewportHovered;                       // the left button is the tool's while it is on
    }

    bool MeasureTool::HandleKeys()
    {
        if (!m_Active) return false;
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace, true)) return RemoveLast() || true;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            if (!m_Points.empty()) m_Points.clear();
            else                   SetActive(false);
            return true;
        }
        return false;
    }
}
