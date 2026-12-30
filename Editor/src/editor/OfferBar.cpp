#include "dxpch.h"
#include "OfferBar.h"
#include "EditorTheme.h"
#include "core/LoadingBarLook.h"
#include "imgui.h"
#include <algorithm>
#include <optional>

namespace DXEngine
{
    void OfferBar::Offer(const std::string& key, const std::string& text, std::vector<Button> buttons)
    {
        Withdraw(key);
        m_Offers.push_back({ key, text, std::move(buttons) });
    }

    void OfferBar::Withdraw(const std::string& key)
    {
        std::erase_if(m_Offers, [&](const One& o) { return o.key == key; });
    }

    const std::string& OfferBar::Text() const
    {
        static const std::string none;
        return m_Offers.empty() ? none : m_Offers.front().text;
    }

    void OfferBar::Answer(size_t button)
    {
        if (m_Offers.empty() || button >= m_Offers.front().buttons.size()) return;
        const std::function<void()> act = m_Offers.front().buttons[button].act;
        m_Offers.pop_front();                                                // (first: it may make a new offer)
        if (act) act();
    }

    void OfferBar::Draw()
    {
        if (m_Offers.empty()) return;
        const One& offer = m_Offers.front();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const float scale = EditorTheme::Scale();
        const ImGuiViewport* viewport = ImGui::GetMainViewport();

        // above the loading bar: both may be there
        const float bar = LoadingBarLook::kPadding * 2.0f + LoadingBarLook::kGap + LoadingBarLook::kBarHeight;
        ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + viewport->Size.y - (LoadingBarLook::kFromBottom + bar + 10.0f) * scale - ImGui::GetTextLineHeight()),
                                ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowViewport(viewport->ID);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * scale, 10.0f * scale));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, std::max(1.0f, scale));          // (the panels below have the same colour)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, LoadingBarLook::kRounding * scale);
        ImGui::PushStyleColor(ImGuiCol_Border, c.accent);
        std::optional<size_t> answer;
        if (ImGui::Begin(kWindowTitle, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
                                              | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav))
        {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
            ImGui::TextUnformatted(offer.text.c_str());
            ImGui::PopTextWrapPos();
            for (size_t i = 0; i < offer.buttons.size(); ++i)
            {
                if (i > 0) ImGui::SameLine();
                if (i == 0) ImGui::PushStyleColor(ImGuiCol_Button, c.accentSoft);        // what it is about
                if (ImGui::Button(offer.buttons[i].label.c_str())) answer = i;
                if (i == 0) ImGui::PopStyleColor();
            }
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(3);
        if (answer) Answer(*answer);
    }
}
