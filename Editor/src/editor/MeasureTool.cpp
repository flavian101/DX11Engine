#include "dxpch.h"
#include "MeasureTool.h"
#include "EditorContext.h"
#include "MetreGrid.h"
#include "ViewportMath.h"
#include "modes/EditorMode.h"
#include "scene/Ray.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace DirectX;

namespace DXEngine
{
    namespace
    {
        constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 170);
        constexpr ImU32 kColours[] = { IM_COL32(255, 214, 64, 255), IM_COL32(96, 208, 255, 255), IM_COL32(255, 138, 101, 255),
                                       IM_COL32(150, 230, 120, 255), IM_COL32(226, 150, 255, 255), IM_COL32(255, 160, 200, 255) };
        ImU32 ColourOf(int number) { return kColours[size_t(std::max(number, 1) - 1) % std::size(kColours)]; }
        ImU32 Faint(ImU32 colour) { return (colour & ~IM_COL32_A_MASK) | (ImU32(150) << IM_COL32_A_SHIFT); }

        void Label(ImDrawList* dl, ImVec2 at, const std::string& text)
        {
            const ImVec2 size = ImGui::CalcTextSize(text.c_str());
            const ImVec2 min(at.x - size.x * 0.5f - 5.0f, at.y - size.y * 0.5f - 3.0f);
            dl->AddRectFilled(min, ImVec2(min.x + size.x + 10.0f, min.y + size.y + 6.0f), IM_COL32(20, 20, 24, 215), 4.0f);
            dl->AddText(ImVec2(min.x + 5.0f, min.y + 3.0f), IM_COL32(255, 240, 190, 255), text.c_str());
        }

    }

    void MeasureTool::SetActive(bool active)
    {
        m_Active = active;
        m_Pointed = 0;
        if (active) return;
        if (Awaiting()) RemoveLast();
        m_Probe.Clear();
    }

    void MeasureTool::AddPoint(const XMFLOAT3& p, bool carryOn)
    {
        if (m_Measurements.empty() || (!Awaiting() && !carryOn))
        {
            m_Measurements.emplace_back();
            m_Measurements.back().number = m_NextNumber++;
        }
        m_Measurements.back().points.push_back(p);
    }

    bool MeasureTool::RemoveLast()
    {
        if (m_Measurements.empty()) return false;
        m_Measurements.back().points.pop_back();
        if (m_Measurements.back().points.empty()) Remove(m_Measurements.size() - 1);
        return true;
    }

    void MeasureTool::Remove(size_t measurement)
    {
        if (measurement >= m_Measurements.size()) return;
        m_Measurements.erase(m_Measurements.begin() + std::ptrdiff_t(measurement));
        m_NextNumber = m_Measurements.empty() ? 1 : m_Measurements.back().number + 1;
    }

    void MeasureTool::Clear()
    {
        m_Measurements.clear();
        m_NextNumber = 1;
        m_Pointed = 0;
        m_Probe.Clear();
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

    float MeasureTool::Measurement::Length() const
    {
        float total = 0.0f;
        for (size_t i = 1; i < points.size(); ++i) total += Measure(points[i - 1], points[i]).distance;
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

    // The measurements in the picture's top left corner: which is which, and a way to be rid of one.
    void MeasureTool::DrawList(const ViewportInput& input)
    {
        m_Pointed = 0;
        if (m_Measurements.empty()) return;
        ImGui::SetCursorScreenPos(ImVec2(input.imageX + 10.0f, input.imageY + 10.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(input.imageW * 0.5f, std::max(input.imageH * 0.5f, 60.0f)));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(20, 20, 24, 215));
        const bool shown = ImGui::BeginChild("##measurements", ImVec2(0, 0),
                                             ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize);
        ImGui::PopStyleColor();
        if (shown)
        {
            size_t remove = m_Measurements.size();
            for (size_t i = 0; i < m_Measurements.size(); ++i)
            {
                const Measurement& m = m_Measurements[i];
                ImGui::PushID(m.number);
                ImGui::BeginGroup();
                if (ImGui::SmallButton("x")) remove = i;
                ImGui::SameLine();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ColourOf(m.number)), "%d", m.number);
                ImGui::SameLine();
                if (m.points.size() < 2)
                    ImGui::TextDisabled("click the second point");
                else if (m.points.size() == 2)
                {
                    const Reading r = Measure(m.points[0], m.points[1]);
                    ImGui::Text("%s", FormatDistance(r.distance).c_str());
                    ImGui::SameLine();
                    ImGui::TextDisabled("level %s, height %s%s", FormatDistance(r.level).c_str(), r.rise >= 0.0f ? "+" : "", FormatDistance(r.rise).c_str());
                }
                else
                {
                    ImGui::Text("%s", FormatDistance(m.Length()).c_str());
                    ImGui::SameLine();
                    ImGui::TextDisabled("path, %d segments", int(m.points.size()) - 1);
                }
                ImGui::EndGroup();
                if (ImGui::IsItemHovered()) m_Pointed = m.number;
                ImGui::PopID();
            }
            if (ImGui::Button("Clear all")) Clear();
            else if (remove < m_Measurements.size()) Remove(remove);
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(70, 72, 80, 255));              // (the theme's is lost on this background)
            ImGui::Checkbox("Keep on screen", &keepOnScreen);
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keep the measurements in the picture when the tool is put away");
        }
        ImGui::EndChild();
    }

    bool MeasureTool::OnViewport(EditorContext& ctx, const ViewportInput& input)
    {
        if (!ctx.camera || !ctx.scene || (!m_Active && !keepOnScreen)) return false;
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
        const bool snap = ImGui::GetIO().KeyCtrl, carryOn = ImGui::GetIO().KeyShift;
        SurfaceProbe::Answer answer = SurfaceProbe::Answer::Nothing;
        XMFLOAT3 under{};
        if (m_Active && ctx.viewportHovered && !ctx.flying)
        {
            XMFLOAT3 origin, direction;
            if (input.MouseRay(ctx, origin, direction))
            {
                // (a click waits for a model that is not ready: the point is where it was clicked, on the surface, never on a box)
                const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
                SurfaceProbe::Point point;
                answer = m_Probe.Under(*ctx.scene, Ray(XMLoadFloat3(&origin), XMLoadFloat3(&direction)), snap, click, point);
                if (answer == SurfaceProbe::Answer::Found)
                {
                    under = point.position;
                    if (click) AddPoint(under, carryOn);
                }
            }
        }
        const bool hovered = answer == SurfaceProbe::Answer::Found;

        // ---- the drawing
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(input.imageX, input.imageY), ImVec2(input.imageX + input.imageW, input.imageY + input.imageH), true);
        auto segment = [&](XMFLOAT3 a, XMFLOAT3 b, ImU32 colour, float width, const std::string& name) {
            const std::string text = name + FormatDistance(Measure(a, b).distance);
            ImVec2 sa, sb;
            // (cut at the camera: a line whose one end is behind it still shows)
            if (!MetreGrid::ClipToNear(a, b, view, camera.GetNearPlane()) || !toScreen(a, sa) || !toScreen(b, sb)) return;
            dl->AddLine(sa, sb, kShadow, width + 2.0f);
            dl->AddLine(sa, sb, colour, width);
            // (far away, the labels of many would pile up on each other: the list has the numbers)
            const float dx = sb.x - sa.x, dy = sb.y - sa.y;
            if (m_Measurements.size() > 1 && dx * dx + dy * dy < 40.0f * 40.0f && width < 4.0f) return;
            Label(dl, ImVec2((sa.x + sb.x) * 0.5f, (sa.y + sb.y) * 0.5f), text);
        };
        auto nameOf = [&](const Measurement& m) { return m_Measurements.size() > 1 ? std::to_string(m.number) + ":  " : std::string(); };
        const bool live = hovered && !m_Measurements.empty() && (Awaiting() || carryOn);      // the next click ends this line
        for (const Measurement& m : m_Measurements)
        {
            const ImU32 colour = ColourOf(m.number);
            for (size_t i = 1; i < m.points.size(); ++i) segment(m.points[i - 1], m.points[i], colour, m.number == m_Pointed ? 4.0f : 2.0f, nameOf(m));
            for (const XMFLOAT3& p : m.points)
            {
                ImVec2 s;
                if (!toScreen(p, s)) continue;
                dl->AddCircleFilled(s, 5.0f, kShadow);
                dl->AddCircleFilled(s, 3.5f, colour);
            }
        }
        if (!m_Active)
        {
            dl->PopClipRect();
            return false;
        }
        if (live) segment(m_Measurements.back().points.back(), under, Faint(ColourOf(m_Measurements.back().number)), 2.0f, nameOf(m_Measurements.back()));
        if (hovered)
        {
            ImVec2 s;
            if (toScreen(under, s))
            {
                const ImU32 colour = ColourOf(live ? m_Measurements.back().number : m_NextNumber);
                dl->AddCircle(s, 7.0f, kShadow, 16, 3.0f);
                dl->AddCircle(s, 7.0f, colour, 16, 1.5f);
                if (snap) dl->AddRect(ImVec2(s.x - 4, s.y - 4), ImVec2(s.x + 4, s.y + 4), colour, 0.0f, 0, 1.5f);      // a square: on a vertex
            }
        }
        else if (answer == SurfaceProbe::Answer::Working)
        {
            const ImVec2 mouse = ImGui::GetMousePos();
            dl->AddCircle(mouse, 7.0f, IM_COL32(200, 200, 200, 160), 16, 1.5f);
            Label(dl, ImVec2(mouse.x, mouse.y - 24.0f), "Reading the surface...");
        }

        // ---- the reading of the line being drawn, and its path (the finished ones are in the list)
        std::string lines;
        if (live)
        {
            const Measurement& last = m_Measurements.back();
            const Reading r = Measure(last.points.back(), under);
            lines = "Distance  " + FormatDistance(r.distance) + "      level  " + FormatDistance(r.level) +
                    "      height  " + (r.rise >= 0.0f ? "+" : "") + FormatDistance(r.rise);
            if (last.points.size() >= 2)
                lines += "\nPath  " + FormatDistance(last.Length() + r.distance) + "  (" + std::to_string(last.points.size()) + " segments)";
        }
        else
            lines = Awaiting() ? "Measure: click the second point" : m_Measurements.empty() ? "Measure: click a point" : "";
        const ImVec2 size = ImGui::CalcTextSize(lines.c_str());
        const ImVec2 at(input.imageX + 10.0f, input.imageY + input.imageH - size.y - 48.0f);
        if (!lines.empty())
        {
            dl->AddRectFilled(ImVec2(at.x - 6, at.y - 4), ImVec2(at.x + size.x + 6, at.y + size.y + 4), IM_COL32(20, 20, 24, 215), 4.0f);
            dl->AddText(at, IM_COL32(255, 240, 190, 255), lines.c_str());
        }
        dl->PopClipRect();
        input.Hint(dl, "Click  two points    Shift  carry on    Ctrl  vertex    Backspace  undo a point    Esc  put away");
        if (!ctx.flying) DrawList(input);

        return ctx.viewportHovered;                       // the left button is the tool's while it is on
    }

    bool MeasureTool::HandleKeys()
    {
        if (!m_Active) return false;
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace, true))
        {
            RemoveLast();
            return true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            if (Awaiting()) RemoveLast();
            else            SetActive(false);
            return true;
        }
        return false;
    }
}
