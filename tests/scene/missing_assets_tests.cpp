// Files a scene names: finding and replacing the names (AssetReferences), and a scene that is opened while files are away: nothing of it is
// lost when it is saved, and it is whole again when they are back. No GPU, no files: a bridge that knows what is "there".
#include "FakeProject.h"
#include "assets/AssetReferences.h"
#include "game/BuiltinComponents.h"
#include "resources/material/Material.h"
#include "scene/ComponentRegistry.h"
#include "scene/Scene.h"
#include "scene/SceneSnapshot.h"
#include "scene/UnloadedAssets.h"
#include "scene/prefab/Prefab.h"
#include "scene/prefab/PrefabLibrary.h"
#include "scene/rock/RockAsset.h"
#include "serialization/Json.h"
#include <cstdio>

using namespace DXEngine;
using namespace FakeFiles;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static std::string Text(Scene& scene, Project& project, bool snapshot = false)
{
    const auto saved = SceneSerializer::Save(scene, project, { .snapshot = snapshot });
    for (const std::string& w : saved.warnings) std::printf("    save: %s\n", w.c_str());
    CHECK(saved.warnings.empty());
    return saved.text;
}
static size_t Open(const std::string& text, Scene& scene, Project& project)
{
    const auto r = SceneSerializer::Load(text, scene, project);
    CHECK(r.ok);
    for (const std::string& w : r.warnings) std::printf("    load: %s\n", w.c_str());
    CHECK(r.warnings.empty());                                      // nothing dropped: what is away is kept
    return r.missing.size();
}
static bool Same(const std::string& a, const std::string& b)
{
    if (a == b) return true;
    size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) ++i;
    const size_t from = i > 200 ? i - 200 : 0;
    std::printf("    texts differ:\n--- was\n%s\n--- now\n%s\n", a.substr(from, 500).c_str(), b.substr(from, 500).c_str());
    return false;
}
static Entity Named(Scene& scene, const std::string& name)
{
    for (const auto [id, n] : scene.Registry().view<NameComponent>().each()) if (n.name == name) return scene.Wrap(id);
    return {};
}
static bool Has(const std::string& text, const char* what) { return text.find(what) != std::string::npos; }

// ------------------------------------------------------------------------------------------------ the names in a text
static void TestReferences()
{
    const Json::Value doc = Json::Parse(R"({
        "materials": [ { "ref": "model/D:/downloads/oak.glb#material/1", "name": "assets/not a file.png", "textures": { "Diffuse": "assets/bark.png", "Normal": null } } ],
        "entities": [ { "id": "a.b", "name": "horse.fbx", "meshRenderer": { "mesh": "model/assets/horse.fbx#mesh/0", "materials": [ null, { "material": 0 } ] },
                        "terrain": { "source": "data", "dataId": "00ff", "layers": [ { "name": "x.png", "albedo": "engine:content/grass.jpg", "roughness": 0.5 } ] },
                        "animator": { "model": "assets/horse.fbx", "mode": "loop" }, "note": "Well done. Go on", "screenText": { "text": "Read letter.png" }, "cube": { "mesh": "primitive/cube?size=1.5" } } ],
        "environment": { "sky": { "type": "cube", "faces": [ "a.png" ] }, "cube": "cube:1.png|2.png|3.png|4.png|5.png|6.png" } })").value;
    std::vector<std::string> certain, maybe;
    size_t grounds = 0;
    AssetReferences::ForEach(doc, [&](const AssetReferences::Reference& r) { (r.certain ? certain : maybe).push_back(r.file); grounds += r.ground; });
    CHECK((certain == std::vector<std::string>{ "D:/downloads/oak.glb", "assets/horse.fbx", "terrains/00ff.terrain", "engine:content/grass.jpg", "1.png", "2.png", "3.png", "4.png", "5.png", "6.png" }));
    CHECK((maybe == std::vector<std::string>{ "assets/bark.png", "assets/horse.fbx", "Well done. Go on", "a.png" }));
    CHECK(grounds == 1);
    CHECK(AssetReferences::LooksLikeAsset("a/b.FBX") && AssetReferences::LooksLikeAsset("x.dxrock") && AssetReferences::LooksLikeAsset("x.dxprefab") && !AssetReferences::LooksLikeAsset("Well done. Go on")
          && !AssetReferences::LooksLikeAsset(".png") && !AssetReferences::LooksLikeAsset("a.png/b") && !AssetReferences::LooksLikeAsset("1.5"));

    // the same answer: the same document; other names: only those, in every form
    CHECK(AssetReferences::Rewrite(doc, [](const auto& r) { return r.file; }).Dump() == doc.Dump());
    const Json::Value moved = AssetReferences::Rewrite(doc, [](const auto& r) { return r.file == "assets/horse.fbx" ? std::string("D:/new/mare.glb") : r.file == "3.png" ? std::string("z.png") : r.file; });
    const Json::Value& e = moved["entities"].At(0);
    CHECK(e["meshRenderer"]["mesh"].AsString() == "model/D:/new/mare.glb#mesh/0" && e["animator"]["model"].AsString() == "D:/new/mare.glb" && e["name"].AsString() == "horse.fbx");
    CHECK(moved["environment"]["cube"].AsString() == "cube:1.png|2.png|z.png|4.png|5.png|6.png");
    CHECK(e["terrain"].SameAs(doc["entities"].At(0)["terrain"]) && moved["materials"].SameAs(doc["materials"]));

    // the picture a terrain is made from is a file; the one it was made from before it was sculpted is not needed
    for (const char* source : { "heightmap", "data" })
    {
        size_t named = 0;
        AssetReferences::ForEach(Json::Parse(std::string(R"({ "terrain": { "heightmap": "assets/hills.png", "source": ")") + source + "\" } }").value,
                                 [&](const AssetReferences::Reference& r) { named += r.file == "assets/hills.png"; });
        CHECK(named == (std::string(source) == "heightmap" ? 1u : 0u));
    }
}

// Opened with files away, saved, opened with the files back: the same file as if nothing had been.
static void TestNothingIsLost()
{
    Project p;
    Scene scene;
    Build(scene, p);
    const std::string whole = Text(scene, p);
    { Scene again; CHECK(Open(whole, again, p) == 0 && Same(whole, Text(again, p))); }

    const std::vector<std::set<std::string>> cases = {
        { "assets/horse.fbx" }, { "D:/downloads/oak.glb" }, { "assets/wall.png" }, { "assets/scratches.png" }, { "assets/rock.png", "assets/rock_height.png" }, { "ground" },
        { "assets/horse.fbx", "D:/downloads/oak.glb", "assets/wall.png", "assets/scratches.png", "assets/rock.png", "assets/rock_height.png", "ground" } };
    for (const auto& away : cases)
    {
        std::printf("    away: %s%s\n", away.begin()->c_str(), away.size() > 1 ? " ..." : "");
        p.away = away;
        Scene broken;
        CHECK(Open(whole, broken, p) > 0);                                       // said
        CHECK(!UnloadedAssets::In(broken).empty());
        const std::string saved = Text(broken, p);
        for (const std::string& file : away) if (file != "ground") CHECK(Has(saved, file.c_str()));

        // opened and saved again and again: the same text; an undo step puts the same back
        Scene second;
        Open(saved, second, p);
        CHECK(Same(saved, Text(second, p)));
        const std::string step = Text(second, p, true);
        CHECK(SceneSnapshot::RestoreText(step, second, p).ok && Same(step, Text(second, p, true)));

        p.away.clear();
        Scene back;
        CHECK(Open(saved, back, p) == 0);
        CHECK(UnloadedAssets::In(back).empty());
        CHECK(back.EntityCount() == scene.EntityCount());
        Entity body = Named(back, "Body"), tail = Named(back, "Tail"), other = Named(back, "Other tail");
        CHECK(body.Has<MeshRendererComponent>() && tail.Has<MeshRendererComponent>() && other.Has<MeshRendererComponent>() && Named(back, "Horse").Has<AnimatorComponent>());
        CHECK(!body.Has<UnloadedComponent>());
        if (body.Has<MeshRendererComponent>() && other.Has<MeshRendererComponent>())
        {
            const auto& m = body.Get<MeshRendererComponent>();
            CHECK(!m.castsShadows && m.materials.size() == 1 && m.materials[0]->GetRoughness() == 0.35f && m.materials[0]->GetTexture(TextureSlot::Normal));
            CHECK(m.materials[0] == tail.Get<MeshRendererComponent>().materials[0]);                 // what shared a material shares it again
            CHECK(m.materials[0] != other.Get<MeshRendererComponent>().materials[0]);                // and what did not, does not
        }
        // The same things, in the same words; the numbers in the material table may be others: compared without it.
        const auto plain = [](const std::string& text) { return Json::Parse(text).value["materials"].Size(); };
        CHECK(plain(whole) == plain(Text(back, p)));
        Scene third;
        const std::string final = Text(back, p);
        CHECK(Open(final, third, p) == 0 && Same(final, Text(third, p)));
        if (!away.count("assets/horse.fbx") && !away.count("ground")) CHECK(Same(whole, final));
    }
}

static void TestStandIns()
{
    Project p;
    Scene scene;
    Build(scene, p);
    const std::string whole = Text(scene, p);
    p.away = { "D:/downloads/oak.glb", "assets/scratches.png" };
    Scene broken;
    Open(whole, broken, p);

    // drawn as without them: the mesh's own look; the override's texture that is away leaves the model's
    const auto& box = Named(broken, "Bark box").Get<MeshRendererComponent>();
    CHECK(box.materials.size() == 1 && box.materials[0] && !box.materials[0]->GetStandsFor().empty() && box.materials[0]->GetName() == "own" && box.materials[0]->GetMetallic() != 0.25f);
    const auto& body = Named(broken, "Body").Get<MeshRendererComponent>();
    CHECK(body.materials[0]->GetMissingTexture(TextureSlot::Normal) == "assets/scratches.png" && !body.materials[0]->GetTexture(TextureSlot::Normal));

    // a duplicate has it too, and is one object of its own when the file is back
    Entity copy = broken.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(broken, Named(broken, "Bark box").Id(), broken, copy.Id());
    const std::string saved = Text(broken, p);
    p.away.clear();
    Scene back;
    CHECK(Open(saved, back, p) == 0);
    const auto a = Named(back, "Bark box").Get<MeshRendererComponent>().materials[0], b = Named(back, "Copy").Get<MeshRendererComponent>().materials[0];
    CHECK(a && b && a != b && a->GetMetallic() == 0.25f && b->GetMetallic() == 0.25f && a->GetParent() == b->GetParent());

    // another texture chosen, or taken away: the missing one is forgotten
    body.materials[0]->SetTexture(TextureSlot::Normal, nullptr);
    CHECK(body.materials[0]->GetMissingTexture(TextureSlot::Normal).empty());
    Named(broken, "Other tail").Get<MeshRendererComponent>().materials[0]->SetTexture(TextureSlot::Normal, nullptr);
    CHECK(!Has(Text(broken, p), "scratches.png"));
}

// Something put on the entity by hand counts, not what could not be loaded; what is copied has it as well.
static void TestReplacedByHand()
{
    Project p;
    Scene scene;
    Build(scene, p);
    const std::string whole = Text(scene, p);
    p.away = { "assets/horse.fbx" };
    Scene broken;
    Open(whole, broken, p);
    Entity body = Named(broken, "Body"), horse = Named(broken, "Horse");
    CHECK(body.Has<UnloadedComponent>() && !body.Has<MeshRendererComponent>() && horse.Has<UnloadedComponent>() && !horse.Has<AnimatorComponent>());
    Entity copy = broken.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(broken, body.Id(), broken, copy.Id());
    CHECK(copy.Has<UnloadedComponent>());
    MeshRendererComponent box;
    box.mesh = p.primitives["primitive/cube"];
    body.Add<MeshRendererComponent>(box);
    const Json::Value doc = Json::Parse(Text(broken, p)).value;
    size_t cubes = 0, parts = 0;
    for (size_t i = 0; i < doc["entities"].Size(); ++i)
    {
        const Json::Value& e = doc["entities"].At(i);
        if (e["name"].AsString() == "Body") cubes += e["meshRenderer"]["mesh"].AsString() == "primitive/cube";
        if (e["name"].AsString() == "Copy") parts += e["meshRenderer"]["mesh"].AsString() == "model/assets/horse.fbx#mesh/0";
    }
    CHECK(cubes == 1 && parts == 1);
}

// The scene's text with another name in it: the way a file that was moved is found.
static void TestFoundElsewhere()
{
    Project p;
    Scene scene;
    Build(scene, p);
    const std::string whole = Text(scene, p);
    p.away = { "assets/horse.fbx" };
    Scene broken;
    Open(whole, broken, p);
    p.AddModel("E:/moved/horse.fbx");
    const std::string text = AssetReferences::Rewrite(Json::Parse(Text(broken, p, true)).value, [](const auto& r) { return r.file == "assets/horse.fbx" ? std::string("E:/moved/horse.fbx") : r.file; }).Dump(2);
    CHECK(SceneSnapshot::RestoreText(text, broken, p).ok);
    CHECK(UnloadedAssets::In(broken).empty() && Named(broken, "Body").Has<MeshRendererComponent>() && Named(broken, "Horse").Has<AnimatorComponent>());
    CHECK(Named(broken, "Body").Get<MeshRendererComponent>().materials[0]->GetParent() == p.models["E:/moved/horse.fbx"]->materials[0]);
    CHECK(!Has(Text(broken, p), "assets/horse.fbx"));
}

static void TestPrefab()
{
    Project p;
    Scene scene;
    Build(scene, p);
    const char* file = "assets/prefabs/horse.dxprefab";
    CHECK(Prefabs::Make(scene, Named(scene, "Horse"), file, p).ok);
    CHECK(Prefabs::Place(scene, file, p).IsValid());
    const std::string whole = Text(scene, p), prefab = p.files[file];
    p.away = { "assets/horse.fbx", "assets/scratches.png" };
    p.Prefabs().Forget();
    Scene broken;
    CHECK(Open(whole, broken, p) > 0);
    CHECK(Prefabs::Copies(broken, file).size() == 2);
    for (Entity copy : Prefabs::Copies(broken, file))
    {
        const auto changes = Prefabs::Changes(broken, copy, p);
        for (const auto& c : changes) std::printf("    a change: %s %s\n", c.name.c_str(), c.path.c_str());
        CHECK(changes.empty());                                                 // missing on both sides: nothing of the copy's own
    }
    CHECK(Same(whole, Text(broken, p)));
    // updated while the files are away: the prefab keeps their names
    Named(broken, "Tail").Get<TransformComponent>().position.y = 3.0f;
    CHECK(Prefabs::Update(broken, Prefabs::Copies(broken, file)[0], p).ok);
    CHECK(Has(p.files[file], "model/assets/horse.fbx#mesh/1") && Has(p.files[file], "assets/scratches.png"));
    p.away.clear();
    p.Prefabs().Forget();
    Scene back;
    CHECK(Open(Text(broken, p), back, p) == 0 && Named(back, "Tail").Has<MeshRendererComponent>());
}

// Prefabs::RenameFiles: the scene and its prefabs name the file at its new place, a prefab that was moved is found, and Undo takes it back.
static void RenameFilesWith(const char* inner)
{
    const auto to = [](std::string from, std::string now) { return [=](const AssetReferences::Reference& r) { return r.file == from ? now : r.file; }; };
    const char* file = "assets/prefabs/horse.dxprefab";
    Project p;
    Scene scene;
    Build(scene, p);
    CHECK(Prefabs::Make(scene, Named(scene, "Tail"), inner, p).ok);              // a prefab inside a prefab
    CHECK(Prefabs::Make(scene, Named(scene, "Horse"), file, p).ok);
    Entity second = Prefabs::Place(scene, file, p);
    CHECK(second.IsValid());
    second.Get<TransformComponent>().position = { 7, 0, 0 };
    scene.CreateEntity("Added", second);                          // the copy's own
    const std::string whole = Text(scene, p);
    const size_t count = scene.EntityCount();

    p.away = { "assets/horse.fbx" };
    p.Prefabs().Forget();
    Scene broken;
    Open(whole, broken, p);
    const std::string before = Text(broken, p, true), oldFile = p.files[file], oldInner = p.files[inner];
    p.AddModel("E:/moved/horse.fbx");
    std::vector<std::string> changed;
    CHECK(Prefabs::RenameFiles(broken, to("assets/horse.fbx", "E:/moved/horse.fbx"), p, &changed).ok);
    CHECK(changed.size() == 2 && !Has(p.files[file], "assets/horse.fbx") && !Has(p.files[inner], "assets/horse.fbx") && Has(p.files[inner], "E:/moved/horse.fbx"));
    CHECK(UnloadedAssets::In(broken).empty() && broken.EntityCount() == count && !Has(Text(broken, p, true), "assets/horse.fbx"));
    CHECK(Prefabs::Copies(broken, file).size() == 2 && Prefabs::Copies(broken, inner).size() == 2);
    for (Entity copy : Prefabs::Copies(broken, file))
    {
        const auto changes = Prefabs::Changes(broken, copy, p);
        for (const auto& c : changes) std::printf("    a change: %s %s\n", c.name.c_str(), c.path.c_str());
        CHECK(changes.size() == (Named(broken, "Added").IsValid() && broken.GetParent(Named(broken, "Added")) == copy ? 1u : 0u));
    }
    const std::string after = Text(broken, p, true);
    CHECK(SceneSnapshot::RestoreText(before, broken, p).ok && p.files[file] == oldFile && p.files[inner] == oldInner && !UnloadedAssets::In(broken).empty());     // Undo
    CHECK(SceneSnapshot::RestoreText(after, broken, p).ok && Has(p.files[inner], "E:/moved/horse.fbx") && UnloadedAssets::In(broken).empty());                // Redo

    // the inner prefab itself was moved: the copies are whole again
    p.away.clear();
    p.files["assets/other/tail.dxprefab"] = p.files[inner];
    const std::string now = Text(broken, p);
    p.away = { inner };
    p.Prefabs().Forget();
    Scene lost;
    CHECK(Open(now, lost, p) > 0 && !UnloadedAssets::In(lost).empty());
    CHECK(Prefabs::RenameFiles(lost, to(inner, "assets/other/tail.dxprefab"), p).ok);
    CHECK(UnloadedAssets::In(lost).empty() && lost.EntityCount() == count && Prefabs::Copies(lost, "assets/other/tail.dxprefab").size() == 2);
    // ... and the outer one
    p.away.clear();
    p.files["assets/other/horse.dxprefab"] = p.files[file];
    const std::string then = Text(lost, p);
    p.away = { file };
    p.Prefabs().Forget();
    Scene gone;
    CHECK(Open(then, gone, p) > 0 && gone.EntityCount() < count);
    CHECK(Prefabs::RenameFiles(gone, to(file, "assets/other/horse.dxprefab"), p).ok && gone.EntityCount() == count && Named(gone, "Added").IsValid());
    CHECK(UnloadedAssets::In(gone).empty());

    // copies of both prefabs and the model are to be used, and the old ones are still there: the copies name each other, the old ones stay as they are
    p.away.clear();
    p.files["assets/own/horse.dxprefab"] = p.files["assets/other/horse.dxprefab"];
    p.files["assets/own/tail.dxprefab"] = p.files["assets/other/tail.dxprefab"];
    p.AddModel("assets/own/horse.fbx");
    p.Prefabs().Forget();
    Scene copied;
    const std::string kept = Text(gone, p);
    Open(kept, copied, p);
    const auto files = p.files;
    const auto own = [](const AssetReferences::Reference& r) { return r.file.rfind("assets/other/", 0) == 0 || r.file.rfind("E:/moved/", 0) == 0 ? "assets/own" + r.file.substr(r.file.rfind('/')) : r.file; };
    const std::string outside = Text(copied, p, true);
    changed.clear();
    CHECK(Prefabs::RenameFiles(copied, own, p, &changed).ok && changed.size() == 2 && copied.EntityCount() == count && UnloadedAssets::In(copied).empty());
    CHECK(p.files["assets/other/horse.dxprefab"] == files.at("assets/other/horse.dxprefab") && p.files["assets/other/tail.dxprefab"] == files.at("assets/other/tail.dxprefab"));
    for (const char* mine : { "assets/own/horse.dxprefab", "assets/own/tail.dxprefab" }) CHECK(!Has(p.files[mine], "assets/other/") && !Has(p.files[mine], "E:/moved/") && Prefabs::Copies(copied, mine).size() == 2);
    const std::string inside = Text(copied, p, true);
    CHECK(!Has(inside, "E:/moved/") && SceneSnapshot::RestoreText(outside, copied, p).ok && Has(Text(copied, p), "assets/other/horse.dxprefab") && Same(Text(copied, p), kept));
    CHECK(SceneSnapshot::RestoreText(inside, copied, p).ok && Prefabs::Copies(copied, "assets/own/tail.dxprefab").size() == 2);
    // ... and one that must not be written is not, whatever it names
    CHECK(SceneSnapshot::RestoreText(outside, copied, p).ok);
    changed.clear();
    CHECK(Prefabs::RenameFiles(copied, to("E:/moved/horse.fbx", "assets/own/horse.fbx"), p, &changed, [](const std::string& f) { return f.rfind("assets/other/", 0) == 0; }).ok && changed.empty());
    CHECK(p.files["assets/other/horse.dxprefab"] == files.at("assets/other/horse.dxprefab") && UnloadedAssets::In(copied).empty() && copied.EntityCount() == count);

    // the same names: what is there by now is loaded
    p.away = { "E:/moved/horse.fbx" };
    p.Prefabs().Forget();
    Scene late;
    const std::string last = Text(gone, p);
    Open(last, late, p);
    CHECK(!UnloadedAssets::In(late).empty());
    p.away.clear();
    changed.clear();
    CHECK(Prefabs::RenameFiles(late, [](const AssetReferences::Reference& r) { return r.file; }, p, &changed).ok && changed.empty() && UnloadedAssets::In(late).empty());
    CHECK(Same(last, Text(late, p)));
}

// (one that comes before the outer one's name, and one after)
static void TestRenameFiles() { for (const char* inner : { "assets/prefabs/tail.dxprefab", "assets/prefabs/a_tail.dxprefab" }) RenameFilesWith(inner); }

// Undo of a renaming never takes back what another program wrote into a prefab; and it reaches a prefab that is only inside another one.
static void TestUndoAndPrefabFiles()
{
    const auto to = [](std::string from, std::string now) { return [=](const AssetReferences::Reference& r) { return r.file == from ? now : r.file; }; };
    const char *inner = "assets/prefabs/a_tail.dxprefab", *file = "assets/prefabs/horse.dxprefab";
    Project p;
    Scene scene;
    Build(scene, p);
    CHECK(Prefabs::Make(scene, Named(scene, "Tail"), inner, p).ok && Prefabs::Make(scene, Named(scene, "Horse"), file, p).ok);
    p.AddModel("E:/moved/horse.fbx");
    {
        const std::string before = Text(scene, p, true), mine = p.files[file];
        std::string theirs = mine;
        const size_t at = theirs.find("\"Other tail\"");
        CHECK(at != std::string::npos);
        theirs.replace(at, 12, "\"Their tail\"");
        p.files[file] = theirs;                                                  // (another program)
        CHECK(Prefabs::RenameFiles(scene, to("assets/horse.fbx", "E:/moved/horse.fbx"), p).ok);
        CHECK(Has(p.files[file], "Their tail") && Has(p.files[file], "E:/moved/horse.fbx"));
        const std::string after = Text(scene, p, true), renamed = p.files[file];
        for (int i = 0; i < 2; ++i)
        {
            CHECK(SceneSnapshot::RestoreText(before, scene, p).ok && p.files[file] == theirs && Has(p.files[inner], "assets/horse.fbx"));
            CHECK(SceneSnapshot::RestoreText(after, scene, p).ok && p.files[file] == renamed && !Has(p.files[inner], "assets/horse.fbx"));
        }
        // changed by another program in between: it stays, and that is said
        p.files[file] = theirs + "\n";
        const auto r = SceneSnapshot::RestoreText(before, scene, p);
        CHECK(r.ok && !r.warnings.empty() && p.files[file] == theirs + "\n");
        p.files[file] = theirs;
    }
    // a scene with one copy, whose own inner one was deleted
    Scene other;
    p.Prefabs().Forget();
    Entity copy = Prefabs::Place(other, file, p);
    CHECK(copy.IsValid() && Prefabs::Copies(other, inner).size() == 1);
    other.DestroyEntity(Prefabs::Copies(other, inner)[0]);
    const std::string before = Text(other, p, true), was = p.files[inner], outer = p.files[file];
    std::vector<std::string> changed;
    CHECK(Prefabs::RenameFiles(other, to("assets/horse.fbx", "E:/moved/horse.fbx"), p, &changed).ok && changed.size() == 2 && p.files[inner] != was);
    CHECK(SceneSnapshot::RestoreText(before, other, p).ok && p.files[inner] == was && p.files[file] == outer);
}

// The model is there, but is not quite the same one: said apart, since loading again does not help.
static void TestNotTheSameFile()
{
    Project p;
    Scene scene;
    Build(scene, p);
    const std::string whole = Text(scene, p);
    for (const char* model : { "assets/horse.fbx", "D:/downloads/oak.glb" }) { p.models[model]->meshes.clear(); p.models[model]->materials.clear(); p.models[model]->skeleton = nullptr; }
    Scene broken;
    CHECK(Open(whole, broken, p) > 0);
    const auto things = UnloadedAssets::In(broken);
    CHECK(!things.empty());
    for (const auto& thing : things) CHECK(thing.lacks);
    CHECK(Named(broken, "Bark box").Get<MeshRendererComponent>().materials[0]->ModelLacksIt());
    p.away = { "assets/horse.fbx", "D:/downloads/oak.glb" };
    Open(whole, broken, p);
    for (const auto& thing : UnloadedAssets::In(broken)) CHECK(!thing.lacks);
    // a cube map is six files; a component put there by hand takes the place of what is kept
    p.away = { "cube:1.png|2.png|3.png|4.png|5.png|6.png", "assets/horse.fbx" };
    Scene sky;
    auto dome = std::make_shared<Material>("dome", ShadingModel::Lit);
    dome->SetMissingTexture(TextureSlot::Environment, "cube:1.png|2.png|3.png|4.png|5.png|6.png");
    MeshRendererComponent r;
    r.mesh = p.primitives["primitive/cube"];
    r.materials = { dome };
    sky.CreateEntity("Sky").Add<MeshRendererComponent>(r);
    CHECK(UnloadedAssets::In(sky).size() == 1 && UnloadedAssets::In(sky)[0].files.size() == 6);
    const size_t all = UnloadedAssets::In(broken).size();
    Named(broken, "Body").Add<MeshRendererComponent>(r);
    CHECK(UnloadedAssets::In(broken).size() == all);                            // (one less, and the dome's picture)
}

static void TestRocks()
{
    Project p;
    RockComponent made;
    made.shape.seed = 5;
    p.files["assets/cliff.dxrock"] = RockAsset::ToText(made);
    made.shape.seed = 77;
    p.files["E:/moved/cliff.dxrock"] = RockAsset::ToText(made);
    Scene scene;
    made.shape.seed = 5;
    made.asset = "assets/cliff.dxrock";
    scene.CreateEntity("Cliff").Add<RockComponent>(made);
    const std::string whole = Text(scene, p);
    p.away = { "assets/cliff.dxrock" };
    Scene broken;
    CHECK(Open(whole, broken, p) == 1 && Named(broken, "Cliff").Get<RockComponent>().shape.seed == 5 && UnloadedAssets::In(broken).size() == 1);
    CHECK(Prefabs::RenameFiles(broken, [](const AssetReferences::Reference& r) { return r.file == "assets/cliff.dxrock" ? std::string("E:/moved/cliff.dxrock") : r.file; }, p).ok);
    CHECK(Named(broken, "Cliff").Get<RockComponent>().shape.seed == 77 && UnloadedAssets::In(broken).empty() && !Has(Text(broken, p), "assetMissing"));
    // there again: an undo step puts back what the rock was (its file may be what is undone); asked for, it is read
    Open(whole, broken, p);
    const std::string step = Text(broken, p, true);
    p.away.clear();
    made.shape.seed = 6;
    p.files["assets/cliff.dxrock"] = RockAsset::ToText(made);
    CHECK(SceneSnapshot::RestoreText(step, broken, p).ok && Named(broken, "Cliff").Get<RockComponent>().shape.seed == 5 && UnloadedAssets::In(broken).size() == 1);
    CHECK(Prefabs::RenameFiles(broken, [](const AssetReferences::Reference& r) { return r.file; }, p).ok);
    CHECK(Named(broken, "Cliff").Get<RockComponent>().shape.seed == 6 && UnloadedAssets::In(broken).empty() );

    // the same for one that is a part of a prefab's copy, and has a file in the scene only
    Scene many;
    Entity box = many.CreateEntity("Box");
    made.asset.clear();
    made.shape.seed = 3;
    many.CreateEntity("Stone", box).Add<RockComponent>(made);
    CHECK(Prefabs::Make(many, box, "assets/prefabs/box.dxprefab", p).ok);
    Entity stone = many.FirstChild(box);
    stone.Get<RockComponent>().asset = "assets/cliff.dxrock";
    const std::string linked = Text(many, p);
    p.away = { "assets/cliff.dxrock" };
    Open(linked, broken, p);
    CHECK(Named(broken, "Stone").Get<RockComponent>().assetMissing && Named(broken, "Stone").Get<RockComponent>().shape.seed == 3);
    p.away.clear();
    CHECK(Prefabs::RenameFiles(broken, [](const AssetReferences::Reference& r) { return r.file; }, p).ok);
    CHECK(!Named(broken, "Stone").Get<RockComponent>().assetMissing && Named(broken, "Stone").Get<RockComponent>().shape.seed == 6);
}

// A terrain layer's roughness is a number and a picture: both are saved. (An older file has the picture under the number's name.)
static void TestLayerRoughness()
{
    Project p;
    Scene scene;
    Build(scene, p);
    auto& layer = Named(scene, "Land").Get<TerrainComponent>().layers[1];
    layer.roughness = 0.375f;
    layer.roughnessMap = p.ResolveTexture("assets/rock_rough.png", TextureSlot::Roughness);
    std::string text = Text(scene, p);
    CHECK(Has(text, "assets/rock_rough.png") && Has(text, "0.375"));
    Scene back;
    CHECK(Open(text, back, p) == 0);
    const auto& same = Named(back, "Land").Get<TerrainComponent>().layers[1];
    CHECK(same.roughness == 0.375f && same.roughnessMap && same.roughnessMap->GetDebugName() == "assets/rock_rough.png");
    p.away = { "assets/rock_rough.png" };
    Scene broken;
    CHECK(Open(text, broken, p) == 1 && Same(text, Text(broken, p)));
    p.away.clear();
    for (size_t at; (at = text.find("\"roughness\": 0.375")) != std::string::npos;) text.replace(at, 18, "\"older\": 0");
    const size_t at = text.find("\"roughnessMap\"");
    CHECK(at != std::string::npos);
    text.replace(at, 14, "\"roughness\"");
    Scene older;
    CHECK(Open(text, older, p) == 0 && Named(older, "Land").Get<TerrainComponent>().layers[1].roughnessMap);
}

int main()
{
    UseBuiltinComponents();
    struct { const char* name; void (*run)(); } tests[] = { { "References", TestReferences }, { "NothingIsLost", TestNothingIsLost }, { "StandIns", TestStandIns },
        { "ReplacedByHand", TestReplacedByHand }, { "FoundElsewhere", TestFoundElsewhere }, { "Prefab", TestPrefab }, { "RenameFiles", TestRenameFiles }, { "UndoAndPrefabFiles", TestUndoAndPrefabFiles }, { "NotTheSameFile", TestNotTheSameFile }, { "Rocks", TestRocks },
        { "LayerRoughness", TestLayerRoughness } };
    for (const auto& t : tests) { std::printf("%s\n", t.name); t.run(); }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed != 0;
}
