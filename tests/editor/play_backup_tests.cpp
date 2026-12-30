// What is not saved survives a game that takes the editor down: the copy of a scene with its sculpted grounds (SceneCopy), opening one in place of its
// scene (SceneFileController), and when a copy is made, offered and removed (PlayBackup), with a second process that is ended while it "plays".
// Real files in the temporary folder. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelImporter.h"
#include "editor/EditorContext.h"
#include "editor/PlayBackup.h"
#include "editor/SceneCopy.h"
#include "editor/SceneFileController.h"
#include "editor/SceneIO.h"
#include "scene/Scene.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <windows.h>

using namespace DXEngine;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static const std::string kBase = (fs::temp_directory_path() / "dx play_backup_tests").generic_string();
static bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
static std::string Read(const std::string& file) { std::string text; SceneIO::ReadTextFile(file, text); return text; }
static uint32_t RevisionOnDisk(const std::string& file) { uint32_t revision = 0; return TerrainBuilder::PeekTerrainRevision(file, revision) ? revision : 0; }

// ------------------------------------------------------------------------------------------------ a project with a scene
struct World
{
    std::string root = kBase + "/project";
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog importLog;
    Scene scene;
    EditorContext ctx;
    std::vector<std::string> lines, paths;
    std::unique_ptr<SceneFileController> file;
    uint64_t ground = 0;

    World()
    {
        std::error_code ec;
        fs::remove_all(kBase, ec);
        fs::create_directories(root);
        TerrainDataStore::Instance().Clear();
        ctx.scene = &scene;
        SceneFileController::Hooks hooks;
        hooks.makeBridge = [this]() -> std::unique_ptr<IAssetBridge> { return Bridge(); };
        hooks.pickSavePath = [this](const std::string&) { return root + "/town.dxscene"; };
        hooks.log = [this](const std::string& line, bool) { lines.push_back(line); };
        hooks.pathChanged = [this](const std::string& path) { paths.push_back(path); };
        file = std::make_unique<SceneFileController>(std::move(hooks));
    }
    std::unique_ptr<EngineAssetBridge> Bridge() { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, importLog, root); }
    bool Logged(const std::string& part) const { for (const std::string& l : lines) if (Has(l, part)) return true; return false; }

    void AddGround(float height)
    {
        ground = TerrainDataStore::Instance().NewId();
        TerrainComponent terrain;
        terrain.settings.source = TerrainSettings::Source::Data;
        terrain.settings.dataId = ground;
        terrain.settings.columns = terrain.settings.rows = 33;
        scene.CreateEntity("Ground").Add<TerrainComponent>(terrain);
        Sculpt(height);
    }
    TerrainComponent* Terrain() { for (auto [id, t] : scene.Registry().view<TerrainComponent>().each()) return &t; return nullptr; }
    // As a brush does it (TerrainEditing): a new version, which the scene names
    void Sculpt(float height)
    {
        Heightfield heights(33, 33, 1.0f);
        heights.At(16, 16) = height;
        Terrain()->settings.revision = TerrainDataStore::Instance().NextRevision(ground);
        TerrainDataStore::Instance().Put(ground, Terrain()->settings.revision, heights);
        Terrain()->heightfield = std::make_shared<Heightfield>(heights);
    }
    float Height() { TerrainComponent* t = Terrain(); return t && t->heightfield ? t->heightfield->At(16, 16) : -1.0f; }
    std::string GroundFile() const { return root + "/" + TerrainFile::PathFor(ground); }
    float HeightOnDisk() const
    {
        std::vector<uint8_t> bytes;
        if (!TerrainBuilder::ReadFile(GroundFile(), bytes)) return -1.0f;
        const TerrainFile::Loaded loaded = TerrainFile::Read(bytes);
        return loaded.ok() ? loaded.ground->At(16, 16) : -1.0f;
    }
    bool Holds(const char* name) { bool found = false; scene.Registry().view<NameComponent>().each([&](const NameComponent& n) { found |= n.name == name; }); return found; }
};

static void TestACopyLeavesTheProjectAlone()
{
    World w;
    w.scene.CreateEntity("Lamp");
    w.AddGround(5.0f);
    CHECK(w.file->Save(w.ctx) && w.HeightOnDisk() == 5.0f);
    const std::string saved = Read(w.root + "/town.dxscene");

    w.scene.CreateEntity("Bridge");
    w.Sculpt(9.0f);
    const std::string copy = kBase + "/copy";
    std::string why;
    w.paths.clear();
    CHECK(w.file->SaveCopy(w.ctx, copy, why) && why.empty());
    CHECK(Read(w.root + "/town.dxscene") == saved && w.HeightOnDisk() == 5.0f);                            // what is saved is what was saved
    CHECK(w.file->IsModified(w.ctx) && Has(w.file->Path(), "town") && w.paths.empty());
    CHECK(fs::exists(SceneCopy::FileIn(copy)) && fs::exists(copy + "/" + TerrainFile::PathFor(w.ground)));

    // a new session: nothing is in memory, and the scene on the disk is open
    TerrainDataStore::Instance().Clear();
    CHECK(w.file->OpenFile(w.ctx, w.root + "/town.dxscene") && w.Height() == 5.0f && !w.Holds("Bridge") && !w.file->IsModified(w.ctx));
    bool opened = false;
    w.file->OpenCopy(w.ctx, copy, w.root + "/town.dxscene", [&] { opened = true; });
    CHECK(opened && w.Height() == 9.0f && w.Holds("Bridge") && w.Holds("Lamp"));
    CHECK(w.file->IsModified(w.ctx) && w.file->Path() == w.root + "/town.dxscene" && w.HeightOnDisk() == 5.0f);      // it is not saved yet
    CHECK(w.file->Save(w.ctx) && w.HeightOnDisk() == 9.0f && !w.file->IsModified(w.ctx) && Has(Read(w.root + "/town.dxscene"), "Bridge"));
    CHECK(!fs::exists(w.root + "/town.dxscene.bak"));                                                       // the file was the older one

    // a ground that cannot be written: no scene file, so it is no copy
    SceneIO::WriteTextFile(kBase + "/blocked/terrains", "a file where the folder should be");
    CHECK(!w.file->SaveCopy(w.ctx, kBase + "/blocked", why) && !why.empty() && !fs::exists(SceneCopy::FileIn(kBase + "/blocked")));
}

// The versions of a ground are counted: after a crash the count goes on from what was saved, so the same number can mean two different grounds.
static void TestTheSameVersionTwice()
{
    World w;
    w.AddGround(5.0f);
    CHECK(w.file->Save(w.ctx));
    w.Sculpt(9.0f);
    const uint32_t version = w.Terrain()->settings.revision;
    const std::string copy = kBase + "/copy";
    std::string why;
    CHECK(w.file->SaveCopy(w.ctx, copy, why));

    TerrainDataStore::Instance().Clear();                          // the editor ended; the next one goes on without the copy, and saves
    CHECK(w.file->OpenFile(w.ctx, w.root + "/town.dxscene"));
    w.Sculpt(3.0f);
    CHECK(w.Terrain()->settings.revision == version);
    std::this_thread::sleep_for(20ms);
    CHECK(w.file->Save(w.ctx) && w.HeightOnDisk() == 3.0f && RevisionOnDisk(w.GroundFile()) == version);

    // a copy that cannot be read takes nothing away
    const std::string bad = kBase + "/bad";
    fs::copy(copy, bad, fs::copy_options::recursive);
    SceneIO::WriteTextFile(SceneCopy::FileIn(bad), "{ not a scene");
    bool opened = false;
    w.lines.clear();
    w.file->OpenCopy(w.ctx, bad, w.root + "/town.dxscene", [&] { opened = true; });
    CHECK(!opened && w.Logged("open failed") && w.Height() == 3.0f && !w.file->IsModified(w.ctx));
    const auto kept = TerrainDataStore::Instance().Get(w.ground, version);
    CHECK(kept && kept->At(16, 16) == 3.0f);

    w.file->OpenCopy(w.ctx, copy, w.root + "/town.dxscene");
    CHECK(w.Height() == 9.0f && w.Terrain()->settings.revision > version);
    w.lines.clear();
    CHECK(w.file->Save(w.ctx) && w.HeightOnDisk() == 9.0f);        // (with the old number the save would have found it written already)
    CHECK(fs::exists(w.root + "/town.dxscene.bak") && w.Logged("saved after the copy"));      // the later save is not lost either
}

static void TestTheQuestionComesFirst()
{
    World w;
    w.scene.CreateEntity("Lamp");
    CHECK(w.file->Save(w.ctx));
    w.scene.CreateEntity("Bridge");
    const std::string copy = kBase + "/copy";
    std::string why;
    CHECK(w.file->SaveCopy(w.ctx, copy, why));
    CHECK(w.file->OpenFile(w.ctx, w.root + "/town.dxscene"));
    w.scene.CreateEntity("Well");

    int opened = 0;
    w.file->OpenCopy(w.ctx, copy, w.root + "/town.dxscene", [&] { ++opened; });
    CHECK(w.file->HasPending() && opened == 0 && w.Holds("Well"));
    w.file->AnswerPending(w.ctx, SceneFileController::Choice::Cancel);
    CHECK(opened == 0 && w.Holds("Well") && !w.Holds("Bridge"));
    w.file->OpenCopy(w.ctx, copy, "", [&] { ++opened; });          // a scene that never had a file
    w.file->AnswerPending(w.ctx, SceneFileController::Choice::DontSave);
    CHECK(opened == 1 && w.Holds("Bridge") && !w.Holds("Well") && w.file->Path().empty() && w.file->IsModified(w.ctx));
}

// ------------------------------------------------------------------------------------------------ PlayBackup
static const std::string kState = kBase + "/project/.editor";
static bool WriteSome(const std::string& folder, std::string&) { return SceneIO::WriteTextFile(SceneCopy::FileIn(folder), "the scene").ok; }
static bool IsCopy(int number) { return fs::exists(SceneCopy::FileIn(kState + "/before_play" + (number > 1 ? " " + std::to_string(number) : ""))); }

struct Editor                                                      // what the editor's part of it is
{
    OfferBar offers;
    PlayBackup backup{ offers, kState };
    std::string opened, log;
    std::function<void()> then;
    bool opens = true;

    Editor()
    {
        PlayBackup::Hooks hooks;
        hooks.open = [this](const PlayBackup::Left& left, std::function<void()> done) { opened += left.scene + ";"; if (opens) done(); else then = done; };
        hooks.fileOf = [](const std::string& scene) { return kBase + "/project/" + scene; };
        hooks.log = [this](const std::string& line, bool) { log += line + "\n"; };
        backup.SetHooks(std::move(hooks));
    }
    bool Play(const std::string& scene = "assets/town.dxscene") { std::string why; return backup.Begin(scene, WriteSome, why) && why.empty(); }
};
static void Clean() { std::error_code ec; fs::remove_all(kBase, ec); }

static void TestACopyWhilePlaying()
{
    Clean();
    Editor e;
    CHECK(e.Play() && IsCopy(1));
    e.backup.End();
    CHECK(!fs::exists(kState + "/before_play"));
    e.backup.End();                                                // (Play without anything unsaved)
    e.backup.Look();
    CHECK(!e.offers.IsWaiting());

    std::string why;
    CHECK(!e.backup.Begin("x", [](const std::string&, std::string& said) { said = "the disk is full"; return false; }, why) && why == "the disk is full");
    CHECK(!fs::exists(kState + "/before_play"));
    e.backup.End();

    // the scene could not be put back: it is offered at once
    CHECK(e.Play());
    e.backup.OfferOwn();
    CHECK(e.offers.IsWaiting() && Has(e.offers.Text(), "could not be put back") && Has(e.offers.Text(), "'town'"));
    e.offers.Answer(0);
    CHECK(e.opened == "assets/town.dxscene;" && !e.offers.IsWaiting() && e.backup.HasOpened() && IsCopy(1));
    e.backup.Settle();
    CHECK(!e.backup.HasOpened() && !IsCopy(1));
}

static void TestOffersWhatWasLeft()
{
    Clean();
    { Editor crashed; CHECK(crashed.Play()); }                     // (it goes without End)
    CHECK(IsCopy(1));
    {
        Editor e;
        e.backup.Look();
        CHECK(e.offers.IsWaiting() && Has(e.offers.Text(), "ended while the game was played") && Has(e.offers.Text(), "'town' had changes") && !Has(e.offers.Text(), "saved again") && Has(e.log, "before_play"));
        e.offers.Answer(1);                                        // later
        e.backup.Look();                                           // (not again before the next start)
        CHECK(!e.offers.IsWaiting() && IsCopy(1));
        CHECK(e.Play("") && IsCopy(2));                            // not over the one that waits
        e.backup.End();
        CHECK(IsCopy(1) && !IsCopy(2));
        CHECK(e.Play(""));                                         // and it crashes again
    }
    std::this_thread::sleep_for(20ms);
    SceneIO::WriteTextFile(kBase + "/project/assets/town.dxscene", "saved later");
    Editor e;
    CHECK(e.backup.Find().size() == 2);
    e.backup.Look();
    CHECK(Has(e.offers.Text(), "A scene without a name"));         // the newest first
    e.offers.Answer(2);                                            // thrown away
    CHECK(!IsCopy(2) && IsCopy(1) && Has(e.offers.Text(), "'town'") && Has(e.offers.Text(), "saved again after that"));

    // the offer stays until the copy is open
    e.opens = false;
    e.offers.Answer(0);
    CHECK(e.offers.IsWaiting() && !e.backup.HasOpened());
    e.then();
    CHECK(!e.offers.IsWaiting() && e.backup.HasOpened() && IsCopy(1));

    // open, and still not saved: what is played next is kept in its place
    CHECK(e.Play() && IsCopy(1) && IsCopy(2));
    e.backup.End();
    CHECK(e.backup.HasOpened() && !IsCopy(1) && IsCopy(2));
    Editor other;
    CHECK(other.backup.Find().empty());                            // it is in use
    e.backup.Settle();
    CHECK(!IsCopy(2));
}

// A second editor on the project while the first one plays; then the first one is ended, as by the Task Manager.
static void TestAnotherProgram()
{
    Clean();
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(self) + L"\" --play";
    STARTUPINFOW si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi));
    for (int i = 0; i < 1000 && !fs::exists(kBase + "/plays"); ++i) std::this_thread::sleep_for(10ms);
    CHECK(IsCopy(1));

    Editor e;
    bool inUse = false;
    CHECK(e.backup.Find(&inUse).empty() && inUse);
    e.backup.Look();
    e.backup.Update(0.0);
    CHECK(!e.offers.IsWaiting());
    CHECK(e.Play() && IsCopy(2));                                  // it can play as well
    e.backup.End();

    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    e.backup.Update(1.0);
    CHECK(!e.offers.IsWaiting());                                  // (not in every frame)
    e.backup.Update(2.5);
    CHECK(e.offers.IsWaiting() && Has(e.offers.Text(), "'town'"));
}

static void TestTooMany()
{
    Clean();
    for (int i = 0; i < 20; ++i) { Editor crashed; CHECK(crashed.Play()); }
    Editor e;
    std::string why;
    CHECK(!e.backup.Begin("x", WriteSome, why) && Has(why, "20 older copies") && e.backup.Find().size() == 20);
}

int main(int count, char** args)
{
    UseBuiltinComponents();
    if (count > 1 && std::string(args[1]) == "--play")
    {
        Editor e;
        e.Play();
        SceneIO::WriteTextFile(kBase + "/plays", "x");
        Sleep(30000);
        return 0;
    }
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "a copy leaves the project as it is",           TestACopyLeavesTheProjectAlone },
        { "a version of a ground that is there twice",    TestTheSameVersionTwice },
        { "unsaved changes are asked about first",        TestTheQuestionComesFirst },
        { "a copy while playing",                         TestACopyWhilePlaying },
        { "what was left is offered",                     TestOffersWhatWasLeft },
        { "another editor that plays, and is ended",      TestAnotherProgram },
        { "copies that nobody answers about",             TestTooMany },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
        std::fflush(stdout);
    }
    Clean();
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
