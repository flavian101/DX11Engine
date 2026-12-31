// AssetIds: a file that is moved or renamed without the editor (the Explorer, git, another program) is still the one a document means.
// Real files in a temporary folder.
#include "assets/AssetIds.h"
#include "assets/AssetIndex.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/ImportLog.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelLibrary.h"
#include "project/EngineAssetBridge.h"
#include "project/FileMoves.h"
#include "project/Project.h"
#include "serialization/Json.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static fs::path P(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
static std::string U(const fs::path& p) { const auto s = p.generic_u8string(); return std::string(s.begin(), s.end()); }

struct Disk
{
    fs::path folder = fs::temp_directory_path() / "dx_asset_ids_tests";
    std::string root = U(folder / P("My g\xC3\xA4me \xE6\xA3\xAE"));
    explicit Disk(bool project = true) { std::error_code ec; fs::remove_all(folder, ec); fs::create_directories(P(root + "/assets")); if (project) Put("Game.dxproject", Project::ToJson({ .name = "Game" })); }
    ~Disk() { std::error_code ec; fs::remove_all(folder, ec); }
    void Put(const std::string& name, const std::string& bytes) const { fs::create_directories(P(root + "/" + name).parent_path()); std::ofstream(P(root + "/" + name), std::ios::binary) << bytes; }
    std::string Get(const std::string& name) const { std::ifstream in(P(root + "/" + name), std::ios::binary); std::ostringstream s; s << in.rdbuf(); return s.str(); }
    bool Has(const std::string& name) const { return fs::exists(P(root + "/" + name)); }
    void Drop(const std::string& name) const { fs::remove_all(P(root + "/" + name)); }
    // as the Explorer does it; 'with': the id as well
    void Move(const std::string& from, const std::string& to, bool with = true) const
    {
        fs::create_directories(P(root + "/" + to).parent_path());
        fs::rename(P(root + "/" + from), P(root + "/" + to));
        if (with && Has(from + ".id")) fs::rename(P(root + "/" + from + ".id"), P(root + "/" + to + ".id"));
    }
    void Copy(const std::string& from, const std::string& to, bool with) const { fs::copy(P(root + "/" + from), P(root + "/" + to)); if (with) fs::copy(P(root + "/" + from + ".id"), P(root + "/" + to + ".id")); }
    // written and read by an object of its own each time, as the engine does
    void Save(const std::string& name, const std::string& text) const { Put(name, AssetIds(root).Stamp(text, root + "/" + name)); }
    std::string Load(const std::string& name) const { return AssetIds(root).Read(Get(name)); }
    std::string Id(const std::string& name) const { const auto id = AssetIds(root).Of(name); return id ? id->ToString() : std::string(); }
};

static std::string SceneWith(const std::string& mesh, const std::string& picture = "assets/wall.png")
{
    Json::Value entity = Json::Value::MakeObject(), renderer = Json::Value::MakeObject(), material = Json::Value::MakeObject(), textures = Json::Value::MakeObject();
    renderer.Set("mesh", "model/" + mesh + "#mesh/0");
    entity.Set("id", "0000000000000001").Set("name", "Oak {x}").Set("meshRenderer", std::move(renderer));
    textures.Set("albedo", picture);
    material.Set("name", "m").Set("textures", std::move(textures));
    Json::Value entities = Json::Value::MakeArray(), materials = Json::Value::MakeArray(), all = Json::Value::MakeObject();
    entities.Push(std::move(entity));
    materials.Push(std::move(material));
    all.Set("format", "dxengine.scene").Set("version", 1).Set("materials", std::move(materials)).Set("entities", std::move(entities));
    return all.Dump(2);
}

static void TestTheList()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/wall.png", "a wall");
    d.Put("assets/other.png", "nobody names it");
    const std::string text = SceneWith("assets/oak.glb");
    d.Save("assets/a.dxscene", text);
    const std::string saved = d.Get("assets/a.dxscene");
    CHECK(saved != text && saved.back() == '\n' && Json::Parse(saved).ok && Json::Parse(saved).value["assetIds"].Size() == 2);
    CHECK(d.Id("assets/oak.glb").size() == 16 && saved.find("\"assets/oak.glb\": \"" + d.Id("assets/oak.glb") + "\"") != std::string::npos);
    CHECK(d.Has("assets/wall.png.id") && !d.Has("assets/other.png.id") && !d.Has("assets/a.dxscene.id"));      // (only what something names)
    // without the list: what was given, to the last byte
    CHECK(d.Load("assets/a.dxscene") == text && AssetIds::Strip(saved) == text && AssetIds::Strip(text) == text);
    // saved again: the same, and no id is made twice
    const std::string id = d.Id("assets/oak.glb");
    d.Save("assets/a.dxscene", saved);
    CHECK(d.Get("assets/a.dxscene") == saved && d.Id("assets/oak.glb") == id);
    for (const std::string& shape : { std::string("{ \"mesh\": \"model/assets/oak.glb#mesh/0\" }"), std::string("{\"mesh\":\"model/assets/oak.glb#mesh/0\"}\r\n\r\n") })
    {
        const std::string stamped = AssetIds(d.root).Stamp(shape);
        CHECK(stamped != shape && Json::Parse(stamped).ok && AssetIds::Strip(stamped) == shape);
    }
    // written by hand, in another place of the document
    const std::string first = "{ \"assetIds\": { \"assets/oak.glb\": \"" + id + "\" }, \"mesh\": \"model/assets/oak.glb#mesh/0\" }";
    CHECK(!Json::Parse(AssetIds::Strip(first)).value.Has("assetIds") && Json::Parse(AssetIds::Strip(first)).value["mesh"].AsString() == "model/assets/oak.glb#mesh/0");
    // something of that name inside the document is not the list
    const std::string inside = "{ \"a\": { \"x\": 1, \"assetIds\": { \"assets/oak.glb\": \"" + id + "\" } }, \"b\": 2 }";
    CHECK(AssetIds::Strip(inside) == inside);
    // what is no document, or has nothing to say, stays as it is
    for (const std::string& other : { std::string("not json"), std::string("{}"), std::string(), std::string("[ 1 ]"), std::string("{ \"name\": \"assetIds\" }"), std::string("{ \"a\": 1, \"b\": \"\\\"assetIds\\\": {\" }") })
        CHECK(AssetIds(d.root).Stamp(other) == other && AssetIds(d.root).Read(other) == other);
    CHECK(AssetIds::IsDocument("a/B.DXSCENE") && AssetIds::IsDocument("x.dxmat") && !AssetIds::IsDocument("a.glb") && !AssetIds::IsDocument("a.terrain") && !AssetIds::IsDocument("game.json"));
    // it is part of the file, not one of its own
    for (const auto& e : Assets::ScanAssets(d.root + "/assets")) CHECK(!e.path.ends_with(".id"));
}

static void TestMoved()
{
    for (const bool with : { true, false })                          // without its id: known by its size and time
    {
        Disk d;
        d.Put("assets/oak.glb", "an oak");
        d.Put("assets/wall.png", "a wall");
        d.Put("assets/zoo/plain.glb", "another");
        d.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
        const std::string id = d.Id("assets/oak.glb");
        d.Move("assets/oak.glb", "assets/trees/big oak \xC3\xA4.glb", with);
        CHECK(AssetIds(d.root).WhereIs("assets/oak.glb") == "assets/trees/big oak \xC3\xA4.glb" && AssetIds(d.root).WhereIs("assets/wall.png").empty());
        AssetIds ids(d.root);
        CHECK(ids.Read(d.Get("assets/a.dxscene")) == SceneWith("assets/trees/big oak \xC3\xA4.glb"));
        CHECK(ids.Followed().size() == 1 && ids.Followed()[0].first == "assets/oak.glb" && ids.Describe() == "'assets/oak.glb' is 'assets/trees/big oak \xC3\xA4.glb' now");
        CHECK(d.Id("assets/trees/big oak \xC3\xA4.glb") == id && !d.Has("assets/oak.glb.id") && !d.Has("assets/zoo/plain.glb.id"));
        // saved from there, moved once more, twice without being saved
        d.Save("assets/a.dxscene", d.Load("assets/a.dxscene"));
        CHECK(d.Get("assets/a.dxscene").find("assets/oak.glb") == std::string::npos);
        d.Move("assets/trees", "assets/wood");
        d.Move("assets/wood/big oak \xC3\xA4.glb", "assets/wood/oak.glb", with);
        d.Move("assets/wall.png", "assets/pictures/brick.png", with);
        CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/wood/oak.glb", "assets/pictures/brick.png"));
        // and back where it was
        d.Move("assets/pictures/brick.png", "assets/wall.png", with);
        CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/wood/oak.glb"));
    }
}

static void TestAnotherOneInItsPlace()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/pine.glb", "a pine tree");
    d.Put("assets/wall.png", "a wall");
    d.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
    d.Save("assets/b.dxscene", SceneWith("assets/pine.glb"));
    // the two change their names
    d.Move("assets/oak.glb", "assets/x.glb"); d.Move("assets/pine.glb", "assets/oak.glb"); d.Move("assets/x.glb", "assets/pine.glb");
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/pine.glb") && d.Load("assets/b.dxscene") == SceneWith("assets/oak.glb"));
    // a new file under the old name, without an id
    d.Move("assets/pine.glb", "assets/trees/oak.glb");
    d.Put("assets/pine.glb", "a new pine");
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/trees/oak.glb"));
    // the file itself was made again, by another program: it is the same one
    d.Put("assets/oak.glb", "a better one");
    CHECK(d.Load("assets/b.dxscene") == SceneWith("assets/oak.glb"));
    // ... and its .id was lost: the name counts
    d.Drop("assets/oak.glb.id");
    CHECK(d.Load("assets/b.dxscene") == SceneWith("assets/oak.glb"));
}

static void TestCopies()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/wall.png", "a wall");
    d.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
    const std::string id = d.Id("assets/oak.glb");
    fs::create_directories(P(d.root + "/assets/old"));
    d.Copy("assets/oak.glb", "assets/old/oak.glb", true);
    d.Copy("assets/oak.glb", "assets/oak2.glb", true);
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/oak.glb"));       // the name decides
    // a copy that is named is another file from then on, and a document that knew it by the old id still means it
    const std::string early = AssetIds(d.root).Stamp(SceneWith("assets/oak2.glb"));
    CHECK(d.Id("assets/oak2.glb") != id && d.Id("assets/oak2.glb").size() == 16 && d.Id("assets/oak.glb") == id);
    std::string old = early;
    old.replace(old.find(d.Id("assets/oak2.glb")), 16, id);
    CHECK(AssetIds(d.root).Read(old) == SceneWith("assets/oak2.glb"));
    // the first one goes: the one with its name takes its place
    d.Drop("assets/oak.glb"); d.Drop("assets/oak.glb.id");
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/old/oak.glb"));

    // gone for good: its name stays, and what was known of it
    d.Drop("assets/wall.png");
    const std::string wall = d.Id("assets/wall.png");
    d.Drop("assets/wall.png.id");
    d.Drop(".cache");
    d.Save("assets/a.dxscene", d.Load("assets/a.dxscene"));
    CHECK(!wall.empty() && d.Get("assets/a.dxscene").find(wall) != std::string::npos);
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/old/oak.glb"));

    // several that could be it, and none is like it: nobody guesses
    Disk e;
    e.Put("assets/oak.glb", "an oak");
    e.Put("assets/wall.png", "a wall");
    e.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
    e.Copy("assets/oak.glb", "assets/one.glb", true);
    e.Move("assets/oak.glb", "assets/two.glb");
    CHECK(e.Load("assets/a.dxscene") == SceneWith("assets/oak.glb") && AssetIds(e.root).WhereIs("assets/oak.glb").empty());
    e.Move("assets/one.glb", "assets/one/oak.glb");                  // (also when both have its name)
    e.Move("assets/two.glb", "assets/two/oak.glb");
    CHECK(e.Load("assets/a.dxscene") == SceneWith("assets/oak.glb"));
    // the same without ids: two of the same size and time
    Disk f;
    f.Put("assets/oak.glb", "an oak");
    f.Put("assets/wall.png", "a wall");
    f.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
    f.Drop("assets/oak.glb.id");
    const auto time = fs::last_write_time(P(f.root + "/assets/oak.glb"));
    f.Move("assets/oak.glb", "assets/one.glb");
    f.Copy("assets/one.glb", "assets/two.glb", false);
    fs::last_write_time(P(f.root + "/assets/two.glb"), time);
    CHECK(f.Load("assets/a.dxscene") == SceneWith("assets/oak.glb") && !f.Has("assets/one.glb.id") && !f.Has("assets/two.glb.id"));
    // ... and one of another kind is not it
    f.Drop("assets/two.glb");
    f.Move("assets/one.glb", "assets/one.txt");
    CHECK(f.Load("assets/a.dxscene") == SceneWith("assets/oak.glb") && !f.Has("assets/one.txt.id"));
}

// Another computer: the folder without .cache, and every file has another time.
static void TestAnotherComputer()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/wall.png", "a wall");
    d.Put("assets/pine.glb", "a pine tree");
    // two branches, before there were ids: one renames the oak, the other makes a scene with it. Both make the same id.
    const std::string there = AssetIds(d.root).Stamp(SceneWith("assets/oak.glb"));
    const std::string id = d.Id("assets/oak.glb");
    d.Drop("assets/oak.glb.id"); d.Drop("assets/wall.png.id"); d.Drop(".cache");
    AssetIds(d.root).Stamp(SceneWith("assets/oak.glb"));
    CHECK(d.Id("assets/oak.glb") == id);
    d.Move("assets/oak.glb", "assets/trees/oak.glb");
    d.Drop(".cache");
    d.Put("assets/b.dxscene", there);
    CHECK(d.Load("assets/b.dxscene") == SceneWith("assets/trees/oak.glb"));
    // the place is taken by a new file of the same size: it is another one
    d.Put("assets/oak.glb", "an elm");
    AssetIds(d.root).Stamp(SceneWith("assets/oak.glb"));
    CHECK(d.Id("assets/oak.glb").size() == 16 && d.Id("assets/oak.glb") != id && d.Id("assets/trees/oak.glb") == id);
    CHECK(d.Load("assets/b.dxscene") == SceneWith("assets/trees/oak.glb"));
    // a scene that git put together, with lines of both sides, is no reason to stop
    d.Put("assets/oak.glb.id", "<<<<<<< ours\r\n0123456789abcdef\r\n=======\r\n");
    CHECK(d.Id("assets/oak.glb") == "0123456789abcdef");
}

static void TestWhatHasANameOnly()
{
    {
        Disk d;
        d.Put("assets/wall.png", "a wall");
        fs::create_directories(d.folder / "away");
        std::ofstream(d.folder / "away" / "oak.glb") << "an oak";
        const std::string away = U(d.folder / "away" / "oak.glb");
        const std::string text = SceneWith(away, "engine:content/none.png");
        CHECK(AssetIds(d.root).Stamp(text) == text && !fs::exists(P(away + ".id")) && AssetIds(d.root).Read(text) == text);
        CHECK(!AssetIds(d.root).Of(away) && !AssetIds(d.root).Of("../away/oak.glb") && AssetIds(d.root).WhereIs("../away/nothing.glb").empty());
        const std::string up = SceneWith("../away/oak.glb");
        CHECK(AssetIds(d.root).Stamp(up).find("oak.glb\": \"") == std::string::npos && !fs::exists(P(away + ".id")));
        // sculpted ground has an id of its own; a plain text is no file
        d.Put("terrains/00000000000000aa.terrain", "ground");
        const std::string ground = "{ \"terrain\": { \"source\": \"data\", \"dataId\": \"00000000000000aa\" }, \"name\": \"some text\" }";
        CHECK(AssetIds(d.root).Stamp(ground) == ground && !d.Has("terrains/00000000000000aa.terrain.id"));
    }
    {
        Disk d(false);                                               // no project
        d.Put("assets/oak.glb", "an oak");
        d.Put("assets/wall.png", "a wall");
        CHECK(AssetIds(d.root).Stamp(SceneWith("assets/oak.glb")) == SceneWith("assets/oak.glb") && !d.Has("assets/oak.glb.id") && !d.Has(".cache"));
    }
    {
        Disk d;                                                      // a built game, or another project, inside: its files are its own
        d.Put("assets/oak.glb", "an oak");
        d.Put("assets/wall.png", "a wall");
        d.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
        d.Put("Built/game.json", "{}");
        d.Move("assets/oak.glb", "Built/assets/oak.glb");
        CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/oak.glb"));
    }
}

// A document from before there were ids, whose file this project remembers from another one.
static void TestOldDocuments()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/wall.png", "a wall");
    const std::string text = SceneWith("assets/oak.glb");
    d.Put("assets/old.dxscene", text);
    CHECK(d.Load("assets/old.dxscene") == text && !d.Has("assets/oak.glb.id"));
    d.Save("assets/a.dxscene", text);
    d.Move("assets/oak.glb", "assets/trees/oak.glb");
    CHECK(d.Load("assets/old.dxscene") == SceneWith("assets/trees/oak.glb"));
    CHECK(d.Load("assets/old.dxscene") == SceneWith("assets/trees/oak.glb"));       // (also when that is known already)
    d.Put(".cache/asset_ids.json", "{ broken");
    CHECK(d.Load("assets/old.dxscene") == text && d.Load("assets/a.dxscene") == SceneWith("assets/trees/oak.glb"));
}

// Files that are looked at are known by the size and time they have now.
static void TestRemember()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/wall.png", "a wall");
    d.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
    d.Put("assets/oak.glb", "an oak with more leaves");
    AssetIds(d.root).Remember({ "assets/oak.glb", "assets/nothing.glb", "engine:content/x.png" });
    d.Move("assets/oak.glb", "assets/leaves.glb", false);
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/leaves.glb"));
    // changed and moved in one go, without its id: nobody can know
    d.Put("assets/leaves.glb", "another one altogether");
    d.Move("assets/leaves.glb", "assets/elm.glb", false);
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/oak.glb"));
}

// The way everything a scene names goes: a material, a prefab. And the project's own file.
static void TestThroughTheBridge()
{
    Disk d;
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const auto bridge = [&] { return EngineAssetBridge(nullptr, models, importer, log, d.root); };
    d.Put("assets/bark.png", "bark");
    const std::string text = "{\n  \"format\": \"dxengine.material\",\n  \"material\": { \"textures\": { \"albedo\": \"assets/bark.png\" } }\n}\n";
    std::string read;
    CHECK(bridge().WriteProjectFile("assets/oak.dxmat", text, nullptr) && d.Get("assets/oak.dxmat").find("assetIds") != std::string::npos);
    CHECK(bridge().ReadProjectFile("assets/oak.dxmat", read) && read == text);
    d.Move("assets/bark.png", "assets/pictures/bark.png");
    CHECK(bridge().ReadProjectFile("assets/oak.dxmat", read) && read.find("\"assets/pictures/bark.png\"") != std::string::npos && read.find("\"assets/bark.png\"") == std::string::npos && read.find("assetIds") == std::string::npos);
    // no document: byte for byte
    CHECK(bridge().WriteProjectFile("assets/a.bin", "\"assetIds\"", nullptr) && d.Get("assets/a.bin") == "\"assetIds\"" && bridge().ReadProjectFile("assets/a.bin", read) && read == "\"assetIds\"");

    d.Put("assets/start.dxscene", SceneWith("assets/none.glb"));
    d.Put("assets/icon.png", "an icon");
    Project::Opened opened = Project::Open(P(d.root));
    opened.info.startScene = "assets/start.dxscene";
    opened.info.game.icon = "assets/icon.png";
    CHECK(opened.ok && Project::Save(opened.file, opened.info).empty() && d.Has("assets/start.dxscene.id"));
    const std::string file = d.Get("Game.dxproject");
    CHECK(Project::Save(opened.file, opened.info).empty() && d.Get("Game.dxproject") == file);
    d.Move("assets/start.dxscene", "assets/scenes/first.dxscene");
    d.Move("assets/icon.png", "assets/logo.png");
    opened = Project::Open(P(d.root));
    CHECK(opened.ok && opened.info.startScene == "assets/scenes/first.dxscene" && opened.info.game.icon == "assets/logo.png" && opened.info.name == "Game");
}

// Renamed, moved and deleted in the Content Browser: the id goes along.
static void TestWithTheEditor()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/oak.glb.import", "{}");
    d.Put("assets/wall.png", "a wall");
    d.Save("assets/a.dxscene", SceneWith("assets/oak.glb"));
    const std::string id = d.Id("assets/oak.glb"), before = d.Get("assets/a.dxscene");
    d.Put("assets/elm.glb.id", "00000000000000ff\n");               // left by a file that is gone
    const FileMoves::Plan plan = FileMoves::Look(d.root, { { "assets/oak.glb", "assets/elm.glb" } });
    const FileMoves::Result r = FileMoves::Do(plan);
    CHECK(r.ok && r.changed.size() == 1 && d.Id("assets/elm.glb") == id && !d.Has("assets/oak.glb.id"));
    CHECK(d.Load("assets/a.dxscene") == SceneWith("assets/elm.glb") && d.Get("assets/a.dxscene").find("\"assets/elm.glb\": \"" + id) != std::string::npos);
    CHECK(d.Get("assets/a.dxscene").find("oak.glb") == std::string::npos);
    // and back
    const FileMoves::Result back = FileMoves::Do(FileMoves::Look(d.root, { { "assets/elm.glb", "assets/oak.glb" } }));
    CHECK(back.ok && d.Get("assets/a.dxscene") == before && d.Id("assets/oak.glb") == id);
    // a scene whose files were moved by somebody else counts as one that uses them, and says both new names afterwards
    d.Move("assets/oak.glb", "assets/trees/oak.glb");
    const FileMoves::Plan next = FileMoves::Look(d.root, { { "assets/trees/oak.glb", "assets/trees/elm.glb" } });
    CHECK(next.users.size() == 1 && FileMoves::Do(next).ok && d.Load("assets/a.dxscene") == SceneWith("assets/trees/elm.glb"));
    d.Move("assets/trees/elm.glb", "assets/ash.glb");
    CHECK(FileMoves::Do(FileMoves::Look(d.root, { { "assets/wall.png", "assets/brick.png" } })).ok && d.Get("assets/a.dxscene").find("model/assets/ash.glb#mesh/0") != std::string::npos);
    // a whole folder
    d.Move("assets/ash.glb", "assets/trees/ash.glb");
    CHECK(FileMoves::Do(FileMoves::Look(d.root, { { "assets/trees", "assets/wood" } })).ok && d.Id("assets/wood/ash.glb") == id && d.Load("assets/a.dxscene") == SceneWith("assets/wood/ash.glb", "assets/brick.png"));
    // deleted with it
    const FileMoves::Deletion gone = FileMoves::LookAtDeleting(d.root, { "assets/brick.png" });
    CHECK(std::find(gone.files.begin(), gone.files.end(), "assets/brick.png.id") != gone.files.end());
}

// A scene with many files that are gone is read about as fast as one where all are there.
static void TestManyMissing()
{
    Disk d;
    std::string text = "{ \"materials\": [";
    for (int i = 0; i < 300; ++i)
    {
        const std::string name = "assets/p" + std::to_string(i) + ".png";
        d.Put(name, "picture " + std::to_string(i));
        text += (i ? ", " : "") + std::string("{ \"textures\": { \"albedo\": \"") + name + "\" } }";
    }
    text += "] }";
    d.Save("assets/a.dxscene", text);
    for (int i = 0; i < 300; ++i) { d.Drop("assets/p" + std::to_string(i) + ".png"); d.Drop("assets/p" + std::to_string(i) + ".png.id"); }
    for (int i = 0; i < 2000; ++i) d.Put("assets/more/f" + std::to_string(i) + ".txt", "x");
    const auto timed = [](const auto& what) { const auto start = std::chrono::steady_clock::now(); what(); return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    const double one = timed([&] { CHECK(AssetIds(d.root).WhereIs("assets/p0.png").empty()); });
    const double all = timed([&] { CHECK(d.Load("assets/a.dxscene") == text); });
    std::printf("among 2000 files, one that is missing: %.0f ms, 300: %.0f ms\n", one * 1000.0, all * 1000.0);
    CHECK(all < one * 40.0 + 0.5);                                   // (the project is looked through once, not once for each)
}

int main()
{
    TestTheList();
    TestMoved();
    TestAnotherOneInItsPlace();
    TestCopies();
    TestAnotherComputer();
    TestWhatHasANameOnly();
    TestOldDocuments();
    TestRemember();
    TestThroughTheBridge();
    TestWithTheEditor();
    TestManyMissing();
    std::printf(g_failed ? "%d check(s) FAILED\n" : "all asset id checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
