// FileMoves (files and folders of a project get another name or place, and everything that names them says so), FileUsers and RenamedFiles.
// Real files in a temporary folder.
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "project/FileMoves.h"
#include "assets/FileOps.h"
#include "assets/model/ModelFiles.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static fs::path P(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
static std::string U(const fs::path& p) { const auto s = p.generic_u8string(); return std::string(s.begin(), s.end()); }
using Names = std::set<std::string>;
using FileMoves::Move;
static constexpr fs::perms kWrite = fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;

struct Disk
{
    fs::path folder = fs::temp_directory_path() / "dx_file_moves_tests";
    std::string root = U(folder / P("My g\xC3\xA4me \xE6\xA3\xAE"));           // (letters no code page has all of)
    Disk() { std::error_code ec; Open(); fs::remove_all(folder, ec); fs::create_directories(P(root + "/assets")); }
    ~Disk() { std::error_code ec; Open(); fs::remove_all(folder, ec); }
    void Open() { std::error_code ec; if (fs::exists(folder, ec)) for (const auto& e : fs::recursive_directory_iterator(folder, ec)) fs::permissions(e.path(), kWrite, fs::perm_options::add, ec); }
    void Put(const std::string& name, const std::string& bytes) const { fs::create_directories(P(root + "/" + name).parent_path()); std::ofstream(P(root + "/" + name), std::ios::binary) << bytes; }
    std::string Read(const std::string& name) const { std::ifstream in(P(root + "/" + name), std::ios::binary); std::ostringstream s; s << in.rdbuf(); return s.str(); }
    bool Has(const std::string& name) const { return fs::exists(P(root + "/" + name)); }
    // everything there is, with what is in it
    std::map<std::string, std::string> All() const
    {
        std::map<std::string, std::string> all;
        for (const auto& e : fs::recursive_directory_iterator(P(root)))
        {
            const std::string name = U(e.path().lexically_relative(P(root)));
            all[name] = e.is_directory() ? "/" : Read(name);
        }
        return all;
    }
    FileMoves::Plan Look(const std::string& from, const std::string& to) const { return FileMoves::Look(root, { { from, to } }); }
    FileMoves::Result Do(const std::string& from, const std::string& to) const { return FileMoves::Do(Look(from, to)); }
    bool Says(const std::string& document, const std::string& name) const { const std::string text = Read(document); return text.find("\"" + name) != std::string::npos || text.find("\"model/" + name) != std::string::npos; }
    static Names Of(const std::vector<Move>& moves) { Names n; for (const Move& m : moves) n.insert(m.from + " > " + m.to); return n; }
    static Names Of(const std::vector<FileUsers::User>& users) { Names n; for (const auto& u : users) n.insert(u.file); return n; }
};

static std::string Scene(const std::string& more, const std::string& mesh = "")
{
    return "{\n  \"format\": \"dxengine.scene\",\n  \"version\": 1,\n" + more + "  \"entities\": [ { \"id\": \"0000000000000001\", \"name\": \"a\"" +
           (mesh.empty() ? "" : ", \"meshRenderer\": { \"mesh\": \"model/" + mesh + "\", \"materials\": [] }") + " } ]\n}\n";
}
static const char* kObj = "mtllib crate.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl wood\nf 1 2 3\n";
static const char* kMtl = "newmtl wood\nmap_Kd wood.png\n";
static const char* kGltf = R"({ "asset": { "version": "2.0" }, "buffers": [ { "uri": "tower.bin", "byteLength": 4 } ], "images": [ { "uri": "textures/stone.png" } ] })";

static void TestAModelIsRenamed()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/oak.glb.import", "{}");
    d.Put("assets/oak2.glb", "another");
    d.Put("assets/scenes/Wood.dxscene", Scene("", "assets/oak.glb#mesh/0"));
    d.Put("assets/scenes/Whole.dxscene", Scene("", d.root + "/Assets/OAK.glb#mesh/0"));           // the whole path, in other capitals
    d.Put("assets/scenes/Other.dxscene", Scene("", "assets/oak2.glb#mesh/0"));
    d.Put("assets/scenes/Odd.dxscene", "not JSON at all, about something else");
    d.Put("assets/Tree.dxprefab", Scene("", "assets/oak.glb#mesh/0"));
    d.Put("other/x.dxproject", "{}");
    d.Put("other/assets/A.dxscene", Scene("", "assets/oak.glb#mesh/0"));                           // another project: its names are its own
    const auto before = d.All();

    const FileMoves::Plan plan = d.Look("assets/oak.glb", "assets/trees/\xC3\x84lte Eiche.glb");
    CHECK(plan.Can() && plan.unreadable.empty() && plan.along.empty() && plan.copies.empty());
    CHECK(Disk::Of(plan.users) == Names({ "assets/scenes/Wood.dxscene", "assets/scenes/Whole.dxscene", "assets/Tree.dxprefab" }));
    CHECK(FileUsers::Count(plan.users) == "2 scenes and 1 prefab");
    CHECK(d.All() == before);                                        // looking changes nothing

    const FileMoves::Result r = FileMoves::Do(plan);
    CHECK(r.ok && r.error.empty() && r.changed.size() == 3);
    CHECK(d.Read("assets/trees/\xC3\x84lte Eiche.glb") == "an oak" && d.Has("assets/trees/\xC3\x84lte Eiche.glb.import") && !d.Has("assets/oak.glb") && !d.Has("assets/oak.glb.import"));
    CHECK(d.Says("assets/scenes/Wood.dxscene", "assets/trees/\xC3\x84lte Eiche.glb#mesh/0"));
    CHECK(d.Says("assets/scenes/Whole.dxscene", "assets/trees/\xC3\x84lte Eiche.glb#mesh/0") && d.Says("assets/Tree.dxprefab", "assets/trees/"));
    CHECK(d.Read("assets/scenes/Other.dxscene") == before.at("assets/scenes/Other.dxscene") && d.Read("assets/scenes/Odd.dxscene") == before.at("assets/scenes/Odd.dxscene"));
    CHECK(d.Read("other/assets/A.dxscene") == before.at("other/assets/A.dxscene"));
    CHECK(r.renamed.Now("assets/oak.glb") == "assets/trees/\xC3\x84lte Eiche.glb" && !r.renamed.Has("assets/oak2.glb"));
    for (const auto& [name, bytes] : d.All()) CHECK(name.find(".tmp") == std::string::npos);

    // taken back: every name as it was
    const FileMoves::Result back = FileMoves::Do(FileMoves::Look(d.root, r.back));
    CHECK(back.ok && d.Has("assets/oak.glb") && d.Has("assets/oak.glb.import") && d.Says("assets/scenes/Wood.dxscene", "assets/oak.glb#mesh/0"));

    // capitals only
    CHECK(d.Do("assets/oak.glb", "assets/Oak.glb").ok && d.All().count("assets/Oak.glb") && d.Says("assets/scenes/Wood.dxscene", "assets/Oak.glb"));
    CHECK(!d.Look("assets/Oak.glb", "assets/Oak.glb").Can() && d.Look("assets/Oak.glb", "assets/Oak.glb").problems.empty());       // nothing to do
}

static void TestWhatIsRefused()
{
    Disk d;
    d.Put("assets/oak.glb", "an oak");
    d.Put("assets/pine.glb", "a pine");
    d.Put("assets/birch.glb.import", "{}");
    d.Put("assets/a/b/c.png", "c");
    d.Put("terrains/1.terrain", "ground");
    d.Put("assets/S.dxscene", Scene("", "assets/oak.glb#mesh/0"));
    const auto before = d.All();
    const auto no = [&](const char* from, const char* to, const char* why)
    {
        const FileMoves::Plan plan = d.Look(from, to);
        const bool refused = !plan.Can() && plan.problems.size() == 1 && plan.problems.front().find(why) != std::string::npos;
        if (!refused) std::printf("    %s > %s: %s\n", from, to, plan.problems.empty() ? "allowed" : plan.problems.front().c_str());
        return refused && !FileMoves::Do(plan).ok;
    };
    CHECK(no("assets/oak.glb", "assets/pine.glb", "already"));
    CHECK(no("assets/oak.glb", "assets/PINE.glb", "already"));
    CHECK(no("assets/oak.glb", "assets/oak.fbx", "ending"));
    CHECK(no("assets/oak.glb", "assets/oak", "ending"));
    CHECK(no("assets/oak.glb", "assets/wh?t.glb", "cannot hold"));
    CHECK(no("assets/oak.glb", "assets/.oak.glb", "hidden"));
    CHECK(no("assets/oak.glb", "../oak.glb", "not in the project"));
    CHECK(no("assets/oak.glb", "assets/birch.glb", "import settings"));
    CHECK(no("assets/gone.glb", "assets/new.glb", "not there any more"));
    CHECK(no("assets", "things", "keeps its name"));
    CHECK(no("terrains/1.terrain", "assets/1.terrain", "keeps its name"));
    CHECK(no("assets/a", "assets/a/b/a", "into itself"));
    CHECK(!FileMoves::Look(d.root, { { "assets/oak.glb", "assets/x.glb" }, { "assets/pine.glb", "assets/X.glb" } }).Can());      // two of one name
    fs::permissions(P(d.root + "/assets/S.dxscene"), kWrite, fs::perm_options::remove);
    CHECK(no("assets/oak.glb", "assets/elm.glb", "read-only"));
    d.Open();
    CHECK(d.All() == before);
    std::atomic<bool> stop{ true };
    CHECK(!FileMoves::Look(d.root, { { "assets/oak.glb", "assets/elm.glb" } }, &stop).Can());
}

static void TestAFolder()
{
    Disk d;
    d.Put("assets/kit/tower.gltf", kGltf);
    d.Put("assets/kit/tower.bin", "1234");
    d.Put("assets/kit/textures/stone.png", "stone");
    d.Put("assets/kit/notes.txt", "hello");
    d.Put("assets/kit/Room.dxprefab", Scene("", "assets/kit/tower.gltf#mesh/0"));
    d.Put("assets/kitchen/a.png", "not in the folder");
    d.Put("assets/Main.dxscene", Scene("  \"environment\": { \"sky\": \"image\", \"image\": \"assets/kitchen/a.png\" },\n", "assets/kit/tower.gltf#mesh/0"));
    fs::create_directories(P(d.root + "/assets/kit/empty"));
    const FileMoves::Result r = d.Do("assets/kit", "assets/castles/keep");
    CHECK(r.ok && !d.Has("assets/kit") && d.Has("assets/castles/keep/textures/stone.png") && d.Has("assets/castles/keep/notes.txt") && d.Has("assets/castles/keep/empty"));
    CHECK(d.Says("assets/Main.dxscene", "assets/castles/keep/tower.gltf#mesh/0") && d.Says("assets/castles/keep/Room.dxprefab", "assets/castles/keep/tower.gltf#mesh/0"));
    CHECK(d.Says("assets/Main.dxscene", "assets/kitchen/a.png"));
    CHECK(ModelFiles::Of(P(d.root + "/assets/castles/keep/tower.gltf")).size() == 2);
    CHECK(FileMoves::Do(FileMoves::Look(d.root, r.back)).ok && d.Has("assets/kit/tower.gltf") && d.Has("assets/castles"));
    CHECK(d.Do("assets/kit", "assets/KIT").ok && d.All().count("assets/KIT/tower.gltf") && d.Says("assets/Main.dxscene", "assets/KIT/tower.gltf"));
}

static void TestWhatAModelNeedsGoesAlong()
{
    Disk d;
    d.Put("assets/crate.obj", kObj);
    d.Put("assets/crate.mtl", kMtl);
    d.Put("assets/wood.png", "wood");
    d.Put("assets/S.dxscene", Scene("", "assets/crate.obj#mesh/0"));
    // renamed: what it names stays beside it
    CHECK(d.Do("assets/crate.obj", "assets/box.obj").ok && d.Has("assets/crate.mtl") && d.Has("assets/wood.png") && ModelFiles::Of(P(d.root + "/assets/box.obj")).size() == 2);
    // moved: only it needs them
    FileMoves::Plan plan = d.Look("assets/box.obj", "assets/props/box.obj");
    CHECK(plan.Can() && Disk::Of(plan.along) == Names({ "assets/crate.mtl > assets/props/crate.mtl", "assets/wood.png > assets/props/wood.png" }) && plan.copies.empty());
    FileMoves::Result r = FileMoves::Do(plan);
    CHECK(r.ok && d.Has("assets/props/crate.mtl") && d.Has("assets/props/wood.png") && !d.Has("assets/wood.png") && d.Says("assets/S.dxscene", "assets/props/box.obj"));
    CHECK(ModelFiles::Of(P(d.root + "/assets/props/box.obj")).size() == 2);
    CHECK(FileMoves::Do(FileMoves::Look(d.root, r.back)).ok && d.Has("assets/box.obj") && d.Has("assets/crate.mtl") && !d.Has("assets/props/wood.png"));

    // others need them too: copied
    d.Put("assets/shelf.obj", kObj);
    plan = d.Look("assets/box.obj", "assets/props/box.obj");
    CHECK(plan.Can() && plan.along.empty() && plan.copies.size() == 2);
    r = FileMoves::Do(plan);
    CHECK(r.ok && r.copied.size() == 2 && d.Has("assets/wood.png") && d.Read("assets/props/wood.png") == "wood");
    CHECK(fs::last_write_time(P(d.root + "/assets/props/wood.png")) == fs::last_write_time(P(d.root + "/assets/wood.png")));
    CHECK(FileMoves::Do(FileMoves::Look(d.root, r.back)).ok);
    FileMoves::RemoveCopies(d.root, r.copied);
    CHECK(d.Has("assets/box.obj") && d.Has("assets/wood.png") && !d.Has("assets/props"));

    // one of the same name with other bytes is in the way; the same bytes are not
    d.Put("assets/props/wood.png", "steel");
    CHECK(!d.Look("assets/box.obj", "assets/props/box.obj").Can());
    d.Put("assets/props/wood.png", "wood");
    CHECK(d.Look("assets/box.obj", "assets/props/box.obj").Can());

    // what is in a folder above goes only with that folder
    d.Put("assets/pack/shared/stone.png", "stone");
    d.Put("assets/pack/models/tower.gltf", R"({ "asset": { "version": "2.0" }, "images": [ { "uri": "../shared/stone.png" } ] })");
    plan = d.Look("assets/pack/models/tower.gltf", "assets/tower.gltf");
    CHECK(!plan.Can() && plan.problems.front().find("move the folder 'assets/pack'") != std::string::npos);
    CHECK(d.Do("assets/pack", "assets/packs/one").ok && ModelFiles::Of(P(d.root + "/assets/packs/one/models/tower.gltf")).size() == 1);
}

static void TestPicturesAModelNames()
{
    Disk d;
    d.Put("assets/kit/tower.gltf", kGltf);
    d.Put("assets/kit/tower.bin", "1234");
    d.Put("assets/kit/textures/stone.png", "stone");
    d.Put("assets/kit/free.png", "nobody's");
    d.Put("assets/S.dxscene", Scene("  \"environment\": { \"sky\": \"image\", \"image\": \"assets/kit/free.png\" },\n"));
    const auto before = d.All();
    for (const auto& [from, to] : { std::pair("assets/kit/textures/stone.png", "assets/kit/textures/rock.png"), std::pair("assets/kit/tower.bin", "assets/kit/data.bin"),
                                    std::pair("assets/kit/textures/stone.png", "assets/stone.png"), std::pair("assets/kit/textures", "assets/kit/tex") })
    {
        const FileMoves::Plan plan = d.Look(from, to);
        CHECK(!plan.Can() && plan.problems.front().find("assets/kit/tower.gltf") != std::string::npos);
    }
    CHECK(d.All() == before);
    CHECK(d.Do("assets/kit/free.png", "assets/sky.png").ok && d.Says("assets/S.dxscene", "assets/sky.png"));
    // both asked for at once, keeping their places
    CHECK(FileMoves::Do(FileMoves::Look(d.root, { { "assets/kit/tower.gltf", "assets/tower.gltf" }, { "assets/kit/tower.bin", "assets/tower.bin" }, { "assets/kit/textures", "assets/textures" } })).ok);
    CHECK(ModelFiles::Of(P(d.root + "/assets/tower.gltf")).size() == 2);
}

static void TestScenesPrefabsAndSkies()
{
    Disk d;
    std::string faces;
    for (const char* f : { "px", "nx", "py", "ny", "pz", "nz" }) { d.Put(std::string("assets/skies/noon/") + f + ".png", f); faces += (faces.empty() ? "\"" : ", \"") + std::string("assets/skies/noon/") + f + ".png\""; }
    d.Put("game.dxproject", "{ \"name\": \"x\", \"startScene\": \"assets/scenes/One.dxscene\" }");
    d.Put("assets/scenes/One.dxscene", Scene("  \"environment\": { \"sky\": \"cube\", \"cubeFaces\": [ " + faces + " ] },\n"));
    d.Put("assets/Lamp.dxprefab", Scene(""));
    std::string placed = Scene("");
    placed.insert(placed.find("\"name\": \"a\""), "\"prefab\": { \"file\": \"assets/Lamp.dxprefab\" }, ");
    d.Put("assets/Street.dxprefab", placed);
    FileMoves::Plan plan = d.Look("assets/scenes/One.dxscene", "assets/scenes/Start.dxscene");
    CHECK(plan.Can() && FileUsers::Count(plan.users) == "the project's start scene");
    CHECK(FileMoves::Do(plan).ok && d.Says("game.dxproject", "assets/scenes/Start.dxscene"));
    CHECK(d.Do("assets/skies/noon", "assets/skies/dusk").ok && d.Says("assets/scenes/Start.dxscene", "assets/skies/dusk/px.png") && d.Read("assets/scenes/Start.dxscene").find("noon") == std::string::npos);
    plan = d.Look("assets/Lamp.dxprefab", "assets/lights/Lamp.dxprefab");
    CHECK(Disk::Of(plan.users) == Names({ "assets/Street.dxprefab" }) && FileMoves::Do(plan).ok && d.Says("assets/Street.dxprefab", "assets/lights/Lamp.dxprefab"));
}

static void TestAllOrNothing()
{
    Disk d;
    d.Put("assets/kit/oak.glb", "an oak");
    d.Put("assets/kit/pine.glb", "a pine");
    d.Put("assets/A.dxscene", Scene("", "assets/kit/oak.glb#mesh/0"));
    d.Put("assets/B.dxscene", Scene("", "assets/kit/oak.glb#mesh/0"));
    const auto before = d.All();
    {
        const FileMoves::Plan plan = d.Look("assets/kit", "assets/new/place");
        fs::permissions(P(d.root + "/assets/B.dxscene"), kWrite, fs::perm_options::remove);       // since it was looked at
        const FileMoves::Result r = FileMoves::Do(plan);
        CHECK(!r.ok && !r.error.empty() && r.renamed.Empty() && r.changed.empty());
        d.Open();
        CHECK(d.All() == before);
    }
    {
        const FileMoves::Plan plan = d.Look("assets/kit", "assets/new/place");
        fs::create_directories(P(d.root + "/assets/new/place"));
        CHECK(!FileMoves::Do(plan).ok && d.Has("assets/kit/oak.glb") && d.Read("assets/A.dxscene") == before.at("assets/A.dxscene"));
        fs::remove_all(P(d.root + "/assets/new"));
    }
    {
        // a file held open by another program
        const FileMoves::Plan plan = FileMoves::Look(d.root, { { "assets/kit/pine.glb", "assets/pine.glb" }, { "assets/kit/oak.glb", "assets/oak.glb" } });
        std::ifstream held(P(d.root + "/assets/kit/oak.glb"), std::ios::binary);
        const FileMoves::Result r = FileMoves::Do(plan);
        held.close();
        CHECK(r.ok || d.All() == before);                            // (some systems let it be moved all the same)
    }
}

// What has changed between looking and doing, and what a move must not take from others.
static void TestWhatOthersHave()
{
    Disk d;
    // a scene made meanwhile
    d.Put("assets/oak.glb", "an oak");
    FileMoves::Plan plan = d.Look("assets/oak.glb", "assets/trees/oak.glb");
    d.Put("assets/New.dxscene", Scene("", "assets/oak.glb#mesh/0"));
    CHECK(plan.Can() && FileMoves::Do(plan).ok && d.Says("assets/New.dxscene", "assets/trees/oak.glb"));

    // other capitals, also of letters that are not ASCII
    d.Put("assets/\xC3\x84rger.png", "a");
    d.Put("assets/Sky.dxscene", Scene("  \"environment\": { \"sky\": \"image\", \"image\": \"assets/\xC3\x84RGER.png\" },\n"));
    CHECK(d.Do("assets/\xC3\x84rger.png", "assets/\xC3\xA4rger.png").ok && d.All().count("assets/\xC3\xA4rger.png") && d.Says("assets/Sky.dxscene", "assets/\xC3\xA4rger.png"));

    // a picture that would be taken for another one by a model that stays
    d.Put("assets/models/house.obj", "mtllib house.mtl\n");
    d.Put("assets/models/house.mtl", "newmtl a\nmap_Kd diffuse.png\n");
    d.Put("assets/textures/diffuse.png", "of the house");
    d.Put("assets/skies/diffuse.png", "a sky");
    d.Put("assets/skies/other.png", "another");
    const auto before = d.All();
    CHECK(!d.Do("assets/skies/diffuse.png", "assets/models/diffuse.png").ok && !d.Do("assets/skies/other.png", "assets/models/Diffuse.png").ok && d.All() == before);
    CHECK(d.Do("assets/skies/diffuse.png", "assets/models/sky.png").ok);

    // two models that each bring another picture to one place
    for (const char* tree : { "elm", "fir" })
    {
        const std::string t = tree;
        for (const std::string& name : { t, t + "2" }) { d.Put("assets/" + t + "/" + name + ".obj", "mtllib " + name + ".mtl\n"); d.Put("assets/" + t + "/" + name + ".mtl", "newmtl a\nmap_Kd textures/bark.png\n"); }
        d.Put("assets/" + t + "/textures/bark.png", "bark of " + t);
    }
    const auto trees = d.All();
    CHECK(!FileMoves::Do(FileMoves::Look(d.root, { { "assets/elm/elm.obj", "assets/wood/elm.obj" }, { "assets/fir/fir.obj", "assets/wood/fir.obj" } })).ok && d.All() == trees);

    // a copy that somebody uses by now stays when the move is taken back
    const auto there = [&](const std::string& scene, const std::string* open)
    {
        FileMoves::Result r = d.Do("assets/elm/elm.obj", "assets/wood/elm.obj");
        CHECK(r.ok && r.copied.size() == 1 && d.Has("assets/wood/textures/bark.png"));
        if (!scene.empty()) d.Put(scene, scene.ends_with(".obj") ? "mtllib elm.mtl\n" : Scene("  \"environment\": { \"sky\": \"image\", \"image\": \"assets/wood/textures/bark.png\" },\n"));
        const FileMoves::Plan back = FileMoves::Look(d.root, r.back, nullptr, r.copied);
        CHECK(back.Can() && FileMoves::Do(back).ok);
        FileMoves::RemoveCopies(d.root, back.unneeded, open);
        const bool has = d.Has("assets/wood/textures/bark.png");
        std::error_code ec;
        if (!scene.empty()) fs::remove(P(d.root + "/" + scene), ec);
        fs::remove_all(P(d.root + "/assets/wood"), ec);
        return has;
    };
    const std::string open = Scene("  \"environment\": { \"sky\": \"image\", \"image\": \"assets/wood/textures/bark.png\" },\n");
    CHECK(!there("", nullptr) && there("", &open) && there("assets/Uses.dxscene", nullptr));
}

static void TestWhatIsTheSame()
{
    Disk d;
    // a scene made in the folder while it was looked at goes with it
    d.Put("assets/village/oak.glb", "an oak");
    d.Put("assets/village/forest.dxscene", Scene("", "assets/village/oak.glb#mesh/0"));
    const FileMoves::Plan plan = d.Look("assets/village", "assets/world/village");
    d.Put("assets/village/forest copy.dxscene", Scene("", "assets/village/oak.glb#mesh/0"));
    const FileMoves::Result r = FileMoves::Do(plan);
    CHECK(r.ok && !d.Has("assets/village") && d.Says("assets/world/village/forest copy.dxscene", "assets/world/village/oak.glb") && r.renamed.Now("assets/village/forest copy.dxscene") == "assets/world/village/forest copy.dxscene");
    CHECK(FileMoves::Do(FileMoves::Look(d.root, r.back)).ok && d.Says("assets/village/forest copy.dxscene", "assets/village/oak.glb") && !d.Has("assets/world/village"));

    // a model that finds the same picture elsewhere is content; with another one it is not
    d.Put("assets/props/crate.obj", kObj);
    d.Put("assets/props/crate.mtl", kMtl);
    d.Put("assets/props/textures/wood.png", "wood");
    d.Put("assets/barrel/wood.png", "wood");
    d.Put("assets/other/wood.png", "another wood");
    CHECK(!d.Do("assets/other/wood.png", "assets/props/wood.png").ok && d.Has("assets/other/wood.png"));
    CHECK(d.Do("assets/barrel/wood.png", "assets/props/wood.png").ok);

    // a glTF looks for the pictures of another folder by their names, too
    d.Put("assets/models/house.gltf", R"({ "asset": { "version": "2.0" }, "images": [ { "uri": "../textures/Diffuse.png" } ] })");
    d.Put("assets/textures/Diffuse.png", "of the house");
    d.Put("assets/skies/diffuse.png", "a sky");
    const auto before = d.All();
    CHECK(!d.Do("assets/skies/diffuse.png", "assets/models/diffuse.png").ok && d.All() == before);
    // only the capitals: it still finds it
    CHECK(d.Do("assets/textures", "assets/Textures").ok && d.Do("assets/Textures/Diffuse.png", "assets/Textures/diffuse.png").ok && d.All().count("assets/Textures/diffuse.png"));

    // folders beside it that are not for pictures are none of a model's business
    for (const char* tree : { "elm", "fir", "oak" })
    {
        const std::string t = std::string("assets/pack/") + tree;
        d.Put(t + "/model.obj", "mtllib model.mtl\n");
        d.Put(t + "/model.mtl", "newmtl a\nmap_Kd bark.png\n");
        d.Put(t + "/bark.png", std::string("bark of ") + tree);
    }
    const FileMoves::Plan pack = d.Look("assets/pack/oak", "assets/pack/tree");
    CHECK(pack.Can() && pack.checks.empty() && FileMoves::Do(pack).ok);

    // a long name goes where it is put; letters are counted, not bytes
    std::string pines;
    for (int i = 0; i < 80; ++i) pines += "\xE6\xA3\xAE";
    CHECK(FileOps::CheckName(pines + ".png").empty() && !FileOps::CheckName(std::string(230, 'a')).empty());
}

// A picture's own settings (TextureSettings) go where it goes: by itself, and along with the model that needs it
static void TestAPicturesSettings()
{
    Disk d;
    d.Put("assets/props/crate.obj", kObj);
    d.Put("assets/props/crate.mtl", kMtl);
    d.Put("assets/props/wood.png", "wood");
    d.Put("assets/props/wood.png.import", "max_size=512");
    d.Put("assets/moss.png", "moss");
    d.Put("assets/moss.png.import", "max_size=256");
    CHECK(d.Do("assets/moss.png", "assets/ground/lichen.png").ok && d.Read("assets/ground/lichen.png.import") == "max_size=256" && !d.Has("assets/moss.png.import"));
    CHECK(d.Do("assets/props/crate.obj", "assets/new/crate.obj").ok && d.Has("assets/new/wood.png") && d.Read("assets/new/wood.png.import") == "max_size=512" && !d.Has("assets/props/wood.png.import"));
    const FileMoves::Deletion del = FileMoves::LookAtDeleting(d.root, { "assets/new/crate.obj" });
    CHECK(Names(del.along.begin(), del.along.end()) == Names({ "assets/new/crate.mtl", "assets/new/wood.png", "assets/new/wood.png.import" }));
    CHECK(FileMoves::LookAtDeleting(d.root, { "assets/ground/lichen.png" }).files.size() == 2);
}

static void TestDeleting()
{
    Disk d;
    d.Put("assets/props/crate.obj", kObj);
    d.Put("assets/props/crate.obj.import", "{}");
    d.Put("assets/props/crate.mtl", kMtl);
    d.Put("assets/props/wood.png", "wood");
    d.Put("assets/S.dxscene", Scene("", "assets/props/crate.obj#mesh/0"));
    const auto before = d.All();
    FileMoves::Deletion del = FileMoves::LookAtDeleting(d.root, { "assets/props/crate.obj" });
    CHECK(Names(del.files.begin(), del.files.end()) == Names({ "assets/props/crate.obj", "assets/props/crate.obj.import" }) && Disk::Of(del.users) == Names({ "assets/S.dxscene" }));
    CHECK(Names(del.along.begin(), del.along.end()) == Names({ "assets/props/crate.mtl", "assets/props/wood.png" }) && del.alongBytes > 4);
    // a picture another model or a scene uses stays
    d.Put("assets/props/shelf.obj", kObj);
    CHECK(FileMoves::LookAtDeleting(d.root, { "assets/props/crate.obj" }).along.empty());
    fs::remove(P(d.root + "/assets/props/shelf.obj"));
    d.Put("assets/T.dxscene", Scene("  \"environment\": { \"sky\": \"image\", \"image\": \"assets/props/wood.png\" },\n"));
    del = FileMoves::LookAtDeleting(d.root, { "assets/props/crate.obj" });
    CHECK(Names(del.along.begin(), del.along.end()) == Names({ "assets/props/crate.mtl" }) && Disk::Of(del.users) == Names({ "assets/S.dxscene" }));
    fs::remove(P(d.root + "/assets/T.dxscene"));
    // a document that cannot be read may name it: it stays
    d.Put("assets/T.dxscene", "{ broken, \"assets/props/wood.png\"");
    del = FileMoves::LookAtDeleting(d.root, { "assets/props/crate.obj" });
    CHECK(Names(del.along.begin(), del.along.end()) == Names({ "assets/props/crate.mtl" }) && del.unreadable.size() == 1);
    fs::remove(P(d.root + "/assets/T.dxscene"));
    // the picture itself: a model names it. The whole folder: only the scene is left
    CHECK(Disk::Of(FileMoves::LookAtDeleting(d.root, { "assets/props/wood.png" }).users) == Names({ "assets/props/crate.obj" }));
    del = FileMoves::LookAtDeleting(d.root, { "assets/props" });
    CHECK(del.files.size() == 4 && del.along.empty() && Disk::Of(del.users) == Names({ "assets/S.dxscene" }));
    CHECK(d.All() == before);

    fs::remove_all(P(d.root + "/assets/props/sub"));
    d.Put("assets/x/y/z.png", "z");
    fs::remove(P(d.root + "/assets/x/y/z.png"));
    FileMoves::RemoveEmptied(d.root, { "assets/x/y/z.png", "assets/props/wood.png" }, "assets");
    CHECK(!d.Has("assets/x") && d.Has("assets/props") && d.Has("assets"));
}

static void TestNames()
{
    Disk d;
    RenamedFiles r(d.root);
    CHECK(r.Empty() && r.Now("assets/a.glb") == "assets/a.glb");
    r.Add("assets/a.glb", "assets/b.glb");
    r.Add("assets/x.png", "assets/y.png");
    CHECK(r.Count() == 2 && r.Now("Assets\\A.GLB") == "assets/b.glb" && r.Now(d.root + "/assets/a.glb") == "assets/b.glb" && r.Now("") == "" && r.Now("assets/c.glb") == "assets/c.glb");
    CHECK(r.Path(d.root + "/assets/a.glb") == d.root + "/assets/b.glb");
    // a document without them is the same to the last byte, whatever it is
    // (what a copy of a missing prefab keeps is text in a text)
    const std::string kept = R"({"prefabs":{},"entities":[{"id":"1","instance":{"missing":"{\"file\":\"assets/L.dxprefab\",\"changes\":[{\"set\":{\"meshRenderer\":{\"mesh\":\"model/assets/a.glb#mesh/0\"}}}]}"}}]})";
    CHECK(r.In(kept).find("model/assets/b.glb#mesh/0") != std::string::npos && r.In(kept).find("assets/a.glb") == std::string::npos);
    Names keptNames;
    CHECK(FileUsers::NamesIn(kept, d.root, { RenamedFiles::KeyOf("assets/a.glb", d.root) }, keptNames) && keptNames.size() == 1);
    // letters an earlier editor stored as the system wrote them: a name all the same, never the end of the program
    for (const char* old : { "assets/W\xE4nde.png", "assets/\x81\x8D\xFF.png" }) { AssetNames::FromStoredPath(old, d.root); AssetNames::ToStoredPath(old, d.root); r.Now(old); CHECK(AssetReferences::LooksLikeAsset(old)); }
    if (FileOps::ToPathOfAnyLetters("\xE4") == P("\xC3\xA4")) CHECK(AssetNames::FromStoredPath("assets/W\xE4nde.png", d.root) == d.root + "/assets/W\xC3\xA4nde.png");
    CHECK(FileOps::Key(P(d.root + "/assets/\xC3\x84RGER.png")) == FileOps::Key(P(d.root + "/assets/\xC3\xA4rger.png")));
    const std::string odd = "{ \"entities\" : [ ],   \"n\":1.50 }";
    CHECK(r.In(odd) == odd && r.In("assets/a.glb is no JSON") == "assets/a.glb is no JSON");
    CHECK(r.In(Scene("", "assets/a.glb#mesh/0")).find("assets/b.glb#mesh/0") != std::string::npos);
    // an undo state says which version of each prefab it knew
    r.Add("assets/L.dxprefab", "assets/lights/L.dxprefab");
    r.versions["1111"] = "2222";
    const std::string state = r.In(Scene("  \"prefabs\": { \"assets/L.dxprefab\": \"1111\", \"assets/M.dxprefab\": \"3333\" },\n"));
    CHECK(state.find("\"assets/lights/L.dxprefab\": \"2222\"") != std::string::npos && state.find("\"assets/M.dxprefab\": \"3333\"") != std::string::npos);

    CHECK(FileOps::CheckName("oak.glb").empty() && FileOps::CheckName("\xE6\xA3\xAE #1").empty());
    for (const char* bad : { "", "a/b", "a:b", "con", "NUL.txt", "end.", "end ", " start", ".hidden", "a\nb" }) CHECK(!FileOps::CheckName(bad).empty());
}

int main()
{
    TestNames();
    TestAModelIsRenamed();
    TestWhatIsRefused();
    TestAFolder();
    TestWhatAModelNeedsGoesAlong();
    TestPicturesAModelNames();
    TestScenesPrefabsAndSkies();
    TestAllOrNothing();
    TestWhatOthersHave();
    TestWhatIsTheSame();
    TestAPicturesSettings();
    TestDeleting();
    if (g_failed) { std::printf("%d checks failed\n", g_failed); return 1; }
    std::printf("file_moves_tests: all checks passed\n");
    return 0;
}
