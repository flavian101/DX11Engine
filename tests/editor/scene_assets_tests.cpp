// SceneAssets (which files the open scene uses, and which are not there) and what the Content Browser and the Inspector make of it. Real files in a
// temporary folder, real ImGui frames without a window or a GPU. "--look <folder>" also writes pictures.
#include "AssetsBench.h"
#include "game/BuiltinComponents.h"

// ------------------------------------------------------------------------------------------------ tests
static void TheList()
{
    Bench b;
    const std::string text = b.SceneText();
    b.Open(text);
    CHECK(b.ctx.sceneAssets.All().size() == 8 && b.ctx.sceneAssets.NotLoadedCount() == 0);              // (seven files, and ground that is in memory)
    CHECK(b.ctx.sceneAssets.MissingCount() == 0);
    const SceneAsset* horse = b.Asset("assets/horse.fbx");
    const SceneAsset* oak = b.Asset("oak.glb");
    CHECK(horse && !horse->outside && !horse->missing && horse->sizeBytes == 1000 && horse->kind == Assets::AssetKind::Model && horse->users.size() == 4);
    CHECK(oak && oak->outside && oak->path == b.away + "/trees/oak/oak.glb" && oak->sizeBytes == 5000 && oak->users.size() == 3);       // two boxes (their materials) and the trees
    CHECK(b.Asset("wall.png") && b.Asset("wall.png")->users == std::vector<Uuid>{ b.scene.GetUuid(b.Named("Wall")) } && !b.Asset("unused.png"));

    // a file goes away while the scene is open: it is said, the scene has it still
    fs::remove(P(b.root + "/assets/wall.png"));
    b.ctx.notice.clear();
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 1 && b.ctx.sceneAssets.All()[0].path == "assets/wall.png" && !b.ctx.notice.empty());
    // ... and is back: nothing to load, it was never lost
    b.File(b.root + "/assets/wall.png");
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 0 && b.ctx.sceneAssets.NotLoadedCount() == 0);

    // opened without them, and there again
    fs::rename(P(b.root + "/assets/horse.fbx"), P(b.root + "/assets/x.tmp"));
    b.Open(text);
    CHECK(b.ctx.sceneAssets.MissingCount() == 1 && b.Asset("horse.fbx")->users.size() == 4 && !b.Named("Horse").Has<AnimatorComponent>());
    fs::rename(P(b.root + "/assets/x.tmp"), P(b.root + "/assets/horse.fbx"));
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 0 && b.ctx.sceneAssets.NotLoadedCount() == 1 && b.Asset("horse.fbx")->notLoaded);
    b.ctx.sceneAssets.LoadAgain();
    CHECK(b.ctx.sceneAssets.IsPending());
    const auto r = b.Do();
    CHECK(r.ok && r.changed && b.Named("Horse").Has<AnimatorComponent>() && b.ctx.sceneAssets.NotLoadedCount() == 0 && UnloadedAssets::In(b.scene).empty());
    CHECK(SceneSerializer::Save(b.scene, *b.disk).text == text);

    // nothing that names files in its own text is taken for one
    const auto none = SceneAssets::Scan("not a scene", b.root);
    CHECK(none.empty());
}

static void Found()
{
    Bench b;
    const std::string text = b.SceneText();
    fs::rename(P(b.away), P(U(b.folder / "models")));                   // the whole folder was moved
    b.Open(text);
    CHECK(b.ctx.sceneAssets.MissingCount() == 2 && UnloadedAssets::In(b.scene).size() >= 3);
    const std::string opened = SceneSerializer::Save(b.scene, *b.disk).text;
    b.ctx.selection.Set(b.Named("Pine"));
    const Uuid pine = b.scene.GetUuid(b.Named("Pine"));
    const std::vector<Entity> keep{ b.Named("Trees"), Entity() };
    const Uuid trees = b.scene.GetUuid(keep[0]);

    // what is chosen is asked for by kind; nothing chosen: nothing happens
    Assets::AssetKind asked = Assets::AssetKind::Other;
    b.ctx.sceneAssets.SetPicker([&](Assets::AssetKind k) { asked = k; return std::string(); });
    b.ctx.sceneAssets.AskWhereIs(*b.Asset("oak.glb"));
    CHECK(asked == Assets::AssetKind::Model && !b.ctx.sceneAssets.IsPending());

    // refused, and the scene is as it was: no such file, another kind, one that cannot be read
    const std::string stored = b.Asset("oak.glb")->stored, there = U(b.folder / "models/trees/oak/oak.glb");
    b.ctx.sceneAssets.Replace(stored, b.away + "/nothing.glb");             CHECK(!b.Do().ok);
    b.ctx.sceneAssets.Replace(stored, b.root + "/assets/wall.png");         CHECK(!b.Do().ok);
    b.disk->unreadable = { there };
    b.ctx.sceneAssets.Replace(stored, there);                               CHECK(!b.Do().ok);
    b.disk->unreadable.clear();
    CHECK(!b.ctx.sceneAssets.IsPending() && SceneSerializer::Save(b.scene, *b.disk).text == opened);

    // found: the pine, which was moved with it, too; the selection stays
    b.ctx.sceneAssets.SetPicker([&](Assets::AssetKind) { return there; });
    b.ctx.sceneAssets.AskWhereIs(*b.Asset("oak.glb"));
    const auto r = b.Do(keep);
    CHECK(r.ok && r.changed && b.ctx.sceneAssets.MissingCount() == 0 && UnloadedAssets::In(b.scene).empty());
    CHECK(b.ctx.selection.Count() == 1 && b.scene.GetUuid(b.ctx.selection.Get()) == pine && r.kept.size() == 2 && b.scene.GetUuid(r.kept[0]) == trees && !r.kept[1].IsValid());
    CHECK(b.Named("Pine").Has<MeshRendererComponent>() && !b.Named("Pine").Has<UnloadedComponent>());
    CHECK(b.Asset("pine.glb") && b.Asset("pine.glb")->path == U(b.folder / "models/trees/pine/pine.glb"));

    // one step: undone, redone
    CHECK(b.history.Undo(b.ctx, *b.disk).ok);
    b.ctx.sceneState = b.history.State(); b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 2 && SceneSerializer::Save(b.scene, *b.disk).text == opened);
    CHECK(b.history.Redo(b.ctx, *b.disk).ok);
    b.ctx.sceneState = b.history.State(); b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 0);

    // a picture renamed, inside the project: named from the project's folder again
    fs::rename(P(b.root + "/assets/wall.png"), P(b.root + "/assets/brick.png"));
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 1);
    b.ctx.sceneAssets.Replace("assets/wall.png", b.root + "/assets/brick.png");
    CHECK(b.Do().ok && b.ctx.sceneAssets.MissingCount() == 0 && SceneSerializer::Save(b.scene, *b.disk).text.find("\"assets/brick.png\"") != std::string::npos);
}

// A model that is only in a prefab; a prefab that cannot be written changes nothing.
static void InAPrefab()
{
    Bench b;
    b.Open(b.SceneText());
    CHECK(Prefabs::Make(b.scene, b.Named("Pine"), "assets/prefabs/pine.dxprefab", *b.disk).ok);
    CHECK(Prefabs::Place(b.scene, "assets/prefabs/pine.dxprefab", *b.disk).IsValid());
    const std::string text = SceneSerializer::Save(b.scene, *b.disk).text;
    CHECK(text.find("pine.glb") == std::string::npos);                     // (the file of the scene says the prefab only)
    fs::rename(P(b.away + "/trees/pine/pine.glb"), P(b.away + "/fir.glb"));
    b.Open(text);
    CHECK(b.ctx.sceneAssets.MissingCount() == 1 && b.Asset("pine.glb") && b.Asset("pine.glb")->users.size() == 2 && b.Asset("pine.dxprefab"));
    b.disk->readOnly = true;
    b.ctx.sceneAssets.Replace(b.Asset("pine.glb")->stored, b.away + "/fir.glb");
    CHECK(!b.Do().ok && b.ctx.sceneAssets.MissingCount() == 1);
    b.disk->readOnly = false;
    b.ctx.sceneAssets.Replace(b.Asset("pine.glb")->stored, b.away + "/fir.glb");
    CHECK(b.Do().ok && b.ctx.sceneAssets.MissingCount() == 0 && UnloadedAssets::In(b.scene).empty());
    std::string prefab;
    CHECK(b.disk->ReadProjectFile("assets/prefabs/pine.dxprefab", prefab) && prefab.find("fir.glb") != std::string::npos && prefab.find("pine.glb") == std::string::npos);
    CHECK(b.history.Undo(b.ctx, *b.disk).ok && b.disk->ReadProjectFile("assets/prefabs/pine.dxprefab", prefab) && prefab.find("pine.glb") != std::string::npos);

    // the prefab itself is gone
    fs::rename(P(b.root + "/assets/prefabs/pine.dxprefab"), P(b.root + "/assets/pine2.dxprefab"));
    b.Open(text);
    CHECK(b.Asset("pine.dxprefab") && b.Asset("pine.dxprefab")->missing && b.Asset("pine.dxprefab")->users.size() == 2);
    b.ctx.sceneAssets.Replace("assets/prefabs/pine.dxprefab", b.root + "/assets/pine2.dxprefab");
    CHECK(b.Do().ok && Prefabs::Copies(b.scene, "assets/pine2.dxprefab").size() == 2);
}

static void TheBrowser()
{
    Bench b;
    const std::string text = b.SceneText();
    fs::remove(P(b.away + "/trees/pine/pine.glb"));
    fs::remove(P(b.root + "/assets/horse.fbx"));
    b.Open(text);
    b.Draw(3);
    CHECK(!b.panel.ShowsUsed());
    const size_t local = b.panel.VisibleAssetCount();
    b.Look("local");
    b.panel.ShowUsed(true);
    b.Draw(3);
    CHECK(b.panel.ShowsUsed() && b.panel.VisibleFolderCount() == 0 && b.panel.VisibleAssetCount() == b.ctx.sceneAssets.All().size());
    b.panel.SelectPath("horse.fbx");
    b.Look("used");
    b.panel.SelectPath(b.away + "/trees/oak/oak.glb");
    b.Look("outside");
    b.panel.SetSearch("pine");
    b.Draw(3);
    CHECK(b.panel.VisibleAssetCount() == 1);
    // double click on one that is missing asks where it is
    std::string wanted;
    b.File(b.away + "/moved/pine.glb");
    b.ctx.sceneAssets.SetPicker([&](Assets::AssetKind) { return b.away + "/moved/pine.glb"; });
    CHECK(!b.panel.Activate(b.ctx, "nothing"));
    CHECK(b.panel.Activate(b.ctx, b.away + "/trees/pine/pine.glb") && b.ctx.sceneAssets.IsPending());
    CHECK(b.Do().ok && b.ctx.sceneAssets.MissingCount() == 1);
    b.panel.SetSearch("");
    b.panel.OpenFolder("");
    b.Draw(3);
    CHECK(!b.panel.ShowsUsed() && b.panel.VisibleAssetCount() == local);

    // an asset field's "show": in its folder when it is in the assets folder, else among the scene's
    b.panel.Reveal("assets/unused.png");
    b.Draw(3);
    CHECK(!b.panel.ShowsUsed() && b.panel.SelectedPath() == "unused.png" && b.panel.TakeShowRequest());
    b.panel.Reveal(b.away + "/trees/oak/oak.glb");
    b.Draw(3);
    CHECK(b.panel.ShowsUsed() && b.panel.SelectedPath() == b.away + "/trees/oak/oak.glb");
    b.panel.Reveal("assets/horse.fbx");
    b.Draw(3);
    CHECK(b.panel.ShowsUsed() && b.panel.SelectedPath() == "horse.fbx");
}

static void TheInspector()
{
    Bench b;
    const std::string text = b.SceneText();
    fs::remove(P(b.root + "/assets/horse.fbx"));
    fs::remove(P(b.root + "/assets/wall.png"));
    fs::remove(P(b.away + "/trees/oak/oak.glb"));
    b.Open(text);
    b.inspect = true;
    for (const char* name : { "Body", "Horse", "Bark box", "Wall", "Land", "Trees" })
    {
        b.ctx.selection.Set(b.Named(name));
        b.Draw(3);
        b.Look(name);
    }
    CHECK(SceneSerializer::Save(b.scene, *b.disk).warnings.empty());
}

// What the user is told: about this scene, about a file that is there but is not quite the same, and about one that is back.
static void WhatIsSaid()
{
    Bench b;
    const std::string text = b.SceneText();
    fs::remove(P(b.root + "/assets/horse.fbx"));
    fs::remove(P(b.root + "/assets/wall.png"));
    b.Open(text);
    CHECK(b.ctx.sceneAssets.MissingCount() == 2 && !b.ctx.notice.empty());
    // another scene, with fewer files missing: said again, and nothing of the first one is left
    b.File(b.root + "/assets/horse.fbx");
    b.ctx.notice.clear();
    b.ctx.sceneAssets.SceneReplaced();
    CHECK(b.ctx.sceneAssets.MissingCount() == 0 && b.ctx.sceneAssets.All().empty());
    b.Open(text);
    CHECK(b.ctx.sceneAssets.MissingCount() == 1 && !b.ctx.notice.empty());
    b.ctx.notice.clear();
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.notice.empty());                                          // once

    // a model that is back is offered, also when a picture that its materials name is not
    fs::remove(P(b.root + "/assets/horse.fbx"));
    fs::remove(P(b.root + "/assets/scratches.png"));
    b.Open(text);
    b.File(b.root + "/assets/horse.fbx");
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.Asset("horse.fbx")->notLoaded);
    b.File(b.root + "/assets/scratches.png");
    b.Open(text);

    // the picture is back: its field takes the same file again
    b.File(b.root + "/assets/wall.png");
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.NotLoadedCount() == 1 && b.Asset("wall.png")->notLoaded);
    b.inspect = true;
    b.ctx.selection.Set(b.Named("Wall"));
    b.Draw(3);
    b.Look("picture is back");
    b.ctx.sceneAssets.LoadAgain();
    CHECK(b.Do().ok && b.ctx.sceneAssets.NotLoadedCount() == 0);

    // a model with fewer parts
    b.disk->ResolveModel("assets/horse.fbx")->meshes.resize(1);
    CHECK(SceneSerializer::Load(text, b.scene, *b.disk).ok);
    TransformSystem::Update(b.scene);
    b.ctx.sceneAssets.SceneReplaced();
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.MissingCount() == 0 && b.ctx.sceneAssets.NotLoadedCount() == 0 && b.Asset("horse.fbx")->lacks);
    b.ctx.selection.Set(b.Named("Tail"));
    b.Look("lacks a part");
    b.inspect = false;
    b.panel.ShowUsed(true);
    b.panel.SelectPath("horse.fbx");
    b.Look("lacks a part, browser");

    // made again under its own name, whole: it is read anew
    b.ctx.sceneAssets.LoadAgain();
    CHECK(b.Do().ok && b.disk->again == std::vector<std::string>{ "assets/horse.fbx" } && !b.Asset("horse.fbx")->lacks);
}

// A file that is there, and was, but makes no sense: said as that, and another one can be chosen.
static void NotReadable()
{
    Bench b;
    const std::string text = b.SceneText();
    fs::remove(P(b.root + "/assets/wall.png"));
    b.Open(text);
    CHECK(b.Asset("wall.png")->missing && !b.Asset("wall.png")->unreadable);
    b.ctx.sceneAssets.SceneReplaced();
    b.File(b.root + "/assets/wall.png");                                   // (nothing knows that it was away: as one that opened badly)
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.UnreadableCount() == 1 && b.ctx.sceneAssets.NotLoadedCount() == 0 && b.Asset("wall.png")->unreadable);
    b.panel.ShowUsed(true);
    b.panel.SelectPath("wall.png");
    b.Look("not readable");
    b.ctx.sceneAssets.LoadAgain();
    CHECK(b.Do().ok && b.ctx.sceneAssets.UnreadableCount() == 0);
}

// One that was only found beside the chosen file, and cannot be read, is no reason to refuse the chosen one.
static void ABrokenNeighbour()
{
    Bench b;
    const std::string text = b.SceneText();
    fs::rename(P(b.away), P(U(b.folder / "models")));
    b.Open(text);
    CHECK(b.ctx.sceneAssets.MissingCount() == 2);
    b.disk->unreadable = { U(b.folder / "models/trees/pine/pine.glb") };
    b.ctx.sceneAssets.Replace(b.Asset("oak.glb")->stored, U(b.folder / "models/trees/oak/oak.glb"));
    const auto r = b.Do();
    CHECK(r.ok && r.changed && !r.warnings.empty() && b.ctx.sceneAssets.MissingCount() == 1 && b.Asset("pine.glb")->missing && !b.Asset("oak.glb")->missing);
}

// What lies outside is copied in, and the scene uses the copies: one step; the originals stay.
static void CopiedIn()
{
    Bench b;
    const std::string sky = b.away + "/noon.hdr", lamp = b.away + "/lamp.dxprefab";
    std::string text = b.SceneText();
    b.File(sky);
    b.Open(text);
    // a prefab from outside, which names a model from outside
    CHECK(Prefabs::Make(b.scene, b.Named("Pine"), lamp, *b.disk).ok);
    { SceneEnvironment e = b.scene.GetEnvironment(); e.sky = SceneEnvironment::Sky::Image; e.imagePath = sky; b.scene.SetEnvironment(e); }
    CHECK(b.history.Record(b.scene, *b.disk).ok);
    b.ctx.sceneState = b.history.State();
    b.ctx.sceneAssets.UpdateNow(b.ctx);
    const std::string before = SceneSerializer::Save(b.scene, *b.disk).text;
    for (const SceneAsset& a : b.ctx.sceneAssets.All()) if (a.outside) std::printf("    outside: %s\n", a.path.c_str());
    CHECK(b.ctx.sceneAssets.OutsideCount() == 4);
    b.panel.ShowUsed(true);
    b.panel.SelectPath(b.away + "/trees/oak/oak.glb");
    b.Look("outside the project");

    const auto wait = [&] { for (int i = 0; i < 3000 && !b.ctx.sceneAssets.HasCopies() && b.ctx.sceneAssets.CopyingCount(); ++i) { b.ctx.sceneAssets.Update(b.ctx, false); std::this_thread::sleep_for(std::chrono::milliseconds(1)); } };
    b.ctx.sceneAssets.CopyAllIn(b.ctx);
    b.ctx.sceneAssets.CopyAllIn(b.ctx);                                    // (an impatient second click)
    CHECK(b.ctx.sceneAssets.CopyingCount() == 4 && !b.ctx.sceneAssets.IsPending() && b.ctx.sceneAssets.IsCopying(sky));
    wait();
    CHECK(b.ctx.sceneAssets.HasCopies() && SceneSerializer::Save(b.scene, *b.disk).text == before);
    b.ctx.selection.Set(b.Named("Trees"));
    const auto r = b.Do();
    CHECK(r.ok && r.changed && r.message.find("4 files are in the project now") == 0 && b.ctx.sceneAssets.OutsideCount() == 0 && !b.ctx.sceneAssets.HasCopies());
    CHECK(b.ctx.sceneAssets.MissingCount() == 0 && UnloadedAssets::In(b.scene).empty() && b.ctx.selection.Get() == b.Named("Trees"));
    const std::string after = SceneSerializer::Save(b.scene, *b.disk).text;
    CHECK(after.find(b.away) == std::string::npos && b.scene.GetEnvironment().imagePath == "assets/skies/noon.hdr");
    CHECK(b.Asset("assets/models/oak.glb") && b.Asset("assets/models/pine.glb") && b.Asset("assets/prefabs/lamp.dxprefab"));
    std::string prefab, original;
    CHECK(b.disk->ReadProjectFile("assets/prefabs/lamp.dxprefab", prefab) && prefab.find("assets/models/pine.glb") != std::string::npos && prefab.find(b.away) == std::string::npos);
    CHECK(b.disk->ReadProjectFile(lamp, original) && original.find(b.away) != std::string::npos);                  // (the original is somebody else's)
    CHECK(Prefabs::Copies(b.scene, "assets/prefabs/lamp.dxprefab").size() == 1);

    CHECK(b.history.Undo(b.ctx, *b.disk).ok && SceneSerializer::Save(b.scene, *b.disk).text == before);
    b.ctx.sceneState = b.history.State(); b.ctx.sceneAssets.UpdateNow(b.ctx);
    CHECK(b.ctx.sceneAssets.OutsideCount() == 4);
    // again: the copies are there, nothing is copied twice
    b.ctx.sceneAssets.CopyIn(b.ctx, { b.away + "/trees/oak/oak.glb" });
    wait();
    CHECK(b.Do().ok && b.Asset("assets/models/oak.glb") && !fs::exists(P(b.root + "/assets/models/oak 2.glb")) && b.ctx.sceneAssets.OutsideCount() == 3);

    // one that cannot be read from its new place: the scene keeps the original, and so do the others get theirs
    // (the prefab outside names the pine: it comes along, and is not written where it is)
    b.disk->unreadable = { "assets/models/pine.glb" };
    fs::remove(P(b.root + "/assets/prefabs/lamp.dxprefab"));               // (the one from before names it)
    b.ctx.sceneAssets.CopyIn(b.ctx, { b.away + "/trees/pine/pine.glb", sky });
    wait();
    const auto half = b.Do();
    CHECK(half.ok && !half.warnings.empty() && b.Asset("trees/pine/pine.glb") && b.scene.GetEnvironment().imagePath == "assets/skies/noon.hdr");
    b.ctx.sceneAssets.CopyIn(b.ctx, { b.away + "/trees/pine/pine.glb" });
    wait();
    const std::string kept = SceneSerializer::Save(b.scene, *b.disk).text;
    CHECK(!b.Do().ok && SceneSerializer::Save(b.scene, *b.disk).text == kept);

    // one of them cannot be copied: said together with what could
    b.disk->unreadable.clear();
    const fs::path cut = P(b.away + "/trees/pine/pine.glb"), aside = P(b.away + "/trees/pine/aside.tmp");
    CHECK(b.history.Undo(b.ctx, *b.disk).ok);
    b.ctx.sceneState = b.history.State(); b.ctx.sceneAssets.UpdateNow(b.ctx);
    fs::rename(cut, aside);
    CHECK(b.ctx.sceneAssets.TakeNewFiles() && !b.ctx.sceneAssets.TakeNewFiles());
    b.ctx.sceneAssets.CopyIn(b.ctx, { b.away + "/trees/pine/pine.glb", sky });
    CHECK(b.ctx.sceneAssets.IsCopying(lamp));                              // (the prefab that names the pine)
    // an undo meanwhile: they wait while something can be redone, and it is said once
    b.ctx.sceneAssets.HoldCopies();
    wait();
    b.ctx.notice.clear();
    CHECK(b.ctx.sceneAssets.TakeNewFiles() == false && b.ctx.sceneAssets.CopiesWait(b.ctx, true) && !b.ctx.notice.empty() && !b.ctx.sceneAssets.CopiesWait(b.ctx, false));
    b.ctx.notice.clear();
    CHECK(b.ctx.sceneAssets.CopiesWait(b.ctx, true) && b.ctx.notice.empty());
    b.ctx.sceneAssets.CopyIn(b.ctx, { sky });                              // asked for again: now it is wanted
    CHECK(!b.ctx.sceneAssets.CopiesWait(b.ctx, true) && b.ctx.sceneAssets.HasCopies());
    const auto partly = b.Do();
    CHECK(partly.ok && partly.message.find("could not be copied") != std::string::npos && !partly.warnings.empty());
    fs::rename(aside, cut);
    CHECK(b.history.Undo(b.ctx, *b.disk).ok);
    b.ctx.sceneState = b.history.State(); b.ctx.sceneAssets.UpdateNow(b.ctx);

    // another scene is opened while it is copied: that one is left alone
    b.disk->unreadable.clear();
    b.ctx.sceneAssets.CopyIn(b.ctx, { b.away + "/trees/pine/pine.glb" });
    b.ctx.sceneAssets.SceneReplaced();
    for (int i = 0; i < 100; ++i) { b.ctx.sceneAssets.Update(b.ctx, false); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(!b.ctx.sceneAssets.HasCopies() && b.ctx.sceneAssets.CopyingCount() == 0);
    CHECK(b.disk->ReadProjectFile(lamp, prefab) && prefab == original);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0) g_look = argv[2];
    struct { const char* name; void (*run)(); } tests[] = { { "the list", TheList }, { "a file is found again", Found }, { "files in a prefab", InAPrefab },
        { "what is said", WhatIsSaid }, { "a broken neighbour", ABrokenNeighbour }, { "not readable", NotReadable }, { "copied into the project", CopiedIn }, { "the Content Browser on it", TheBrowser }, { "the Inspector on what is missing", TheInspector } };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.run();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "All tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
