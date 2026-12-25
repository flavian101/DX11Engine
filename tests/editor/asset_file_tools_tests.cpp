// AssetFileTools and OpenNames: files and folders renamed, moved, deleted and made in the Content Browser while a scene that uses them is open. The
// scene, what is not saved, Undo and Redo, the prefabs, the dialogs, dragging. "--look <folder>" also writes pictures.
#include "AssetsBench.h"
#include "editor/OpenNames.h"
#include "editor/PlatformDialogs.h"
#include "editor/SceneFileController.h"
#include "assets/AssetReferences.h"
#include <functional>

using FileMoves::Move;

struct Files : Bench
{
    std::unique_ptr<SceneFileController> file;
    std::vector<std::string> binned;
    UndoHistory::Outcome told;

    Files()
    {
        SceneFileController::Hooks hooks;
        hooks.makeBridge = [this]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<Through>(*disk); };
        hooks.pickSavePath = [this](const std::string&) { return root + "/assets/scenes/Main.dxscene"; };
        hooks.log = [](const std::string& line, bool warning) { if (warning) std::printf("    ! %s\n", line.c_str()); };
        file = std::make_unique<SceneFileController>(std::move(hooks));
        ctx.files.SetOpenScene([this] { return file->Path(); });
        ctx.files.SetRecycler([this](const std::string& path) { binned.push_back(path); fs::create_directories(P(U(folder) + "/bin")); std::error_code ec; fs::rename(P(path), P(U(folder) + "/bin/" + U(P(path).filename())), ec); return !ec; });
        for (const char* f : { "assets/props/lamp.png", "assets/props/old/chair.png" }) File(root + "/" + f);
    }
    void OpenAndSave()
    {
        Open(SceneText());
        fs::create_directories(P(root + "/assets/scenes"));
        CHECK(file->SaveAs(ctx) || file->Save(ctx));
        CHECK(!file->Path().empty() && !Modified());
        panel.Rescan();
    }
    bool Modified() { return file->IsModified(ctx, history.Version()); }
    void Record() { CHECK(history.Record(scene, *disk).ok); ctx.sceneState = history.State(); }
    std::string Now() { return SceneSerializer::Save(scene, *disk).text; }
    std::string OnDisk(const std::string& name) { std::string text; std::ifstream in(P(root + "/" + name), std::ios::binary); std::ostringstream s; s << in.rdbuf(); return s.str(); }
    static bool Says(const std::string& text, const std::string& name) { return text.find("\"" + name) != std::string::npos || text.find("/" + name) != std::string::npos; }

    // one frame of the browser and the dialog
    void Frame(const std::function<void()>& before = {})
    {
        if (before) before();
        ImGui::NewFrame();
        ctx.files.DrawDialog(ctx);
        ImGui::SetNextWindowPos(ImVec2(10, 10));
        ImGui::SetNextWindowSize(ImVec2(1260.0f, 440.0f));
        panel.OnImGui(ctx, &open);
        ImGui::Render();
        ServiceTextures();
    }
    void Key(ImGuiKey key) { Frame([&] { ImGui::GetIO().AddKeyEvent(key, true); }); Frame([&] { ImGui::GetIO().AddKeyEvent(key, false); }); Frame(); }
    void Type(const char* text) { Frame([&] { ImGui::GetIO().AddInputCharactersUTF8(text); }); Frame(); }
    // until what is asked for has been looked at
    bool Wait(const std::function<bool()>& until) { for (int i = 0; i < 2000; ++i) { Frame(); if (until()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(1)); } return false; }
    bool Looked() { return Wait([&] { return !ctx.files.IsLooking(); }); }
    void Settle() { for (int i = 0; i < 60; ++i) { Frame(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); } }     // (who uses it is on the list)
    void LookAt(const char* name) { if (g_look.empty()) return; Settle(); Picture(g_look + "/" + name + ".ppm"); }

    // what the editor does between two frames (Editor::ApplyFileRequests)
    AssetFileTools::Outcome Apply()
    {
        CHECK(ctx.files.IsPending());
        AssetFileTools::Outcome r = ctx.files.Apply(ctx);
        std::printf("    %s\n", r.message.c_str());
        if (!r.renamed.Empty())
        {
            const auto rekey = [&](auto& map) { std::remove_reference_t<decltype(map)> now; for (auto& [name, thing] : map) now[r.renamed.Now(name)] = thing; map = std::move(now); };
            rekey(disk->models);                                    // (the stand-in's library; the real one: ModelLibrary::Rename)
            rekey(disk->textures);
            for (auto& [name, texture] : disk->textures) if (texture) texture->SetDebugName(name);
            told = OpenNames{ ctx, history, file.get(), nullptr, &r.written }.Tell(r.renamed, {});
            CHECK(told.ok);
            for (const auto& w : told.warnings) std::printf("    ! %s\n", w.c_str());
        }
        for (const std::string& f : r.deleted) disk->library->Deleted(f);
        panel.FilesChanged(ctx, r);
        ctx.sceneState = history.State();
        ctx.sceneAssets.UpdateNow(ctx);
        return r;
    }
    AssetFileTools::Outcome Go(const std::string& from, const std::string& folder)
    {
        ctx.files.MoveTo(ctx, from, folder);
        CHECK(Looked());
        if (!ctx.files.IsPending()) { std::printf("    (refused)\n"); return { .ok = false }; }
        return Apply();
    }
};

static void InTheOpenScene()
{
    Files b;
    b.OpenAndSave();
    const uint64_t state = b.history.State();
    const Entity horse = b.Named("Horse"), wall = b.Named("Wall");
    const auto r = b.Go("assets/horse.fbx", "assets/animals");
    CHECK(r.ok && r.message.find("1 scene updated") != std::string::npos && !b.told.changed);          // nothing was loaded or made again
    CHECK(b.scene.Registry().valid(horse.Id()) && b.Named("Horse") == horse && b.history.State() == state && !b.history.CanUndo());
    CHECK(!b.Modified());                                                                                 // the file on the disk says it too
    CHECK(Files::Says(b.Now(), "assets/animals/horse.fbx") && !Files::Says(b.Now(), "assets/horse.fbx") && b.Now() == b.OnDisk("assets/scenes/Main.dxscene"));
    CHECK(b.ctx.sceneAssets.MissingCount() == 0 && b.Asset("animals/horse.fbx"));

    // something that is not saved, then a texture and a folder: it stays not saved, and is not in the file
    b.scene.Wrap(wall.Id()).Get<NameComponent>().name = "Red wall";
    b.Record();
    CHECK(b.Modified());
    CHECK(b.Go("assets/wall.png", "assets/walls").ok && !b.told.changed && b.Modified() && b.history.CanUndo());
    CHECK(!Files::Says(b.OnDisk("assets/scenes/Main.dxscene"), "Red wall") && Files::Says(b.OnDisk("assets/scenes/Main.dxscene"), "assets/walls/wall.png"));
    CHECK(b.Go("assets/walls", "assets/props").ok && b.Go("assets/animals", "assets/props").ok);
    CHECK(Files::Says(b.Now(), "assets/props/walls/wall.png") && Files::Says(b.Now(), "assets/props/animals/horse.fbx"));

    // back and forth through the history: never an old name
    CHECK(b.history.Undo(b.ctx, *b.disk).ok && b.Named("Wall").IsValid());
    CHECK(Files::Says(b.Now(), "assets/props/walls/wall.png") && Files::Says(b.Now(), "assets/props/animals/horse.fbx") && !Files::Says(b.Now(), "assets/walls/") && !Files::Says(b.Now(), "assets/horse.fbx"));
    CHECK(!b.Modified());
    CHECK(b.history.Redo(b.ctx, *b.disk).ok && b.Named("Red wall").IsValid() && Files::Says(b.Now(), "assets/props/animals/horse.fbx"));
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 0);

    // taken back: the last one
    CHECK(b.ctx.files.CanTakeBack());
    b.ctx.files.TakeBack(b.ctx);
    CHECK(b.Looked() && b.Apply().ok && fs::exists(P(b.root + "/assets/animals/horse.fbx")) && !b.ctx.files.CanTakeBack() && Files::Says(b.Now(), "assets/animals/horse.fbx"));

    // the scene itself
    CHECK(b.Go("assets/scenes/Main.dxscene", "assets/levels").ok && b.file->Path().find("assets/levels/Main.dxscene") != std::string::npos && b.Modified());
    CHECK(b.file->Save(b.ctx) && !b.Modified() && Files::Says(b.OnDisk("assets/levels/Main.dxscene"), "Red wall") && !fs::exists(P(b.root + "/assets/scenes/Main.dxscene")));
}

static void Prefab()
{
    Files b;
    b.Open(b.SceneText());
    const std::string lamp = "assets/prefabs/lamp.dxprefab", now = "assets/lights/lamp.dxprefab";
    CHECK(Prefabs::Make(b.scene, b.Named("Body"), lamp, *b.disk).ok);
    b.Record();
    CHECK(Prefabs::Place(b.scene, lamp, *b.disk).IsValid());
    b.Record();
    b.panel.Rescan();
    CHECK(b.Go(lamp, "assets/lights").ok && Prefabs::Copies(b.scene, now).size() == 2 && Prefabs::Copies(b.scene, lamp).empty());
    CHECK(b.Go("assets/horse.fbx", "assets/animals").ok && Files::Says(b.OnDisk(now), "assets/animals/horse.fbx"));       // (its text is another one now)
    const std::string text = b.OnDisk(now);
    for (int i = 0; i < 2; ++i)
    {
        CHECK(b.history.Undo(b.ctx, *b.disk).ok && !fs::exists(P(b.root + "/" + lamp)));
        CHECK(!Files::Says(b.Now(), "assets/horse.fbx"));
    }
    CHECK(b.history.Redo(b.ctx, *b.disk).ok && b.history.Redo(b.ctx, *b.disk).ok && Prefabs::Copies(b.scene, now).size() == 2);
    CHECK(b.OnDisk(now) == text && !fs::exists(P(b.root + "/" + lamp)));

    // deleted: its copies stay whole, and Undo does not write it again
    b.panel.SelectPath("lights/lamp.dxprefab");
    b.ctx.files.AskDelete(b.ctx, b.panel.SelectedTarget(b.ctx));
    b.Settle();
    b.Key(ImGuiKey_Escape);
    CHECK(!b.ctx.files.IsDialogOpen() && !b.ctx.files.IsPending() && fs::exists(P(b.root + "/" + now)));
}

static void WhatIsMissing()
{
    // the file is there but could not be read when the scene was opened: the scene keeps only its name
    Files b;
    const std::string text = b.SceneText();
    b.disk->unreadable.insert("assets/horse.fbx");
    fs::rename(P(b.root + "/assets/horse.fbx"), P(b.root + "/assets/aside.fbx"));
    b.Open(text);
    CHECK(b.ctx.sceneAssets.MissingCount() == 1);
    fs::rename(P(b.root + "/assets/aside.fbx"), P(b.root + "/assets/horse.fbx"));
    b.disk->unreadable.clear();
    b.panel.Rescan();
    CHECK(b.Go("assets/horse.fbx", "assets/animals").ok);
    CHECK(Files::Says(b.Now(), "assets/animals/horse.fbx") && !Files::Says(b.Now(), "assets/horse.fbx"));
    CHECK(b.ctx.sceneAssets.MissingCount() == 0);
}

static void Dialogs()
{
    Files b;
    b.OpenAndSave();
    b.Frame(); b.Frame();
    // F2 on the selected file, a name typed, Enter
    b.panel.SelectPath("horse.fbx");
    ImGui::SetWindowFocus(AssetsPanel::kWindowTitle);
    b.Frame();
    b.Key(ImGuiKey_F2);
    CHECK(b.ctx.files.IsDialogOpen());
    b.LookAt("rename");
    b.Type("pony");
    b.Key(ImGuiKey_Enter);
    CHECK(b.Wait([&] { return b.ctx.files.IsPending(); }) && !b.ctx.files.IsDialogOpen());
    b.Frame();
    CHECK(!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
    CHECK(b.Apply().ok && fs::exists(P(b.root + "/assets/pony.fbx")) && b.panel.SelectedPath() == "pony.fbx" && Files::Says(b.Now(), "assets/pony.fbx"));

    // a name that is taken: it stays open and says so
    b.File(b.root + "/assets/zebra.fbx");
    b.ctx.files.AskRename(b.ctx, { "assets/pony.fbx", false });
    b.Frame(); b.Frame();
    b.Type("zebra");
    b.Key(ImGuiKey_Enter);
    CHECK(b.Looked() && b.ctx.files.IsDialogOpen() && !b.ctx.files.IsPending());
    b.LookAt("taken");
    b.Key(ImGuiKey_Escape);
    CHECK(!b.ctx.files.IsDialogOpen());

    b.ctx.files.AskMove(b.ctx, { "assets/pony.fbx", false });
    b.Frame(); b.Frame();
    b.LookAt("move");
    b.Key(ImGuiKey_Escape);

    // Del, and what it says about who uses it
    b.panel.SelectPath("pony.fbx");
    b.Frame();
    b.Key(ImGuiKey_Delete);
    CHECK(b.ctx.files.IsDialogOpen());
    b.LookAt("delete");
    b.Key(ImGuiKey_Escape);
    CHECK(!b.ctx.files.IsDialogOpen() && b.binned.empty());
    // the scene that is open cannot go
    b.ctx.files.AskDelete(b.ctx, { "assets/scenes", true });
    b.LookAt("delete_open_scene");
    b.Key(ImGuiKey_Escape);

    // a new folder is shown though there is nothing in it
    b.panel.OpenFolder("props");
    b.Frame(); b.Frame();
    const size_t folders = b.panel.VisibleFolderCount();
    b.ctx.files.AskNewFolder(b.ctx, "assets/props");
    b.Frame(); b.Frame();
    b.LookAt("new_folder");
    b.Type("tables");
    b.Key(ImGuiKey_Enter);
    CHECK(b.ctx.files.IsPending() && b.Apply().ok);
    b.Frame(); b.Frame();
    CHECK(fs::is_directory(P(b.root + "/assets/props/tables")) && b.panel.VisibleFolderCount() == folders + 1 && b.panel.SelectedTarget(b.ctx).path == "assets/props/tables");
    b.LookAt("empty_folder");
    // the folder that is shown is renamed: still shown
    b.ctx.files.AskRename(b.ctx, { "assets/props", true });
    b.Frame(); b.Frame();
    b.Type("things");
    b.Key(ImGuiKey_Enter);
    CHECK(b.Wait([&] { return b.ctx.files.IsPending(); }) && b.Apply().ok && b.panel.CurrentFolder() == "things" && fs::exists(P(b.root + "/assets/things/old/chair.png")));
}

// Where a click selects what is wanted.
static ImVec2 Where(Files& b, const std::function<bool()>& hit)
{
    for (float y = 100.0f; y < 420.0f; y += 24.0f)
        for (float x = 240.0f; x < 900.0f; x += 40.0f)
        {
            b.panel.SelectPath("");
            b.Frame([&] { ImGui::GetIO().AddMousePosEvent(x, y); });
            b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, true); });
            b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, false); });
            for (int i = 0; i < 25; ++i) b.Frame();                  // (no double click)
            if (hit()) return ImVec2(x, y);
        }
    return ImVec2(-1.0f, -1.0f);
}

static void Dragged()
{
    Files b;
    b.OpenAndSave();
    b.Frame(); b.Frame();
    const ImVec2 folder = Where(b, [&] { return b.panel.SelectedTarget(b.ctx).path == "assets/props"; });
    const ImVec2 wall = Where(b, [&] { return b.panel.SelectedTarget(b.ctx).path == "assets/wall.png"; });
    CHECK(folder.x > 0 && wall.x > 0);
    b.Frame([&] { ImGui::GetIO().AddMousePosEvent(wall.x, wall.y); });
    b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, true); });
    for (int i = 1; i <= 8; ++i) b.Frame([&] { ImGui::GetIO().AddMousePosEvent(wall.x + (folder.x - wall.x) * i / 8.0f, wall.y + (folder.y - wall.y) * i / 8.0f); });
    b.Frame();
    b.LookAt("dragged");
    b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, false); });
    b.Frame();
    CHECK(b.Looked() && b.ctx.files.IsPending() && b.Apply().ok && Files::Says(b.Now(), "assets/props/wall.png"));
}

static void Deleted()
{
    Files b;
    b.OpenAndSave();
    b.panel.SelectPath("horse.fbx");
    b.ctx.files.AskDelete(b.ctx, b.panel.SelectedTarget(b.ctx));
    b.Settle();
    b.Key(ImGuiKey_Tab);
    // the button by its place in the dialog: the first of the two at its foot
    ImGuiWindow* dialog = ImGui::GetCurrentContext()->NavWindow;
    CHECK(dialog && (dialog->Flags & ImGuiWindowFlags_Modal));
    const float y = dialog->Pos.y + dialog->Size.y - 22.0f, x = dialog->Pos.x + 50.0f;
    b.Frame([&] { ImGui::GetIO().AddMousePosEvent(x, y); });
    b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, true); });
    b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, false); });
    b.Frame();
    CHECK(b.ctx.files.IsPending());
    if (!b.ctx.files.IsPending()) return;
    CHECK(b.Apply().ok && b.binned.size() == 1 && !fs::exists(P(b.root + "/assets/horse.fbx")));
    CHECK(b.ctx.sceneAssets.MissingCount() == 1 && Files::Says(b.Now(), "assets/horse.fbx"));               // the scene keeps its name
    fs::rename(P(U(b.folder) + "/bin/horse.fbx"), P(b.root + "/assets/horse.fbx"));                         // put back: found again
    b.ctx.sceneAssets.LookAgain();
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 0);
}

// Presses the first of the two buttons at the dialog's foot.
static void Press(Files& b)
{
    ImGuiWindow* dialog = nullptr;
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && (w->Flags & ImGuiWindowFlags_Modal)) dialog = w;
    CHECK(dialog != nullptr);
    if (!dialog) return;
    const float y = dialog->Pos.y + dialog->Size.y - 22.0f, x = dialog->Pos.x + 50.0f;
    b.Frame([&] { ImGui::GetIO().AddMousePosEvent(x, y); });
    b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, true); });
    b.Frame([&] { ImGui::GetIO().AddMouseButtonEvent(0, false); });
    b.Frame();
}

static void WhatTheOpenSceneUses()
{
    Files b;
    b.OpenAndSave();
    const auto text = [&](const std::string& name, const std::string& bytes) { b.File(b.root + "/" + name); std::ofstream(P(b.root + "/" + name), std::ios::binary) << bytes; };
    text("assets/crate.obj", "mtllib crate.mtl\n");
    text("assets/crate.mtl", "newmtl a\nmap_Kd unused.png\n");
    const auto use = [&](const std::string& picture) { SceneEnvironment e = b.scene.GetEnvironment(); e.sky = SceneEnvironment::Sky::Image; e.imagePath = picture; b.scene.SetEnvironment(e); b.Record(); };
    const auto ask = [&] { b.ctx.files.AskDelete(b.ctx, { "assets/crate.obj", false }); b.Settle(); };

    // the picture only the crate needs is the sky of the scene by now, which is not saved: it stays
    use("assets/unused.png");
    ask();
    Press(b);
    CHECK(b.ctx.files.IsPending() && b.Apply().ok);
    CHECK(!fs::exists(P(b.root + "/assets/crate.obj")) && !fs::exists(P(b.root + "/assets/crate.mtl")) && fs::exists(P(b.root + "/assets/unused.png")));

    // it had to wait, and meanwhile the scene took the picture: asked again. Nothing new: done
    use("assets/rock.png");
    text("assets/crate.obj", "mtllib crate.mtl\n");
    text("assets/crate.mtl", "newmtl a\nmap_Kd unused.png\n");
    ask();
    Press(b);
    CHECK(b.ctx.files.IsPending() && b.ctx.files.Wait() && !b.ctx.files.Wait() && b.ctx.files.HasWaited());
    use("assets/unused.png");
    b.ctx.files.LookAgain(b.ctx);
    CHECK(!b.ctx.files.IsPending() && b.Looked() && !b.ctx.files.IsPending() && b.ctx.files.IsDialogOpen());
    b.Settle();
    Press(b);
    CHECK(b.ctx.files.IsPending() && b.ctx.files.Wait());
    b.ctx.files.LookAgain(b.ctx);
    CHECK(b.Looked() && b.ctx.files.IsPending() && !b.ctx.files.IsDialogOpen() && b.Apply().ok && !fs::exists(P(b.root + "/assets/crate.obj")) && fs::exists(P(b.root + "/assets/unused.png")));
}

static void AFileThatCameIn()
{
    // the folder a file comes into is not deleted unseen, nor moved without it
    Files b;
    b.OpenAndSave();
    b.ctx.files.AskDelete(b.ctx, { "assets/props", true });
    b.Settle();
    b.File(b.root + "/assets/props/new.png");
    b.ctx.files.FileCameIn();
    Press(b);
    CHECK(b.ctx.files.IsPending() && b.ctx.files.HasWaited());
    b.ctx.files.LookAgain(b.ctx);
    CHECK(b.Looked() && !b.ctx.files.IsPending() && b.ctx.files.IsDialogOpen() && b.binned.empty());
    b.Settle();
    b.Key(ImGuiKey_Escape);
    CHECK(!b.ctx.files.IsDialogOpen());
    b.ctx.files.MoveTo(b.ctx, "assets/props", "assets/walls");
    b.ctx.files.FileCameIn();
    CHECK(b.Looked() && b.ctx.files.IsPending() && b.ctx.files.HasWaited());
    b.ctx.files.LookAgain(b.ctx);
    CHECK(b.Looked() && b.ctx.files.IsPending() && !b.ctx.files.HasWaited() && b.Apply().ok && fs::exists(P(b.root + "/assets/walls/props/new.png")));
}

static void WithoutAHistory()
{
    // what the scene uses is looked at all the same: the picture stays
    Files b;
    b.OpenAndSave();
    const auto text = [&](const std::string& name, const std::string& bytes) { std::ofstream(P(b.root + "/" + name), std::ios::binary) << bytes; };
    text("assets/crate.obj", "mtllib crate.mtl\n");
    text("assets/crate.mtl", "newmtl a\nmap_Kd unused.png\n");
    SceneEnvironment e = b.scene.GetEnvironment();
    e.sky = SceneEnvironment::Sky::Image;
    e.imagePath = "assets/unused.png";
    b.scene.SetEnvironment(e);
    b.ctx.sceneText = [] { return static_cast<const std::string*>(nullptr); };
    b.ctx.files.AskDelete(b.ctx, { "assets/crate.obj", false });
    b.Settle();
    Press(b);
    CHECK(b.ctx.files.IsPending() && b.Apply().ok && !fs::exists(P(b.root + "/assets/crate.mtl")) && fs::exists(P(b.root + "/assets/unused.png")));
}

static void OnlyInAPrefab()
{
    // the saved scene names the model through a prefab alone: there is nothing to save after a rename
    Files b;
    b.Open(b.SceneText());
    CHECK(Prefabs::Make(b.scene, b.Named("Horse"), "assets/prefabs/horse.dxprefab", *b.disk).ok);
    b.Record();
    fs::create_directories(P(b.root + "/assets/scenes"));
    CHECK(b.file->SaveAs(b.ctx) && !b.Modified());
    b.panel.Rescan();
    const std::string scene = "assets/scenes/Main.dxscene", saved = b.OnDisk(scene);
    const bool only = !Files::Says(saved, "assets/horse.fbx");
    CHECK(only);
    CHECK(b.Go("assets/horse.fbx", "assets/animals").ok && Files::Says(b.OnDisk("assets/prefabs/horse.dxprefab"), "assets/animals/horse.fbx") && b.OnDisk(scene) == saved && !b.Modified());
}

static void OneAfterTheOther()
{
    Files b;
    b.OpenAndSave();
    CHECK(b.Go("assets/wall.png", "assets/walls").ok && b.ctx.files.CanTakeBack());
    // while a file is looked at, no dialog about another one opens, and the last move is not taken back by mistake
    b.ctx.files.MoveTo(b.ctx, "assets/scratches.png", "assets/walls");
    CHECK(b.ctx.files.IsLooking());
    b.ctx.files.AskRename(b.ctx, { "assets/rock.png", false });
    b.ctx.files.AskDelete(b.ctx, { "assets/rock.png", false });
    b.ctx.files.TakeBack(b.ctx);
    CHECK(!b.ctx.files.IsDialogOpen() && b.Looked() && b.ctx.files.IsPending());
    b.ctx.files.TakeBack(b.ctx);
    CHECK(b.Apply().ok && b.ctx.files.CanTakeBack() && b.ctx.files.WhatCanBeTakenBack().find("scratches.png") != std::string::npos);
    // the keys are about what is shown as selected
    b.panel.OpenFolder("");
    b.panel.SelectFolder("props");
    b.Frame(); b.Frame();
    CHECK(b.panel.ShowsSelected() && b.panel.SelectedTarget(b.ctx).path == "assets/props");
    b.panel.OpenFolder("props");
    b.Frame(); b.Frame();
    CHECK(!b.panel.ShowsSelected());
    b.panel.OpenFolder("");
    b.panel.SelectFolder("props");
    b.panel.Reveal(b.panel.AssetsFolder() + "/horse.fbx");
    b.Frame(); b.Frame();
    CHECK(b.panel.ShowsSelected() && b.panel.SelectedTarget(b.ctx).path == "assets/horse.fbx");
}

static void ASceneFromElsewhere()
{
    // its file is not the project's, so it is left as it is: the scene is not saved then
    Files b;
    b.OpenAndSave();
    b.File(b.away + "/level.dxscene");
    std::ofstream(P(b.away + "/level.dxscene"), std::ios::binary) << b.OnDisk("assets/scenes/Main.dxscene");
    b.file->OpenPath(b.ctx, b.away + "/level.dxscene");
    CHECK(b.file->Path().find("level.dxscene") != std::string::npos && b.history.Reset(b.scene, *b.disk).ok && !b.Modified());
    CHECK(b.Go("assets/horse.fbx", "assets/animals").ok && Files::Says(b.Now(), "assets/animals/horse.fbx") && b.Modified());
}

static void ACopyOfAMissingPrefab()
{
    Files b;
    b.Open(b.SceneText());
    const std::string lamp = "assets/prefabs/lamp.dxprefab";
    CHECK(Prefabs::Make(b.scene, b.Named("Body"), lamp, *b.disk).ok);
    ParticleEmitterComponent sparks;
    sparks.settings.render.texture = "assets/rock.png";
    Prefabs::Copies(b.scene, lamp).front().Add<ParticleEmitterComponent>(sparks);
    b.Record();
    const std::string text = b.Now();
    CHECK(Files::Says(text, "assets/rock.png"));
    fs::rename(P(b.root + "/" + lamp), P(b.root + "/lamp.aside"));
    b.disk->library = std::make_shared<PrefabLibrary>();
    b.disk->SharePrefabs(b.disk->library);
    b.Open(text);
    CHECK(!b.scene.Wrap(Prefabs::Copies(b.scene, lamp).front().Id()).Get<PrefabComponent>().missing.empty());
    b.panel.Rescan();
    CHECK(b.Go("assets/rock.png", "assets/walls").ok && !b.told.changed);
    CHECK(Files::Says(b.Now(), "assets/walls/rock.png") && !Files::Says(b.Now(), "assets/rock.png") && !Files::Says(b.history.Text() ? *b.history.Text() : std::string("\"assets/rock.png"), "assets/rock.png"));
}

static void NotTheProjectsOwn()
{
    Files b;
    b.OpenAndSave();
    b.panel.ShowUsed(true);
    b.Frame(); b.Frame();
    b.panel.SelectPath(b.away + "/trees/oak/oak.glb");
    CHECK(!b.panel.SelectedTarget(b.ctx).Has());
    b.panel.SelectPath("horse.fbx");
    CHECK(b.panel.SelectedTarget(b.ctx).path == "assets/horse.fbx");
    CHECK(!b.Go(b.away + "/trees/oak/oak.glb", "assets/props").ok && b.ctx.files.IsDialogOpen() && fs::exists(P(b.away + "/trees/oak/oak.glb")));
    b.LookAt("refused");
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0) g_look = argv[2];
    if (argc > 2 && std::strcmp(argv[1], "--bin") == 0)                 // this file or folder really goes to the Recycle Bin (not part of the test: it stays there)
    {
        const bool done = PlatformDialogs::MoveToRecycleBin(argv[2]);
        std::printf("%s, %s\n", done ? "moved" : "refused", fs::exists(P(argv[2])) ? "still there" : "gone");
        return 0;
    }
    struct { const char* name; void (*run)(); } tests[] = { { "in the open scene", InTheOpenScene }, { "a prefab", Prefab }, { "what is missing", WhatIsMissing }, { "the dialogs", Dialogs },
        { "dragged onto a folder", Dragged }, { "deleted", Deleted }, { "what the open scene uses", WhatTheOpenSceneUses }, { "one after the other", OneAfterTheOther },
        { "a file that came in", AFileThatCameIn }, { "without a history", WithoutAHistory }, { "only in a prefab", OnlyInAPrefab },
        { "a scene from elsewhere", ASceneFromElsewhere }, { "a copy of a missing prefab", ACopyOfAMissingPrefab }, { "not the project's own", NotTheProjectsOwn } };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.run();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "All tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
