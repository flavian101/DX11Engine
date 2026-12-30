// ProjectImport (a file from anywhere copied into the project with what it needs) and ModelFiles (what that is). Real files in a temporary folder.
#include "project/ProjectImport.h"
#include "assets/model/ModelFiles.h"
#include "assets/model/TextureSearch.h"
#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#undef near
#undef far
#endif
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static fs::path P(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
static std::string U(const fs::path& p) { const auto s = p.generic_u8string(); return std::string(s.begin(), s.end()); }
static std::string Read(const std::string& file) { std::ifstream in(P(file), std::ios::binary); std::ostringstream s; s << in.rdbuf(); return s.str(); }
static void Put(const std::string& file, const std::string& bytes) { fs::create_directories(P(file).parent_path()); std::ofstream(P(file), std::ios::binary) << bytes; }

struct Disk
{
    fs::path folder = fs::temp_directory_path() / "dx_project_import_tests";
    std::string away = U(folder / "downloads"), assets = U(folder / P("My g\xC3\xA4me") / "assets");       // (a name that is not ASCII)
    Disk() { std::error_code ec; fs::remove_all(folder, ec); fs::create_directories(P(assets)); fs::create_directories(P(away)); }
    ~Disk() { std::error_code ec; fs::remove_all(folder, ec); }
    // every file of the project, seen from the assets folder
    std::set<std::string> Files() const
    {
        std::set<std::string> all;
        for (const auto& e : fs::recursive_directory_iterator(P(assets))) all.insert(U(e.path().lexically_relative(P(assets))) + (e.is_directory() ? "/" : ""));
        for (auto it = all.begin(); it != all.end();) it = it->back() == '/' ? all.erase(it) : std::next(it);
        return all;
    }
    bool HasLeftovers() const { for (const auto& e : fs::recursive_directory_iterator(P(assets))) if (U(e.path().filename())[0] == '.') return true; return false; }
};
using Names = std::set<std::string>;

static std::set<std::string> NeededBy(const std::string& model) { std::set<std::string> at; for (const auto& f : ModelFiles::Of(P(model))) at.insert(f.at); return at; }

static void TestOneFile()
{
    Disk d;
    Put(d.away + "/oak.glb", "an oak");
    Put(d.away + "/other.png", "not its business");
    const auto then = fs::file_time_type::clock::now() - std::chrono::hours(100);
    fs::last_write_time(P(d.away + "/oak.glb"), then);
    const auto r = ProjectImport::Bring(d.away + "/oak.glb", d.assets + "/models");
    CHECK(r.ok && !r.wasThere && r.files == 1 && r.bytes == 6 && r.file == d.assets + "/models/oak.glb");
    CHECK(Read(r.file) == "an oak" && fs::last_write_time(P(r.file)) == fs::last_write_time(P(d.away + "/oak.glb")));
    CHECK(d.Files() == Names({ "models/oak.glb" }) && !d.HasLeftovers() && Read(d.away + "/oak.glb") == "an oak");
    CHECK(ProjectImport::Describe(d.away + "/oak.glb", r).rfind("Copied oak.glb to ", 0) == 0);

    // the same again, also under its other time: it is there
    fs::last_write_time(P(d.away + "/oak.glb"), fs::file_time_type::clock::now());
    const auto again = ProjectImport::Bring(d.away + "/oak.glb", d.assets + "/models");
    CHECK(again.ok && again.wasThere && again.file == r.file && again.files == 0 && d.Files().size() == 1);

    // another file of that name: both stay what they are. As many bytes, only one differs
    Put(d.away + "/new/oak.glb", "an oaK");
    const auto other = ProjectImport::Bring(d.away + "/new/oak.glb", d.assets + "/models");
    CHECK(other.ok && !other.wasThere && other.file == d.assets + "/models/oak 2.glb" && Read(other.file) == "an oaK" && Read(r.file) == "an oak");
    CHECK(ProjectImport::Describe(d.away + "/new/oak.glb", other).find("as oak 2.glb") != std::string::npos);
    CHECK(ProjectImport::Bring(d.away + "/new/oak.glb", d.assets + "/models").file == other.file);

    // the settings somebody chose for the model come along, and are no reason for a folder
    Put(d.away + "/pine.glb", "a pine"); Put(d.away + "/pine.glb.import", "unit=cm\n");
    const auto pine = ProjectImport::Bring(d.away + "/pine.glb", d.assets + "/models");
    CHECK(pine.ok && pine.files == 2 && pine.file == d.assets + "/models/pine.glb" && Read(d.assets + "/models/pine.glb.import") == "unit=cm\n" && !d.HasLeftovers());

    // ... and a picture's: with it alone, and with a model that needs it
    Put(d.away + "/moss.png", "moss"); Put(d.away + "/moss.png.import", "max_size=512\n");
    const auto moss = ProjectImport::Bring(d.away + "/moss.png", d.assets + "/textures");
    CHECK(moss.ok && moss.files == 2 && Read(d.assets + "/textures/moss.png.import") == "max_size=512\n");
    Put(d.away + "/hut/hut.obj", "mtllib hut.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl a\nf 1 2 3\n"); Put(d.away + "/hut/hut.mtl", "newmtl a\nmap_Kd planks.png\n");
    Put(d.away + "/hut/planks.png", "planks"); Put(d.away + "/hut/planks.png.import", "max_size=256\n");
    const auto hut = ProjectImport::Bring(d.away + "/hut/hut.obj", d.assets + "/models");
    CHECK(hut.ok && Read(d.assets + "/models/hut/planks.png.import") == "max_size=256\n");

    // no such file; a folder that cannot be made
    CHECK(!ProjectImport::Bring(d.away + "/none.glb", d.assets + "/models").ok);
    const auto blocked = ProjectImport::Bring(d.away + "/oak.glb", d.assets + "/models/oak.glb/inside");
    CHECK(!blocked.ok && !blocked.error.empty());
    CHECK(ProjectImport::Bring(d.away + "/oak.glb", d.assets + "/models").wasThere);
}

static void TestNamesThatAreNotAscii()
{
    Disk d;
    const std::string tree = d.away + "/B\xC3\xA4ume/L\xC3\xA4rche.gltf";
    Put(tree, "{\"asset\":{},\"images\":[{\"uri\":\"Rinde gr\xC3\xBCn.png\"},{\"uri\":\"N%C3%A4del.png\"}],\"buffers\":[{\"uri\":\"data.bin\"}]}");
    Put(d.away + "/B\xC3\xA4ume/Rinde gr\xC3\xBCn.png", "bark"); Put(d.away + "/B\xC3\xA4ume/N\xC3\xA4""del.png", "needles"); Put(d.away + "/B\xC3\xA4ume/data.bin", "numbers");
    const auto r = ProjectImport::Bring(tree, d.assets + "/models");
    CHECK(r.ok && r.files == 4 && r.file == d.assets + "/models/L\xC3\xA4rche/L\xC3\xA4rche.gltf");
    CHECK(Read(d.assets + "/models/L\xC3\xA4rche/Rinde gr\xC3\xBCn.png") == "bark" && Read(d.assets + "/models/L\xC3\xA4rche/N\xC3\xA4""del.png") == "needles");
}

static void TestAModelWithItsFiles()
{
    Disk d;
    // a glTF: its numbers one folder up, its pictures below; an unused picture stays behind
    const std::string ship = d.away + "/ship/export/ship.gltf";
    Put(ship, R"({"asset":{"version":"2.0"},"buffers":[{"uri":"../data/hull%20one.bin"}],"images":[{"uri":"tex/wood.png"},{"uri":"tex\/sail.png"}]})");
    Put(d.away + "/ship/data/hull one.bin", "numbers"); Put(d.away + "/ship/export/tex/wood.png", "wood"); Put(d.away + "/ship/export/tex/sail.png", "sail");
    Put(d.away + "/ship/export/tex/unused.png", "unused");
    CHECK(NeededBy(ship) == Names({ "../data/hull one.bin", "tex/wood.png", "tex/sail.png" }));
    const auto r = ProjectImport::Bring(ship, d.assets + "/models");
    CHECK(r.ok && r.files == 4 && r.file == d.assets + "/models/ship/export/ship.gltf");
    CHECK(d.Files() == Names({ "models/ship/export/ship.gltf", "models/ship/data/hull one.bin", "models/ship/export/tex/wood.png", "models/ship/export/tex/sail.png" }));
    CHECK(ProjectImport::Bring(ship, d.assets + "/models").wasThere);
    CHECK(NeededBy(r.file) == NeededBy(ship));                                     // the copy finds the copies

    // what lies about in the same folder is not its business, whatever else is called like that in it
    Put(d.away + "/cup.gltf", R"({"asset":{},"materials":[{"name":"holiday.png"}],"images":[{"uri":"data:image/png;base64,AAAA","name":"holiday.png"},{"uri":"cup.png"}]})");
    Put(d.away + "/holiday.png", "private"); Put(d.away + "/cup.png", "cup");
    CHECK(NeededBy(d.away + "/cup.gltf") == Names({ "cup.png" }));

    // one of its pictures is another one now: not the same model any more
    Put(d.away + "/ship/export/tex/sail.png", "SAIL");
    const auto newer = ProjectImport::Bring(ship, d.assets + "/models");
    CHECK(newer.ok && newer.file == d.assets + "/models/ship 2/export/ship.gltf" && Read(d.assets + "/models/ship/export/tex/sail.png") == "sail");

    // an OBJ, whose material file names the pictures
    Put(d.away + "/box/box.obj", "mtllib box.mtl\nv 0 0 0\n"); Put(d.away + "/box/box.mtl", "newmtl a\nmap_Kd maps/box colour.png\n"); Put(d.away + "/box/maps/box colour.png", "c");
    const auto box = ProjectImport::Bring(d.away + "/box/box.obj", d.assets + "/props");
    CHECK(box.ok && box.files == 3 && fs::exists(P(d.assets + "/props/box/maps/box colour.png")) && box.file == d.assets + "/props/box/box.obj");
}

// Pictures beside the model's folder, and one named by its whole path on this disk: the copy must use its own, not the ones it was copied from.
static void TestPicturesFromElsewhere()
{
    Disk d;
    const std::string distant = d.away + "/work/paint/TX_Skin.png";
    Put(distant, "skin"); Put(d.away + "/horse/textures/TX_Mane.png", "mane");
    std::string fbx = "Kaydara FBX Binary";
    std::string back = distant; for (char& c : back) if (c == '/') c = '\\';
    for (const std::string& s : { std::string("Filename"), back + "Q", back, std::string("C:\\nowhere\\TX_Mane.png"), std::string("C:\\nowhere\\TX_Gone.png") }) { fbx.push_back('\0'); fbx.push_back('\x01'); fbx += s; }
    const std::string horse = d.away + "/horse/source/Horse.fbx";
    Put(horse, fbx);
    CHECK(NeededBy(horse) == Names({ "textures/TX_Skin.png", "../textures/TX_Mane.png" }));
    const auto r = ProjectImport::Bring(horse, U(d.folder / "game/assets/models"));
    CHECK(r.ok && r.files == 3 && r.file == U(d.folder / "game/assets/models/Horse/source/Horse.fbx"));
    const fs::path home = P(r.file).parent_path();
    CHECK(fs::path(TextureSearch::Resolve(back, home)).lexically_normal() == (home / "textures/TX_Skin.png").lexically_normal());
    CHECK(fs::path(TextureSearch::Resolve("C:\\nowhere\\TX_Mane.png", home)).lexically_normal() == (home.parent_path() / "textures/TX_Mane.png").lexically_normal());
    // where no copy lies beside it, a whole path is what it says; also when one of the name does, but is another picture
    CHECK(fs::equivalent(TextureSearch::Resolve(back, P(horse).parent_path()), P(distant)));
    Put(U(home / "textures/TX_Skin.png"), "another skin");
    CHECK(fs::equivalent(TextureSearch::Resolve(back, home), P(distant)));
}

// The importer decides which file a name means: only that one comes along, wherever others of the name lie, and however many files lie about.
static void TestOnlyWhatIsNamed()
{
    Disk d;
    Put(d.away + "/chair.obj", "mtllib chair.mtl\n");
    Put(d.away + "/chair.mtl", "map_Kd diffuse.png\nmap_Bump -bm 0.5 chair tex/deep/the bump.png\nmap_Ks a.png b.png\n");
    Put(d.away + "/castle/diffuse.png", "a castle"); Put(d.away + "/holiday/a.png", "private"); Put(d.away + "/chair tex/deep/the bump.png", "bump");
    CHECK(NeededBy(d.away + "/chair.obj") == Names({ "chair.mtl", "chair tex/deep/the bump.png" }));
    Put(d.away + "/textures/diffuse.png", "its own"); Put(d.away + "/a.png", "a"); Put(d.away + "/b.png", "b");
    CHECK(NeededBy(d.away + "/chair.obj") == Names({ "chair.mtl", "chair tex/deep/the bump.png", "textures/diffuse.png", "a.png", "b.png" }));

    // two pictures of one name and size, far apart: each keeps being the one it was, also when the originals are gone
    const std::string wall = d.away + "/lib/wall/colour.tga", roof = d.away + "/lib/roof/colour.tga", other = d.away + "/old/roof/colour.tga";
    Put(wall, "wall"); Put(roof, "roof"); Put(other, "OLD!");
    Put(d.away + "/house/house.obj", "mtllib house.mtl\n"); Put(d.away + "/house/house.mtl", "map_Kd " + wall + "\nmap_Kd " + roof + "\nmap_Kd " + other + "\n");
    const auto house = ProjectImport::Bring(d.away + "/house/house.obj", U(d.folder / "game/assets/models"));
    CHECK(house.ok && house.files == 5);
    const fs::path home = P(house.file).parent_path();
    const auto seen = [&](const std::string& name) { return Read(U(P(TextureSearch::Resolve(name, home)))); };
    const auto near = [&](const std::string& name) { return U(P(TextureSearch::Resolve(name, home))).rfind(U(home), 0) == 0; };
    CHECK(seen(wall) == "wall" && seen(roof) == "roof" && seen(other) == "OLD!" && near(wall) && near(roof) && near(other));
    fs::rename(P(d.away + "/lib"), P(d.away + "/lib2")); fs::rename(P(d.away + "/old"), P(d.away + "/old2"));
    CHECK(seen(wall) == "wall" && seen(roof) == "roof" && seen(other) == "OLD!");

    // copied once more, from the project (Build Game): still the same three, where nothing of the originals is left
    const auto further = ProjectImport::Bring(house.file, U(d.folder / "second/assets/models"));
    fs::rename(home, d.folder / "gone");
    const auto seenThere = [&](const std::string& name) { return Read(U(P(TextureSearch::Resolve(name, P(further.file).parent_path())))); };
    CHECK(further.ok && further.files == 5 && seenThere(wall) == "wall" && seenThere(roof) == "roof" && seenThere(other) == "OLD!");

    // an FBX says each picture twice, by its author's path and from the model: they stay where they are
    std::string fbx = "Kaydara FBX Binary";
    for (const char* wood : { "wood", "brick" }) for (const std::string& path : { std::string("C:\\artist\\home\\"), std::string() }) { fbx.push_back('\0'); fbx += path + "textures\\" + wood + "\\basecolor.png"; }
    Put(d.away + "/home/home.fbx", fbx); Put(d.away + "/home/textures/wood/basecolor.png", "wood"); Put(d.away + "/home/textures/brick/basecolor.png", "brick");
    CHECK(NeededBy(d.away + "/home/home.fbx") == Names({ "textures/wood/basecolor.png", "textures/brick/basecolor.png" }));
    // a name with a space whose end is the name of another picture; one that exists and is named by its whole path in a glTF
    Put(d.away + "/bark/tree.obj", "mtllib tree.mtl\n"); Put(d.away + "/bark/tree.mtl", "map_Kd C:\\artist\\old bark.png\n"); Put(d.away + "/bark/bark.png", "bark"); Put(d.away + "/bark/old bark.png", "old");
    CHECK(NeededBy(d.away + "/bark/tree.obj").count("old bark.png") == 1);
    Put(d.away + "/abs/ship.gltf", "{\"asset\":{},\"images\":[{\"uri\":\"" + d.away + "/bark/bark.png\"}]}");
    CHECK(NeededBy(d.away + "/abs/ship.gltf") == Names({ "textures/bark.png" }));
    // a place that another model's picture has
    std::vector<std::string> at;
    for (const auto& f : ModelFiles::Of(P(d.away + "/abs/ship.gltf"), nullptr, [](const std::string& place, const fs::path&) { return place == "textures/bark.png"; })) at.push_back(f.at);
    CHECK(at == std::vector<std::string>{ "textures/bark/bark.png" });

    // named by its whole path, and it lies in a folder beside the model's that nobody would look into
    Put(d.away + "/art/floor/normal.tga", "floor"); Put(d.away + "/art/wall/normal.tga", "wall!"); Put(d.away + "/art/wall/wall.obj", "mtllib wall.mtl\n");
    Put(d.away + "/art/wall/wall.mtl", "map_Bump normal.tga\nmap_Bump " + d.away + "/art/floor/normal.tga\n");
    CHECK(Read(TextureSearch::Resolve(d.away + "/art/floor/normal.tga", P(d.away + "/art/wall"))) == "floor");       // (as long as the near one: another all the same)
    CHECK(NeededBy(d.away + "/art/wall/wall.obj") == Names({ "wall.mtl", "normal.tga", "textures/floor/normal.tga" }));
    Put(d.away + "/art/wall/sub/normal.tga", "sub"); Put(d.away + "/art/wall/wall.mtl", "map_Bump -bm 0.5 sub/normal.tga\nmap_Bump -bm 0.5 sub/normal.tga\n");
    CHECK(NeededBy(d.away + "/art/wall/wall.obj") == Names({ "wall.mtl", "sub/normal.tga" }));
}

// Files a reader opens that are not named as they lie on the disk, or not at all.
static void TestWhatReadersKnow()
{
    Disk d;
    Put(d.away + "/house.obj", "mtllib untitled.mtl\n"); Put(d.away + "/house.mtl", "map_Kd house.png\n"); Put(d.away + "/house.png", "h");
    CHECK(NeededBy(d.away + "/house.obj") == Names({ "house.mtl", "house.png" }));
    // letters of the system, not UTF-8: found where it is there, never a crash
    Put(d.away + "/ansi/a.obj", "mtllib a.mtl\n"); Put(d.away + "/ansi/a.mtl", "map_Kd C:\\Users\\J\xF6rg\\bark.png\nmap_Kd ../B\xE4ume/x.png\nmap_Kd Rinde gr\xFCn.png\nmap_Kd \x81\x8D\xFF.png\n"); Put(d.away + "/ansi/bark.png", "b");
    Put(d.away + "/ansi/Rinde gr\xC3\xBCn.png", "r");
    DWORD page = 0;
    GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&page), sizeof(page) / sizeof(wchar_t));
    CHECK(ProjectImport::Bring(d.away + "/ansi/a.obj", d.assets + "/models").ok && NeededBy(d.away + "/ansi/a.obj").count("bark.png") == 1);
    const std::string green = TextureSearch::Resolve("Rinde gr\xFCn.png", P(d.away) / "ansi");             // (as the importer asks)
    if (page == 1252) CHECK(green.ends_with("Rinde gr\xC3\xBCn.png") && NeededBy(d.away + "/ansi/a.obj").size() == 3);
    // glTF 1: objects by name. A name with "%20" really in it. A picture the importer takes from somewhere else than the glTF says: both
    Put(d.away + "/one/duck.gltf", R"({"asset":{"version":"1.0"},"buffers":{"duck":{"uri":"Duck0.bin"}},"images":{"skin":{"uri":"skin.png"}}})"); Put(d.away + "/one/Duck0.bin", "n"); Put(d.away + "/one/skin.png", "s");
    CHECK(NeededBy(d.away + "/one/duck.gltf") == Names({ "Duck0.bin", "skin.png" }));
    Put(d.away + "/two/ship.gltf", R"({"asset":{},"buffers":[{"uri":"hull%20one.bin"}],"images":[{"uri":"../common/bark.png"}]})");
    Put(d.away + "/two/hull%20one.bin", "n"); Put(d.away + "/common/bark.png", "far"); Put(d.away + "/two/textures/bark.png", "own");
    CHECK(NeededBy(d.away + "/two/ship.gltf") == Names({ "hull%20one.bin", "../common/bark.png", "textures/bark.png" }));
    // a person of three parts, their skins and pictures; its settings come along
    for (const char* part : { "lower", "upper", "head" }) { Put(d.away + "/sarge/" + part + ".md3", "IDP3"); Put(d.away + "/sarge/" + part + "_default.skin", std::string("l_legs,models/players/sarge/") + part + ".tga\n"); Put(d.away + "/sarge/" + part + ".tga", part); }
    Put(d.away + "/sarge/upper.md3.import", "unit=cm\n");
    const auto sarge = ProjectImport::Bring(d.away + "/sarge/upper.md3", d.assets + "/models");
    CHECK(ProjectImport::UsualFolder("upper.md3") == "models" && sarge.ok && sarge.files == 10 && fs::exists(P(d.assets + "/models/upper/head.tga")) && fs::exists(P(d.assets + "/models/upper/upper.md3.import")));
    Put(d.away + "/imp/imp.md5mesh", "MD5Version 10\nshader \"models/imp.tga\"\n"); Put(d.away + "/imp/imp.md5anim", "a"); Put(d.away + "/imp/imp.tga", "t");
    CHECK(NeededBy(d.away + "/imp/imp.md5mesh") == Names({ "imp.md5anim", "imp.tga" }));
    // Blender names pictures from its file's folder with "//"
    Put(d.away + "/b/b.blend", std::string("BLENDER\0//tex\\stone.png\0", 24)); Put(d.away + "/b/tex/stone.png", "s");
    CHECK(NeededBy(d.away + "/b/b.blend") == Names({ "tex/stone.png" }));
}

// Two threads and the same place: one waits for the other, and nothing is mixed or lost.
static void TestSeveralAtOnce()
{
    Disk d;
    const std::string big(6 << 20, 'x');
    for (const char* at : { "/one", "/two" }) { Put(d.away + at + "/tree/tree.obj", "mtllib tree.mtl\n"); Put(d.away + at + "/tree/tree.mtl", "map_Kd bark.png\n"); Put(d.away + at + "/tree/bark.png", big + at); }
    std::vector<ProjectImport::Result> r(6);
    std::vector<std::thread> threads;
    for (size_t i = 0; i < r.size(); ++i) threads.emplace_back([&, i] { r[i] = ProjectImport::Bring(d.away + (i % 2 ? "/one" : "/two") + "/tree/tree.obj", d.assets + "/models"); });
    for (std::thread& t : threads) t.join();
    for (size_t i = 0; i < r.size(); ++i) CHECK(r[i].ok && r[i].file == r[i % 2].file && Read(U(P(r[i].file).parent_path() / "bark.png")) == big + (i % 2 ? "/one" : "/two"));
    CHECK(r[0].file != r[1].file && d.Files().size() == 6 && !d.HasLeftovers());
}

// A prefab whose copy names the copies of its files is the same prefab.
static void TestPrefabs()
{
    Disk d;
    const auto prefab = [](const std::string& model, const std::string& name) { return R"({"format":"dxprefab","version":1,"entities":[{"name":")" + name + R"(","mesh":"model/)" + model + R"(#mesh/0"}]})"; };
    Put(d.away + "/pine.glb", "a pine"); Put(d.away + "/lamp.dxprefab", prefab(d.away + "/pine.glb", "Lamp"));
    const auto lamp = ProjectImport::Bring(d.away + "/lamp.dxprefab", d.assets + "/prefabs");
    CHECK(lamp.ok && ProjectImport::Bring(d.away + "/pine.glb", d.assets + "/models").ok);
    Put(lamp.file, prefab("assets/models/pine.glb", "Lamp"));
    const auto again = ProjectImport::Bring(d.away + "/lamp.dxprefab", d.assets + "/prefabs");
    CHECK(again.wasThere && again.file == lamp.file);
    Put(d.assets + "/models/pine.glb", "another");
    CHECK(ProjectImport::Bring(d.away + "/lamp.dxprefab", d.assets + "/prefabs").file == d.assets + "/prefabs/lamp 2.dxprefab");
    Put(d.assets + "/models/pine.glb", "a pine"); Put(d.away + "/lamp.dxprefab", prefab(d.away + "/pine.glb", "Big lamp"));
    CHECK(ProjectImport::Bring(d.away + "/lamp.dxprefab", d.assets + "/prefabs").file == d.assets + "/prefabs/lamp 3.dxprefab");
}

static void TestPicturesAndTheirFolders()
{
    Disk d;
    for (const char* face : { "back", "bottom", "front", "left", "right", "top" }) Put(d.away + "/night/" + face + ".png", face);
    Put(d.away + "/grass.png", "g"); Put(d.away + "/rock.dxrock", "{}"); Put(d.away + "/lamp.dxprefab", "{}"); Put(d.away + "/noon.hdr", "h"); Put(d.away + "/hills.r16", "r");
    CHECK(ProjectImport::UsualFolder(d.away + "/grass.png") == "textures" && ProjectImport::UsualFolder(d.away + "/night/left.png") == "skies" && ProjectImport::UsualFolder(d.away + "/noon.hdr") == "skies");
    CHECK(ProjectImport::UsualFolder("x/A.FBX") == "models" && ProjectImport::UsualFolder("a.dxrock") == "rocks" && ProjectImport::UsualFolder("a.dxprefab") == "prefabs" && ProjectImport::UsualFolder("a.r16") == "heightmaps");
    // a face of a cube map brings the others, and they find it there
    const auto left = ProjectImport::Bring(d.away + "/night/left.png", d.assets + "/skies"), top = ProjectImport::Bring(d.away + "/night/top.png", d.assets + "/skies");
    CHECK(left.ok && left.files == 6 && left.file == d.assets + "/skies/night/left.png" && top.wasThere && top.file == d.assets + "/skies/night/top.png");
    CHECK(ProjectImport::Bring(d.away + "/grass.png", d.assets + "/textures").files == 1);

    CHECK(ProjectImport::IsInside(d.assets + "/textures/grass.png", d.assets) && !ProjectImport::IsInside(d.away + "/grass.png", d.assets) && !ProjectImport::IsInside(d.assets + "2/a.png", d.assets));
    CHECK(ProjectImport::IsInside("assets/a.png", "assets") && ProjectImport::IsInside("assets/a.png", ".") && !ProjectImport::IsInside("assets/../a.png", "assets"));
}

// Stopped in the middle, or a file it needs that cannot be read: nothing of it is there.
static void TestAllOrNothing()
{
    Disk d;
    Put(d.away + "/big/big.obj", "mtllib big.mtl\n"); Put(d.away + "/big/big.mtl", "map_Kd big.png\n"); Put(d.away + "/big/big.png", std::string(5 << 20, 'x'));
    std::atomic<bool> stop{ false };
    uint64_t last = 0, all = 0;
    const auto r = ProjectImport::Bring(d.away + "/big/big.obj", d.assets + "/models", [&](uint64_t done, uint64_t total) { CHECK(done >= last && done <= total); last = done; all = total; if (done > (2u << 20)) stop = true; }, &stop);
    CHECK(!r.ok && r.error == "it was stopped" && d.Files().empty() && !d.HasLeftovers() && all > (5u << 20));
    // what an editor that ended in the middle left behind is no trouble
    Put(d.assets + "/models/.importing big/big.png", "half");
    const auto whole = ProjectImport::Bring(d.away + "/big/big.obj", d.assets + "/models");
    CHECK(whole.ok && whole.files == 3 && !d.HasLeftovers() && fs::file_size(P(d.assets + "/models/big/big.png")) == (5u << 20));
#ifdef _WIN32
    Put(d.away + "/held/held.obj", "mtllib held.mtl\n"); Put(d.away + "/held/held.mtl", "x");
    const HANDLE held = CreateFileW(P(d.away + "/held/held.mtl").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);       // (nobody else may read it)
    const auto locked = ProjectImport::Bring(d.away + "/held/held.obj", d.assets + "/models");
    CloseHandle(held);
    CHECK(!locked.ok && locked.error.find("held.mtl") != std::string::npos && !fs::exists(P(d.assets + "/models/held")) && !d.HasLeftovers());
#endif
}

static void TestOnItsOwnThread()
{
    Disk d;
    Put(d.away + "/a.glb", "a"); Put(d.away + "/b.glb", "b");
    ProjectImporter importer;
    importer.Ask(d.away + "/a.glb", d.assets + "/models", 7);
    importer.Ask(d.away + "/none.glb", d.assets + "/models", 8);
    importer.Ask(d.away + "/b.glb", d.assets + "/models", 9);
    std::vector<ProjectImporter::Done> done;
    for (int i = 0; i < 5000 && done.size() < 3; ++i) { ProjectImporter::Done one; if (importer.Take(one)) done.push_back(one); else std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(done.size() == 3 && importer.Pending() == 0);
    if (done.size() == 3) CHECK(done[0].tag == 7 && done[0].result.ok && done[1].tag == 8 && !done[1].result.ok && done[2].tag == 9 && done[2].result.ok);
    // gone while it copies: it stops, and leaves nothing
    Put(d.away + "/huge.glb", std::string(64 << 20, 'x'));
    { ProjectImporter brief; brief.Ask(d.away + "/huge.glb", d.assets + "/huge", 1); std::this_thread::sleep_for(std::chrono::milliseconds(3)); }
    CHECK(!d.HasLeftovers());
}

// --bring <file> <folder>: does it with a file of yours, and says what came along.
static int BringThis(const std::string& file, const std::string& folder)
{
    const auto start = std::chrono::steady_clock::now();
    const auto needed = ModelFiles::Of(P(file));
    const auto looked = std::chrono::steady_clock::now();
    for (const auto& f : needed) std::printf("  %s  <-  %s\n", f.at.c_str(), U(f.from).c_str());
    const auto r = ProjectImport::Bring(file, folder);
    const auto ms = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
    std::printf("%s\n%s\nlooked %.0f ms, all %.0f ms\n", ProjectImport::Describe(file, r).c_str(), r.file.c_str(), ms(start, looked), ms(looked, std::chrono::steady_clock::now()));
    return r.ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    if (argc > 3 && std::string(argv[1]) == "--bring") return BringThis(argv[2], argv[3]);
    struct { const char* name; void (*run)(); } tests[] = { { "OneFile", TestOneFile }, { "NamesThatAreNotAscii", TestNamesThatAreNotAscii }, { "AModelWithItsFiles", TestAModelWithItsFiles },
        { "PicturesFromElsewhere", TestPicturesFromElsewhere }, { "OnlyWhatIsNamed", TestOnlyWhatIsNamed }, { "WhatReadersKnow", TestWhatReadersKnow }, { "SeveralAtOnce", TestSeveralAtOnce }, { "Prefabs", TestPrefabs }, { "PicturesAndTheirFolders", TestPicturesAndTheirFolders }, { "AllOrNothing", TestAllOrNothing }, { "OnItsOwnThread", TestOnItsOwnThread } };
    int bad = 0;
    for (const auto& t : tests) { const int before = g_failed; try { t.run(); } catch (const std::exception& e) { std::printf("  threw: %s\n", e.what()); ++g_failed; } std::printf("%s %s\n", g_failed == before ? "ok" : "FAILED", t.name); bad += g_failed != before; }
    std::printf(bad ? "%d failed\n" : "all passed\n", bad);
    return bad ? 1 : 0;
}
