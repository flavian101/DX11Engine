// The editor's panels through real ImGui frames, without a window (EditorUiBench.h; ImGui's own assertions are the oracle): the Content Browser, importing, the fields that choose a file, scene files and prefabs.
#include "EditorUiBench.h"

// New / Open / Save / Save As and the "unsaved changes" question, with temp files, stand-in dialogs and the real asset bridge
// (generated meshes need no device). The modal is drawn in real ImGui frames; the answers are given directly.
struct FileEnv
{
    FileEnv()
    {
        dir = (std::filesystem::temp_directory_path() / "dx_scene_file_tests").generic_string();
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        SceneFileController::Hooks hooks;
        hooks.pickOpenPath = [this] { ++openDialogs; return openAnswer; };
        hooks.pickSavePath = [this](const std::string& suggested) { ++saveDialogs; lastSuggested = suggested; return saveAnswer; };
        hooks.makeBridge = [this]() -> std::unique_ptr<IAssetBridge>
        {
            return std::make_unique<EngineAssetBridge>(nullptr, models, importer, bridgeLog, dir);
        };
        hooks.log = [this](const std::string& line, bool warning) { lines.push_back((warning ? "! " : "  ") + line); };
        hooks.pathChanged = [this](const std::string& path) { paths.push_back(path); };
        hooks.quit = [this] { ++quits; };
        controller = std::make_unique<SceneFileController>(std::move(hooks));
    }
    ~FileEnv() { std::filesystem::remove_all(dir); }

    bool Logged(const char* part) const { for (const auto& l : lines) if (l.find(part) != std::string::npos) return true; return false; }

    std::string dir, openAnswer, saveAnswer, lastSuggested;
    int openDialogs = 0, saveDialogs = 0, quits = 0;
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog bridgeLog;
    std::vector<std::string> lines;
    std::vector<std::string> paths;              // what the controller reported as the scene's file, in order
    std::unique_ptr<SceneFileController> controller;
};

static void TestSceneFileController()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    SceneFileController& files = *env.controller;

    Scene scene;
    TestContext ctx;
    ctx.scene = &scene;
    Entity a = scene.CreateEntity("a");
    Entity b = scene.CreateEntity("b", a);
    { MeshRendererComponent r; r.mesh = Mesh::CreateCube(nullptr, 2.0f); r.materials = { MaterialFactory::CreateLitMaterial("paint") }; b.Add<MeshRendererComponent>(r); }
    a.Get<TransformComponent>().position = { 1, 2, 3 };
    ctx.selection.Set(b);
    const std::string path = env.dir + "/level.dxscene";

    // a scene that was never saved counts as modified
    CHECK(files.IsModified(ctx) && files.Path().empty() && !files.HasPending());

    // Save with no file yet asks where (the suggestion is a name), writes it, and the scene is no longer modified
    env.saveAnswer = path;
    CHECK(files.Save(ctx) && env.saveDialogs == 1 && env.lastSuggested == "scene.dxscene");
    CHECK(std::filesystem::is_regular_file(path) && files.Path() == path && !files.IsModified(ctx) && env.Logged("saved 2 entities"));

    // an edit makes it modified; Save now writes to the same file WITHOUT asking
    a.Get<TransformComponent>().position = { 4, 5, 6 };
    CHECK(files.IsModified(ctx));
    CHECK(files.Save(ctx) && env.saveDialogs == 1 && !files.IsModified(ctx));

    // Save As cancelled: nothing changes
    env.saveAnswer.clear();
    std::string before; SceneIO::ReadTextFile(path, before);
    CHECK(!files.SaveAs(ctx) && env.saveDialogs == 2 && files.Path() == path);
    std::string after; SceneIO::ReadTextFile(path, after);
    CHECK(before == after);
    // Save As to a new name (no extension typed): the extension is added, the path moves
    env.saveAnswer = env.dir + "/copy";
    CHECK(files.SaveAs(ctx) && files.Path() == env.dir + "/copy.dxscene" && env.lastSuggested == path && std::filesystem::is_regular_file(env.dir + "/copy.dxscene"));
    CHECK(files.Save(ctx));                                                                    // keeps writing to the new file
    env.saveAnswer = path;
    CHECK(files.SaveAs(ctx) && files.Path() == path);

    // ---- New, unmodified: immediate
    env.openDialogs = 0;
    files.New(ctx);
    CHECK(!files.HasPending() && scene.EntityCount() == 0 && !ctx.selection.Has() && files.Path().empty() && !files.IsModified(ctx));

    // ---- Open, unmodified: loads, selection cleared, world matrices current, not modified
    env.openAnswer = path;
    files.Open(ctx);
    CHECK(env.openDialogs == 1 && !files.HasPending() && scene.EntityCount() == 2 && files.Path() == path);
    CHECK(!ctx.selection.Has() && TransformSystem::IsCurrent(scene) && !files.IsModified(ctx) && env.Logged("opened"));
    Entity la = scene.FindByUuid(Uuid{}).IsValid() ? Entity() : Entity();
    scene.Registry().view<NameComponent>().each([&](entt::entity e, const NameComponent& n) { if (n.name == "a") la = scene.Wrap(e); });
    CHECK(la.IsValid() && la.Get<TransformComponent>().position.x == 4 && la.Get<TransformComponent>().world._41 == 4);
    auto kids = scene.GetChildren(la);
    CHECK(kids.size() == 1 && kids[0].Get<MeshRendererComponent>().mesh->GetSourceName() == "primitive/cube?size=2");

    // ---- Open, modified: asks; each answer
    la.Get<TransformComponent>().position = { 9, 9, 9 };
    files.Open(ctx);
    CHECK(files.HasPending() && env.openDialogs == 1);                                         // nothing happened yet
    Frame([&] { files.OnImGui(ctx); });
    CHECK(ImGui::IsPopupOpen("Unsaved changes", ImGuiPopupFlags_AnyPopupId) || files.HasPending());   // the modal is up
    files.AnswerPending(ctx, SceneFileController::Choice::Cancel);
    CHECK(!files.HasPending() && env.openDialogs == 1 && la.Get<TransformComponent>().position.x == 9);   // still the edited scene

    files.Open(ctx);
    env.openAnswer = path;
    ctx.selection.Set(la);                                                                     // something is selected: it is not in the loaded scene
    CHECK(ctx.selection.Has());
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);                           // discard the edit, load the file
    CHECK(!files.HasPending() && env.openDialogs == 2 && !files.IsModified(ctx) && !ctx.selection.Has());
    scene.Registry().view<NameComponent>().each([&](entt::entity e, const NameComponent& n) { if (n.name == "a") la = scene.Wrap(e); });
    CHECK(la.Get<TransformComponent>().position.x == 4);

    la.Get<TransformComponent>().position = { 7, 7, 7 };
    files.Open(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::Save);                               // saves to the current file, then opens it again
    CHECK(!files.HasPending() && env.openDialogs == 3);
    scene.Registry().view<NameComponent>().each([&](entt::entity e, const NameComponent& n) { if (n.name == "a") la = scene.Wrap(e); });
    CHECK(la.Get<TransformComponent>().position.x == 7);                                       // the edit was saved, not lost

    // Save chosen but the save dialog is cancelled (new scene has no path): the pending action is dropped, nothing is lost
    files.New(ctx);                                                                            // unmodified: immediate
    ctx.scene->CreateEntity("lonely");
    env.saveAnswer.clear();
    files.Open(ctx);
    CHECK(files.HasPending());
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(!files.HasPending() && scene.EntityCount() == 1 && env.openDialogs == 3);             // no dialog for Open, the scene is still there

    // New, modified: asks too
    files.New(ctx);
    CHECK(files.HasPending() && scene.EntityCount() == 1);
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(!files.HasPending() && scene.EntityCount() == 0);

    // ---- bad files change nothing
    ctx.scene->CreateEntity("keep");
    env.openAnswer = env.dir + "/corrupt.dxscene";
    SceneIO::WriteTextFile(env.openAnswer, "{ this is not a scene");
    files.Open(ctx);                                                                           // modified (never saved): asks
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.Logged("open failed"));
    env.openAnswer = env.dir + "/does_not_exist.dxscene";
    files.New(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);       // (modified: it asks first)
    ctx.scene->CreateEntity("keep");
    files.Open(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.Logged("is not a file"));
    env.openAnswer = env.dir + "/future.dxscene";
    SceneIO::WriteTextFile(env.openAnswer, "{\"format\":\"dxengine.scene\",\"version\":99,\"entities\":[]}");
    files.Open(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.Logged("update the engine"));

    // a cancelled Open dialog is not an error
    env.openAnswer.clear();
    const size_t logged = env.lines.size();
    files.Open(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.lines.size() == logged);

    // an answer with nothing pending does nothing
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1);

    // a failing save (the target is a directory) says so and keeps the state
    const std::string pathBefore = files.Path();
    std::filesystem::create_directories(env.dir + "/blocked.dxscene");
    env.saveAnswer = env.dir + "/blocked.dxscene";
    CHECK(!files.SaveAs(ctx) && env.Logged("save failed") && files.Path() == pathBefore && std::filesystem::is_directory(env.dir + "/blocked.dxscene"));
    CHECK(env.paths.empty() == false);

    // ---- the file the scene is tied to is reported (the editor remembers it as the starting scene): saves and opens report the
    //      path, New reports "", failures and cancels report nothing
    {
        FileEnv e2;
        Scene s2; EditorContext c2; c2.scene = &s2;
        s2.CreateEntity("one");
        const std::string saved = e2.dir + "/one.dxscene";
        e2.saveAnswer = saved;
        CHECK(e2.controller->Save(c2) && e2.paths == std::vector<std::string>{ saved });
        e2.saveAnswer.clear();
        CHECK(!e2.controller->SaveAs(c2) && e2.paths.size() == 1);                                // cancelled
        e2.controller->New(c2);
        CHECK(e2.paths.size() == 2 && e2.paths.back().empty());                                   // New: no file
        CHECK(!e2.controller->OpenFile(c2, e2.dir + "/missing.dxscene") && e2.paths.size() == 2 && e2.Logged("open failed"));

        // ---- OpenFile: no dialog, no question about unsaved changes (the start-up scene is built in code and has nothing to lose)
        s2.CreateEntity("unsaved");
        CHECK(e2.controller->IsModified(c2));
        e2.openDialogs = 0;
        CHECK(e2.controller->OpenFile(c2, saved));
        CHECK(e2.openDialogs == 0 && !e2.controller->HasPending() && s2.EntityCount() == 1 && e2.controller->Path() == saved);
        CHECK(!e2.controller->IsModified(c2) && e2.paths.size() == 3 && e2.paths.back() == saved && e2.Logged("opened"));
        CHECK(TransformSystem::IsCurrent(s2) && !c2.selection.Has());

        // a file that cannot be loaded leaves the scene and the path alone
        SceneIO::WriteTextFile(e2.dir + "/junk.dxscene", "not json at all");
        CHECK(!e2.controller->OpenFile(c2, e2.dir + "/junk.dxscene") && s2.EntityCount() == 1 && e2.controller->Path() == saved && e2.paths.size() == 3);
        CHECK(!e2.controller->OpenFile(c2, "") && e2.paths.size() == 3);

        EditorContext none;
        CHECK(!e2.controller->OpenFile(none, saved));                                             // no scene
    }
}

// OpenPath: a scene chosen elsewhere (the Content Browser) opens without the file dialog, with the same question about unsaved changes.
static void TestSceneFileOpenPath()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    SceneFileController& files = *env.controller;

    Scene scene;
    TestContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("saved");
    const std::string path = env.dir + "/level.dxscene";
    env.saveAnswer = path;
    CHECK(files.Save(ctx));

    // unmodified: it opens at once, and no dialog is shown
    files.New(ctx);
    CHECK(scene.EntityCount() == 0);
    files.OpenPath(ctx, path);
    CHECK(!files.HasPending() && scene.EntityCount() == 1 && files.Path() == path && env.openDialogs == 0);

    // modified: it asks first, and Cancel forgets the file (a later Open uses the dialog, not the forgotten path)
    scene.CreateEntity("extra");
    files.OpenPath(ctx, env.dir + "/forgotten.dxscene");
    CHECK(files.HasPending() && scene.EntityCount() == 2 && env.openDialogs == 0);
    files.AnswerPending(ctx, SceneFileController::Choice::Cancel);
    CHECK(!files.HasPending() && scene.EntityCount() == 2);
    env.openAnswer = path;
    files.Open(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(env.openDialogs == 1 && scene.EntityCount() == 1 && !env.Logged("forgotten"));

    // modified, "don't save": the requested file opens, still without a dialog
    scene.CreateEntity("extra");
    files.OpenPath(ctx, path);
    CHECK(files.HasPending());
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(!files.HasPending() && scene.EntityCount() == 1 && env.openDialogs == 1);

    // nothing to open, no scene: nothing happens
    files.OpenPath(ctx, "");
    EditorContext none;
    files.OpenPath(none, path);
    CHECK(!files.HasPending() && scene.EntityCount() == 1);
}

// Closing the editor (Escape, the window's X, File > Exit) asks about unsaved changes like New and Open do: it used to close at once.
static void TestSceneFileQuit()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    SceneFileController& files = *env.controller;

    Scene scene;
    TestContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("saved");
    env.saveAnswer = env.dir + "/level.dxscene";
    CHECK(files.Save(ctx));

    files.Quit(ctx);                                          // nothing unsaved: it closes at once
    CHECK(env.quits == 1 && !files.HasPending());

    scene.CreateEntity("extra");                              // unsaved: it asks, and Cancel stays
    files.Quit(ctx);
    CHECK(env.quits == 1 && files.HasPending());
    files.AnswerPending(ctx, SceneFileController::Choice::Cancel);
    CHECK(env.quits == 1 && !files.HasPending() && scene.EntityCount() == 2);

    files.Quit(ctx);                                          // Don't Save: closes, the file is as it was
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(env.quits == 2 && scene.EntityCount() == 2);

    files.Quit(ctx);                                          // Save: saves, then closes
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(env.quits == 3 && !files.IsModified(ctx));

    env.saveAnswer.clear();                                   // a never-saved scene whose Save As is cancelled: stays open
    files.New(ctx);
    scene.CreateEntity("new");
    files.Quit(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(env.quits == 3 && !files.HasPending());
}

// Save As without the system dialog: the editor asks for the name itself (SceneBrowser), later. Whatever was waiting for the save (New,
// Open, Quit) goes on once it is saved, and nothing happens when the question is cancelled.
static void TestSceneFileAsksForTheNameInTheEditor()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    std::function<void(const std::string&)> answer;      // the dialog's answer, given by the test when it likes
    int asked = 0;
    std::string suggested = "?";
    {
        SceneFileController::Hooks hooks;
        hooks.pickOpenPath = [&env] { ++env.openDialogs; return env.openAnswer; };
        hooks.askSavePath = [&](const std::string& current, std::function<void(const std::string&)> done) { ++asked; suggested = current; answer = std::move(done); };
        hooks.makeBridge = [&env]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, env.models, env.importer, env.bridgeLog, env.dir); };
        hooks.log = [&env](const std::string& line, bool warning) { env.lines.push_back((warning ? "! " : "  ") + line); };
        hooks.quit = [&env] { ++env.quits; };
        env.controller = std::make_unique<SceneFileController>(std::move(hooks));
    }
    SceneFileController& files = *env.controller;
    Scene scene;
    TestContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("a");

    // Save with no file: asks, saves nothing yet
    CHECK(!files.Save(ctx) && asked == 1 && suggested.empty() && files.IsAskingForName() && files.Path().empty());
    CHECK(!files.SaveAs(ctx) && asked == 1);                                 // one question at a time
    answer(env.dir + "/assets/scenes/First");                                // the extension is added
    CHECK(!files.IsAskingForName() && files.Path() == env.dir + "/assets/scenes/First.dxscene" && std::filesystem::is_regular_file(files.Path()));

    // cancelled: nothing changes
    CHECK(!files.SaveAs(ctx) && asked == 2 && suggested == env.dir + "/assets/scenes/First.dxscene");
    answer(std::string());
    CHECK(!files.IsAskingForName() && files.Path() == env.dir + "/assets/scenes/First.dxscene");

    // a new scene, edited, then Quit -> Save: the name is asked, and the editor closes only once it is saved
    files.New(ctx);
    scene.CreateEntity("b");
    files.Quit(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(asked == 3 && files.IsAskingForName() && env.quits == 0 && !files.HasPending());
    answer(env.dir + "/assets/scenes/Second.dxscene");
    CHECK(env.quits == 1 && files.Path() == env.dir + "/assets/scenes/Second.dxscene" && !files.IsModified(ctx));

    // Open a chosen file -> Save -> cancelled name: still the edited scene, and the chosen file is forgotten
    files.New(ctx);
    scene.CreateEntity("c");
    files.OpenPath(ctx, env.dir + "/assets/scenes/First.dxscene");
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(asked == 4 && files.IsAskingForName());
    answer(std::string());
    CHECK(scene.EntityCount() == 1 && files.Path().empty() && env.openDialogs == 0);
    // ... and again, named this time: saved, then the chosen file opens
    files.OpenPath(ctx, env.dir + "/assets/scenes/First.dxscene");
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    answer(env.dir + "/assets/scenes/Third.dxscene");
    CHECK(std::filesystem::is_regular_file(env.dir + "/assets/scenes/Third.dxscene") && files.Path() == env.dir + "/assets/scenes/First.dxscene" && env.openDialogs == 0);

    // the open scene's file renamed by the scene browser: Save writes the new name
    std::filesystem::rename(env.dir + "/assets/scenes/First.dxscene", env.dir + "/assets/scenes/Renamed.dxscene");
    RenamedFiles renamed(env.dir), another(env.dir);
    renamed.Add("assets/scenes/First.dxscene", "assets/scenes/Renamed.dxscene");
    another.Add("assets/scenes/Other.dxscene", "x.dxscene");
    files.Renamed(renamed);
    CHECK(files.Path() == env.dir + "/assets/scenes/Renamed.dxscene");
    files.Renamed(another);                                                                      // not this scene: nothing
    CHECK(files.Path() == env.dir + "/assets/scenes/Renamed.dxscene");
}

// The Save Scene and Open Scene dialogs and the Scenes window, in real ImGui frames: a name typed into the dialog is saved inside the
// project's assets/scenes; a scene chosen in Open is opened through the hook.
static void TestSceneBrowserDialogs()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "dx_scene_browser_tests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets" / "scenes");
    std::filesystem::create_directories(root / "assets" / "levels");
    { std::ofstream(root / "assets" / "levels" / "Forest.dxscene") << "{}"; }
    { std::ofstream(root / "Old.dxscene") << "{}"; }

    SceneBrowser browser;
    std::string opened, current;
    SceneBrowser::Hooks hooks;
    hooks.currentPath = [&] { return current; };
    hooks.open = [&](const std::string& path) { opened = path; };
    browser.SetHooks(hooks);
    browser.SetRoot(root.generic_string());

    // Save: suggests a free "Untitled" in assets/scenes; Cancel answers ""
    std::string saved = "?";
    browser.AskSave(std::string(), [&](const std::string& path) { saved = path; });
    CHECK(browser.IsDialogOpen());
    Frame([&] { browser.DrawDialogs(); });
    Frame([&] { browser.DrawDialogs(); });
    CHECK(ImGui::IsPopupOpen("Save Scene", ImGuiPopupFlags_AnyPopupId) && saved == "?");
    // Enter in the name field saves (the field has the keyboard when the dialog appears)
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); browser.DrawDialogs(); });
    CHECK(!browser.IsDialogOpen());
    CHECK(ProjectScenes::SamePath(saved, (root / "assets" / "scenes" / "Untitled.dxscene").generic_string()));
    CHECK(std::filesystem::is_directory(root / "assets" / "scenes"));

    // the Scenes window lists both scenes; Open Scene + Enter opens the first match of what was typed
    bool open = true;
    Frame([&] { browser.OnImGui(&open); browser.DrawDialogs(); });
    browser.ShowOpenDialog();
    Frame([&] { browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddInputCharactersUTF8("fore"); browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); browser.DrawDialogs(); });
    CHECK(ProjectScenes::SamePath(opened, (root / "assets" / "levels" / "Forest.dxscene").generic_string()));
    CHECK(!browser.IsDialogOpen());

    std::filesystem::remove_all(root);
}

// An asset field: the list of the project's assets of its kind (from a stand-in source), drawn in real frames; what it accepts.
static void TestAssetPickerField()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Texture, "assets/textures/grass.png"));
    CHECK(!AssetPicker::Accepts(AssetPicker::Kind::Texture, "assets/models/tree.fbx"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Model, "assets/models/tree.fbx"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Heightmap, "maps/island.r16") && !AssetPicker::Accepts(AssetPicker::Kind::Heightmap, "a.jpg"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Foliage, "assets/foliage/Pine.dxfoliage"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Environment, "assets/skies/day.hdr"));

    struct Source : IAssetSource
    {
        std::vector<Assets::AssetEntry> entries;
        std::string revealed;
        const std::vector<Assets::AssetEntry>& Entries() override { return entries; }
        std::string FullPath(const Assets::AssetEntry& e) const override { return "assets/" + e.path; }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry&) override { return {}; }
        std::string CopyIntoProject(const std::string&, const std::string&) override { return {}; }
        void Reveal(const std::string& path) override { revealed = path; }
    } source;
    for (const char* name : { "textures/grass.png", "textures/rock.jpg", "models/tree.fbx" })
    {
        Assets::AssetEntry e;
        e.path = name;
        e.name = std::filesystem::path(name).filename().string();
        e.folder = std::filesystem::path(name).parent_path().generic_string();
        e.kind = Assets::ClassifyFile(e.name);
        source.entries.push_back(e);
    }
    AssetPicker::SetSource(&source);
    std::string path = "assets/textures/grass.png";
    bool changed = false;
    for (int i = 0; i < 3; ++i)
        Frame([&]
        {
            ImGui::Begin("picker");
            if (PropertyGrid::Begin("grid"))
            {
                AssetPicker::Options o;
                changed |= AssetPicker::Row("Colour", path, o);
                PropertyGrid::End();
            }
            ImGui::End();
        });
    CHECK(!changed && path == "assets/textures/grass.png");
    AssetPicker::SetSource(nullptr);
}

// A file that opens with problems (here: a value that makes no sense) must not be overwritten by the first save without a trace: the original
// is kept as .bak, once. A file that opened cleanly makes no backup, nor does one that only names a missing file: the scene still has that.
static void TestSceneFileKeepsTheOriginalOfAFileThatOpenedWithProblems()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;                                        // its importer has no loader: every model import fails, like a missing file
    SceneFileController& files = *env.controller;

    Scene scene;
    TestContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("clean");
    const std::string clean = env.dir + "/clean.dxscene";
    env.saveAnswer = clean;
    CHECK(files.Save(ctx));
    CHECK(files.OpenFile(ctx, clean));
    CHECK(files.Save(ctx) && !std::filesystem::exists(clean + ".bak"));          // opened without problems: no backup

    const std::string broken = env.dir + "/broken.dxscene";
    const std::string text =
        "{ \"format\": \"dxengine.scene\", \"version\": 1, \"entities\": [ { \"id\": \"0000000000000001\", \"name\": \"horse\", "
        "\"meshRenderer\": { \"mesh\": \"model/models/horse.fbx#mesh/0\", \"materials\": [] } } ] }";
    CHECK(SceneIO::WriteTextFile(broken, text).ok);

    CHECK(files.OpenFile(ctx, broken) && scene.EntityCount() == 1 && env.Logged("could not be loaded"));
    CHECK(!scene.Wrap(scene.Registry().view<NameComponent>().begin()[0]).Has<MeshRendererComponent>());     // not loaded ...
    CHECK(files.Save(ctx) && !std::filesystem::exists(broken + ".bak") && !env.Logged("the original is kept as"));
    std::string back;
    CHECK(SceneIO::ReadTextFile(broken, back).ok && back.find("model/models/horse.fbx#mesh/0") != std::string::npos);      // ... still named in what is written

    const std::string odd = "{ \"format\": \"dxengine.scene\", \"version\": 1, \"entities\": [ { \"id\": \"0000000000000001\", \"name\": \"eye\", \"camera\": { \"fov\": \"wide\" } } ] }";
    CHECK(SceneIO::WriteTextFile(broken, odd).ok && files.OpenFile(ctx, broken));
    CHECK(files.Save(ctx));
    CHECK(SceneIO::ReadTextFile(broken + ".bak", back).ok && back == odd);        // the original
    CHECK(env.Logged("the original is kept as"));

    CHECK(files.Save(ctx) && !std::filesystem::exists(broken + ".bak2"));         // once per opening, not on every save
}

// ------------------------------------------------------------ the Assets panel: files, a held import, the library, the log
static std::shared_ptr<ModelAsset> TestModelAsset()
{
    auto asset = std::make_shared<ModelAsset>();
    DirectX::XMFLOAT4X4 identity; DirectX::XMStoreFloat4x4(&identity, DirectX::XMMatrixIdentity());
    asset->AddNode("RootNode", -1, identity);
    asset->AttachMesh(0, asset->AddMesh("body", MakeCube()));
    asset->warnings = { "a texture is missing" };
    return asset;
}

// Models that are read in the background (the editor's way): the frames go on, and what arrives goes where it was asked for, when nothing is in
// the way, and only if it is still wanted. The readers wait until the test lets them go.
static void TestModelsInTheBackground()
{
    UiEnv env;
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_models_in_background_test";
    fs::remove_all(root);
    fs::create_directories(root);
    for (const char* f : { "tree.fbx", "hull.glb", "rock.glb", "broken.obj" }) std::ofstream(root / f) << "x";
    const auto file = [&](const char* name) { return (root / name).generic_string(); };

    Scene scene; TestContext ctx; Populate(scene, ctx);
    ctx.camera = std::make_shared<EditorCamera>();
    const auto look = [&](float x) { ctx.camera->GetCamera()->SetPosition({ x, 0, 0 }); };
    std::mutex mutex; std::set<std::string> held; std::atomic<int> loads{ 0 }; std::atomic<bool> mended{ false };
    const auto hold = [&](const char* name) { std::lock_guard<std::mutex> lock(mutex); held.insert(name); };
    const auto release = [&](const char* name) { std::lock_guard<std::mutex> lock(mutex); held.erase(name); };
    const auto reader = [&](const std::string& path, bool, std::string& error) -> std::shared_ptr<ModelAsset>
    {
        ++loads;
        const std::string name = fs::path(path).filename().string();
        for (;;)
        {
            { std::lock_guard<std::mutex> lock(mutex); if (!held.count(name)) break; }
            if (LoadProgress::Stopping()) return nullptr;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (name == "broken.obj" && !mended) { error = "not a model"; return nullptr; }
        return TestModelAsset();
    };
    AssetsPanel panel;
    panel.SetAssetsFolder(root.string());
    panel.Imports().Importer().SetLoadFunction(reader);
    panel.Imports().Importer().LoadInBackground({ reader, reader });
    bool open = true;
    auto frame = [&] { ctx.editsPending = false; Frame([&] { panel.Update(ctx); panel.OnImGui(ctx, &open); }); };      // (every frame's edits are recorded)
    const auto until = [&](const std::function<bool()>& done)
    {
        for (int i = 0; i < 5000; ++i) { if (done()) return true; frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        return false;
    };
    const auto named = [&](const char* name) { std::vector<Entity> found; for (Entity e : SceneEditing::AllEntities(scene)) if (e.Get<NameComponent>().name == name) found.push_back(e); return found; };
    const size_t start = scene.EntityCount();
    ctx.selection.Clear();

    // ---- the frames go on while it is read; it goes where the camera looked when it was asked for
    hold("tree.fbx");
    look(100.0f);
    const DirectX::XMFLOAT3 at = ctx.SpawnPoint();
    panel.Imports().RequestImport(file("tree.fbx"), true);
    frame();
    CHECK(until([&] { return loads == 1; }));
    look(-500.0f);
    for (int i = 0; i < 20; ++i) frame();
    CHECK(panel.Imports().IsBusy() && panel.Imports().IsPending(file("tree.fbx")) && !panel.Imports().IsPending(file("hull.glb")) && panel.Imports().WaitingForScene() == 1 && scene.EntityCount() == start);
    // another one that is ready sooner does not wait for it
    panel.Imports().RequestImport(file("hull.glb"), true);
    CHECK(until([&] { return named("hull").size() == 1; }));
    CHECK(named("tree").empty() && ctx.selection.Has() && ctx.selection.Get() == named("hull")[0]);
    release("tree.fbx");
    CHECK(until([&] { return !panel.Imports().IsBusy(); }));
    CHECK(named("tree").size() == 1 && loads == 2 && ctx.models.Count() == 2);
    if (named("tree").size() == 1)
    {
        const DirectX::XMFLOAT3 p = named("tree")[0].Get<TransformComponent>().position;
        CHECK(p.x == at.x && p.y == at.y && p.z == at.z);
        CHECK(ctx.selection.Get() == named("tree")[0]);          // only the other arrival came between: it is selected
    }

    // ---- one that is there already is placed in the next frame; two at once in two frames (two undo steps)
    panel.Imports().RequestImport(file("tree.fbx"), true);
    panel.Imports().RequestImport(file("hull.glb"), true);
    frame();
    CHECK(named("tree").size() + named("hull").size() == 3);
    frame();
    CHECK(named("tree").size() == 2 && named("hull").size() == 2 && !panel.Imports().IsBusy() && loads == 2);

    // ---- nothing changes the scene in the middle of a drag
    ctx.handsFull = true;
    panel.Imports().RequestImport(file("tree.fbx"), true);
    panel.Imports().RequestImport(file("rock.glb"), true);
    CHECK(until([&] { return loads == 3; }));
    for (int i = 0; i < 30; ++i) frame();
    CHECK(named("tree").size() == 2 && ctx.models.Count() == 2);
    ctx.handsFull = false;
    CHECK(until([&] { return !panel.Imports().IsBusy(); }));
    CHECK(named("tree").size() == 3 && named("rock").size() == 1);

    // ---- whoever has gone on keeps what is selected; so does a mode that works on it
    const Entity mine = named("Sun")[0];
    const auto arriveAfter = [&](const std::function<void()>& meanwhile)
    {
        ctx.models.Remove(file("rock.glb"));
        ctx.notice.clear();
        ctx.selection.Set(mine);
        hold("rock.glb");
        panel.Imports().RequestImport(file("rock.glb"), true);
        frame();
        meanwhile();
        release("rock.glb");
        CHECK(until([&] { return !panel.Imports().IsBusy(); }));
    };
    arriveAfter([] {});
    CHECK(ctx.selection.Has() && ctx.selection.Get().Get<NameComponent>().name == "rock" && ctx.notice.empty());
    arriveAfter([&] { ctx.selection.Set(named("Cube")[0]); });
    CHECK(ctx.selection.Get() == named("Cube")[0] && ctx.notice == "Added rock to the scene");
    arriveAfter([&] { ++ctx.sceneState; });                      // (it was moved, say)
    CHECK(ctx.selection.Get() == mine);
    arriveAfter([&] { ctx.hand.Choose(ctx, mine, ScatterThing{ {}, 1, 7, 0 }); });      // one scattered thing of what was selected already
    CHECK(ctx.selection.Get() == mine && ctx.hand.Thing());
    ctx.hand.Clear();
    arriveAfter([&] { ctx.Modes().Enter(ctx, EditorModeId::Landscape); });
    CHECK(ctx.selection.Get() == mine);
    ctx.Modes().Enter(ctx, EditorModeId::Select);
    CHECK(named("rock").size() == 6);

    // ---- an impatient second click is not a second tree in the same place; from elsewhere it is one
    ctx.models.Remove(file("rock.glb"));
    hold("rock.glb");
    panel.Imports().RequestImport(file("rock.glb"), true);
    panel.Imports().RequestImport(file("rock.glb"), true);
    frame();
    CHECK(panel.Imports().WaitingForScene() == 1 && ctx.notice == "rock is still loading");
    look(40.0f);
    panel.Imports().RequestImport(file("rock.glb"), true);
    frame();
    CHECK(panel.Imports().WaitingForScene() == 2);

    // ---- Ctrl+Z takes back what was asked for last, unless something was done since
    ctx.editsPending = true;                                     // (something was: that is what is undone)
    CHECK(panel.Imports().CancelNewest(ctx).empty());
    ctx.editsPending = false;
    CHECK(panel.Imports().CancelNewest(ctx) == "rock" && panel.Imports().WaitingForScene() == 1);
    ++ctx.sceneState;
    CHECK(panel.Imports().CancelNewest(ctx).empty() && panel.Imports().WaitingForScene() == 1);
    // that was undone: what is still to come does not end the redo, however long it takes
    --ctx.sceneState;
    ctx.canRedo = true;
    panel.Imports().HoldPlacements();
    ctx.notice.clear();
    release("rock.glb");
    CHECK(until([&] { return !ctx.notice.empty(); }) && ctx.notice.find("rock is loaded") == 0);
    for (int i = 0; i < 20; ++i) frame();
    CHECK(named("rock").size() == 6 && panel.Imports().WaitingForScene() == 1);
    // something asked for now is an edit like any other, and does
    panel.Imports().RequestImport(file("tree.fbx"), true);
    frame();
    CHECK(named("tree").size() == 4 && named("rock").size() == 6);
    ctx.canRedo = false;
    frame();
    CHECK(named("rock").size() == 7 && !panel.Imports().IsBusy());
    // and it can still be taken back, being in the state it was asked for in
    panel.Imports().RequestImport(file("tree.fbx"), true);
    ctx.canRedo = true;
    panel.Imports().HoldPlacements();
    frame();
    CHECK(named("tree").size() == 4 && panel.Imports().IsBusy());
    CHECK(panel.Imports().CancelNewest(ctx) == "tree" && !panel.Imports().IsBusy());
    ctx.canRedo = false;
    // one that is not wanted any more by whoever asked: gone, and nothing to undo
    bool wanted = true, called = false;
    panel.Imports().WhenLoaded(file("tree.fbx"), [&](EditorContext&, const std::shared_ptr<ModelAsset>&, bool) { called = true; }, [&] { return wanted; });
    wanted = false;
    CHECK(panel.Imports().CancelNewest(ctx).empty() && !panel.Imports().IsBusy());
    frame();
    CHECK(!called);

    // ---- another scene: imported, not added
    ctx.models.Remove(file("rock.glb"));
    hold("rock.glb");
    int told = 0; bool failed = true, had = true;
    const auto ready = [&](EditorContext&, const std::shared_ptr<ModelAsset>& asset, bool f) { ++told; failed = f; had = asset != nullptr; };
    panel.Imports().RequestImport(file("rock.glb"), true);
    panel.Imports().WhenLoaded(file("rock.glb"), ready);
    frame();
    panel.Imports().SceneReplaced(ctx);
    CHECK(told == 1 && !failed && !had && panel.Imports().WaitingForScene() == 0);
    release("rock.glb");
    CHECK(until([&] { return !panel.Imports().IsBusy() && ctx.models.Contains(file("rock.glb")); }) && named("rock").size() == 7 && told == 1);

    // one that failed and waits to be told (after an undo) when the scene goes; and one whose file is mended meanwhile
    ctx.canRedo = true;
    int heard = 0; bool heardFailed = false;
    const auto listen = [&](EditorContext&, const std::shared_ptr<ModelAsset>&, bool f) { ++heard; heardFailed = f; };
    panel.Imports().WhenLoaded(file("broken.obj"), listen);
    panel.Imports().HoldPlacements();
    CHECK(until([&] { return panel.Log().Count(Assets::LogSeverity::Error) == 1; }));
    frame();
    CHECK(heard == 0 && panel.Imports().WaitingForScene() == 1);
    panel.Imports().SceneReplaced(ctx);
    CHECK(heard == 1 && !heardFailed && !panel.Imports().IsBusy());
    frame();
    panel.Imports().WhenLoaded(file("broken.obj"), listen);
    panel.Imports().HoldPlacements();
    CHECK(until([&] { return panel.Log().Count(Assets::LogSeverity::Error) == 2; }));
    mended = true;
    panel.Imports().RequestImport(file("broken.obj"), false);
    CHECK(until([&] { return ctx.models.Contains(file("broken.obj")); }));
    ctx.canRedo = false;
    CHECK(until([&] { return !panel.Imports().IsBusy(); }) && heard == 2 && !heardFailed);
    mended = false;
    ctx.models.Remove(file("broken.obj"));

    // ---- somebody who only wants the model; and one that cannot be read, which is said where it is seen
    panel.Imports().WhenLoaded(file("rock.glb"), ready);
    CHECK(until([&] { return told == 2; }) && had && !failed);
    ctx.notice.clear();
    panel.Imports().WhenLoaded(file("broken.obj"), ready);
    panel.Imports().RequestImport(file("broken.obj"), true);
    CHECK(until([&] { return !panel.Imports().IsBusy(); }));
    CHECK(told == 3 && failed && !had && ctx.notice.find("not a model") != std::string::npos && panel.Log().Count(Assets::LogSeverity::Error) == 3);

    // ---- needed at once while it is being read (a scene is opened): there it is, and the request still does its part
    ctx.models.Remove(file("hull.glb"));
    const size_t hulls = named("hull").size();
    panel.Imports().RequestImport(file("hull.glb"), true);
    frame();
    Assets::ImportLog& log = panel.MutableLog();
    CHECK(panel.Imports().Importer().Import(ctx.models, log, file("hull.glb")).model);
    CHECK(until([&] { return !panel.Imports().IsBusy(); }) && named("hull").size() == hulls + 1);

    // ---- a reimport: the copies in the scene move to the new model
    const std::shared_ptr<ModelAsset> old = ctx.models.Find(file("hull.glb"))->asset;
    panel.Imports().RequestImport(file("hull.glb"), false, true);
    CHECK(until([&] { return !panel.Imports().IsBusy(); }));
    const std::shared_ptr<ModelAsset> now = ctx.models.Find(file("hull.glb"))->asset;
    const auto drawnWith = [&](const std::shared_ptr<ModelAsset>& a) { size_t n = 0; for (Entity e : named("hull")) n += e.Get<MeshRendererComponent>().mesh == a->meshes[0].mesh; return n; };
    CHECK(now != old && drawnWith(now) == 1 && drawnWith(old) == 0);

    // ---- previews: drawn one at a time, and not kept
    ctx.models.Clear();
    panel.GeneratePreviews();
    CHECK(panel.PreviewsPending() == 4);
    CHECK(until([&] { return panel.PreviewsPending() == 0; }) && ctx.models.Count() == 0);

    // ---- the panel goes while something is being read
    hold("tree.fbx");
    panel.Imports().RequestImport(file("tree.fbx"), true);
    frame();
    panel.Imports().Importer().LoadInBackground({});
    CHECK(!panel.Imports().Importer().LoadsInBackground());
    release("tree.fbx");
    fs::remove_all(root);
}

static void TestAssetsPanel()
{
    UiEnv env;

    // a folder with models in it, and a file that is not one
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_assets_panel_test";
    fs::remove_all(root);
    fs::create_directories(root / "ship");
    for (const char* f : { "tree.fbx", "ship/hull.glb", "ship/broken.obj", "ship/notes.txt" }) std::ofstream(root / f) << "x";

    Scene scene; TestContext ctx; Populate(scene, ctx);
    AssetsPanel panel;
    panel.SetAssetsFolder(root.string());
    int loads = 0;
    panel.Imports().Importer().SetLoadFunction([&](const std::string& path, bool, std::string& error) -> std::shared_ptr<ModelAsset>
    {
        ++loads;
        if (path.find("broken") != std::string::npos) { error = "not a model"; return nullptr; }
        return TestModelAsset();
    });
    bool open = true;
    auto frame = [&] { Frame([&] { panel.Update(ctx); panel.OnImGui(ctx, &open); }); };

    // the panel lists the three model files (the .txt is not one) and draws without anything imported
    for (int i = 0; i < 3; ++i) frame();
    CHECK(ctx.models.Count() == 0 && !panel.Imports().IsBusy());

    // without a background, a request is held for one frame, then the import runs (TestModelsInTheBackground: with one)
    const size_t entitiesBefore = scene.EntityCount();
    panel.Imports().RequestImport((root / "tree.fbx").string(), true);
    CHECK(panel.Imports().IsBusy() && loads == 0);
    frame();                                                               // frame 1: the click is seen, no work yet
    CHECK(panel.Imports().IsBusy() && loads == 0 && ctx.models.Count() == 0);
    frame();                                                               // frame 2: the work
    CHECK(!panel.Imports().IsBusy() && loads == 1 && ctx.models.Count() == 1);

    // it went into the scene, named like the file, selected, with the library counting the instance
    CHECK(scene.EntityCount() == entitiesBefore + 1);                      // a one-node model: one entity
    CHECK(ctx.selection.Has() && ctx.selection.Get().Get<NameComponent>().name == "tree");
    CHECK(ctx.selection.Get().Has<MeshRendererComponent>());
    CHECK(ctx.revealSelection);
    CHECK(ctx.models.All()[0].instances == 1);
    CHECK(panel.Log().Count(Assets::LogSeverity::Info) >= 2 && panel.Log().Count(Assets::LogSeverity::Warning) == 1);   // import, add; the warning

    // the same model again: no second read, one more instance
    panel.Imports().RequestImport((root / "tree.fbx").string(), true);
    frame(); frame();
    CHECK(loads == 1 && ctx.models.All()[0].instances == 2 && scene.EntityCount() == entitiesBefore + 2);

    // import only: nothing is added to the scene
    panel.Imports().RequestImport((root / "ship/hull.glb").string(), false);
    frame(); frame();
    CHECK(loads == 2 && ctx.models.Count() == 2 && scene.EntityCount() == entitiesBefore + 2);

    // two at once: one after the other
    ctx.models.Remove((root / "ship/hull.glb").string());
    ctx.models.Remove((root / "tree.fbx").string());
    panel.Imports().RequestImport((root / "tree.fbx").string(), false);
    panel.Imports().RequestImport((root / "ship/hull.glb").string(), false);
    frame(); frame();
    CHECK(loads == 3 && panel.Imports().IsBusy());
    frame(); frame();
    CHECK(loads == 4 && !panel.Imports().IsBusy() && ctx.models.Count() == 2);
    ctx.models.NoteInstance((root / "tree.fbx").string());
    ctx.models.NoteInstance((root / "tree.fbx").string());
    loads = 2;

    // a reimport reads again and keeps one entry
    panel.Imports().RequestImport((root / "ship/hull.glb").string(), false, true);
    frame(); frame();
    CHECK(loads == 3 && ctx.models.Count() == 2);

    // a file that fails: an error line, nothing added
    const size_t errors = panel.Log().Count(Assets::LogSeverity::Error);
    panel.Imports().RequestImport((root / "ship/broken.obj").string(), true);
    frame(); frame();
    CHECK(ctx.models.Count() == 2 && panel.Log().Count(Assets::LogSeverity::Error) == errors + 1 && scene.EntityCount() == entitiesBefore + 2);

    // the "Import file..." picker: a chosen file is imported, a cancelled dialog does nothing
    std::string chosen;
    panel.Imports().SetFilePicker([&] { return std::vector<std::string>{ chosen }; });
    panel.Imports().PickAndImport();
    CHECK(!panel.Imports().IsBusy());
    chosen = (root / "tree.fbx").string();
    panel.Imports().PickAndImport();
    CHECK(panel.Imports().IsBusy());
    frame(); frame();
    CHECK(ctx.models.All()[0].instances == 3);

    // a file from outside is copied into the project, into the folder that is shown, and the copy is imported
    const fs::path outside = fs::temp_directory_path() / "dx_assets_panel_outside";
    fs::remove_all(outside); fs::create_directories(outside);
    std::ofstream(outside / "crate.obj") << "mtllib crate.mtl\n"; std::ofstream(outside / "crate.mtl") << "newmtl a\n"; std::ofstream(outside / "broken.obj") << "y"; std::ofstream(outside / "rock.png") << "z";
    const size_t entitiesThen = scene.EntityCount();
    chosen = (outside / "crate.obj").string();
    panel.OpenFolder("ship");
    panel.Imports().PickAndImport();
    frame(); frame();
    const std::string crate = (root / "ship/crate/crate.obj").string();
    CHECK(!panel.Imports().IsBusy() && fs::exists(crate) && fs::exists(root / "ship/crate/crate.mtl") && ctx.models.Contains(crate) && !ctx.models.Contains(chosen));
    CHECK(scene.EntityCount() == entitiesThen + 1 && panel.CurrentFolder() == "ship/crate" && panel.SelectedPath() == "ship/crate/crate.obj");
    // it has a folder of its own, which is shown: the next one goes beside it, not into it
    panel.Imports().PickAndImport(); frame(); frame();
    CHECK(!fs::exists(root / "ship/crate/crate") && !fs::exists(root / "ship/crate 2") && scene.EntityCount() == entitiesThen + 2);
    // from the top of the assets: the usual folder. The same file again: the same copy
    panel.OpenFolder("");
    panel.Imports().PickAndImport(); frame(); frame();
    panel.OpenFolder("");
    panel.Imports().PickAndImport(); frame(); frame();
    CHECK(fs::exists(root / "models/crate/crate.obj") && !fs::exists(root / "models/crate 2") && scene.EntityCount() == entitiesThen + 4);
    // one that is gone before it is copied
    chosen = (outside / "gone.obj").string();
    const size_t problems = panel.Log().Count(Assets::LogSeverity::Error);
    panel.Imports().PickAndImport(); frame(); frame();
    CHECK(!panel.Imports().IsBusy() && panel.Log().Count(Assets::LogSeverity::Error) == problems + 1 && scene.EntityCount() == entitiesThen + 4);
    // what the asset fields and the sky ask for; one that is in the project is where it is
    CHECK(fs::equivalent(panel.CopyIntoProject((outside / "rock.png").string(), "textures"), root / "textures/rock.png"));
    CHECK(fs::equivalent(panel.CopyIntoProject((root / "tree.fbx").string(), "models"), root / "tree.fbx") && !fs::exists(root / "models/tree.fbx"));
    CHECK(panel.CopyIntoProject((outside / "gone.png").string(), "textures").empty());
    // in the background: copied and read while the frames go on
    panel.Imports().Importer().LoadInBackground({ [](const std::string&, bool, std::string&) { return TestModelAsset(); } });
    fs::rename(outside / "crate.obj", outside / "chest.obj");
    chosen = (outside / "chest.obj").string();
    panel.OpenFolder("");
    panel.Imports().PickAndImport();
    CHECK(panel.Imports().IsBusy() && panel.Imports().IsPending(chosen));
    for (int i = 0; i < 3000 && panel.Imports().IsBusy(); ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(!panel.Imports().IsBusy() && ctx.models.Contains((root / "models/chest/chest.obj").string()) && scene.EntityCount() == entitiesThen + 5);
    // imported twice while it is read: one; and the browser stays where somebody went meanwhile
    fs::rename(outside / "chest.obj", outside / "box.obj");
    chosen = (outside / "box.obj").string();
    std::atomic<bool> go{ false };
    panel.Imports().Importer().LoadInBackground({ [&go](const std::string&, bool, std::string&) { while (!go) std::this_thread::sleep_for(std::chrono::milliseconds(1)); return TestModelAsset(); } });
    panel.OpenFolder("");
    panel.Imports().PickAndImport();
    for (int i = 0; i < 3000 && !panel.Imports().IsPending((root / "models/box/box.obj").string()); ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    panel.Imports().PickAndImport();
    panel.OpenFolder("ship");
    for (int i = 0; i < 300 && !fs::exists(root / "models/box/box.obj"); ++i) frame();
    for (int i = 0; i < 60; ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    go = true;
    for (int i = 0; i < 3000 && panel.Imports().IsBusy(); ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(!panel.Imports().IsBusy() && scene.EntityCount() == entitiesThen + 6 && panel.CurrentFolder() == "ship" && !fs::exists(root / "models/box/box"));
    panel.Imports().Importer().LoadInBackground({});
    fs::remove_all(outside);

    // everything draws with models imported, a filter, an empty result, and the window closed
    panel.Imports().RequestImport("", true);                                         // an empty path is not a request
    CHECK(!panel.Imports().IsBusy());
    for (int i = 0; i < 3; ++i) frame();
    panel.SetAssetsFolder((root / "does_not_exist").string());             // a missing folder: a hint, no crash
    for (int i = 0; i < 2; ++i) frame();
    panel.SetAssetsFolder(root.string());
    open = false;
    frame();
    open = true;

    // without a reader or without a scene nothing crashes
    AssetsPanel bare;
    EditorContext bareCtx; bareCtx.scene = &scene;                         // (an empty library: the file is not "already imported")
    bare.SetAssetsFolder(root.string());
    bare.Imports().RequestImport((root / "tree.fbx").string(), true);
    Frame([&] { bare.Update(bareCtx); bare.OnImGui(bareCtx, &open); });
    Frame([&] { bare.Update(bareCtx); bare.OnImGui(bareCtx, &open); });
    CHECK(bare.Log().Count(Assets::LogSeverity::Error) == 1 && bareCtx.models.Count() == 0);
    EditorContext noScene;
    AssetsPanel p2;
    p2.Imports().Importer().SetLoadFunction([](const std::string&, bool, std::string&) { return TestModelAsset(); });
    p2.SetAssetsFolder(root.string());
    p2.Imports().RequestImport((root / "tree.fbx").string(), true);
    Frame([&] { p2.Update(noScene); p2.OnImGui(noScene, &open); });
    Frame([&] { p2.Update(noScene); p2.OnImGui(noScene, &open); });
    CHECK(noScene.models.Count() == 1);                                    // imported, nothing to add it to

    // the inspector's Add component menu lists the imported meshes: drawn for an entity without a renderer
    InspectorPanel inspector;
    Entity bareEntity = scene.CreateEntity("needs a mesh");
    ctx.selection.Set(bareEntity);
    for (int i = 0; i < 3; ++i) Frame([&] { inspector.OnImGui(ctx, &open); });
    fs::remove_all(root);
}

// The Content Browser: every kind of asset, folders and the search, what a double click does, the preview batch, a model dropped on the
// viewport. (No GPU: thumbnails stay on their icons; the drawing paths are all walked in real ImGui frames.)
static void TestContentBrowser()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_content_browser_test";
    fs::remove_all(root);
    auto touch = [&](const char* file) { fs::create_directories((root / file).parent_path()); std::ofstream(root / file) << "x"; };
    for (const char* f : { "models/ship/hull.glb", "models/ship/hull.bin", "models/tree.fbx", "textures/grass.jpg", "textures/grass_normal.png",
                           "textures/dawn.hdr", "scenes/demo.dxscene", "shaders/lit.hlsl", "readme.txt" }) touch(f);
    for (const char* face : { "back", "bottom", "front", "left", "right", "top" })
        touch((std::string("textures/NightSky/night") + face + ".png").c_str());

    Scene scene; TestContext ctx; Populate(scene, ctx);
    AssetsPanel panel;
    panel.SetAssetsFolder(root.string());
    int loads = 0;
    panel.Imports().Importer().SetLoadFunction([&](const std::string&, bool, std::string&) -> std::shared_ptr<ModelAsset> { ++loads; return TestModelAsset(); });
    std::string openedScene;
    panel.SetSceneOpener([&](EditorContext&, const std::string& path) { openedScene = path; });
    bool open = true;
    auto frame = [&](int n = 1) { for (int i = 0; i < n; ++i) Frame([&] { panel.Update(ctx); panel.OnImGui(ctx, &open); }); };

    // the root: three folders (shaders only hold "other" files, readme.txt is one too), nothing loose
    frame(3);
    CHECK(panel.CurrentFolder().empty() && panel.VisibleFolderCount() == 3 && panel.VisibleAssetCount() == 0);

    // a folder: the cube-map folder is ONE skybox next to the pictures, not six textures
    panel.OpenFolder("textures");
    frame(2);
    CHECK(panel.CurrentFolder() == "textures" && panel.VisibleFolderCount() == 0 && panel.VisibleAssetCount() == 4);
    panel.OpenFolder("models");
    frame(2);
    CHECK(panel.VisibleFolderCount() == 1 && panel.VisibleAssetCount() == 1);                  // ship/, tree.fbx

    // the search looks at everything below the folder shown
    panel.OpenFolder("");
    panel.SetSearch("hull");
    frame(2);
    CHECK(panel.VisibleFolderCount() == 0 && panel.VisibleAssetCount() == 1);                  // hull.glb (hull.bin is not a content kind)
    panel.SetSearch("nothing called this");
    frame(2);
    CHECK(panel.VisibleAssetCount() == 0);
    panel.SetSearch("");

    // every kind has details and a tooltip's worth of drawing
    for (const char* path : { "models/tree.fbx", "textures/grass.jpg", "textures/dawn.hdr", "textures/NightSky", "scenes/demo.dxscene" })
    {
        panel.SelectPath(path);
        frame(2);
        CHECK(panel.SelectedPath() == path);
    }

    // a double click: a model is imported and put into the scene (one frame later, like any import), a scene is opened (through the editor's
    // opener), a cube-map sky without a device does nothing but say so, an unknown path is not an asset
    const size_t entities = scene.EntityCount();
    CHECK(panel.Activate(ctx, "models/tree.fbx") && panel.Imports().IsBusy());
    frame(2);
    CHECK(!panel.Imports().IsBusy() && loads == 1 && ctx.models.Count() == 1 && scene.EntityCount() == entities + 1);
    CHECK(panel.Activate(ctx, "scenes/demo.dxscene") && openedScene == panel.AssetsFolder() + "/scenes/demo.dxscene");
    const size_t errors = panel.Log().Count(Assets::LogSeverity::Error);
    CHECK(panel.Activate(ctx, "textures/NightSky") && scene.EntityCount() == entities + 1);
    CHECK(panel.Log().Count(Assets::LogSeverity::Error) == errors);
    CHECK(!panel.Activate(ctx, "models/does_not_exist.fbx"));

    // previews: models are imported one at a time to be drawn and are unloaded again (the renderer is not there: nothing to draw, nothing left over)
    ctx.models.Clear();
    panel.GeneratePreviews();
    CHECK(panel.PreviewsPending() == 2);
    for (int i = 0; i < 80 && panel.PreviewsPending() > 0; ++i) frame();
    frame(2);
    CHECK(panel.PreviewsPending() == 0 && !panel.Imports().IsBusy() && ctx.models.Count() == 0 && loads == 3);

    // a model dropped on the viewport is imported and added
    ctx.droppedAssets = { panel.AssetsFolder() + "/models/tree.fbx" };
    frame(3);
    CHECK(ctx.droppedAssets.empty() && ctx.models.Count() == 1);

    // the folder being shown disappears: the browser goes up to one that exists
    panel.OpenFolder("textures");
    frame(2);
    fs::remove_all(root / "textures");
    panel.Rescan();
    frame(2);
    CHECK(panel.CurrentFolder().empty());

    // a missing assets folder: a hint, no crash; and a closed window draws nothing
    panel.SetAssetsFolder((root / "missing").string());
    frame(3);
    CHECK(panel.VisibleAssetCount() == 0 && panel.VisibleFolderCount() == 0);
    open = false;
    frame(2);
    fs::remove_all(root);
}

// Prefabs from the panels: the menu asks for a name, the file is on the disk, a copy is placed, the Inspector's row updates and reverts, undo takes
// the file back.
static void TestPrefabTools()
{
    UiEnv env;
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_prefab_ui_test";
    fs::remove_all(root);
    fs::create_directories(root);
    const std::string folder = root.generic_string();
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const auto library = std::make_shared<PrefabLibrary>();
    Scene scene;
    TestContext ctx;
    ctx.scene = &scene;
    ctx.projectRoot = folder;
    ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge>
    {
        auto bridge = std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder);
        bridge->SharePrefabs(library);
        return bridge;
    };
    const auto text = [&](const std::string& file) { std::ifstream in(root / file, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
    const auto intensity = [&](Entity copy) { return scene.FirstChild(copy).Get<LightComponent>().intensity; };

    Entity lamp = scene.CreateEntity("Lamp / old"), bulb = scene.CreateEntity("Bulb", lamp);
    bulb.Add<LightComponent>().intensity = 2.0f;
    const Uuid lampId = scene.GetUuid(lamp);
    UndoHistory history;
    CHECK(history.Reset(scene, *ctx.makeBridge()).ok);

    // the menu item, the dialog, the button
    ctx.selection.Set(lamp);
    auto menu = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(300, 300));
        if (ImGui::Begin("Menu")) ctx.prefabs.DrawMenuItems(ctx, ctx.selection.All());
        ImGui::End();
        ctx.prefabs.DrawDialog(ctx);
    };
    for (int i = 0; i < 2; ++i) Frame(menu);
    CHECK(ClickItem(menu, "Menu", "Make prefab..."));
    for (int i = 0; i < 3; ++i) Frame(menu);
    CHECK(ClickItem(menu, "Make a prefab", "Make prefab") && ctx.prefabs.IsPending());
    const std::string file = "assets/prefabs/Lamp _ old.dxprefab";
    PrefabTools::Outcome done = ctx.prefabs.Apply(ctx, { bulb });
    CHECK(done.ok && done.newFile && done.kept.size() == 1 && done.kept[0] == bulb && !ctx.prefabs.IsPending());
    CHECK(fs::is_regular_file(root / file) && !fs::exists(root / (file + ".tmp")) && Prefabs::IsCopy(lamp) && ctx.selection.Is(lamp) && ctx.editsPending);
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);

    // from the Content Browser: a copy ahead of the camera, which is what is selected
    AssetsPanel panel;
    panel.SetAssetsFolder(folder + "/assets");
    bool open = true;
    auto browser = [&] { panel.Update(ctx); panel.OnImGui(ctx, &open); };
    for (int i = 0; i < 2; ++i) Frame(browser);
    panel.SelectPath("prefabs/Lamp _ old.dxprefab");
    for (int i = 0; i < 2; ++i) Frame(browser);
    CHECK(panel.Activate(ctx, "prefabs/Lamp _ old.dxprefab") && ctx.prefabs.IsPending());
    CHECK(ctx.prefabs.Apply(ctx, {}).ok && scene.EntityCount() == 4);
    Entity copy = ctx.selection.Get();
    const Uuid copyId = copy.IsValid() ? scene.GetUuid(copy) : Uuid();
    CHECK(copy.IsValid() && copy != lamp && Prefabs::IsCopy(copy) && intensity(copy) == 2.0f && Prefabs::Copies(scene, file).size() == 2);
    history.Record(scene, *ctx.makeBridge());

    // Ctrl+D of a copy is a copy, of a part of one is not
    Entity again = SceneEditing::Duplicate(scene, copy);
    CHECK(Prefabs::IsCopy(again) && Prefabs::Changes(scene, again, *ctx.makeBridge()).empty());
    Entity part = SceneEditing::Duplicate(scene, scene.FirstChild(copy));
    CHECK(part.IsValid() && !part.Has<PrefabComponent>() && Prefabs::CopyOf(scene, part) == copy);
    scene.DestroyEntity(again);
    scene.DestroyEntity(part);

    // the Inspector's row: update from the placed copy, and the first follows
    InspectorPanel inspector;
    HierarchyPanel hierarchy;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(520, 600));
        inspector.OnImGui(ctx, &open);
        hierarchy.OnImGui(ctx, &open);
    };
    scene.FirstChild(copy).Get<LightComponent>().intensity = 5.0f;
    history.Record(scene, *ctx.makeBridge());
    const std::string before = text(file);
    for (int i = 0; i < 3; ++i) Frame(draw);
    const auto row = [] { return ImHashStr("prefab", 0, ImGui::FindWindowByName("Inspector")->ID); };
    CHECK(ClickItem(draw, "Inspector", "Update prefab", row()));
    done = ctx.prefabs.Apply(ctx, {});
    CHECK(done.ok && done.message.find("1 other") != std::string::npos && text(file) != before);
    lamp = scene.FindByUuid(lampId); copy = scene.FindByUuid(copyId);
    CHECK(intensity(lamp) == 5.0f && intensity(copy) == 5.0f && ctx.selection.Count() == 1 && ctx.selection.Is(copy));
    history.Record(scene, *ctx.makeBridge());

    // undo takes the file back too, redo gives it again
    const std::string after = text(file);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && text(file) == before && intensity(scene.FindByUuid(lampId)) == 2.0f && intensity(scene.FindByUuid(copyId)) == 5.0f);
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && text(file) == after && intensity(scene.FindByUuid(lampId)) == 5.0f);

    // a part is selected: the row says so; revert; unpack
    copy = scene.FindByUuid(copyId);
    scene.FirstChild(copy).Get<LightComponent>().range = 77.0f;
    ctx.selection.Set(scene.FirstChild(copy));
    ctx.prefabs.Apply(ctx, {});                                  // (nothing asked: only the list is made anew)
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(ClickItem(draw, "Inspector", "Revert", row()) && ctx.prefabs.Apply(ctx, {}).ok);
    copy = scene.FindByUuid(copyId);
    CHECK(scene.FirstChild(copy).Get<LightComponent>().range != 77.0f && ctx.selection.Is(scene.FirstChild(copy)));
    for (int i = 0; i < 2; ++i) Frame(draw);
    CHECK(ClickItem(draw, "Inspector", "Select it", row()) && ctx.selection.Is(copy));
    ctx.prefabs.Unpack(ctx, copy);
    CHECK(ctx.prefabs.Apply(ctx, {}).ok && !Prefabs::IsCopy(copy) && !Prefabs::CopyOf(scene, scene.FirstChild(copy)).IsValid());
    for (int i = 0; i < 2; ++i) Frame(draw);

    // what cannot be done says why, and changes nothing
    ctx.prefabs.Place("assets/prefabs/none.dxprefab");
    done = ctx.prefabs.Apply(ctx, {});
    CHECK(!done.ok && done.message.find("not there") != std::string::npos);

    Prefabs::Change change{ Prefabs::Change::Kind::Value, "Bulb", "light/castsShadows", Uuid() };
    CHECK(PrefabTools::Describe(change) == "Bulb: Light, casts shadows");
    change.path = "meshRenderer/materials/0/material/roughness";
    CHECK(PrefabTools::Describe(change) == "Bulb: Mesh renderer, material 1, roughness");
    change = { Prefabs::Change::Kind::Gone, "Bulb", "light", Uuid() };
    CHECK(PrefabTools::Describe(change) == "Bulb: Light removed");
    fs::remove_all(root);
}

// A Scatter is made over what is selected (else over the ground); its section adds a surface, an item and a rule, which take effect.
// The size of one picture (TextureSettingsEditor): chosen, applied to its file, taken back; another picture shows its own
static void TestTextureSettingsEditor()
{
    UiEnv env;
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_texture_settings_test";
    fs::remove_all(root);
    fs::create_directories(root);
    const std::string bark = (root / "bark.png").string(), leaf = (root / "leaf.png").string();
    for (const std::string& f : { bark, leaf }) std::ofstream(f) << "x";
    std::ofstream(leaf + ".import") << "max_size=512\nsharpness=3\n";

    TextureSettingsEditor editor;
    std::string shown = bark;
    int saved = 0;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(60, 40));
        ImGui::SetNextWindowSize(ImVec2(320, 400));
        if (ImGui::Begin("Picture")) saved += editor.Draw(shown, 2048, 1024, nullptr);
        ImGui::End();
    };
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ImGuiID own = ImHashStr("texture_settings", 0, ImGui::FindWindowByName("Picture")->ID);
    CHECK(editor.Edited().IsDefault() && !editor.HasChanges() && saved == 0 && !fs::exists(bark + ".import"));       // looking writes nothing

    CHECK(ClickItem(draw, "Picture", "##maxsize", own) && ClickItem(draw, popup(), "1024 px"));
    CHECK(editor.Edited().maxSize == 1024 && editor.HasChanges() && !fs::exists(bark + ".import"));
    CHECK(ClickItem(draw, "Picture", "Revert", own) && !editor.HasChanges() && editor.Edited().IsDefault());
    CHECK(ClickItem(draw, "Picture", "##maxsize", own) && ClickItem(draw, popup(), "256 px") && ClickItem(draw, "Picture", "Apply", own));
    CHECK(saved == 1 && !editor.HasChanges() && TextureSettings::LoadFor(bark).maxSize == 256);

    shown = leaf;
    for (int i = 0; i < 2; ++i) Frame(draw);
    CHECK(editor.Saved().maxSize == 512 && !editor.HasChanges());
    CHECK(ClickItem(draw, "Picture", "##maxsize", own) && ClickItem(draw, popup(), "As in the file") && ClickItem(draw, "Picture", "Apply", own));
    CHECK(saved == 2 && !fs::exists(leaf + ".import") && TextureSettings::LoadFor(bark).maxSize == 256);             // nothing to say: no file
    fs::remove_all(root);
}

int main(int argc, char** argv)
{
    const UiTest tests[] = {
        { "scene files: new, open, save, the question", TestSceneFileController },
        { "scene files: open a chosen path", TestSceneFileOpenPath },
        { "scene files: closing asks about unsaved changes", TestSceneFileQuit },
        { "scene files: the name is asked in the editor", TestSceneFileAsksForTheNameInTheEditor },
        { "scene browser: save and open inside the project", TestSceneBrowserDialogs },
        { "asset picker: kinds and the field", TestAssetPickerField },
        { "scene files: the original of a damaged file is kept", TestSceneFileKeepsTheOriginalOfAFileThatOpenedWithProblems },
        { "assets panel: import, library, log", TestAssetsPanel },
        { "assets panel: models in the background", TestModelsInTheBackground },
        { "content browser: kinds, folders, search, actions", TestContentBrowser },
        { "texture settings: chosen, applied, taken back", TestTextureSettingsEditor },
        { "prefabs: made, placed, updated, undone from the panels", TestPrefabTools },
    };
    return RunUiTests(argc, argv, tests);
}
