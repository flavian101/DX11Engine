#pragma once
// ============================================================================
// ProjectPrograms: which editor and which Game.exe belong to a project.
//
// A project with C++ of its own (its folder code/) has programs of its own, with that code in them (cmake/ProjectCode.cmake, game/GameCode.h);
// every other project uses the ones that come with the engine. The build writes down which is which, a line for each:
//
//     <build>/Projects/<configuration>.txt       <project folder>|<name>|<Editor.exe>|<Game.exe>         (no folder: the engine's own)
//
// This reads that list and answers: which editor opens a project, whether this one has the project's code, and as it is now, and which
// Game.exe Build Game may ship. An editor that was copied away from its build has no list: it opens everything itself, as ever.
// ============================================================================
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace DXEngine::ProjectPrograms
{
    struct Programs
    {
        std::filesystem::path project;                        // empty: the engine's own programs
        std::string name;                                     // <name>Editor and <name>Game are the build's targets
        std::filesystem::path editor, game;                   // where they are, or will be once they are built
    };

    struct List
    {
        std::filesystem::path file;                           // empty, or not there: no build is known
        std::vector<Programs> programs;

        std::string Configuration() const;                    // "Development": the file's name
        std::filesystem::path BuildFolder() const;
        const Programs* Of(const std::filesystem::path& project) const;
        const Programs* WithEditor(const std::filesystem::path& editor) const;
        const Programs* Engine() const;
    };
    List Read(const std::filesystem::path& file);
    // The list of the build that made this editor, as it is now.
    List Known();

    // The editor that is running. 'built': when it was made, as its file said at the start (a build puts a new file in its place while it runs).
    struct Running
    {
        std::filesystem::path editor;
        std::filesystem::file_time_type built{};
    };
    // The first call looks, so it belongs at the very start (ProjectStartup).
    const Running& ThisEditor();

    // When a project's code was changed last; nothing when it has none (no .cpp in its folder code/, as the build sees it).
    std::optional<std::filesystem::file_time_type> CodeChanged(const std::filesystem::path& project);

    // The editor that opens 'project': its own when it has code and that is built, else the engine's, else the one that is running.
    std::filesystem::path EditorFor(const std::filesystem::path& project, const List& list, const Running& running);

    // Has the running editor the project's code, as it is now? 'what' is for the status bar and "" when all is well; 'todo' says how to get there;
    // 'sign' is the same in two or three words, to be seen all the time.
    struct State
    {
        bool hasCode = false;                                 // the project has code of its own
        bool current = true;                                  // and it is in this editor as it is on the disk (true without code)
        bool restart = false;                                 // the project's own editor is built with the code as it is now: only a restart is missing
        std::string sign, what, todo;
    };
    State Look(const std::filesystem::path& project, const List& list, const Running& running);

    // The Game.exe that Build Game ships. None: 'why' says what is missing. Never one without the project's code, or with an older state of it.
    struct Game
    {
        std::filesystem::path program;
        std::string why;
    };
    Game GameFor(const std::filesystem::path& project, const List& list, const Running& running);

    // The same file or folder: Windows does not tell D:/Game from d:\game\.
    bool Same(const std::filesystem::path& a, const std::filesystem::path& b);
}
