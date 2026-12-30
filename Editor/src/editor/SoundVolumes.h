#pragma once
// ============================================================================
// SoundVolumes: how loud the game's music, effects ... are to each other (SoundMix). They belong to the project (.dxproject), and Build Game gives them to the
// game. View > Sound volumes; Play uses them, too.
// ============================================================================
#include "project/Project.h"
#include <filesystem>
#include <functional>
#include <string>

namespace DXEngine
{
    class SoundVolumes
    {
    public:
        static constexpr const char* kWindowTitle = "Sound volumes";
        // Of the project in that folder. Reads its file when it changed.
        const SoundMix& Of(const std::string& projectRoot);
        // Once a frame, inside the ImGui frame. 'log': what could not be written.
        void OnImGui(const std::string& projectRoot, bool& open, const std::function<void(const std::string&)>& log);

    private:
        void Keep(const std::function<void(const std::string&)>& log);
        std::string m_Root;
        std::filesystem::path m_File;
        std::filesystem::file_time_type m_Time{};
        SoundMix m_Mix;
        bool m_Changed = false;
    };
}
