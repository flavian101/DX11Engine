#pragma once
// ============================================================================
// ProjectStartup: which project the editor opens, and switching to another one.
//
// At start-up (CreateApplication, before the engine makes anything: the texture cache, the log file and the layout are the
// project's), in this order:
//   1. the command line:  Editor.exe --project <folder or .dxproject>   (or the .dxproject itself, as a file association passes it)
//   2. the most recent project that still exists (recent_projects.txt in %LOCALAPPDATA%\Somnium Engine)
//   3. "Documents\Somnium Engine Projects\My Project", made when it is not there yet
// (Before the engine was called Somnium Engine both folders were named DXEngine. What is in those is still found.)
// The project becomes the working directory and goes to the front of the recent list. The first time a project is opened by this
// editor, the window layout and the editor settings kept in the engine's folder (where editors before projects kept them) are
// copied into its .editor folder, so nobody loses their layout.
//
// Switching project (File > Open Project, New Project, Recent) starts a new editor on it and closes this one: everything that
// belongs to a project (caches, the log, the content browser, the shaders' hot reload) starts clean.
//
// A project with code of its own has an editor of its own (ProjectPrograms). Whichever editor is started, that one opens it: the first
// one starts it and ends before it has made anything. Not under a debugger, which would lose its program, and not with --stay on the
// command line; the editor then opens the project itself and says that its code is missing.
// ============================================================================
#include <filesystem>
#include <string>
#include <vector>

namespace DXEngine::ProjectStartup
{
    constexpr size_t kMaxRecent = 10;
    constexpr const char* kStateFolder = ".editor";       // the editor's state inside a project

    // The project named on the command line (args[0] is the program): "--project <path>" or a bare .dxproject file / project folder.
    // Empty when none is named.
    std::filesystem::path ProjectArgument(const std::vector<std::wstring>& args);
    // --stay: this editor opens the project, whatever it is. Every editor that starts another one says so to it: they never send a project round.
    bool StayArgument(const std::vector<std::wstring>& args);
    // --after <process>: the editor that this one takes over from. It is waited for: it writes its settings and its layout as it closes. 0: none.
    unsigned long AfterArgument(const std::vector<std::wstring>& args);
    // What starts 'editor' on 'project' (with --stay), after the process 'after' has ended (0: at once).
    std::wstring CommandLine(const std::filesystem::path& editor, const std::filesystem::path& project, unsigned long after = 0);

    // ---- the recent projects, newest first (one folder per line)
    std::filesystem::path RecentFile();                                   // %LOCALAPPDATA%\Somnium Engine\recent_projects.txt
    std::filesystem::path OldRecentFile();                                // ... and under the name the engine had before: read while there is no new one
    std::vector<std::filesystem::path> LoadRecent(const std::filesystem::path& file);
    bool SaveRecent(const std::filesystem::path& file, const std::vector<std::filesystem::path>& folders);
    // 'folder' to the front; the same folder (any case, any spelling) once; at most kMaxRecent.
    void PushRecent(std::vector<std::filesystem::path>& folders, const std::filesystem::path& folder);

    // Documents\Somnium Engine Projects\My Project; the one in "DXEngine Projects" when only that is there
    std::filesystem::path DefaultProjectFolder();

    struct Choice
    {
        std::filesystem::path folder;     // the project to open (empty when none could be found or made: see error)
        bool created = false;             // it was made just now (the default project)
        std::string why;                  // "named on the command line", "the last project", "a new project"
        std::string error;                // the argument named no project, or the default could not be made
    };
    // The rule above, without entering anything. A named argument that is not a project is an error (the editor then says so and
    // falls back to the next rule).
    Choice Choose(const std::filesystem::path& argument, const std::vector<std::filesystem::path>& recent, const std::filesystem::path& fallback);

    // Copies <engineRoot>/<file> into <project>/.editor/<file> for each name when the project has none yet (the first time).
    void CarryOverEditorState(const std::filesystem::path& engineRoot, const std::filesystem::path& project, const std::vector<std::string>& files);

    // All of start-up: choose, enter, remember, carry the state over. What happened goes to the Log. (Nothing could be opened: the editor
    // runs in the engine's folder, as before projects, and Current is empty.)
    // False: the project's own editor was started instead, and this one has nothing left to do.
    bool EnterAtStartup();

    // The project the editor has open (what EnterAtStartup entered); empty when none.
    const std::filesystem::path& Current();

    // The scene the editor starts with in 'project', as the project stores it: 'lastScene' (opened or saved last; the editor's own memory),
    // else the project's start scene (ProjectInfo). A file that is gone does not count; "" when there is none.
    std::string StartingScene(const std::filesystem::path& project, const std::string& lastScene);

    // Starts a new editor on 'project': the project's own when it has one (ProjectPrograms::EditorFor). It waits until this one has closed. False when it could not be started (this
    // one should then stay open).
    bool Relaunch(const std::filesystem::path& project, std::string* error = nullptr);
}
