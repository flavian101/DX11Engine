// ProjectStartup: which project the editor opens (the command line, the recent list, the default), and the recent list itself.
#include "project/Project.h"
#include "editor/ProjectStartup.h"
#include <cstdio>
#include <fstream>
#include <windows.h>
#include <shellapi.h>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static const fs::path kBase = fs::temp_directory_path() / "dx_project_startup_tests";

static void TestTheArgument()
{
    using ProjectStartup::ProjectArgument;
    CHECK(ProjectArgument({ L"Editor.exe" }).empty());
    CHECK(ProjectArgument({ L"Editor.exe", L"--project", L"D:\\Games\\Island" }) == fs::path(L"D:\\Games\\Island"));
    CHECK(ProjectArgument({ L"Editor.exe", L"D:\\Games\\Island\\Island.dxproject" }) == fs::path(L"D:\\Games\\Island\\Island.dxproject"));
    CHECK(ProjectArgument({ L"Editor.exe", L"--project" }).empty());               // nothing after it
    CHECK(ProjectArgument({ L"Editor.exe", L"--verbose", L"D:\\Games\\Island" }) == fs::path(L"D:\\Games\\Island"));

    // what one editor starts another with: the same folder, and never on to a third one
    CHECK(!ProjectStartup::StayArgument({ L"Editor.exe", L"--project", L"D:\\Games\\Island" }) && !ProjectStartup::StayArgument({}) && !ProjectStartup::StayArgument({ L"--stay" }));
    for (const wchar_t* folder : { L"D:\\My Games\\Caf\u00e9 Island", L"D:\\My Games\\Caf\u00e9 Island\\", L"D:\\" })
    {
        const std::wstring line = ProjectStartup::CommandLine(L"D:\\The Engine\\Editor.exe", folder);
        int count = 0;
        LPWSTR* argv = CommandLineToArgvW(line.c_str(), &count);
        const std::vector<std::wstring> args(argv, argv + count);
        LocalFree(argv);
        CHECK(args.size() == 4 && args[0] == L"D:\\The Engine\\Editor.exe" && ProjectStartup::StayArgument(args) && ProjectStartup::AfterArgument(args) == 0);
        CHECK(fs::path(ProjectArgument(args).generic_wstring() + L"/").lexically_normal() == fs::path(std::wstring(folder) + L"/").lexically_normal());
    }
    // ... and whom it waits for: the number is not taken for the project
    CHECK(ProjectStartup::CommandLine(L"D:\\E.exe", L"D:\\Games", 1234) == L"\"D:\\E.exe\" --project \"D:/Games\" --stay --after 1234");
    CHECK(ProjectStartup::AfterArgument({ L"E.exe", L"--stay", L"--after", L"1234", L"D:\\Games" }) == 1234 && ProjectStartup::AfterArgument({ L"E.exe", L"--after" }) == 0 && ProjectStartup::AfterArgument({}) == 0);
    CHECK(ProjectArgument({ L"E.exe", L"--after", L"1234", L"D:\\Games" }) == fs::path(L"D:\\Games") && ProjectArgument({ L"E.exe", L"--after", L"1234" }).empty());
    CHECK(ProjectArgument({ L"Editor.exe", L"--stay", L"D:\\Games\\Island" }) == fs::path(L"D:\\Games\\Island"));
}

static void TestTheRecentList()
{
    std::vector<fs::path> list;
    ProjectStartup::PushRecent(list, kBase / "a");
    ProjectStartup::PushRecent(list, kBase / "b");
    ProjectStartup::PushRecent(list, kBase / "A" / "");                     // the same folder in another spelling
    CHECK(list.size() == 2 && list.front().filename() == "A" && list[1].filename() == "b");
    for (int i = 0; i < 20; ++i) ProjectStartup::PushRecent(list, kBase / ("p" + std::to_string(i)));
    CHECK(list.size() == ProjectStartup::kMaxRecent && list.front().filename() == "p19");

    const fs::path file = kBase / "state" / "recent_projects.txt";
    std::vector<fs::path> unicode = { kBase / L"Caf\u00e9 Project", kBase / "plain" };
    CHECK(ProjectStartup::SaveRecent(file, unicode));
    const std::vector<fs::path> back = ProjectStartup::LoadRecent(file);
    CHECK(back.size() == 2 && back[0] == fs::path(unicode[0].generic_wstring()) && back[1].filename() == "plain");
    CHECK(ProjectStartup::LoadRecent(kBase / "missing.txt").empty());
}

static void TestTheChoice()
{
    const fs::path one = kBase / "one", two = kBase / "two", fallback = kBase / "Documents" / "My Project";
    CHECK(Project::Create(one).ok && Project::Create(two).ok);

    ProjectStartup::Choice c = ProjectStartup::Choose(two, { one }, fallback);
    CHECK(c.folder == fs::absolute(two).lexically_normal() && c.error.empty() && !c.created);      // the command line first

    c = ProjectStartup::Choose(kBase / "not a project", { kBase / "gone", one }, fallback);
    CHECK(!c.error.empty() && c.folder == fs::absolute(one).lexically_normal());                    // said, then the newest that exists

    c = ProjectStartup::Choose({}, { kBase / "gone" }, fallback);
    CHECK(c.created && Project::IsProject(fallback) && c.folder == fs::absolute(fallback).lexically_normal());   // the default, made
    c = ProjectStartup::Choose({}, {}, fallback);
    CHECK(!c.created && Project::IsProject(c.folder));                                              // and found the next time
}

static void TestTheStartingScene()
{
    const fs::path folder = fs::temp_directory_path() / "dxengine_starting_scene";
    std::error_code ec;
    fs::remove_all(folder, ec);
    const Project::Opened made = Project::Create(folder, "Start");
    CHECK(made.ok);
    CHECK(ProjectStartup::StartingScene(folder, "").empty());                                       // a new project names none
    ProjectInfo info = made.info;
    info.startScene = "assets/scenes/first.dxscene";
    { std::ofstream out(made.file, std::ios::binary); out << Project::ToJson(info); }
    CHECK(ProjectStartup::StartingScene(folder, "").empty());                                       // named, but not there
    { std::ofstream out(folder / "assets/scenes/first.dxscene"); out << "{}"; }
    { std::ofstream out(folder / "assets/scenes/last.dxscene"); out << "{}"; }
    CHECK(ProjectStartup::StartingScene(folder, "") == info.startScene);                            // the first time: the project's
    CHECK(ProjectStartup::StartingScene(folder, "assets/scenes/last.dxscene") == "assets/scenes/last.dxscene");
    CHECK(ProjectStartup::StartingScene(folder, "assets/scenes/gone.dxscene") == info.startScene);  // the last one is gone
    fs::remove_all(folder, ec);
}

static void TestCarryOver()
{
    const fs::path engine = kBase / "engine", project = kBase / "carried";
    fs::create_directories(engine);
    CHECK(Project::Create(project).ok);
    std::ofstream(engine / "editor_layout_v3.ini") << "old layout";
    ProjectStartup::CarryOverEditorState(engine, project, { "editor_layout_v3.ini", "editor_prefs.ini" });
    CHECK(fs::is_regular_file(project / ".editor" / "editor_layout_v3.ini"));
    CHECK(!fs::exists(project / ".editor" / "editor_prefs.ini"));                // the engine had none

    std::ofstream(project / ".editor" / "editor_layout_v3.ini") << "the project's own";
    ProjectStartup::CarryOverEditorState(engine, project, { "editor_layout_v3.ini" });
    std::ifstream in(project / ".editor" / "editor_layout_v3.ini");
    std::string text;
    std::getline(in, text);
    CHECK(text == "the project's own");                                            // never overwritten
}

int main()
{
    std::error_code ec;
    fs::remove_all(kBase, ec);
    fs::create_directories(kBase);
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "the command line names a project",    TestTheArgument },
        { "the recent list",                     TestTheRecentList },
        { "which project opens",                 TestTheChoice },
        { "which scene it starts with",          TestTheStartingScene },
        { "the editor's state is carried over",  TestCarryOver },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    fs::remove_all(kBase, ec);
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
