#pragma once
// ============================================================================
// SoundVolumes: how loud the game's music, effects ... are to each other (SoundMix). They belong to the project (.dxproject), and Build Game gives them to the
// game. View > Sound volumes; Play uses them, too.
// ============================================================================
#include "ProjectSetting.h"
#include <functional>
#include <string>

namespace DXEngine
{
    class SoundVolumes
    {
    public:
        static constexpr const char* kWindowTitle = "Sound volumes";
        // Of the project in that folder. Reads its file when it changed.
        const SoundMix& Of(const std::string& projectRoot) { return m_Mix.Of(projectRoot); }
        // Once a frame, inside the ImGui frame. 'log': what could not be written.
        void OnImGui(const std::string& projectRoot, bool& open, const std::function<void(const std::string&)>& log);

    private:
        ProjectSetting<SoundMix> m_Mix{ &ProjectInfo::Game::sound, "sound volumes" };
    };
}
