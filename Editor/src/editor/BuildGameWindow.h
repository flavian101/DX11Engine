#pragma once
#include "project/Project.h"
#include "game/GameBuild.h"
#include "game/SceneFiles.h"
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace DXEngine
{
    namespace BusyWork { class Task; }

    // ==================================================================
    // BuildGameWindow: File > Build Game. What the game is called, where it starts, its icon, its window and loading picture (kept in the project's
    // .dxproject, so everybody who works on it has them), where it is built, the scenes that go along, and the build itself.
    //
    // The build runs in the background (GameBuild); editing goes on meanwhile. Its progress is in this window and in the editor's loading bar,
    // whether the window is open or not.
    // ==================================================================
    class BuildGameWindow
    {
    public:
        static constexpr const char* kWindowTitle = "Build Game";

        struct Hooks
        {
            std::function<std::string()> openScene;                                   // the scene that is being edited, as the project stores it ("" = never saved)
            // Writes the open scene when it has changes. False: it could not (it is asking for a name).
            std::function<bool()> save;
            std::function<std::string()> refuse;                                      // why no game can be built now ("" = it can): asked first, before anything is saved
            std::function<void(GameBuild::Options&)> fill;                            // what the settings do not have: the program, the engine's folder, how it is drawn
            std::function<std::string()> pickFolder;
            std::function<void(const std::string& path)> showInExplorer, start;       // the built game
            std::function<void(const std::string& folder)> built;                     // it worked: remember the folder
            std::function<void(const std::string& line, bool warning)> log;
            std::function<void(const std::string& text)> notify;
        };
        ~BuildGameWindow();
        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }
        // 'root': the project's folder. 'folder': where it was built last.
        void SetProject(const std::string& root, const std::string& folder);

        void Show() { m_Open = m_Appearing = true; }
        bool IsOpen() const { return m_Open; }
        // Call every frame, inside the ImGui frame.
        void OnImGui();
        // Call every frame, whether anything is drawn or not: a build that is done says so.
        void Update();

        // Starts to build with the settings as they are. False: not now (one is running, or something is missing: Message says what).
        bool Build();
        void StopBuild() { if (m_Job) m_Job->stop = true; }
        bool IsBuilding() const { return m_Job != nullptr; }
        const std::string& Message() const { return m_Message; }
        const GameBuild::Result& Last() const { return m_Last; }

        // The scene the game starts with: the one chosen, else the one that is open.
        std::string StartScene() const;
        ProjectInfo& Info() { return m_Info; }
        std::string& Folder() { return m_Folder; }

    private:
        struct Job
        {
            std::thread thread;
            std::atomic<bool> stop = false, done = false;
            std::mutex mutex;                              // of the two below
            std::string what;
            uint64_t at = 0, total = 0;
            GameBuild::Result result;
            std::string folder;
            std::shared_ptr<BusyWork::Task> task;
        };

        void ReadProject();
        void Keep();
        void LookAtScenes();
        void DrawSettings();
        void DrawScenes();
        void DrawBuild();

        Hooks m_Hooks;
        std::string m_Root, m_Folder;
        std::filesystem::path m_File;                      // the .dxproject
        std::filesystem::file_time_type m_FileTime{};
        ProjectInfo m_Info;
        bool m_Open = false, m_Appearing = false, m_Changed = false;
        std::string m_Message;
        bool m_MessageIsBad = false;
        std::unique_ptr<Job> m_Job;
        GameBuild::Result m_Last;

        std::string m_ScenesOf;                            // the start scene that m_Scenes is about
        std::vector<SceneFiles::Reached> m_Scenes;
        std::future<std::vector<SceneFiles::Reached>> m_Looking;
        std::chrono::steady_clock::time_point m_Looked{};
    };
}
