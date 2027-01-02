// The Content Browser in daily use: favourites, the files used last, how it was left, several files chosen with the mouse, and what is done with all of
// them: moved, deleted, put into the scene side by side. Real files, real ImGui frames. "--look <folder>" also writes pictures.
#include "FilesBench.h"
#include "editor/BrowserMemory.h"
#include "editor/EntityBounds.h"
#include "editor/PathSelection.h"
#include "editor/PrefabTools.h"
#include "assets/model/ModelAsset.h"
#include "game/BuiltinComponents.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"

using Names = std::vector<std::string>;
using View = AssetsPanel::View;

static void Selection()
{
    const Names shown{ "a", "b", "c", "d", "e" };
    PathSelection s;
    s.Click("b", shown, false, false);
    CHECK(s.All() == Names{ "b" } && s.Primary() == "b");
    s.Click("d", shown, false, true);                                        // Shift: b to d
    CHECK((s.All() == Names{ "b", "c", "d" }) && s.Primary() == "d");
    s.Click("a", shown, false, true);                                        // ... again from b, the other way
    CHECK((s.All() == Names{ "b", "a" }));
    s.Click("d", shown, true, false);                                        // Ctrl: this one too
    CHECK((s.All() == Names{ "b", "a", "d" }) && s.Primary() == "d");
    s.Click("a", shown, true, false);                                        // ... and not any more
    CHECK((s.All() == Names{ "b", "d" }) && !s.Has("a"));
    s.Click("c", shown, true, true);                                         // Ctrl + Shift: a to c as well
    CHECK((s.All() == Names{ "d", "a", "b", "c" }));
    s.KeepOnly([](const std::string& n) { return n != "d"; });
    CHECK((s.All() == Names{ "a", "b", "c" }));
    s.Rename([](std::string& n) { if (n == "b") n = "x/b"; });
    CHECK((s.All() == Names{ "a", "x/b", "c" }) && s.Has("x/b") && !s.Has("b"));
    s.Click("e", shown, false, false);
    CHECK(s.All() == Names{ "e" });
    s.Set("gone");
    s.Click("c", shown, false, true);                                        // the last click is not on the list: an ordinary click
    CHECK(s.All() == Names{ "c" });
    s.SetMany({ "a", "a", "", "b" });
    CHECK((s.All() == Names{ "a", "b" }));
    s.Set("");
    CHECK(s.Empty() && s.Primary().empty());
}

static void Remembered()
{
    BrowserMemory m;
    m.SetFavourite("Models/Oak.glb", true);
    m.SetFavourite("trees", true);
    m.SetFavourite("models/oak.GLB", true);                                  // capitals do not matter
    CHECK(m.Favourites().size() == 2 && m.IsFavourite("models/oak.glb") && !m.IsFavourite("models"));
    for (size_t i = 0; i < BrowserMemory::kMostRecent + 5; ++i) m.NoteUsed("f" + std::to_string(i));
    m.NoteUsed("F20");
    CHECK(m.Recent().size() == BrowserMemory::kMostRecent && m.Recent().front() == "F20" && std::count(m.Recent().begin(), m.Recent().end(), "f20") == 0);
    BrowserMemory::View v;
    v.source = "favourites"; v.folder = "models/B\xC3\xA4ume"; v.kind = "textures"; v.list = true; v.details = false; v.tile = 90.0f;
    m.SetLeft(v);
    BrowserMemory other;
    CHECK(other.Take(m.Text()) && other.Favourites() == m.Favourites() && other.Recent() == m.Recent() && other.Left() == v);

    CHECK(!other.Take("{ broken") && !other.Take("[1]") && other.Left() == v && other.Recent() == m.Recent());        // nothing was changed
    CHECK(other.Take(R"({ "favourites": [1, "a", null, "A"], "recent": "x", "view": { "tile": 1e9, "list": "yes", "kind": 3 }, "new": {} })"));
    CHECK(other.Favourites() == Names{ "a" } && other.Recent().empty() && other.Left() == BrowserMemory::View{});

    const fs::path folder = fs::temp_directory_path() / ("dx_browser_memory_" + std::to_string(_getpid()));
    fs::remove_all(folder);
    const std::string file = U(folder / "in" / "browser.json");
    {
        BrowserMemory a;
        a.Open(file);
        a.SaveIfChanged();
        CHECK(!fs::exists(P(file)));                                         // nothing to say: no file
        a.SetFavourite("x", true);
        a.SaveIfChanged();
        BrowserMemory b;
        b.Open(file);
        CHECK(b.Favourites() == Names{ "x" });
    }
    {
        // two editors with one project: nobody's favourites are lost
        BrowserMemory a, b;
        a.Open(file);
        b.Open(file);
        for (const char* n : { "one", "two" }) a.SetFavourite(n, true);
        a.NoteUsed("by a");
        a.SaveIfChanged();
        BrowserMemory::View v = b.Left();
        v.list = true;
        b.SetLeft(v);
        b.SetFavourite("x", false);
        b.SetFavourite("three", true);
        b.NoteUsed("by b");
        b.SaveIfChanged();
        CHECK((b.Favourites() == Names{ "one", "two", "three" }) && (b.Recent() == Names{ "by b", "by a" }) && b.Left().list);
        BrowserMemory after;
        after.Open(file);
        CHECK(after.Favourites() == b.Favourites() && after.Recent() == b.Recent());
        b.ForgetRecent();
        b.SetFavourites({ "one", "three" }, false);
        b.SaveIfChanged();
        after.Open(file);
        CHECK(after.Favourites() == Names{ "two" } && after.Recent().empty());

        // held by another program: it is not taken for a missing one, and nobody waits for it
        const HANDLE held = CreateFileW(P(file).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE);
        BrowserMemory late, idle;
        late.Open(file);
        idle.Open(file);
        CHECK(!idle.ReadLate() && !idle.Left().list);
        late.SetFavourite("late", true);
        const auto start = std::chrono::steady_clock::now();
        late.SaveIfChanged();
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(500));
        CloseHandle(held);
        CHECK(idle.ReadLate() && idle.Left().list && idle.Favourites() == Names{ "two" } && !idle.ReadLate());       // as it was left, only later
        late.SaveIfChanged();
        CHECK(late.Left().list);

        // it can be read, but not written, and then the other editor is faster: what is ours stays ours
        idle.SaveIfChanged();
        BrowserMemory slow;
        slow.Open(file);
        slow.SetFavourite("mine", true);
        slow.SetFavourite("two", false);
        const HANDLE reading = CreateFileW(P(file).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        slow.SaveIfChanged();
        CloseHandle(reading);
        after.Open(file);
        CHECK(!after.IsFavourite("mine"));
        after.SetFavourite("theirs", true);
        after.SaveIfChanged();
        slow.SaveIfChanged();
        CHECK((slow.Favourites() == Names{ "late", "theirs", "mine" }));
        slow.SetFavourites({ "theirs", "mine" }, false);
        slow.SetFavourites({ "two", "late" }, true);
        slow.SaveIfChanged();
        after.Open(file);
        CHECK((after.Favourites() == Names{ "late", "two" }));

        // a new name that is still known from a file that is gone
        BrowserMemory twice;
        twice.SetFavourites({ "a.png", "b.png" }, true);
        twice.NoteUsed("a.png");
        twice.NoteUsed("b.png");
        twice.Rename([](std::string& n) { if (n == "b.png") n = "A.png"; });
        CHECK(twice.Favourites().size() == 1 && twice.Recent().size() == 1);
        twice.SetFavourite("a.png", false);
        CHECK(!twice.IsFavourite("A.png"));
        // names in the letters of an old system are no names
        CHECK(twice.Take("{ \"favourites\": [\"B\xE4ume/oak.glb\", \"ok\"], \"recent\": [\"\xE4\"], \"view\": { \"folder\": \"\xE4\" } }"));
        CHECK(twice.Favourites() == Names{ "ok" } && twice.Recent().empty() && twice.Left().folder.empty());
    }
    std::ofstream(P(file), std::ios::trunc) << "{ \"favourites\": [";
    BrowserMemory c;
    c.Open(file);
    CHECK(c.Favourites().empty() && fs::exists(P(file + ".old")));           // it is put aside before it is written over
    fs::remove_all(folder);
}

// ---------------------------------------------------------------- in the window
struct Browser : Files
{
    std::map<std::string, ImVec2> at;                                        // where the tiles are
    int loads = 0;
    std::set<std::string> bad;

    Browser()
    {
        ImGui::GetIO().ConfigWindowsMoveFromTitleBarOnly = true;             // (as the editor has it)
        ImGui::GetIO().MouseDoubleClickTime = 0.0f;
        OpenAndSave();
        panel.Imports().Importer().SetLoadFunction([this](const std::string& path, bool, std::string& error) -> std::shared_ptr<ModelAsset>
        {
            ++loads;
            const std::string name = AssetNames::ToStoredPath(path, root);
            if (bad.count(name)) { error = "not a model"; return nullptr; }
            return disk->ResolveModel(name);
        });
        Step(1);
        ImGui::SetWindowSize(AssetsPanel::kWindowTitle, ImVec2(1260.0f, 620.0f));
        Step(3);
    }
    void Step(int n = 1, const std::function<void()>& before = {}) { for (int i = 0; i < n; ++i) { Frame(i ? std::function<void()>{} : before); panel.Update(ctx); } }
    void Mouse(ImVec2 p) { Step(1, [&] { ImGui::GetIO().AddMousePosEvent(p.x, p.y); }); }
    void Button(bool down, int which = 0) { Step(1, [&] { ImGui::GetIO().AddMouseButtonEvent(which, down); }); }
    void Click(ImVec2 p, bool ctrl = false, bool shift = false)
    {
        Step(1, [&] { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, ctrl); ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, shift); });
        Mouse(p);
        Button(true);
        Button(false);
        Step(1, [&] { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false); });
    }
    void Press(ImGuiKey key, bool ctrl) { Step(1, [&] { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, ctrl); ImGui::GetIO().AddKeyEvent(key, true); }); Step(1, [&] { ImGui::GetIO().AddKeyEvent(key, false); ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); }); }
    void DragTo(ImVec2 from, ImVec2 to)
    {
        Mouse(from);
        Button(true);
        for (int i = 1; i <= 6; ++i) Mouse(ImVec2(from.x + (to.x - from.x) * i / 6.0f, from.y + (to.y - from.y) * i / 6.0f));
        Step(2);
    }
    void Look(const char* name) { if (!g_look.empty()) { Step(3); Picture(g_look + "/" + name + ".ppm"); } }
    // Where the tiles are: every place is clicked once.
    void Find()
    {
        at.clear();
        for (float y = 125.0f; y < 460.0f; y += 40.0f)
            for (float x = 225.0f; x < 960.0f; x += 40.0f)
            {
                panel.SelectPath("");
                Click(ImVec2(x, y));
                if (const Names& s = panel.SelectedPaths(); s.size() == 1) at.emplace(s.front(), ImVec2(x, y));
            }
        panel.SelectPath("");
        for (const auto& [name, p] : at) CHECK(name.size() > 0);
    }
    size_t Entities() { return scene.EntityCount(); }
    // The box of a root.
    std::pair<float, float> Along(const std::string& name)
    {
        TransformSystem::Update(scene);
        DirectX::XMFLOAT3 min{}, max{};
        const Entity e = Named(name);
        CHECK(e.IsValid() && ComputeSubtreeBox(e, min, max));
        return { min.x, max.x };
    }
};

static void Mouse()
{
    Browser b;
    b.Find();
    for (const char* n : { "props", "scenes", "horse.fbx", "rock.png", "unused.png", "wall.png" }) CHECK(b.at.count(n) == 1);
    const Names shown = b.panel.ShownPaths();
    CHECK(shown.size() == 8 && b.at.size() >= 6);

    b.Click(b.at["horse.fbx"]);
    b.Click(b.at["wall.png"], true);
    CHECK((b.panel.SelectedPaths() == Names{ "horse.fbx", "wall.png" }));
    b.Look("two_chosen");
    b.Click(b.at["horse.fbx"], true);
    CHECK(b.panel.SelectedPaths() == Names{ "wall.png" });
    b.Click(b.at["props"]);
    b.Click(b.at["rock.png"], false, true);                                  // from the folder to the picture
    const size_t to = std::find(shown.begin(), shown.end(), "rock.png") - shown.begin();
    CHECK(b.panel.SelectedPaths() == Names(shown.begin(), shown.begin() + to + 1));

    // one of several is pressed: they stay until the button is up
    b.Mouse(b.at["horse.fbx"]);
    b.Button(true);
    CHECK(b.panel.SelectedPaths().size() == to + 1);
    b.Button(false);
    CHECK(b.panel.SelectedPaths() == Names{ "horse.fbx" });

    // the right button keeps them, too, and shows what can be done with all of them
    b.Click(b.at["wall.png"], true);
    b.Mouse(b.at["horse.fbx"]);
    b.Button(true, 1);
    b.Button(false, 1);
    CHECK(b.panel.SelectedPaths().size() == 2 && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
    b.Look("menu_of_two");
    b.Click(ImVec2(940.0f, 560.0f));                                         // (closes the menu)
    b.Click(ImVec2(940.0f, 560.0f));

    // everything that is shown; then an empty place: nothing
    b.panel.SelectPath("");
    b.Press(ImGuiKey_A, true);
    CHECK(b.panel.HasKeyboard() && b.panel.SelectedPaths() == shown);
    b.Look("all_chosen");
    b.panel.SetSearch("rock");                                               // what is not seen is not chosen
    b.Step(2);
    CHECK((b.panel.SelectedPaths() == Names{ "rock.png", "rock_height.png" }));
    b.panel.SetSearch("");
    b.Step(2);

    // a box, from an empty place below the tiles back over them
    const ImVec2 corner(940.0f, 560.0f);
    b.Click(corner);
    CHECK(b.panel.SelectedPaths().empty());
    b.DragTo(corner, ImVec2(b.at["props"].x, b.at["props"].y));
    b.Look("box");
    CHECK(b.panel.SelectedPaths().size() >= 6);
    b.Button(false);
    CHECK(b.panel.SelectedPaths().size() >= 6);
    b.Click(corner);
    CHECK(b.panel.SelectedPaths().empty());

    // one that is chosen, but in another folder: a box with Ctrl does not keep it
    b.panel.SelectPath("horse.fbx");
    b.panel.OpenFolder("props");
    b.Step(2);
    CHECK(b.panel.SelectedPaths() == Names{ "horse.fbx" });
    b.Mouse(corner);
    b.Step(1, [] { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true); });
    b.DragTo(corner, ImVec2(230.0f, 130.0f));
    b.Button(false);
    b.Step(1, [] { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); });
    CHECK(b.panel.SelectedPaths() == b.panel.ShownPaths() && b.panel.SelectedPaths().size() == 2);

    // while one kind is shown, all of them are the files: a folder holds more than is seen
    b.File(b.root + "/assets/props/lamp.glb");
    b.panel.Rescan();
    b.panel.OpenFolder("");
    b.Step(2);
    b.Click(ImVec2(215.0f, 82.0f));                                          // the chip "Textures"
    b.Step(2);
    CHECK(b.panel.ShownPaths().front() == "props");
    b.Click(corner);
    b.Press(ImGuiKey_A, true);
    CHECK(b.panel.SelectedPaths().size() == 5 && b.panel.ShownPaths().size() == 6);
    b.DragTo(corner, ImVec2(230.0f, 130.0f));
    b.Button(false);
    CHECK(b.panel.SelectedPaths().size() == 5);
}

static void DraggedTogether()
{
    Browser b;
    b.Find();
    b.panel.SelectPaths({ "rock.png", "wall.png", "horse.fbx" });
    b.DragTo(b.at["wall.png"], b.at["props"]);
    b.Look("dragged_together");
    b.Button(false);
    CHECK(b.Looked() && b.ctx.files.IsPending());
    if (!b.ctx.files.IsPending()) return;
    CHECK(b.Apply().ok);
    for (const char* n : { "rock.png", "wall.png", "horse.fbx" }) CHECK(fs::exists(P(b.root + "/assets/props/" + n)) && !fs::exists(P(b.root + "/assets/" + n)));
    CHECK(Files::Says(b.Now(), "assets/props/horse.fbx") && b.ctx.files.WhatCanBeTakenBack() == "3 files moved to props");
    b.ctx.files.TakeBack(b.ctx);                                             // all of them again
    CHECK(b.Looked() && b.Apply().ok);
    for (const char* n : { "rock.png", "wall.png", "horse.fbx" }) CHECK(fs::exists(P(b.root + "/assets/" + n)));

    // onto Favourites, in the left column
    b.Step(3);
    CHECK(b.panel.Memory().Favourites().empty());
    b.panel.SelectPaths({ "props", "unused.png" });
    ImVec2 row(-1.0f, 0.0f);
    for (float y = 100.0f; y < 260.0f && row.x < 0.0f; y += 6.0f)
    {
        b.panel.Show(View::Folders);
        b.Click(ImVec2(60.0f, y));
        if (b.panel.Shows() == View::Favourites) row = ImVec2(60.0f, y);
    }
    CHECK(row.x > 0.0f);
    b.panel.OpenFolder("");
    b.Step(2);
    b.panel.SelectPaths({ "props", "unused.png" });
    b.DragTo(b.at["unused.png"], row);
    b.Button(false);
    b.Step(2);
    CHECK(b.panel.Memory().IsFavourite("props") && b.panel.Memory().IsFavourite("unused.png") && b.panel.Memory().Favourites().size() == 2);
}

static void MovedAndDeleted()
{
    Browser b;
    // a folder, a file in it (it goes with the folder), a file, and one that is there already
    b.ctx.files.MoveTo(b.ctx, Names{ "assets/props", "assets/props/lamp.png", "assets/wall.png", "assets/scenes/Main.dxscene" }, "assets/scenes");
    CHECK(b.Looked() && b.ctx.files.IsPending() && b.Apply().ok);
    CHECK(fs::exists(P(b.root + "/assets/scenes/props/lamp.png")) && fs::exists(P(b.root + "/assets/scenes/wall.png")) && b.ctx.files.WhatCanBeTakenBack() == "1 file and 1 folder moved to scenes");
    b.ctx.files.TakeBack(b.ctx);
    CHECK(b.Looked() && b.Apply().ok && fs::exists(P(b.root + "/assets/props/lamp.png")));

    // all of it or nothing: two of one name
    b.File(b.root + "/assets/more/wall.png");
    b.ctx.files.MoveTo(b.ctx, Names{ "assets/wall.png", "assets/more/wall.png", "assets/rock.png" }, "assets/props");
    CHECK(b.Looked() && !b.ctx.files.IsPending() && b.ctx.files.IsDialogOpen() && fs::exists(P(b.root + "/assets/rock.png")));
    b.Key(ImGuiKey_Escape);

    // what lies outside the project stays, and the dialog says so
    b.panel.ShowUsed(true);
    b.Step(3);
    b.panel.SelectPaths({ "wall.png", b.away + "/trees/oak/oak.glb", "horse.fbx" });
    size_t others = 0;
    CHECK(b.panel.SelectedTargets(b.ctx, &others).size() == 2 && others == 1);
    b.ctx.files.AskMove(b.ctx, b.panel.SelectedTargets(b.ctx), others);
    b.Settle();
    b.Look("move_two");
    b.Key(ImGuiKey_Escape);
    b.Look("used_several");

    // Del: all that is chosen
    b.panel.OpenFolder("");
    b.Step(2);
    b.panel.SelectPaths({ "unused.png", "scratches.png", "props" });
    b.Step(1);
    b.Key(ImGuiKey_F2);
    CHECK(!b.ctx.files.IsDialogOpen() && !b.ctx.notice.empty());              // one name at a time
    b.Press(ImGuiKey_Delete, false);
    CHECK(b.ctx.files.IsDialogOpen());
    b.Settle();
    b.Look("delete_three");
    ImGuiWindow* dialog = nullptr;
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && (w->Flags & ImGuiWindowFlags_Modal)) dialog = w;
    CHECK(dialog != nullptr);
    if (!dialog) return;
    b.Click(ImVec2(dialog->Pos.x + 50.0f, dialog->Pos.y + dialog->Size.y - 22.0f));
    CHECK(b.ctx.files.IsPending());
    if (!b.ctx.files.IsPending()) return;
    const auto r = b.Apply();
    CHECK(r.ok && r.message.find("2 files and 1 folder are in the Recycle Bin") == 0 && b.binned.size() == 3);
    CHECK(!fs::exists(P(b.root + "/assets/unused.png")) && !fs::exists(P(b.root + "/assets/props")) && fs::exists(P(b.root + "/assets/wall.png")));
    CHECK(b.panel.SelectedPaths().empty());

    // a model that cannot go keeps its settings; one that somebody else deleted is not said to be in the bin
    const auto remove = [&](const Names& names)
    {
        b.panel.SelectPaths(names);
        b.ctx.files.AskDelete(b.ctx, b.panel.SelectedTargets(b.ctx));
    };
    const auto yes = [&]
    {
        b.Settle();
        ImGuiWindow* d = nullptr;
        for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && (w->Flags & ImGuiWindowFlags_Modal)) d = w;
        CHECK(d != nullptr);
        if (d) b.Click(ImVec2(d->Pos.x + 50.0f, d->Pos.y + d->Size.y - 22.0f));
        CHECK(b.ctx.files.IsPending());
        return b.Apply();
    };
    b.File(b.root + "/assets/horse.fbx.import");
    b.panel.Rescan();
    b.Step(2);
    b.stuck = "horse.fbx";
    remove({ "horse.fbx", "rock_height.png" });
    const auto some = yes();
    CHECK(!some.ok && some.message.find("'horse.fbx' was not deleted") == 0 && some.message.find("The others are in the Recycle Bin") != std::string::npos);
    CHECK(fs::exists(P(b.root + "/assets/horse.fbx.import")) && !fs::exists(P(b.root + "/assets/rock_height.png")));
    b.stuck.clear();
    b.Step(2);
    fs::remove(P(b.root + "/assets/wall.png"));
    remove({ "wall.png", "rock.png" });
    CHECK(yes().message == "'rock.png' is in the Recycle Bin. 'wall.png' was not there any more");
}

static void Favourites()
{
    Browser b;
    b.panel.OpenMemory(".editor/content_browser.json");
    b.Find();
    // the star at the foot of a tile's picture: found by trying the places right of where the tile was hit
    const ImVec2 horse = b.at["horse.fbx"];
    for (float y = horse.y; y < horse.y + 110.0f && b.panel.Memory().Favourites().empty(); y += 8.0f)
        for (float x = horse.x; x < horse.x + 110.0f && b.panel.Memory().Favourites().empty(); x += 8.0f) b.Click(ImVec2(x, y));
    CHECK(b.panel.Memory().Favourites().size() == 1);
    for (const std::string& n : Names(b.panel.Memory().Favourites())) b.panel.Memory().SetFavourite(n, false);
    for (const char* n : { "wall.png", "props", "horse.fbx", "props/old/chair.png" }) b.panel.Memory().SetFavourite(n, true);
    b.panel.Show(View::Favourites);
    b.Step(2);
    CHECK((b.panel.ShownPaths() == Names{ "props", "props/old/chair.png", "horse.fbx", "wall.png" }));       // folders, then files, by name
    b.panel.Rescan();                                                        // in the middle of a frame (an import does it): no tile points into the old folders
    CHECK(b.panel.ShownPaths().empty() && !b.panel.ShowsSelected());
    b.Step(1);
    CHECK(b.panel.ShownPaths().size() == 4);
    b.Look("favourites");
    b.panel.SetSearch("horse");
    b.Step(2);
    CHECK(b.panel.ShownPaths() == Names{ "horse.fbx" });
    b.panel.SetSearch("");

    // a file gets another name, another goes and comes back
    b.panel.Show(View::Folders);
    b.panel.Memory().SetFavourite("props", false);
    b.panel.Memory().SetFavourite("PROPS", true);                         // (it was kept with other capitals)
    CHECK(b.Go("assets/props", "assets/scenes").ok);
    CHECK(b.panel.Memory().IsFavourite("scenes/props") && b.panel.Memory().IsFavourite("scenes/props/old/chair.png") && !b.panel.Memory().IsFavourite("props"));
    fs::rename(P(b.root + "/assets/wall.png"), P(b.root + "/away.png"));
    b.panel.Rescan();
    b.panel.Show(View::Favourites);
    b.Step(2);
    CHECK(b.panel.VisibleAssetCount() == 2 && b.panel.Memory().IsFavourite("wall.png"));
    fs::rename(P(b.root + "/away.png"), P(b.root + "/assets/wall.png"));
    b.panel.Rescan();
    b.Step(2);
    CHECK(b.panel.VisibleAssetCount() == 3);

    // the lists of the asset fields show them first
    const auto favourites = static_cast<IAssetSource&>(b.panel).Favourites();
    CHECK(favourites.size() == 3 && std::any_of(favourites.begin(), favourites.end(), [](const Assets::AssetEntry* e) { return e->path == "wall.png"; }));      // (the folder is none of them)

    // the next start: as it was left
    for (int i = 0; i < 80; ++i) b.Step();
    AssetsPanel next;
    next.OpenMemory(".editor/content_browser.json");
    CHECK(next.Shows() == View::Favourites && next.Memory().Favourites() == b.panel.Memory().Favourites());
}

// Another program takes a folder away. A picture in it may just be read for its tile: then it is asked again, as one does in the Explorer.
static bool TakenAway(const fs::path& folder)
{
    std::error_code ec;
    for (int i = 0; i < 200; ++i)
    {
        fs::remove_all(folder, ec);
        if (!ec && !fs::exists(folder, ec)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    std::printf("  still there: %s\n", ec.message().c_str());
    return false;
}

static void LeftAsItWas()
{
    Browser b;
    fs::create_directories(P(b.root + "/.editor"));
    std::ofstream(P(b.root + "/.editor/content_browser.json")) << R"({ "view": { "source": "folder", "folder": "props/old", "kind": "textures", "list": true, "tile": 100 } })";
    {
        AssetsPanel p;
        p.OpenMemory(".editor/content_browser.json");
        const auto draw = [&] { for (int i = 0; i < 3; ++i) { ImGui::NewFrame(); p.OnImGui(b.ctx, &b.open); ImGui::Render(); ServiceTextures(); } };
        draw();
        CHECK(p.CurrentFolder() == "props/old" && p.VisibleAssetCount() == 1);
        CHECK(TakenAway(P(b.root + "/assets/props/old")));                   // the folder is gone: the one above it
        p.Rescan();
        draw();
        CHECK(p.CurrentFolder() == "props" && p.VisibleAssetCount() == 1 && p.VisibleFolderCount() == 0);
    }                                                                        // (what is changed last is written at the end)
    BrowserMemory m;
    m.Open(b.root + "/.editor/content_browser.json");
    CHECK(m.Left().folder == "props" && m.Left().kind == "textures" && m.Left().list && m.Left().tile == 100.0f);
}

static void Recent()
{
    Browser b;
    b.panel.Show(View::Recent);
    b.Step(2);
    b.Look("recent_empty");
    CHECK(b.panel.ShownPaths().empty());
    b.panel.NoteUsed(b.root + "/assets/wall.png");
    b.panel.NoteUsed("assets/horse.fbx");
    b.panel.NoteUsed(b.away + "/trees/oak/oak.glb");                         // not the project's own
    b.panel.NoteUsed("");
    CHECK(b.panel.Memory().Recent().size() == 2);
    b.Step(2);
    CHECK((b.panel.ShownPaths() == Names{ "horse.fbx", "wall.png" }));
    // used while the list is open: the tiles stay where they are; opened again, the newest is first
    CHECK(b.panel.Activate(b.ctx, "wall.png"));
    b.panel.NoteUsed("assets/wall.png");
    b.Step(2);
    CHECK((b.panel.ShownPaths() == Names{ "horse.fbx", "wall.png" }));
    b.panel.Show(View::Recent);
    b.Step(2);
    CHECK((b.panel.ShownPaths() == Names{ "wall.png", "horse.fbx" }));
    b.Look("recent");
    // a model that is added to the scene is used
    b.panel.Memory().ForgetRecent();
    CHECK(b.panel.Activate(b.ctx, "horse.fbx"));
    b.Step(4);
    CHECK(b.panel.Memory().Recent() == Names{ "horse.fbx" });
}

static void SideBySide()
{
    Browser b;
    for (const char* f : { "assets/m/one.fbx", "assets/m/two.fbx", "assets/m/three.fbx", "assets/m/bad.fbx" }) b.File(b.root + "/" + f);
    b.bad.insert("assets/m/bad.fbx");
    b.panel.Rescan();
    const std::string m = "assets/m/";
    const size_t before = b.Entities();
    b.ctx.selection.Set(Entity());
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", m + "bad.fbx", m + "two.fbx", m + "three.fbx", "assets/wall.png" });
    CHECK(b.panel.Imports().WaitingForScene() == 4);
    size_t seen = before;
    bool atOnce = true;
    for (int i = 0; i < 12; ++i)
    {
        b.Step();
        if (b.Entities() != seen && seen != before) atOnce = false;          // (one frame, so one step of Undo)
        seen = b.Entities();
    }
    CHECK(atOnce && b.panel.Imports().WaitingForScene() == 0 && b.loads == 4 && b.ctx.selection.Count() == 3);
    const auto one = b.Along("one"), two = b.Along("two"), three = b.Along("three");
    CHECK(two.first > one.second && three.first > two.second && two.first - one.second < 2.0f);
    CHECK(b.Named("one").Get<TransformComponent>().position.z == b.Named("three").Get<TransformComponent>().position.z);

    // Undo while they load: none of them comes
    b.ctx.models.Clear();
    b.loads = 0;
    const size_t then = b.Entities();
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", m + "two.fbx" });
    b.Step(2);
    b.ctx.editsPending = false;
    CHECK(b.panel.Imports().CancelNewest(b.ctx) == "two and 1 more" && b.panel.Imports().WaitingForScene() == 0);
    b.Step(4);
    CHECK(b.Entities() == then);

    // asked for twice while they load: once
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", m + "two.fbx" });
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", m + "two.fbx" });
    CHECK(b.panel.Imports().WaitingForScene() == 2);
    b.Step(6);

    // with a prefab: it stands beside the models; dropped on the viewport it is the same
    const std::string lamp = "assets/prefabs/Lamp.dxprefab";
    Entity made = b.Named("one");
    CHECK(made.IsValid());
    b.ctx.prefabs.Make(b.ctx, made, lamp);
    CHECK(b.ctx.prefabs.Apply(b.ctx, {}).ok);
    b.panel.Rescan();
    b.ctx.selection.Set(Entity());
    b.ctx.droppedAssets = { lamp, m + "two.fbx", m + "three.fbx" };
    const size_t copies = Prefabs::Copies(b.scene, lamp).size();
    b.Step(6);
    CHECK(b.ctx.droppedAssets.empty() && b.ctx.prefabs.IsPending());
    CHECK(b.ctx.prefabs.Apply(b.ctx, {}).ok && Prefabs::Copies(b.scene, lamp).size() == copies + 1 && b.ctx.selection.Count() == 3);
    TransformSystem::Update(b.scene);
    std::vector<std::pair<float, float>> row;
    for (const Entity& e : b.ctx.selection.All())
    {
        DirectX::XMFLOAT3 min{}, max{};
        CHECK(ComputeSubtreeBox(e, min, max));
        row.push_back({ min.x, max.x });
    }
    for (size_t i = 1; i < row.size(); ++i) CHECK(row[i].first > row[i - 1].second);

    // none of the models can be read: the prefab comes all the same; several prefabs stand side by side, too
    b.panel.Imports().AddAllToScene(b.ctx, { m + "bad.fbx", lamp });
    b.Step(4);
    CHECK(b.ctx.prefabs.IsPending() && b.ctx.prefabs.Apply(b.ctx, {}).ok && Prefabs::Copies(b.scene, lamp).size() == copies + 2);
    // nothing takes the selection from somebody who has gone on to something else while the models were read
    const Entity other = b.Named("Wall");
    b.ctx.models.Clear();
    b.ctx.selection.Set(Entity());
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", lamp });
    b.Step(1);
    b.ctx.selection.Set(other);
    b.Step(5);
    CHECK(b.ctx.prefabs.IsPending() && b.ctx.prefabs.Apply(b.ctx, {}).ok && b.ctx.selection.All() == std::vector<Entity>{ other });

    // asked for once more, now with a prefab: that one comes with them
    b.ctx.models.Clear();
    size_t lamps = Prefabs::Copies(b.scene, lamp).size();
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", m + "two.fbx" });
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", lamp });
    CHECK(b.panel.Imports().WaitingForScene() == 2);
    b.Step(6);
    CHECK(b.ctx.prefabs.IsPending() && b.ctx.prefabs.Apply(b.ctx, {}).ok && Prefabs::Copies(b.scene, lamp).size() == ++lamps);

    // after an undo they wait, also when no model can be read (a new step would end the redo); asked for again they come
    for (const bool readable : { false, true })
    {
        const Names two = { m + (readable ? "three.fbx" : "bad.fbx"), lamp };
        b.ctx.models.Clear();
        b.panel.Imports().AddAllToScene(b.ctx, two);
        b.Step(1);
        b.panel.Imports().HoldPlacements();
        b.ctx.canRedo = true;
        const size_t there = b.Entities();
        b.Step(6);
        CHECK(!b.ctx.prefabs.IsPending() && b.Entities() == there && b.panel.Imports().WaitingForScene() == 1);
        b.panel.Imports().AddAllToScene(b.ctx, two);
        CHECK(b.panel.Imports().WaitingForScene() == 1);
        b.Step(4);
        CHECK(b.ctx.prefabs.IsPending() && b.ctx.prefabs.Apply(b.ctx, {}).ok && Prefabs::Copies(b.scene, lamp).size() == ++lamps && b.panel.Imports().WaitingForScene() == 0);
        b.ctx.canRedo = false;
    }
    // the file could not be read, and can be by the time it is asked for again; asked for alone, it is not 'still loading'
    for (const bool alone : { false, true })
    {
        b.ctx.models.Clear();
        b.bad.insert(m + "one.fbx");
        b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", lamp });
        b.Step(1);
        b.panel.Imports().HoldPlacements();
        b.ctx.canRedo = true;
        b.Step(4);
        b.bad.erase(m + "one.fbx");
        b.loads = 0;
        const size_t there = b.Entities();
        if (alone) b.panel.Imports().RequestImport(m + "one.fbx", true); else b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", lamp });
        b.Step(6);
        CHECK(b.loads == 1 && b.Entities() > there && b.ctx.prefabs.IsPending() == !alone);
        b.ctx.canRedo = false;
        b.Step(3);
        CHECK(b.ctx.prefabs.IsPending() && b.ctx.prefabs.Apply(b.ctx, {}).ok);
    }

    // asked for again after something else was done: Ctrl + Z means them
    b.ctx.models.Clear();
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", m + "two.fbx" });
    b.Step(1);
    b.ctx.sceneState += 1000;
    b.panel.Imports().AddAllToScene(b.ctx, { m + "one.fbx", lamp });
    b.panel.Update(b.ctx);
    b.ctx.editsPending = false;
    CHECK(!b.panel.Imports().CancelNewest(b.ctx).empty() && b.panel.Imports().WaitingForScene() == 0);

    b.ctx.selection.Set(Entity());
    b.ctx.prefabs.Place(lamp);
    b.ctx.prefabs.Place(lamp);
    CHECK(b.ctx.prefabs.Apply(b.ctx, {}).ok && b.ctx.selection.Count() == 2);
    auto placed = b.ctx.selection.All();
    if (placed.size() == 2) CHECK(placed[0].Get<TransformComponent>().position.x != placed[1].Get<TransformComponent>().position.x);
}

// "--many <files>": how long a frame takes while that many are chosen, and doing something with all of them. A third of them are models.
static void Many(int count)
{
    Browser b;
    fs::create_directories(P(b.root + "/assets/many"));
    for (int i = 0; i < count; ++i) std::ofstream(P(b.root + "/assets/many/file " + std::to_string(i) + (i % 3 ? ".png" : ".fbx"))) << i;
    b.panel.Rescan();
    b.panel.OpenFolder("many");
    b.Step(5);
    const auto time = [&](const char* what, int times, const std::function<void()>& run)
    {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < times; ++i) run();
        std::printf("%-44s %9.2f ms\n", what, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / times);
    };
    time("a frame, nothing chosen", 20, [&] { b.Step(); });
    time("Ctrl + A", 1, [&] { b.panel.SelectAll(); });
    CHECK(static_cast<int>(b.panel.SelectedPaths().size()) == count);
    b.Step(2);
    time("a frame, all chosen", 20, [&] { b.Step(); });
    time("all are favourites", 1, [&] { b.panel.Memory().SetFavourites(b.panel.SelectedPaths(), true); });
    b.Step(2);
    time("a frame, all chosen and favourites", 20, [&] { b.Step(); });
    b.panel.Show(View::Favourites);
    b.Step(2);
    time("a frame, the favourites", 20, [&] { b.Step(); });
    b.panel.Show(View::Folders);
    b.Step(2);
    b.panel.SelectAll();
    Names paths;
    for (const std::string& n : b.panel.SelectedPaths()) paths.push_back("assets/" + n);
    time("asking where to move them", 1, [&] { b.ctx.files.AskMove(b.ctx, b.panel.SelectedTargets(b.ctx)); });
    time("a frame of that dialog", 20, [&] { b.Step(); });
    b.Looked();
    b.Key(ImGuiKey_Escape);
    time("looking at the move", 1, [&] { b.ctx.files.MoveTo(b.ctx, paths, "assets/props"); while (b.ctx.files.IsLooking()) b.Frame(); });
    time("moving them", 1, [&] { CHECK(b.Apply().ok); });
    b.Step(2);
    CHECK(b.panel.Memory().IsFavourite("props/file 0.fbx") && b.panel.SelectedPaths().empty());       // (they are not among the tiles any more)

    b.panel.Imports().Importer().LoadInBackground({ [&](const std::string&, bool, std::string& error) -> std::shared_ptr<ModelAsset> { std::this_thread::sleep_for(std::chrono::seconds(5)); error = "slow"; return nullptr; } });
    Names models;
    for (int i = 0; i < count; i += 3) models.push_back("assets/props/file " + std::to_string(i) + ".fbx");
    time("adding the models to the scene", 1, [&] { b.panel.Imports().AddAllToScene(b.ctx, models); });
    b.Step(3);
    time("a frame while they are read", 10, [&] { b.Step(); });
}

// The parts of a building: each at its own place. Several files from outside at once, and a folder of them.
static void PartsOfOneThing()
{
    const PlacedBox middle{ { -5, 0, -5 }, { 5, 4, 5 } }, beside{ { 6, 0, -5 }, { 16, 4, 5 } }, corner{ { 0, 0, 0 }, { 2, 2, 2 } };
    CHECK(ArePartsOfOneThing({ middle, beside }) && !ArePartsOfOneThing({ middle, middle }) && !ArePartsOfOneThing({ beside }) && !ArePartsOfOneThing({ corner, corner, corner }));

    Browser b;
    const auto part = [&](const std::string& name, float x)
    {
        auto asset = std::make_shared<ModelAsset>();
        asset->name = name;
        ModelNode base;
        base.name = "root";
        asset->nodes.push_back(base);
        ModelNode child;
        child.name = "part"; child.parent = 0; child.position = { x, 0, 0 }; child.meshes = { 0 };
        asset->nodes.push_back(child);
        asset->AddMesh("part", std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 2.0f)), nullptr));
        b.File(b.root + "/assets/house/" + name + ".fbx");
        b.disk->models["assets/house/" + name + ".fbx"] = asset;
        return b.root + "/assets/house/" + name + ".fbx";
    };
    const std::vector<std::string> house{ part("hall", 0.0f), part("tower", 30.0f) };
    b.panel.Rescan();
    b.panel.Imports().AddAllToScene(b.ctx, house);
    b.Step(6);
    CHECK(b.Along("hall") == std::make_pair(-1.0f, 1.0f) && b.Along("tower") == std::make_pair(29.0f, 31.0f) && b.ctx.selection.Count() == 2);
    const auto last = [&] { return b.ctx.selection.All(); };
    b.panel.Imports().AddAllToScene(b.ctx, house, AssetImports::Placing::SideBySide);
    b.Step(6);
    TransformSystem::Update(b.scene);
    DirectX::XMFLOAT3 lo, hi, lo2, hi2;
    CHECK(last().size() == 2 && ComputeSubtreeBox(last()[0], lo, hi) && ComputeSubtreeBox(last()[1], lo2, hi2) && lo2.x > hi.x && lo2.x < hi.x + 2.0f);
    b.panel.Imports().AddAllToScene(b.ctx, { house[1] }, AssetImports::Placing::OwnPlaces);
    b.Step(6);
    TransformSystem::Update(b.scene);
    CHECK(last().size() == 1 && ComputeSubtreeBox(last()[0], lo, hi) && lo.x == 29.0f);

    // one at a time, wherever the camera looks: a building at its own place, and its lights (nothing to be seen in the file) with it, also when it was moved
    CHECK(AreNamedAlike("temple_v5_fx", "Temple_v5_LOD0") && AreNamedAlike("temple", "temple_fx") && !AreNamedAlike("temple_v5_fx", "house_v5_fx") && !AreNamedAlike("oak", "oak") &&
          !AreNamedAlike("temple_v4_a_b", "temple_v5_c_d") && !AreNamedAlike("a_1", "a_2"));
    const auto lights = [&](const std::string& name)
    {
        auto asset = std::make_shared<ModelAsset>();
        ModelNode base, lamp;
        base.name = "root"; lamp.name = "lamp"; lamp.parent = 0; lamp.position = { 3, 4, 5 };
        asset->nodes = { base, lamp };
        ModelLight light; light.node = 1; asset->lights = { light };
        b.File(b.root + "/assets/house/" + name + ".fbx");
        b.disk->models["assets/house/" + name + ".fbx"] = asset;
        return b.root + "/assets/house/" + name + ".fbx";
    };
    const std::string castle = part("castle_v5_LOD0", 40.0f), glow = lights("castle_v5_fx"), chair = part("chair", 0.0f), alone = lights("street_lamps");
    b.panel.Rescan();
    const auto at = [&](const char* name) { Entity e = b.Named(name); CHECK(e.IsValid()); return e.Get<TransformComponent>().position; };
    const auto put = [&](const std::string& file) { b.panel.Imports().RequestImport(file, true); b.Step(6); };
    const auto camera = std::make_shared<EditorCamera>();                    // (without one everything goes to 0, 0, 0)
    b.ctx.camera = camera;
    camera->SetPose({ 200.0f, 30.0f, 100.0f }, {});
    put(chair);
    CHECK(at("chair").x > 100.0f);                                           // a thing like any other: ahead of the camera
    put(castle);
    CHECK(at("castle_v5_LOD0").x == 0.0f && at("castle_v5_LOD0").y == 0.0f && at("castle_v5_LOD0").z == 0.0f);
    b.Named("castle_v5_LOD0").Get<TransformComponent>().position = { 7, 8, 9 };
    camera->SetPose({ -300.0f, 30.0f, 100.0f }, {});
    put(glow);
    CHECK(at("castle_v5_fx").x == 7.0f && at("castle_v5_fx").y == 8.0f && at("castle_v5_fx").z == 9.0f && b.ctx.notice.find("castle_v5_LOD0") != std::string::npos);
    put(alone);
    CHECK(at("street_lamps").x == 0.0f && at("street_lamps").z == 0.0f);
    b.panel.Imports().AddAllToScene(b.ctx, { castle }, AssetImports::Placing::Ahead);
    b.Step(6);
    CHECK(b.ctx.selection.Count() == 1 && b.ctx.selection.Get().Get<TransformComponent>().position.x < -100.0f);
    b.scene.DestroyEntity(b.ctx.selection.Get());
    b.scene.DestroyEntity(b.Named("castle_v5_LOD0"));
    b.scene.DestroyEntity(b.Named("castle_v5_fx"));
    b.ctx.selection.Set(Entity());
    b.panel.Imports().AddAllToScene(b.ctx, { glow, castle });                          // both at once
    b.Step(6);
    CHECK(at("castle_v5_fx").x == 0.0f && at("castle_v5_LOD0").x == 0.0f && b.ctx.selection.Count() == 2);
    b.ctx.camera = nullptr;

    // from outside: chosen together in the dialog, copied, and in the scene side by side
    const size_t before = b.Entities();
    b.panel.OpenFolder("props");
    b.panel.Imports().SetFilePicker([&] { return Names{ b.away + "/trees/oak/oak.glb", b.away + "/trees/pine/pine.glb" }; });
    b.panel.Imports().PickAndImport();
    CHECK(b.panel.Imports().WaitingForScene() == 2);
    b.Step(8);
    CHECK(fs::exists(P(b.root + "/assets/props/oak.glb")) && fs::exists(P(b.root + "/assets/props/pine.glb")) && b.Entities() > before && last().size() == 2);
    const auto oak = b.Along("oak"), pine = b.Along("pine");
    CHECK(pine.first > oak.second);

    // dragged in from the Explorer: a folder is all the models in it; a picture is copied. Not onto the viewport: imported only
    const size_t then = b.Entities();
    b.File(b.away + "/bark.png");
    b.panel.OpenFolder("");
    b.panel.Imports().ImportFiles({ b.away + "/trees", b.away + "/bark.png" }, false);
    b.Step(8);
    CHECK(!b.panel.Imports().IsBusy() && b.Entities() == then && fs::exists(P(b.root + "/assets/models/oak.glb")) && fs::exists(P(b.root + "/assets/models/pine.glb")) && fs::exists(P(b.root + "/assets/textures/bark.png")));
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0) g_look = argv[2];
    if (argc > 2 && std::strcmp(argv[1], "--many") == 0) { Many(std::atoi(argv[2])); return g_failed ? 1 : 0; }
    struct { const char* name; void (*run)(); } tests[] = { { "choosing", Selection }, { "what is remembered", Remembered }, { "the mouse on the tiles", Mouse }, { "dragged together", DraggedTogether },
        { "moved and deleted together", MovedAndDeleted }, { "favourites", Favourites }, { "left as it was", LeftAsItWas }, { "used last", Recent }, { "side by side", SideBySide }, { "parts of one thing", PartsOfOneThing } };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        const auto start = std::chrono::steady_clock::now();
        // (an exception says what it is about: without this the test only ends with 0xc0000409)
        try { t.run(); }
        catch (const std::exception& e) { std::printf("  FAILED: threw %s\n", e.what()); ++g_failed; }
        std::printf("%s  %s  (%.1f s)\n", g_failed == before ? "PASS" : "FAIL", t.name, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }
    std::printf(g_failed ? "%d FAILED\n" : "All tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
