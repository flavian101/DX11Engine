#include "dxpch.h"
#include "PropertyGrid.h"
#include "EditorTheme.h"

#include "imgui.h"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <cstdarg>

namespace DXEngine
{
    namespace PropertyGrid
    {
        namespace
        {
            // Rows are label | control. A narrow panel puts the label ABOVE the control, so both get the full width.
            bool  g_stacked = false;
            float g_labelWidth = 0.0f;
            bool  g_indented = false;            // the current row's controls are indented past the label

            void CloseRow()
            {
                if (g_indented) ImGui::Unindent(g_labelWidth);
                g_indented = false;
            }
        }

        bool Begin(const char* id)
        {
            ImGui::PushID(id);
            const float scale = EditorTheme::Scale();
            const float available = ImGui::GetContentRegionAvail().x;
            g_stacked = available < 250.0f * scale;
            g_labelWidth = std::floor((std::min)((std::max)(available * 0.40f, 100.0f * scale), 190.0f * scale));
            return true;
        }

        void End()
        {
            CloseRow();
            ImGui::PopID();
        }

        // Where the shown part of a label ends: ImGui's convention, "Position (mixed)###Position" shows "Position (mixed)" and is
        // identified by "###Position" only, so the text can change while a field is being dragged.
        static const char* VisibleEnd(const char* label)
        {
            const char* hashes = std::strstr(label, "##");
            return hashes ? hashes : label + std::strlen(label);
        }

        void Label(const char* label, const char* tooltip)
        {
            CloseRow();
            if (g_stacked)
            {
                if (label[0]) ImGui::TextUnformatted(label, VisibleEnd(label));
                if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
            }
            else
            {
                const float start = ImGui::GetCursorPosX();
                ImGui::AlignTextToFramePadding();
                // a long label wraps onto a second line: it is never cut off
                ImGui::PushTextWrapPos(start + g_labelWidth - ImGui::GetStyle().ItemSpacing.x);
                ImGui::TextUnformatted(label, VisibleEnd(label));
                ImGui::PopTextWrapPos();
                if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::Indent(g_labelWidth);
                g_indented = true;
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
        }

        namespace
        {
            // one axis: a coloured letter button (click = reset) followed by the drag field
            bool Axis(const char* letter, const ImVec4& color, float& value, float resetValue, float speed, const char* format,
                      float letterWidth, float fieldWidth)
            {
                bool changed = false;
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(color.x * 0.75f, color.y * 0.75f, color.z * 0.75f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, color);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, ImGui::GetStyle().FramePadding.y));
                if (ImGui::Button(letter, ImVec2(letterWidth, 0.0f)))
                {
                    value = resetValue;
                    changed = true;
                }
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Reset %s", letter);

                ImGui::SameLine(0.0f, 0.0f);
                char id[8];
                snprintf(id, sizeof(id), "##%s", letter);
                ImGui::SetNextItemWidth(fieldWidth);
                changed |= ImGui::DragFloat(id, &value, speed, 0.0f, 0.0f, format);
                return changed;
            }
        }

        bool Vec3(const char* label, DirectX::XMFLOAT3& v, float speed, DirectX::XMFLOAT3 reset, const char* format, const char* tooltip)
        {
            const float letterWidth = ImGui::GetFrameHeight() * 0.8f;
            const float gap         = ImGui::GetStyle().ItemInnerSpacing.x;
            const float readable    = ImGui::CalcTextSize("-000.00").x;
            // three numbers do not fit beside the label: put the label on its own line and give them the whole width
            const float beside = ImGui::GetContentRegionAvail().x - (g_indented ? 0.0f : g_labelWidth);
            if (!g_stacked && (beside - 3.0f * letterWidth - 2.0f * gap) / 3.0f < readable)
            {
                CloseRow();
                ImGui::TextUnformatted(label, VisibleEnd(label));
                if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
            }
            else
                Label(label, tooltip);
            ImGui::PushID(label);
            const EditorTheme::Palette& p = EditorTheme::Colors();

            const float available   = ImGui::GetContentRegionAvail().x;
            // what is left for each number once the three letters and two gaps are taken out
            float field = std::floor((available - 3.0f * letterWidth - 2.0f * gap) / 3.0f);
            // too narrow to read three numbers side by side: one axis per line
            const bool column = field < readable;
            if (column) field = available - letterWidth;
            field = (std::max)(field, 1.0f);

            bool changed = Axis("X", p.axisX, v.x, reset.x, speed, format, letterWidth, field);
            if (!column) ImGui::SameLine(0.0f, gap);
            changed |= Axis("Y", p.axisY, v.y, reset.y, speed, format, letterWidth, field);
            if (!column) ImGui::SameLine(0.0f, gap);
            changed |= Axis("Z", p.axisZ, v.z, reset.z, speed, format, letterWidth, field);

            ImGui::PopID();
            return changed;
        }

        bool Floats(const char* label, float* values, int count, float speed, float min, float max, const char* format, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::DragScalarN("##v", ImGuiDataType_Float, values, count, speed, &min, &max, format);
            ImGui::PopID();
            return changed;
        }

        bool Float(const char* label, float& value, float speed, float min, float max, const char* format, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::DragFloat("##v", &value, speed, min, max, format);
            ImGui::PopID();
            return changed;
        }

        bool Int(const char* label, int& value, int min, int max, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::DragInt("##v", &value, 0.2f, min, max, "%d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopID();
            return changed;
        }

        bool Slider(const char* label, float& value, float min, float max, const char* format, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::SliderFloat("##v", &value, min, max, format);
            ImGui::PopID();
            return changed;
        }

        bool Checkbox(const char* label, bool& value, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::Checkbox("##v", &value);
            ImGui::PopID();
            return changed;
        }

        bool Color3(const char* label, float* rgb, bool hdr, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::ColorEdit3("##v", rgb, hdr ? ImGuiColorEditFlags_HDR : ImGuiColorEditFlags_None);
            ImGui::PopID();
            return changed;
        }

        bool Color4(const char* label, float* rgba, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::ColorEdit4("##v", rgba, ImGuiColorEditFlags_AlphaPreviewHalf);
            ImGui::PopID();
            return changed;
        }

        bool Combo(const char* label, int& index, const char* const* items, int count, const char* tooltip)
        {
            Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::Combo("##v", &index, items, count);
            ImGui::PopID();
            return changed;
        }

        void Text(const char* label, const char* format, ...)
        {
            Label(label);
            va_list args;
            va_start(args, format);
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
            ImGui::TextWrappedV(format, args);
            ImGui::PopStyleColor();
            va_end(args);
        }

        bool Section(const char* label, bool defaultOpen)
        {
            ImGui::PushStyleColor(ImGuiCol_Header,        ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
            const bool open = ImGui::CollapsingHeader(label, defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
            ImGui::PopStyleColor(3);
            return open;
        }

        void Note(const char* format, ...)
        {
            va_list args;
            va_start(args, format);
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
            ImGui::TextWrappedV(format, args);
            ImGui::PopStyleColor();
            va_end(args);
        }

        void SameLineIfFits(const char* nextLabel)
        {
            const ImGuiStyle& style = ImGui::GetStyle();
            const float width = ImGui::CalcTextSize(nextLabel, nullptr, true).x + style.FramePadding.x * 2.0f;
            const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;   // cursor is at the line start here
            if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= rightEdge)
                ImGui::SameLine();
        }
    }
}
