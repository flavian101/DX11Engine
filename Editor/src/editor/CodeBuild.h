#pragma once
// ============================================================================
// CodeBuild: builds the C++ of a project (its folder code/) from the editor, with the CMake, the compiler and the build folder that this editor was
// made with. What comes out is the project's own Editor.exe and Game.exe (cmake/ProjectCode.cmake); the editor then only has to start again.
//
//     if (build.Start(...).empty()) ...          "" or why it cannot
//     if (auto r = build.Update()) ...           once a frame; once, when it is over
//
// It runs in the background, with the loading bar (and its Stop). Problems go to the Log as they come, category "Code": the Console shows them, and
// opens the file they are about (FileLink). Everything the build says is there too, as Trace.
//
// A build that did not get through leaves the programs as they were: MakeRoom.cmake moves the old one out of the way before the new one is linked,
// and this puts it back.
// ============================================================================
#include "ProjectPrograms.h"
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace DXEngine
{
    namespace BusyWork { class Task; }

    class CodeBuild
    {
    public:
        // What the build folder was made with, from its CMakeCache.txt.
        struct Tools
        {
            std::filesystem::path cmake;
            std::filesystem::path source;                    // the engine's
            std::filesystem::path environment;               // vcvars64.bat, for a build that calls the compiler itself (Ninja); empty: it finds it by itself
            std::string toolset;                             // the compiler's version, "14.52.37025"
            std::filesystem::path studio;                    // Visual Studio's devenv.exe; empty: there is none
            std::string why;                                 // "" or what is missing, for somebody who wanted to build
            bool Ready() const { return why.empty(); }
        };
        static Tools FindTools(const ProjectPrograms::List& list);

        struct Result
        {
            bool ok = false, stopped = false;
            size_t errors = 0, warnings = 0;
            bool changedMeanwhile = false;                   // the code was saved again while it was being built: what came out may be the older one
            std::string why;                                 // it could not even be tried
        };

        ~CodeBuild();

        // "" or why not (it is running already, a tool is missing). 'project' is made known to the build first when it is not.
        std::string Start(const std::filesystem::path& project, const ProjectPrograms::List& list, const Tools& tools);
        void Stop() { m_Stop = true; }
        bool IsRunning() const { return m_Running; }
        std::optional<Result> Update();

        // Writes the first file of a project's code: code/GameCode.cpp, with a component and a system that work as they are. "" or why not (it has code).
        static std::string AddCode(const std::filesystem::path& project, const Tools& tools);
        // The name a project's components begin with in the scene files: "My Game 2" -> "myGame2".
        static std::string KeyName(const std::string& project);

    private:
        Result Work(const std::filesystem::path& project, const std::filesystem::path& listFile, const Tools& tools, BusyWork::Task& shown);

        std::thread m_Thread;
        std::atomic<bool> m_Stop{ false };
        bool m_Running = false;                              // the main thread's: until Update handed the result over
        std::mutex m_Mutex;
        std::optional<Result> m_Result;                      // the thread's, when it is done
    };
}
