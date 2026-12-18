// ProjectScenes: the scene files of a project (the Scenes window, Save Scene and Open Scene). Plain std::filesystem on a temp folder.
#include "editor/ProjectScenes.h"
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static void Touch(const fs::path& p)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p) << "{}";
}

static void TestListAndFolders(const fs::path& root)
{
    Touch(root / "assets" / "scenes" / "b.dxscene");
    Touch(root / "assets" / "scenes" / "A.dxscene");
    Touch(root / "assets" / "levels" / "cave" / "Deep.dxscene");
    Touch(root / "assets" / ".cache" / "hidden.dxscene");          // the editor's own folders are not looked into
    Touch(root / "assets" / "textures" / "grass.png");
    Touch(root / "Old.DXSCENE");                                    // an older project's, beside the .dxproject (any case)
    Touch(root / "elsewhere" / "Not.dxscene");                      // outside assets/ and not at the top: not the project's

    const auto scenes = ProjectScenes::List(root.generic_string());
    CHECK(scenes.size() == 4);
    if (scenes.size() == 4)
    {
        CHECK(scenes[0].path == "Old.DXSCENE" && scenes[0].folder.empty() && scenes[0].name == "Old");
        CHECK(scenes[1].path == "assets/levels/cave/Deep.dxscene" && scenes[1].folder == "assets/levels/cave");
        CHECK(scenes[2].name == "A" && scenes[3].name == "b");      // by name, case aside
        CHECK(scenes[2].modified > 0 && scenes[2].bytes == 2);
    }

    const auto folders = ProjectScenes::Folders(root.generic_string());
    CHECK(!folders.empty() && folders[0] == "assets/scenes");
    bool levels = false, cave = false, hidden = false, assets = false;
    for (const std::string& f : folders)
    {
        levels |= f == "assets/levels";
        cave |= f == "assets/levels/cave";
        hidden |= f.find(".cache") != std::string::npos;
        assets |= f == "assets";
    }
    CHECK(levels && cave && !hidden && assets);

    // a project with nothing yet still offers assets/scenes
    const fs::path empty = root / "empty";
    fs::create_directories(empty);
    CHECK(ProjectScenes::List(empty.generic_string()).empty());
    CHECK(ProjectScenes::Folders(empty.generic_string()).size() == 2);    // assets/scenes and assets
}

static void TestNames(const fs::path& root)
{
    CHECK(ProjectScenes::CheckName("Forest").empty());
    CHECK(ProjectScenes::CheckName("Level 1 - the cave").empty());
    CHECK(!ProjectScenes::CheckName("").empty());
    CHECK(!ProjectScenes::CheckName("a/b").empty() && !ProjectScenes::CheckName("what?").empty() && !ProjectScenes::CheckName("x:y").empty());
    CHECK(!ProjectScenes::CheckName("con").empty() && !ProjectScenes::CheckName("NUL").empty());
    CHECK(!ProjectScenes::CheckName("dot.").empty() && !ProjectScenes::CheckName(" lead").empty());

    CHECK(ProjectScenes::PathFor("assets/scenes", "A") == "assets/scenes/A.dxscene");
    CHECK(ProjectScenes::PathFor("", "A") == "A.dxscene");
    CHECK(ProjectScenes::UniqueName(root.generic_string(), "assets/scenes", "Fresh") == "Fresh");
    CHECK(ProjectScenes::UniqueName(root.generic_string(), "assets/scenes", "A") == "A 2");
    Touch(root / "assets" / "scenes" / "A 2.dxscene");
    CHECK(ProjectScenes::UniqueName(root.generic_string(), "assets/scenes", "A") == "A 3");

    CHECK(ProjectScenes::Relative((root / "assets" / "scenes" / "A.dxscene").generic_string(), root.generic_string()) == "assets/scenes/A.dxscene");
    CHECK(ProjectScenes::Relative((root.parent_path() / "outside.dxscene").generic_string(), root.generic_string()).empty());
    CHECK(ProjectScenes::SamePath((root / "assets/scenes/A.dxscene").generic_string(), (root / "assets" / "scenes" / "." / "A.dxscene").string()));

    CHECK(ProjectScenes::Age(1000, 1030) == "just now");
    CHECK(ProjectScenes::Age(1000, 1000 + 300) == "5 min ago");
    CHECK(ProjectScenes::Age(1000, 1000 + 7200) == "2 h ago");
    CHECK(ProjectScenes::Age(1000, 1000 + 86400 * 3) == "3 days ago");
    CHECK(ProjectScenes::Age(0, 5000).empty());
}

static void TestRenameAndDuplicate(const fs::path& root)
{
    const std::string r = root.generic_string();
    std::string to, error;
    CHECK(ProjectScenes::Rename(r, "assets/scenes/A.dxscene", "Meadow", to, error) && to == "assets/scenes/Meadow.dxscene");
    CHECK(fs::exists(root / "assets/scenes/Meadow.dxscene") && !fs::exists(root / "assets/scenes/A.dxscene"));
    // never over another scene, never a bad name, never a file that is gone
    CHECK(!ProjectScenes::Rename(r, "assets/scenes/Meadow.dxscene", "b", to, error) && !error.empty());
    CHECK(!ProjectScenes::Rename(r, "assets/scenes/Meadow.dxscene", "bad/name", to, error));
    CHECK(!ProjectScenes::Rename(r, "assets/scenes/Gone.dxscene", "Other", to, error));
    // only the case changes: allowed
    CHECK(ProjectScenes::Rename(r, "assets/scenes/Meadow.dxscene", "meadow", to, error) && fs::exists(root / "assets/scenes/meadow.dxscene"));

    std::string copy;
    CHECK(ProjectScenes::Duplicate(r, "assets/scenes/meadow.dxscene", copy, error) && copy == "assets/scenes/meadow copy.dxscene");
    CHECK(ProjectScenes::Duplicate(r, "assets/scenes/meadow.dxscene", copy, error) && copy == "assets/scenes/meadow copy 2.dxscene");
    CHECK(fs::exists(root / copy));
}

int main()
{
    const fs::path root = fs::temp_directory_path() / "dx_project_scenes_tests";
    fs::remove_all(root);
    fs::create_directories(root);
    std::printf("project scenes: list and folders\n");  TestListAndFolders(root);
    std::printf("project scenes: names\n");             TestNames(root);
    std::printf("project scenes: rename, duplicate\n"); TestRenameAndDuplicate(root);
    fs::remove_all(root);
    if (g_failed) { std::printf("%d check(s) FAILED\n", g_failed); return 1; }
    std::printf("all project scenes tests passed\n");
    return 0;
}
