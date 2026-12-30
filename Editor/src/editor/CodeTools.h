#pragma once
// ============================================================================
// CodeTools: Tools > Code, for a project's own C++ (its folder code/): build it, restart with it, open its folder, begin with some. The build is
// CodeBuild's, where a project's programs are is ProjectPrograms'; this is the menu, what is said and what is offered afterwards.
// ============================================================================
#include "CodeBuild.h"
#include "ProjectPrograms.h"
#include <functional>
#include <string>

namespace DXEngine
{
    class OfferBar;

    class CodeTools
    {
    public:
        struct Hooks
        {
            std::function<std::string()> project;                             // its folder
            std::function<ProjectPrograms::List()> programs;                  // ProjectPrograms::Known
            // Looks again whether this editor has the project's code as it is now (Editor::CheckProjectCode), and says it.
            std::function<ProjectPrograms::State()> look;
            std::function<void()> restart;                                    // the same project in a new editor; asks about unsaved changes first
            std::function<void()> showConsole;
            std::function<void(const std::string& text)> notify;
            std::function<void(const std::string& folder)> openFolder;
            std::function<bool()> debugged;                                   // the editor runs under a debugger: a new one would not
        };

        explicit CodeTools(OfferBar& offers) : m_Offers(offers) {}
        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }

        // Once a frame, also while playing: takes the build's result.
        void Update();
        void DrawMenu(const ProjectPrograms::State& state);                   // the entries, inside an open menu

        void Build();
        void Stop() { m_Build.Stop(); }
        void AddCode();
        bool IsBuilding() const { return m_Build.IsRunning(); }

        // Visual Studio's program, for opening a file (FileLink); empty when there is none.
        const std::filesystem::path& Studio() { return Tools().studio; }

    private:
        const CodeBuild::Tools& Tools();
        void Say(const std::string& text) { if (m_Hooks.notify) m_Hooks.notify(text); }
        void Done(const CodeBuild::Result& result);

        OfferBar& m_Offers;
        Hooks m_Hooks;
        CodeBuild m_Build;
        CodeBuild::Tools m_Tools;
        bool m_HasTools = false;                                              // looked for once: they do not go away while the editor runs
    };
}
