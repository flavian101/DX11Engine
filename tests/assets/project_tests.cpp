// Project (a .dxproject folder) and the engine's own names (AssetNames "engine:..."). Temp folders only.
#include "assets/AssetNames.h"
#include "assets/EngineRoot.h"
#include "project/Project.h"
#include <cstdio>
#include <fstream>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static fs::path Fresh(const char* name)
{
    const fs::path base = fs::temp_directory_path() / "dx_project_tests" / name;
    fs::remove_all(base);
    fs::create_directories(base);
    return base;
}

static void TestCreateAndOpen()
{
    const fs::path base = Fresh("create");
    const Project::Opened made = Project::Create(base / "My Game");
    CHECK(made.ok);
    CHECK(made.info.name == "My Game" && made.file == base / "My Game" / "My Game.dxproject");
    CHECK(fs::is_directory(base / "My Game" / "assets" / "scenes") && fs::is_directory(base / "My Game" / "assets" / "models"));
    CHECK(fs::is_regular_file(base / "My Game" / ".gitignore"));
    CHECK(Project::IsProject(base / "My Game"));

    CHECK(!Project::Create(base / "My Game").ok);                     // a project already
    CHECK(Project::FolderOf(made.file) == made.folder);               // the file names its folder
    CHECK(Project::FolderOf(base / "My Game" / "") == made.folder);   // a trailing separator
    CHECK(!Project::FolderOf(base).has_value());                      // not a project

    const Project::Opened opened = Project::Open(made.folder);
    CHECK(opened.ok && opened.info.name == "My Game" && opened.file == made.file);

    // a folder that holds models already becomes a project around them; a name Windows refuses becomes a file name it takes
    fs::create_directories(base / "models");
    std::ofstream(base / "models" / "rock.fbx") << "x";
    const Project::Opened around = Project::Create(base / "models", "Rocks: v2");
    CHECK(around.ok && around.file.filename() == "Rocks_ v2.dxproject" && fs::exists(base / "models" / "rock.fbx"));
    CHECK(Project::Open(around.file).info.name == "Rocks: v2");

    std::ofstream(base / "afile") << "x";
    CHECK(!Project::Create(base / "afile").ok);                        // a file, not a folder
}

static void TestTheFile()
{
    ProjectInfo info;
    info.name = "Island";
    info.startScene = "assets/scenes/island.dxscene";
    ProjectInfo back;
    CHECK(Project::FromJson(Project::ToJson(info), back) && back.name == "Island" && back.startScene == info.startScene);

    std::string error;
    ProjectInfo untouched; untouched.name = "kept";
    CHECK(!Project::FromJson("{ \"format\": \"dxengine.scene\", \"version\": 1 }", untouched, &error) && untouched.name == "kept" && !error.empty());
    CHECK(!Project::FromJson("{ \"format\": \"dxengine.project\", \"version\": 99 }", untouched, &error) && error.find("newer") != std::string::npos);
    CHECK(!Project::FromJson("not json", untouched, &error));
    // the game's window and pictures; none of it said: the usual, and nothing is written about it
    CHECK(back.game == ProjectInfo::Game{} && Project::ToJson(info).find("game") == std::string::npos);
    info.game = { "The Isle", 1920, 1080, true, "assets/i.png", "assets/l.png" };
    info.game.sound.groups[3] = 0.3f;
    info.game.layers.SetMeets(info.game.layers.Add("Barrier"), PhysicsLayers::kThings, false);
    CHECK(Project::FromJson(Project::ToJson(info), back) && back.game == info.game && back.game.sound.groups[3] == 0.3f);
    // written over a file from a newer editor: what is not known here stays
    const std::string newer = R"({ "format": "dxengine.project", "version": 1, "name": "x", "future": [1, 2], "game": { "saves": 3, "icon": "old.png" } })";
    info.game.icon.clear();
    const std::string over = Project::ToJson(info, newer);
    CHECK(over.find("\"future\"") != std::string::npos && over.find("\"saves\"") != std::string::npos && over.find("old.png") == std::string::npos);
    CHECK(Project::FromJson(over, back) && back.game == info.game && back.name == "Island");
    CHECK(Project::FromJson("{ \"format\": \"dxengine.project\", \"version\": 1, \"future\": [1, 2] }", back));   // unknown keys are fine
    // layers as they are at first are not written, also over a file that had others
    info.game.layers = PhysicsLayers();
    CHECK(over.find("\"physics\"") != std::string::npos && Project::ToJson(info, over).find("\"physics\"") == std::string::npos && back.game.layers == PhysicsLayers());
}

static void TestEngineNames()
{
    const fs::path engine = Fresh("engine");
    const fs::path project = Fresh("project");
    fs::create_directories(engine / "assets" / "shaders");
    EngineRoot::Set(engine);
    CHECK(EngineRoot::Get() == fs::absolute(engine).lexically_normal());
    CHECK(EngineRoot::Content() == EngineRoot::Get() / "assets" / "content");

    const std::string root = project.generic_string();
    const std::string grass = (engine / "assets" / "content" / "terrain" / "grass.jpg").generic_string();
    CHECK(AssetNames::ToStoredPath(grass, root) == "engine:content/terrain/grass.jpg");       // the engine's: by its engine name
    CHECK(AssetNames::FromStoredPath("engine:content/terrain/grass.jpg", root) == fs::path(grass).lexically_normal().generic_string());
    CHECK(AssetNames::ToStoredPath("engine:content/terrain/grass.jpg", root) == "engine:content/terrain/grass.jpg");   // stored already
    CHECK(AssetNames::IsEngineName("engine:x") && !AssetNames::IsEngineName("assets/engine:x"));
    CHECK(AssetNames::EngineName("content\\terrain\\grass.jpg") == "engine:content/terrain/grass.jpg");

    // the project's own files stay relative to the project, also when the project is inside the engine's folder (a built game)
    CHECK(AssetNames::ToStoredPath((project / "assets" / "rock.png").generic_string(), root) == "assets/rock.png");
    const std::string inside = (engine / "assets" / "content" / "x.png").generic_string();
    CHECK(AssetNames::ToStoredPath(inside, engine.generic_string()) == "assets/content/x.png");
    // a file elsewhere stays absolute
    const std::string elsewhere = (fs::temp_directory_path() / "dx_project_tests" / "other" / "a.png").lexically_normal().generic_string();
    CHECK(AssetNames::ToStoredPath(elsewhere, root) == elsewhere);
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "create and open a project",      TestCreateAndOpen },
        { "the .dxproject file",            TestTheFile },
        { "engine names",                   TestEngineNames },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    std::error_code ec;
    fs::remove_all(fs::temp_directory_path() / "dx_project_tests", ec);
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
