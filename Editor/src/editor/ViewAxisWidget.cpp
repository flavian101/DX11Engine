#include "dxpch.h"
#include "ViewAxisWidget.h"
#include "EditorTheme.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::ViewAxisWidget
{
    EditorCamera::View ViewFrom(int axis, bool positive)
    {
        using V = EditorCamera::View;
        switch (axis)
        {
        case 0:  return positive ? V::Right : V::Left;
        case 1:  return positive ? V::Top : V::Bottom;
        default: return positive ? V::Back : V::Front;
        }
    }

    const char* Name(EditorCamera::View view, bool orthographic)
    {
        using V = EditorCamera::View;
        switch (view)
        {
        case V::Top:    return "Top";
        case V::Bottom: return "Bottom";
        case V::Front:  return "Front";
        case V::Back:   return "Back";
        case V::Right:  return "Right";
        case V::Left:   return "Left";
        default:        return orthographic ? "Ortho" : "Persp";
        }
    }

    Result Draw(const char* id, ImVec2 center, float radius, const DirectX::XMFLOAT3& right, const DirectX::XMFLOAT3& up,
                const DirectX::XMFLOAT3& forward, const char* label)
    {
        Result result;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const EditorTheme::Palette& pal = EditorTheme::Colors();
        const ImVec4 colours[3] = { pal.axisX, pal.axisY, pal.axisZ };
        const char* names[3] = { "X", "Y", "Z" };
        const float knob = std::max(radius * 0.2f, 6.0f);

        // the six ends, drawn far to near (the nearer covers the farther)
        struct End { int axis; bool positive; ImVec2 at; float depth; };
        End ends[6];
        for (int a = 0; a < 3; ++a)
        {
            const float w[3] = { a == 0 ? 1.0f : 0.0f, a == 1 ? 1.0f : 0.0f, a == 2 ? 1.0f : 0.0f };
            const float sx = w[0] * right.x + w[1] * right.y + w[2] * right.z;
            const float sy = w[0] * up.x + w[1] * up.y + w[2] * up.z;
            const float sz = w[0] * forward.x + w[1] * forward.y + w[2] * forward.z;
            const float reach = radius - knob;
            ends[a * 2]     = { a, true,  ImVec2(center.x + sx * reach, center.y - sy * reach),  sz };
            ends[a * 2 + 1] = { a, false, ImVec2(center.x - sx * reach, center.y + sy * reach), -sz };
        }
        std::sort(std::begin(ends), std::end(ends), [](const End& a, const End& b) { return a.depth > b.depth; });   // far (along forward) first

        // a soft disc behind, brighter under the mouse
        ImGui::SetCursorScreenPos(ImVec2(center.x - radius, center.y - radius));
        ImGui::InvisibleButton(id, ImVec2(radius * 2.0f, radius * 2.0f));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        dl->AddCircleFilled(center, radius, hovered ? IM_COL32(255, 255, 255, 34) : IM_COL32(0, 0, 0, 40), 32);

        const ImVec2 mouse = ImGui::GetIO().MousePos;
        int hit = -1;                                       // the nearest end under the mouse (the last drawn wins)
        for (int i = 0; i < 6; ++i)
        {
            const float dx = mouse.x - ends[i].at.x, dy = mouse.y - ends[i].at.y;
            if (dx * dx + dy * dy <= knob * knob) hit = i;
        }

        for (int i = 0; i < 6; ++i)
        {
            const End& e = ends[i];
            ImVec4 c = colours[e.axis];
            if (!e.positive) c.w = 0.55f;
            const ImU32 colour = ImGui::ColorConvertFloat4ToU32(c);
            if (e.positive) dl->AddLine(center, e.at, colour, 2.0f);
            dl->AddCircleFilled(e.at, e.positive ? knob : knob * 0.7f, colour, 20);
            if (i == hit) dl->AddCircle(e.at, knob + 1.5f, IM_COL32(255, 255, 255, 230), 20, 1.5f);
            if (e.positive)
            {
                const ImVec2 size = ImGui::CalcTextSize(names[e.axis]);
                dl->AddText(ImVec2(e.at.x - size.x * 0.5f, e.at.y - size.y * 0.5f), IM_COL32(20, 20, 24, 255), names[e.axis]);
            }
        }
        // the label is a button too (as in Unity): in an axis view the middle of the cross is an axis end, so the label is the way back
        bool labelHovered = false, labelClicked = false;
        if (label && *label)
        {
            const ImVec2 size = ImGui::CalcTextSize(label);
            const ImVec2 at(center.x - size.x * 0.5f, center.y + radius + 2.0f);
            ImGui::SetCursorScreenPos(ImVec2(at.x - 4.0f, at.y));
            ImGui::PushID(id);
            ImGui::InvisibleButton("##label", ImVec2(size.x + 8.0f, size.y));
            ImGui::PopID();
            labelHovered = ImGui::IsItemHovered();
            labelClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            dl->AddText(at, labelHovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(210, 214, 222, 220), label);
        }

        if (clicked)
        {
            if (hit >= 0) { result.click = Click::View; result.view = ViewFrom(ends[hit].axis, ends[hit].positive); }
            else          result.click = Click::ToggleOrthographic;
        }
        if (labelClicked) result.click = Click::ToggleOrthographic;
        if (hovered) ImGui::SetTooltip(hit >= 0 ? "Look along this axis (orthographic)" : "Perspective / orthographic");
        else if (labelHovered) ImGui::SetTooltip("Perspective / orthographic");
        return result;
    }
}
