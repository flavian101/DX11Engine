#pragma once
// ============================================================================
// ProjectSetting: one of the things a project says about its game (ProjectInfo::Game), for a window that changes it: how loud the groups of sounds are, who meets
// whom. It is kept in the .dxproject file, reads that again when somebody else changed it, and leaves what else is in it alone.
//
//     ProjectSetting<SoundMix> m_Mix{ &ProjectInfo::Game::sound, "sound volumes" };
//     m_Mix.Of(projectRoot);                     as it is now
//     m_Mix.Change().all = 0.5f;                 while a slider is dragged
//     if (m_Mix.Changed()) m_Mix.Keep(log);      once it is let go of
// ============================================================================
#include "project/Project.h"
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>

namespace DXEngine
{
    template<class T>
    class ProjectSetting
    {
    public:
        using Log = std::function<void(const std::string&)>;

        ProjectSetting(T ProjectInfo::Game::* member, const char* name) : m_Member(member), m_Name(name) {}

        // Of the project in that folder. Without one, or when its file cannot be read: as in a new project.
        const T& Of(const std::string& projectRoot)
        {
            std::error_code ec;
            if (m_Changed) return m_Value;                                        // (being changed right now)
            const auto now = std::chrono::steady_clock::now();
            if (projectRoot == m_Root)
            {
                if (!m_File.empty() ? std::filesystem::last_write_time(m_File, ec) == m_Time && !ec : now - m_Looked < std::chrono::seconds(1)) return m_Value;
            }
            m_Root = projectRoot;
            m_Looked = now;
            const Project::Opened project = Project::Open(m_Root);
            m_Value = project.ok ? project.info.game.*m_Member : T();
            m_File = project.ok ? project.file : std::filesystem::path();
            if (project.ok) m_Time = std::filesystem::last_write_time(m_File, ec);
            return m_Value;
        }
        const T& Now() const { return m_Value; }
        bool HasFile() const { return !m_File.empty(); }

        T&   Change() { m_Changed = true; return m_Value; }
        bool Changed() const { return m_Changed; }

        // Writes it. 'log': why it could not be.
        void Keep(const Log& log)
        {
            m_Changed = false;
            // (as the file is now: another window writes what else is in it)
            Project::Opened project = Project::Open(m_Root);
            std::string error = project.error;
            if (project.ok)
            {
                project.info.game.*m_Member = m_Value;
                error = Project::Save(project.file, project.info);
            }
            if (!error.empty()) { if (log) log(m_Name + ": " + error); return; }
            std::error_code ec;
            m_File = project.file;
            m_Time = std::filesystem::last_write_time(m_File, ec);
        }

    private:
        T ProjectInfo::Game::* m_Member;
        std::string m_Name;
        std::string m_Root;
        std::filesystem::path m_File;
        std::filesystem::file_time_type m_Time{};
        std::chrono::steady_clock::time_point m_Looked{};
        T m_Value;
        bool m_Changed = false;
    };
}
