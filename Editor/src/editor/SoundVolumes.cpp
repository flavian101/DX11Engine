#include "dxpch.h"
#include "SoundVolumes.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "imgui.h"

namespace DXEngine
{
    const SoundMix& SoundVolumes::Of(const std::string& projectRoot)
    {
        std::error_code ec;
        if (m_Changed) return m_Mix;                                          // (being changed right now)
        if (projectRoot == m_Root && !m_File.empty() && std::filesystem::last_write_time(m_File, ec) == m_Time && !ec) return m_Mix;
        m_Root = projectRoot;
        const Project::Opened project = Project::Open(m_Root);
        m_Mix = project.ok ? project.info.game.sound : SoundMix();
        m_File = project.ok ? project.file : std::filesystem::path();
        if (project.ok) m_Time = std::filesystem::last_write_time(m_File, ec);
        return m_Mix;
    }

    void SoundVolumes::Keep(const std::function<void(const std::string&)>& log)
    {
        m_Changed = false;
        // (as the file is now: another window writes what else is in it)
        Project::Opened project = Project::Open(m_Root);
        std::string error = project.error;
        if (project.ok)
        {
            project.info.game.sound = m_Mix;
            error = Project::Save(project.file, project.info);
        }
        if (!error.empty()) { if (log) log("sound volumes: " + error); return; }
        std::error_code ec;
        m_File = project.file;
        m_Time = std::filesystem::last_write_time(m_File, ec);
    }

    void SoundVolumes::OnImGui(const std::string& projectRoot, bool& open, const std::function<void(const std::string&)>& log)
    {
        if (!open) { if (m_Changed) Keep(log); return; }
        const float scale = EditorTheme::Scale();
        ImGui::SetNextWindowSize(ImVec2(380.0f * scale, 0.0f), ImGuiCond_FirstUseEver);
        const ImGuiViewport* view = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(view->WorkPos.x + view->WorkSize.x * 0.5f, view->WorkPos.y + view->WorkSize.y * 0.4f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin(kWindowTitle, &open, ImGuiWindowFlags_NoDocking))
        {
            Of(projectRoot);
            if (m_File.empty()) ImGui::TextDisabled("There is no project to keep them.");
            else if (PropertyGrid::Begin("sound volumes"))
            {
                const auto row = [&](const char* label, float& value, const char* tooltip)
                {
                    float percent = value * 100.0f;
                    if (PropertyGrid::Slider(label, percent, 0.0f, 100.0f, "%.0f %%", tooltip)) { value = percent * 0.01f; m_Changed = true; }
                };
                row("All", m_Mix.all, "Of everything the game plays");
                static const char* const kTips[kSoundGroupCount] = { "Steps, blows, doors", "Wind, rain, a stream", "What somebody says", "It goes on while a menu is open", "The clicks of buttons" };
                for (size_t i = 0; i < kSoundGroupCount; ++i) row(SoundGroupName(static_cast<SoundGroup>(i)), m_Mix.groups[i], kTips[i]);
                PropertyGrid::End();
                PropertyGrid::Note("Which one a sound belongs to is said in its Inspector. They are kept with the project; Build Game gives them to the game.");
            }
        }
        ImGui::End();
        if (m_Changed && !ImGui::IsAnyItemActive()) Keep(log);                // (not at every pixel of a drag)
    }
}
