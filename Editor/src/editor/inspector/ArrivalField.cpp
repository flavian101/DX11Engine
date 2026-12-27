#include "dxpch.h"
#include "ArrivalField.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneNames.h"
#include <algorithm>
#include <cctype>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        bool Contains(const std::string& text, const char* part)
        {
            const auto same = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); };
            const std::string_view p(part);
            return p.empty() || std::search(text.begin(), text.end(), p.begin(), p.end(), same) != text.end();
        }
    }

    void ArrivalField::Draw(EditorContext& ctx, std::string& arriveAt, const std::string& scene)
    {
        PropertyGrid::Label("Arrives at", "An object of the other scene: its character stands there and looks the way the object's blue arrow points. An empty one will do.");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (!ImGui::BeginCombo("##arrives", arriveAt.empty() ? "Where its character stands" : arriveAt.c_str(), ImGuiComboFlags_HeightLarge)) return;
        const SceneNames::Answer nothing;
        const SceneNames::Answer& there = scene.empty() ? nothing : SceneNames::Of(scene);
        if (ImGui::IsWindowAppearing()) { m_Search[0] = '\0'; ImGui::SetKeyboardFocusHere(); }
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##search", "Search", m_Search, sizeof(m_Search));
        if (!m_Search[0] && ImGui::Selectable("Where its character stands", arriveAt.empty())) { arriveAt.clear(); ctx.MarkEdited(); }
        int shown = 0;
        for (const std::string& name : there.names)
        {
            if (!Contains(name, m_Search)) continue;
            ImGui::PushID(shown++);
            if (ImGui::Selectable(name.c_str(), name == arriveAt)) { arriveAt = name; ctx.MarkEdited(); }
            ImGui::PopID();
        }
        if (shown == 0) ImGui::TextDisabled(scene.empty() ? "Choose the scene first" : !there.found ? "The scene cannot be read" : "Nothing found");
        ImGui::EndCombo();
    }

    std::string ArrivalField::Problem(const std::string& arriveAt, const std::string& scene)
    {
        if (arriveAt.empty() || scene.empty()) return {};
        const SceneNames::Answer& there = SceneNames::Of(scene);
        if (!there.found || std::binary_search(there.names.begin(), there.names.end(), arriveAt)) return {};
        return "There is no '" + arriveAt + "' in that scene (as it is saved).";
    }
}
