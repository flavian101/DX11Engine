#include "dxpch.h"
#include "LoadingBar.h"
#include "EditorTheme.h"
#include "core/BusyWork.h"
#include "core/LoadingBarLook.h"
#include "imgui.h"
#include "imgui_internal.h"      // BringWindowToDisplayFront
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace DXEngine
{
    namespace LoadingBar
    {
        namespace
        {
            ImU32 Col(const LoadingBarLook::Rgba& c) { return IM_COL32(c.r, c.g, c.b, c.a); }
        }

        void Draw()
        {
            std::vector<BusyWork::Item> items = BusyWork::Now();
            items.erase(std::remove_if(items.begin(), items.end(), [](const BusyWork::Item& i) { return i.seconds < LoadingBarLook::kShowAfter; }), items.end());
            if (items.empty()) return;

            // the oldest one is named; the others are counted
            const BusyWork::Item& first = items.front();
            std::string words = first.label;
            if (!words.empty()) words[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(words[0])));
            if (items.size() > 1) words += "  (and " + std::to_string(items.size() - 1) + " more)";
            std::string count;
            if (first.total > 1) count = std::to_string(std::min(first.done, first.total)) + " of " + std::to_string(first.total);

            const float scale = EditorTheme::Scale();
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            const float pad = LoadingBarLook::kPadding * scale;
            const float barHeight = std::max(2.0f, LoadingBarLook::kBarHeight * scale);
            const float textHeight = ImGui::GetTextLineHeight();
            const float width = std::min(LoadingBarLook::kWidth * scale, viewport->Size.x - 20.0f);
            const float height = pad * 2.0f + textHeight + LoadingBarLook::kGap * scale + barHeight;
            const ImVec2 min(viewport->Pos.x + (viewport->Size.x - width) * 0.5f,
                             viewport->Pos.y + viewport->Size.y - LoadingBarLook::kFromBottom * scale - height);
            const ImVec2 max(min.x + width, min.y + height);

            ImDrawList* dl = ImGui::GetForegroundDrawList(const_cast<ImGuiViewport*>(viewport));
            dl->AddRectFilled(min, max, Col(LoadingBarLook::kBackground), LoadingBarLook::kRounding * scale);

            float textRight = max.x - pad;
            if (!count.empty())
            {
                const float w = ImGui::CalcTextSize(count.c_str()).x;
                dl->AddText(ImVec2(max.x - pad - w, min.y + pad), Col(LoadingBarLook::kTextDim), count.c_str());
                textRight -= w + pad;
            }
            const ImVec4 clip(min.x + pad, min.y, textRight, max.y);
            dl->AddText(nullptr, 0.0f, ImVec2(min.x + pad, min.y + pad), Col(LoadingBarLook::kText), words.c_str(), nullptr, 0.0f, &clip);

            const ImVec2 trackMin(min.x + pad, max.y - pad - barHeight), trackMax(max.x - pad, max.y - pad);
            dl->AddRectFilled(trackMin, trackMax, Col(LoadingBarLook::kTrack));
            const float length = trackMax.x - trackMin.x;
            if (first.total > 1)
            {
                const float share = std::min(1.0f, static_cast<float>(first.done) / static_cast<float>(first.total));
                dl->AddRectFilled(trackMin, ImVec2(trackMin.x + length * share, trackMax.y), Col(LoadingBarLook::kFill));
            }
            else
            {
                const float from = trackMin.x + length * LoadingBarLook::SliderAt(ImGui::GetTime());
                dl->AddRectFilled(ImVec2(from, trackMin.y), ImVec2(from + length * LoadingBarLook::kSlider, trackMax.y), Col(LoadingBarLook::kFill));
            }

            // Beside it: over it a button would be drawn, but the bar would be over the button
            if (!first.canStop) return;
            ImGui::SetNextWindowPos(ImVec2(max.x + 6.0f * scale, min.y));
            ImGui::SetNextWindowSize(ImVec2(0.0f, height));
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * scale, 6.0f * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, LoadingBarLook::kRounding * scale);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, Col(LoadingBarLook::kBackground));
            if (ImGui::Begin(kStopWindow, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking
                                                 | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav))
            {
                ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
                if (ImGui::Button("Stop", ImVec2(ImGui::CalcTextSize("Stop").x + 24.0f * scale, ImGui::GetContentRegionAvail().y))) BusyWork::Stop(first.id);
            }
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(3);
        }
    }
}
