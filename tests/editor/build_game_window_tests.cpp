// File > Build Game (Editor/src/editor/BuildGameWindow.h): real ImGui frames with no window and no GPU, and a real project on disk: the settings kept in
// its .dxproject, the scenes that go along with what is wrong with their doors, the build in the background, stopping it. "--look <folder>": pictures.
#include "UiPicture.h"
#include "core/BusyWork.h"
#include "editor/BuildGameWindow.h"
#include "editor/EditorTheme.h"
#include "game/GameProject.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static std::string g_look;

static void WriteFile(const fs::path& file, const std::string& text)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}
static std::string ReadFile(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}
static std::string SceneText(const std::string& entities) { return R"({ "format": "dxengine.scene", "version": 3, "entities": [ )" + entities + " ] }"; }

struct Bench
{
    fs::path temp = fs::temp_directory_path() / "dx_build_game_window_tests", root = temp / "project", out = temp / "game", file;
    BuildGameWindow window;
    std::string open = "assets/scenes/crypt.dxscene", built, started, noticed, refused;
    int saves = 0;
    std::vector<std::string> warnings;
    bool canSave = true, slow = false;

    Bench()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(620, 640);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        EditorTheme::Apply(1.0f);
        fs::remove_all(temp);
        const Project::Opened made = Project::Create(root, "Ashen Isle");
        CHECK(made.ok);
        file = made.file;
        WriteFile(root / "assets/shaders/Lit.hlsl", "//");
        WriteFile(root / "assets/scenes/fort.dxscene", SceneText(R"({ "name": "Fog gate", "sceneDoor": { "scene": "assets/scenes/crypt.dxscene", "arriveAt": "Stairs" } }, { "name": "Broken gate", "sceneDoor": { "scene": "assets/scenes/keep.dxscene" } })"));
        WriteFile(root / "assets/scenes/crypt.dxscene", SceneText(R"({ "name": "Up", "sceneDoor": { "scene": "assets/scenes/fort.dxscene", "arriveAt": "Courtyard" } }, { "name": "Stairs" })"));
        WriteFile(temp / "bin/Game.exe", "MZ stand-in");
        BuildGameWindow::Hooks hooks;
        hooks.openScene = [this] { return open; };
        hooks.save = [this] { ++saves; return canSave; };
        hooks.refuse = [this] { return refused; };
        hooks.fill = [this](GameBuild::Options& o) { o.executable = temp / "bin/Game.exe"; o.engineRoot = root; };
        hooks.built = [this](const std::string& folder) { built = folder; };
        hooks.start = [this](const std::string& path) { started = path; };
        hooks.log = [this](const std::string& line, bool warning) { if (warning) warnings.push_back(line); };
        hooks.notify = [this](const std::string& text) { noticed = text; };
        window.SetHooks(std::move(hooks));
        window.SetProject(root.generic_string(), "");
    }
    ~Bench() { ImGui::DestroyContext(); std::error_code ec; fs::remove_all(temp, ec); }

    void Draw(int times = 2)
    {
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            window.Update();
            window.OnImGui();
            ImGui::Render();
            ServiceTextures();
        }
    }
    void Wait() { for (int i = 0; i < 400 && window.IsBuilding(); ++i) { Draw(1); std::this_thread::sleep_for(std::chrono::milliseconds(10)); } CHECK(!window.IsBuilding()); }
    void Settle() { for (int i = 0; i < 30; ++i) { Draw(1); std::this_thread::sleep_for(std::chrono::milliseconds(5)); } }
    void Look(const char* name) { if (!g_look.empty()) Picture(g_look + "/" + name + ".ppm"); }
};

static void TestSettingsAreTheProjects()
{
    Bench b;
    b.Draw();
    CHECK(!b.window.IsOpen());
    const std::string before = ReadFile(b.file);
    b.window.Show();
    b.Settle();
    b.Look("open");
    CHECK(b.window.IsOpen() && ReadFile(b.file) == before);                   // looking changes nothing
    CHECK(b.window.StartScene() == "assets/scenes/crypt.dxscene");             // none is chosen: the open one
    // changed on disk while it is open (a scene that was renamed)
    ProjectInfo info = b.window.Info();
    info.startScene = "assets/scenes/fort.dxscene";
    info.game.width = 1600;
    info.game.height = 900;
    CHECK(Project::Save(b.file, info).empty());
    fs::last_write_time(b.file, fs::last_write_time(b.file) + std::chrono::seconds(2));
    b.Settle();
    CHECK(b.window.StartScene() == "assets/scenes/fort.dxscene" && b.window.Info().game.width == 1600);
    b.Look("scenes");
}

static void TestBuild()
{
    Bench b;
    b.window.Show();
    b.Draw();
    CHECK(!b.window.Build() && b.window.Message().find("folder") != std::string::npos);
    b.window.Folder() = b.out.generic_string();
    b.canSave = false;
    CHECK(!b.window.Build() && b.window.Message().find("Save") != std::string::npos && !fs::exists(b.out));
    b.canSave = true;
    b.open.clear();
    CHECK(!b.window.Build() && b.window.Message().find("scene the game starts in") != std::string::npos);
    b.open = "assets/scenes/crypt.dxscene";
    const int saves = b.saves;
    b.refused = "The project's code was changed after its Game.exe was built.";              // said, also in the Console; nothing is saved or built
    CHECK(!b.window.Build() && b.window.Message() == b.refused && b.saves == saves && !fs::exists(b.out) && b.warnings.size() == 1 && b.warnings[0] == "build: " + b.refused);
    b.refused.clear();
    b.warnings.clear();

    ProjectInfo info = b.window.Info();
    info.game.layers.Add("Barrier");
    CHECK(Project::Save(b.file, info).empty());
    fs::last_write_time(b.file, fs::last_write_time(b.file) + std::chrono::seconds(2));
    b.Draw();
    CHECK(b.window.Build() && b.window.IsBuilding() && !b.window.Build());      // one at a time
    CHECK(BusyWork::Now().size() == 1 && BusyWork::Now()[0].label == "Building the game");
    b.Wait();
    CHECK(BusyWork::Now().empty() && b.window.Last().ok && b.built == b.out.generic_string() && b.noticed.find("Game built") == 0);
    CHECK(b.window.Last().scenes == 2 && fs::exists(b.out / "Ashen Isle.exe"));
    CHECK(b.warnings.size() == 3);                                            // the scene that is not there (its door, its name) and the arrival
    GameProject game;
    CHECK(GameProject::FromJson(ReadFile(b.out / "game.json"), game).ok && game.title == "Ashen Isle" && game.startScene == "assets/scenes/crypt.dxscene" && game.width == 1280 && game.layers == info.game.layers);
    b.Draw(3);
    b.Look("built");
    // again: nothing to do
    CHECK(b.window.Build());
    b.Wait();
    CHECK(b.window.Last().ok && b.window.Last().written == 0 && b.window.Message().find("Nothing had changed") != std::string::npos);
    // it cannot work: said, and the editor lives on
    b.window.Folder() = b.root.generic_string();
    CHECK(b.window.Build());
    b.Wait();
    CHECK(!b.window.Last().ok && b.window.Message().find("project itself") != std::string::npos && b.noticed.find("Build Game:") == 0);
}

static void TestStopAndQuit()
{
    Bench b;
    for (int i = 0; i < 300; ++i) WriteFile(b.root / "assets/shaders" / (std::to_string(i) + ".hlsl"), std::string(2000, 'x'));
    b.window.Folder() = b.out.generic_string();
    CHECK(b.window.Build());
    b.window.StopBuild();
    b.Wait();
    CHECK(b.window.Last().stopped || b.window.Last().ok);                     // (it may have been done just before)
    CHECK(b.window.Build());                                                  // and the window goes while it builds: no crash, nothing left running
}

int main(int argc, char** argv)
{
    for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--look") { g_look = argv[i + 1]; fs::create_directories(g_look); }
    struct { const char* name; void (*run)(); } tests[] = {
        { "the settings are the project's", TestSettingsAreTheProjects },
        { "building",                       TestBuild },
        { "stopping, and closing meanwhile", TestStopAndQuit },
    };
    for (const auto& t : tests) { std::printf("%s\n", t.name); t.run(); }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
