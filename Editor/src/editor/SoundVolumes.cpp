#include "dxpch.h"
#include "SoundVolumes.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "imgui.h"

namespace DXEngine
{
    void SoundVolumes::OnImGui(const std::string& projectRoot, bool& open, const std::function<void(const std::string&)>& log)
    {
        if (!open) { if (m_Mix.Changed()) m_Mix.Keep(log); return; }
        const float scale = EditorTheme::Scale();
        ImGui::SetNextWindowSize(ImVec2(380.0f * scale, 0.0f), ImGuiCond_FirstUseEver);
        const ImGuiViewport* view = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(view->WorkPos.x + view->WorkSize.x * 0.5f, view->WorkPos.y + view->WorkSize.y * 0.4f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin(kWindowTitle, &open, ImGuiWindowFlags_NoDocking))
        {
            SoundMix mix = m_Mix.Of(projectRoot);
            if (!m_Mix.HasFile()) ImGui::TextDisabled("There is no project to keep them.");
            else if (PropertyGrid::Begin("sound volumes"))
            {
                const auto row = [&](const char* label, float& value, const char* tooltip)
                {
                    float percent = value * 100.0f;
                    if (PropertyGrid::Slider(label, percent, 0.0f, 100.0f, "%.0f %%", tooltip)) { value = percent * 0.01f; m_Mix.Change() = mix; }
                };
                row("All", mix.all, "Of everything the game plays");
                static const char* const kTips[kSoundGroupCount] = { "Steps, blows, doors", "Wind, rain, a stream", "What somebody says", "It goes on while a menu is open", "The clicks of buttons" };
                for (size_t i = 0; i < kSoundGroupCount; ++i) row(SoundGroupName(static_cast<SoundGroup>(i)), mix.groups[i], kTips[i]);
                PropertyGrid::End();
                PropertyGrid::Note("Which one a sound belongs to is said in its Inspector. They are kept with the project; Build Game gives them to the game.");
            }
        }
        ImGui::End();
        if (m_Mix.Changed() && !ImGui::IsAnyItemActive()) m_Mix.Keep(log);                // (not at every pixel of a drag)
    }
}
