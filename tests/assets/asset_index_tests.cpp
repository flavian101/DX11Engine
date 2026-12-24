// AssetIndex + ThumbnailImage: what the Content Browser lists, and the CPU side of thumbnails. Pure logic (no GPU).
#include "assets/AssetIndex.h"
#include "assets/ThumbnailImage.h"
#include "assets/ThumbnailLoader.h"
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>

using namespace DXEngine::Assets;
namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

static void Touch(const fs::path& file, size_t bytes = 10)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << std::string(bytes, 'x');
}

static const AssetEntry* Find(const std::vector<AssetEntry>& entries, const std::string& path)
{
    for (const AssetEntry& e : entries) if (e.path == path) return &e;
    return nullptr;
}

static void Classification()
{
    CHECK(ClassifyFile("ship.FBX") == AssetKind::Model && ClassifyFile("a.glb") == AssetKind::Model);
    CHECK(ClassifyFile("a.png") == AssetKind::Texture && ClassifyFile("a.JPG") == AssetKind::Texture && ClassifyFile("a.tga") == AssetKind::Texture);
    CHECK(ClassifyFile("studio.hdr") == AssetKind::Skybox);                      // Radiance: a sky
    CHECK(ClassifyFile("lion_rough_2k.exr") == AssetKind::Texture);              // an EXR is a texture ...
    CHECK(ClassifyFile("kloppenheim_hdri_4k.exr") == AssetKind::Skybox);         // ... unless its name says sky
    CHECK(ClassifyFile("demo.dxscene") == AssetKind::Scene && ClassifyFile("Lamp.dxprefab") == AssetKind::Prefab);
    CHECK(ClassifyFile("forward.hlsl") == AssetKind::Shader && ClassifyFile("common.hlsli") == AssetKind::Shader);
    CHECK(ClassifyFile("license.txt") == AssetKind::Other && ClassifyFile("scene.bin") == AssetKind::Other && ClassifyFile("noext") == AssetKind::Other);
    CHECK(std::string(AssetKindName(AssetKind::Skybox)) == "Skybox" && std::string(AssetKindPlural(AssetKind::Texture)) == "Textures");
    CHECK((kMaskContent & kMaskOther) == 0 && (kMaskContent | kMaskOther) == kMaskEverything);
}

static void CubeMapOrder()
{
    std::array<size_t, 6> order{};
    // the order of EditorLayer's night sky: back, bottom, front, left, right, top
    CHECK(OrderCubeMapFaces({ "nightFront", "nightTop", "nightBack", "nightRight", "nightBottom", "nightLeft" }, order));
    CHECK(order[0] == 2 && order[1] == 4 && order[2] == 0 && order[3] == 5 && order[4] == 3 && order[5] == 1);
    CHECK(OrderCubeMapFaces({ "back", "bottom", "front", "left", "right", "top" }, order) && order[0] == 0 && order[5] == 5);
    CHECK(OrderCubeMapFaces({ "3", "1", "0", "5", "4", "2" }, order) && order[0] == 2 && order[1] == 1 && order[2] == 5 && order[3] == 0);
    CHECK(!OrderCubeMapFaces({ "back", "bottom", "front", "left", "right" }, order));                       // five
    CHECK(!OrderCubeMapFaces({ "back", "bottom", "front", "left", "right", "right" }, order));              // a face twice
    CHECK(!OrderCubeMapFaces({ "a", "b", "c", "d", "e", "f" }, order));
    CHECK(!OrderCubeMapFaces({ "0", "1", "2", "3", "4", "4" }, order));
    CHECK(!OrderCubeMapFaces({ "0", "1", "2", "3", "4", "10" }, order));
}

static fs::path MakeTree()
{
    const fs::path root = fs::temp_directory_path() / "dx_asset_index_test";
    fs::remove_all(root);
    Touch(root / "models" / "ship" / "hull.glb", 1000);
    Touch(root / "models" / "ship" / "hull.bin", 50);
    Touch(root / "models" / "ship" / "textures" / "hull_diffuse.png", 300);
    Touch(root / "models" / "Apple.OBJ", 100);
    Touch(root / "textures" / "grass.jpg", 200);
    Touch(root / "textures" / "grass_normal.jpg", 200);
    Touch(root / "textures" / "dawn.hdr", 5000);
    for (const char* f : { "back", "bottom", "front", "left", "right", "top" })        // a cube map
        Touch(root / "textures" / "NightSky" / (std::string("night") + f + ".png"), 100);
    for (const char* f : { "0", "1", "2", "3", "4", "5" })                             // another, numbered
        Touch(root / "textures" / "SpaceBox" / (std::string(f) + ".png"), 50);
    for (int i = 0; i < 9; ++i)                                                        // nine pictures: a texture set, not a sky
        Touch(root / "textures" / "rock" / ("rock_" + std::to_string(i) + ".jpg"), 10);
    Touch(root / "scenes" / "demo.dxscene", 700);
    Touch(root / "shaders" / "lit.hlsl", 30);
    Touch(root / ".cache" / "thumbnails" / "abc.tga", 30);                             // hidden: never listed
    Touch(root / ".hidden.png", 5);
    Touch(root / "models" / "ship" / "hull.glb.import", 20);                         // its import settings: part of the model, not listed
    Touch(root / "readme.txt", 5);
    return root;
}

static void ScanClassifiesAndGroups()
{
    const fs::path root = MakeTree();
    const std::vector<AssetEntry> all = ScanAssets(root.string());

    CHECK(!ScanAssets((root / "missing").string()).size());
    CHECK(!ScanAssets("").size());

    for (const AssetEntry& e : all) CHECK(e.path.find(".cache") == std::string::npos && e.name[0] != '.');
    CHECK(!Find(all, "models/ship/hull.glb.import"));

    const AssetEntry* hull = Find(all, "models/ship/hull.glb");
    CHECK(hull && hull->kind == AssetKind::Model && hull->folder == "models/ship" && hull->name == "hull.glb" && hull->sizeBytes == 1000 && hull->Stem() == "hull");
    const AssetEntry* bin = Find(all, "models/ship/hull.bin");
    CHECK(bin && bin->kind == AssetKind::Other);
    const AssetEntry* dawn = Find(all, "textures/dawn.hdr");
    CHECK(dawn && dawn->kind == AssetKind::Skybox && !dawn->isCubeMap);
    const AssetEntry* scene = Find(all, "scenes/demo.dxscene");
    CHECK(scene && scene->kind == AssetKind::Scene);

    // the night sky is ONE entry: its folder, in the folder above, six faces in loader order, their sizes added up
    const AssetEntry* night = Find(all, "textures/NightSky");
    CHECK(night && night->isCubeMap && night->kind == AssetKind::Skybox && night->name == "NightSky" && night->folder == "textures");
    CHECK(night && night->sizeBytes == 600);
    CHECK(night && night->faces[0] == "textures/NightSky/nightback.png" && night->faces[5] == "textures/NightSky/nighttop.png");
    CHECK(night && fs::path(night->faces[2]).filename() == "nightfront.png");
    CHECK(!Find(all, "textures/NightSky/nightback.png"));                       // the faces are not listed again
    const AssetEntry* space = Find(all, "textures/SpaceBox");
    CHECK(space && space->isCubeMap && fs::path(space->faces[3]).filename() == "3.png");
    CHECK(!Find(all, "textures/rock") && Find(all, "textures/rock/rock_3.jpg"));   // nine pictures are textures

    // sorted: a folder, its subfolders, the next folder; names case-insensitive
    std::vector<std::string> folders;
    for (const AssetEntry& e : all) if (folders.empty() || folders.back() != e.folder) folders.push_back(e.folder);
    std::set<std::string> distinct(folders.begin(), folders.end());
    CHECK(distinct.size() == folders.size());                                    // no folder appears twice (sorted together)
    for (size_t i = 1; i < all.size(); ++i)                                      // within a folder: by name, ignoring case
        if (all[i].folder == all[i - 1].folder)
        {
            std::string a = all[i - 1].name, b = all[i].name;
            for (char& c : a) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (char& c : b) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            CHECK(a <= b);
        }
    fs::remove_all(root);
}

static void FolderTreeAndQueries()
{
    const fs::path root = MakeTree();
    const std::vector<AssetEntry> all = ScanAssets(root.string());

    // content kinds only: "models" holds Apple.OBJ, hull.glb and hull_diffuse.png; hull.bin is not counted
    const FolderNode tree = BuildFolderTree(all, kMaskContent);
    const FolderNode* models = FindFolder(tree, "models");
    const FolderNode* ship = FindFolder(tree, "models/ship");
    const FolderNode* textures = FindFolder(tree, "textures");
    CHECK(models && models->itemCount == 3 && ship && ship->itemCount == 2);
    CHECK(textures && textures->itemCount == 2 + 1 + 2 + 9);                    // grass x2, dawn.hdr, two skies, nine rocks
    CHECK(FindFolder(tree, "") == &tree && tree.itemCount == 3 + textures->itemCount + 1);   // + the scene
    CHECK(!FindFolder(tree, "textures/NightSky"));                              // consumed by the sky
    CHECK(!FindFolder(tree, "shaders"));                                        // only shaders: not a content folder ...
    CHECK(FindFolder(BuildFolderTree(all, kMaskEverything), "shaders"));        // ... but there with every kind
    CHECK(!FindFolder(tree, "nonsense") && !FindFolder(tree, "models/nope"));
    for (size_t i = 1; i < tree.children.size(); ++i) CHECK(tree.children[i - 1].name < tree.children[i].name);

    // one folder, not recursive
    AssetQuery q;
    q.folder = "textures";
    const std::vector<size_t> here = QueryAssets(all, q);
    CHECK(here.size() == 5);                                                    // grass x2, dawn.hdr, NightSky, SpaceBox
    // kinds
    q.kinds = KindBit(AssetKind::Skybox);
    CHECK(QueryAssets(all, q).size() == 3);
    q.kinds = kMaskOther;
    CHECK(QueryAssets(all, q).empty());
    // recursive from the root with a text
    q = AssetQuery();
    q.recursive = true;
    q.text = "HULL";
    const std::vector<size_t> hulls = QueryAssets(all, q);
    CHECK(hulls.size() == 2);                                                   // hull.glb, hull_diffuse.png (hull.bin is not content)
    q.kinds = kMaskEverything;
    CHECK(QueryAssets(all, q).size() == 3);
    q.folder = "textures";
    q.text = "hull";
    CHECK(QueryAssets(all, q).empty());                                         // only below 'textures'
    q.folder = "models/ship";
    q.recursive = false;
    q.text = "";
    q.kinds = kMaskContent;
    CHECK(QueryAssets(all, q).size() == 1);                                     // hull.glb (the picture is one folder down, hull.bin is not content)
    q.kinds = kMaskEverything;
    CHECK(QueryAssets(all, q).size() == 2);                                     // hull.glb, hull.bin

    const auto counts = CountByKind(all, "", true);
    CHECK(counts[size_t(AssetKind::Model)] == 2 && counts[size_t(AssetKind::Scene)] == 1 && counts[size_t(AssetKind::Shader)] == 1);
    CHECK(counts[size_t(AssetKind::Skybox)] == 3);
    fs::remove_all(root);
}

static void FolderStrings()
{
    CHECK(ParentFolder("a/b") == "a" && ParentFolder("a") == "" && ParentFolder("") == "");
    CHECK(FolderName("a/b") == "b" && FolderName("a") == "a" && FolderName("") == "");
    CHECK(JoinFolder("a", "b") == "a/b" && JoinFolder("", "b") == "b" && JoinFolder("a", "") == "a");
    CHECK(IsSameOrInside("a/b", "a") && IsSameOrInside("a", "a") && IsSameOrInside("a", "") && IsSameOrInside("", ""));
    CHECK(!IsSameOrInside("ab", "a") && !IsSameOrInside("a", "a/b") && !IsSameOrInside("", "a"));
}

static void ThumbnailMath()
{
    int w = 0, h = 0;
    FitInside(8192, 4096, 128, w, h);  CHECK(w == 128 && h == 64);
    FitInside(100, 400, 200, w, h);    CHECK(w == 50 && h == 200);
    FitInside(64, 32, 128, w, h);      CHECK(w == 64 && h == 32);            // never enlarged
    FitInside(10000, 1, 100, w, h);    CHECK(w == 100 && h == 1);            // never zero
    FitInside(0, 5, 100, w, h);        CHECK(w == 1 && h == 1);
    FitInside(5, 5, 0, w, h);          CHECK(w == 1 && h == 1);

    // a 4x4 picture: left half red, right half blue -> 2x2 of the same colours (box average keeps flat areas exact)
    std::vector<uint8_t> src(4 * 4 * 4);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
        {
            uint8_t* p = &src[(y * 4 + x) * 4];
            p[0] = x < 2 ? 255 : 0; p[1] = 0; p[2] = x < 2 ? 0 : 255; p[3] = 255;
        }
    const Pixels8 small = Downscale(src.data(), 4, 4, 2);
    CHECK(small.ok() && small.width == 2 && small.height == 2);
    CHECK(small.rgba[0] == 255 && small.rgba[2] == 0 && small.rgba[4] == 0 && small.rgba[6] == 255 && small.rgba[3] == 255);

    // black and white pixels average to grey
    const uint8_t checker[16] = { 0,0,0,255,  255,255,255,255,  255,255,255,255,  0,0,0,255 };
    const Pixels8 one = Downscale(checker, 2, 2, 1);
    CHECK(one.ok() && one.width == 1 && one.rgba[0] >= 127 && one.rgba[0] <= 128 && one.rgba[3] == 255);

    // already small: the same pixels; bad input: empty
    const Pixels8 same = Downscale(src.data(), 4, 4, 16);
    CHECK(same.ok() && same.width == 4 && same.rgba == src);
    CHECK(!Downscale(nullptr, 4, 4, 2).ok() && !Downscale(src.data(), 0, 4, 2).ok() && !Downscale(src.data(), 4, 4, 0).ok());

    // a wide strip keeps its aspect and covers every source pixel (the last column is not dropped)
    std::vector<uint8_t> strip(1000 * 3 * 4, 0);
    for (int y = 0; y < 3; ++y) { uint8_t* p = &strip[(y * 1000 + 999) * 4]; p[0] = 255; p[3] = 255; }
    const Pixels8 thin = Downscale(strip.data(), 1000, 3, 100);
    CHECK(thin.ok() && thin.width == 100 && thin.height == 1 && thin.rgba[99 * 4] > 0);

    // TGA: 18 byte header, BGRA pixels, top-left origin
    const uint8_t px[8] = { 10, 20, 30, 40,  50, 60, 70, 80 };
    const std::vector<uint8_t> tga = EncodeTga(px, 2, 1);
    CHECK(tga.size() == 18 + 8 && tga[2] == 2 && tga[12] == 2 && tga[14] == 1 && tga[16] == 32 && (tga[17] & 0x20));
    CHECK(tga[18] == 30 && tga[19] == 20 && tga[20] == 10 && tga[21] == 40 && tga[22] == 70);
    CHECK(EncodeTga(nullptr, 2, 1).empty() && EncodeTga(px, 0, 1).empty() && EncodeTga(px, 70000, 1).empty());

    // cache file names
    const std::string a = ThumbnailFileName("c:/p/a.fbx", 100, 5, 160);
    CHECK(a.size() == 16 + 4 && a.substr(16) == ".tga");
    CHECK(a == ThumbnailFileName("c:/p/a.fbx", 100, 5, 160));
    CHECK(a != ThumbnailFileName("c:/p/b.fbx", 100, 5, 160) && a != ThumbnailFileName("c:/p/a.fbx", 101, 5, 160));
    CHECK(a != ThumbnailFileName("c:/p/a.fbx", 100, 6, 160) && a != ThumbnailFileName("c:/p/a.fbx", 100, 5, 512));
}

// ---- the loader: a fake decoder (no stb), real threads, a real cache folder
static std::vector<ThumbnailLoader::Result> WaitFor(ThumbnailLoader& loader, size_t count)
{
    std::vector<ThumbnailLoader::Result> all;
    for (int i = 0; i < 2000 && all.size() < count; ++i)
    {
        for (auto& r : loader.TakeResults()) all.push_back(std::move(r));
        if (all.size() < count) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return all;
}

static void TgaRoundTrip()
{
    std::vector<uint8_t> px;
    for (int i = 0; i < 3 * 2; ++i) { px.push_back(uint8_t(i * 10)); px.push_back(uint8_t(i * 20)); px.push_back(uint8_t(i * 30)); px.push_back(uint8_t(255 - i)); }
    std::string id;
    const std::vector<uint8_t> tga = EncodeTga(px.data(), 3, 2, "dx 4096 2048 1");
    const Pixels8 back = DecodeTga32(tga.data(), tga.size(), &id);
    CHECK(back.ok() && back.width == 3 && back.height == 2 && back.rgba == px && id == "dx 4096 2048 1");
    CHECK(!DecodeTga32(tga.data(), 10).ok() && !DecodeTga32(tga.data(), tga.size() - 1).ok() && !DecodeTga32(nullptr, 0).ok());
    CHECK(EncodeTga(px.data(), 3, 2, std::string(300, 'x')).empty());
    // a bottom-left origin file is flipped to top-down
    std::vector<uint8_t> flipped = EncodeTga(px.data(), 3, 2);
    flipped[17] = 0x08;
    const Pixels8 up = DecodeTga32(flipped.data(), flipped.size());
    CHECK(up.ok() && up.rgba[0] == px[3 * 4 + 0] && up.rgba[3 * 4] == px[0]);
}

static void LoaderWorksAndCaches()
{
    const fs::path dir = fs::temp_directory_path() / "dx_thumb_loader_test";
    fs::remove_all(dir);
    Touch(dir / "src" / "wide.png", 40);
    Touch(dir / "src" / "bad.png", 40);
    std::atomic<int> decodes{ 0 };

    auto decoder = [&](const std::string& path) -> ThumbnailLoader::Decoded
    {
        ++decodes;
        ThumbnailLoader::Decoded d;
        if (path.find("bad") != std::string::npos) { d.error = "could not decode 'bad.png'"; return d; }
        d.pixels.width = 400; d.pixels.height = 200;
        d.pixels.rgba.assign(400 * 200 * 4, 200);
        d.sourceWidth = 4000; d.sourceHeight = 2000;
        return d;
    };

    const std::string cache = (dir / "cache").generic_string();
    const std::string wide = (dir / "src" / "wide.png").generic_string();
    const std::string bad = (dir / "src" / "bad.png").generic_string();
    {
        ThumbnailLoader loader(decoder, cache, 2);
        loader.Enqueue({ "wide", wide, 100, true });
        loader.Enqueue({ "wide", wide, 100, true });                           // the same key twice: one job
        loader.Enqueue({ "bad", bad, 100, true });
        loader.Enqueue({ "", wide, 100, true });                               // no key: ignored
        auto results = WaitFor(loader, 2);
        CHECK(results.size() == 2 && decodes == 2 && loader.Pending() == 0);
        for (const auto& r : results)
        {
            if (r.key == "wide")
                CHECK(r.error.empty() && r.pixels.ok() && r.pixels.width == 100 && r.pixels.height == 50 && !r.fromCache && r.sourceWidth == 4000 && r.sourceHeight == 2000);
            else
                CHECK(r.key == "bad" && !r.error.empty() && !r.pixels.ok());
        }
        CHECK(!loader.CacheFile(wide, 100).empty() && fs::exists(loader.CacheFile(wide, 100)));
        CHECK(!fs::exists(loader.CacheFile(bad, 100)));                         // a failure is not cached
        CHECK(loader.TakeResults().empty());
    }
    {
        // a second "session": the cache answers, nothing is decoded, the original's size comes back with it
        ThumbnailLoader loader(decoder, cache, 1);
        loader.Enqueue({ "wide", wide, 100, true });
        auto results = WaitFor(loader, 1);
        CHECK(results.size() == 1 && results[0].fromCache && decodes == 2 && results[0].pixels.width == 100 && results[0].sourceWidth == 4000 && results[0].sourceHeight == 2000);

        // cache-only jobs: a miss says so, and decodes nothing
        loader.Enqueue({ "model", bad, 100, false });
        results = WaitFor(loader, 1);
        CHECK(results.size() == 1 && results[0].notCached && results[0].error.empty() && decodes == 2);

        // Store makes a cache-only job succeed (a model rendered by the GPU), Forget undoes it
        Pixels8 rendered; rendered.width = 8; rendered.height = 8; rendered.rgba.assign(8 * 8 * 4, 77);
        CHECK(loader.Store(bad, 100, rendered));
        loader.Enqueue({ "model", bad, 100, false });
        results = WaitFor(loader, 1);
        CHECK(results.size() == 1 && results[0].fromCache && results[0].pixels.width == 8 && results[0].pixels.rgba[0] == 77);
        loader.Forget(bad, 100);
        loader.Enqueue({ "model", bad, 100, false });
        results = WaitFor(loader, 1);
        CHECK(results.size() == 1 && results[0].notCached);

        // a changed file has a new cache name: the old thumbnail is not shown for it
        const std::string before = loader.CacheFile(wide, 100);
        Touch(dir / "src" / "wide.png", 99);
        CHECK(loader.CacheFile(wide, 100) != before);
        CHECK(loader.CacheFile((dir / "src" / "gone.png").generic_string(), 100).empty());      // no such file: no name
        CHECK(!loader.Store((dir / "src" / "gone.png").generic_string(), 100, rendered));
    }
    {
        // no cache folder at all: everything is decoded, nothing is written; shutting down with work queued is clean
        ThumbnailLoader loader(decoder, "", 1);
        CHECK(loader.CacheFile(wide, 100).empty() && !loader.Store(wide, 100, Pixels8()));
        for (int i = 0; i < 50; ++i) loader.Enqueue({ "k" + std::to_string(i), wide, 64, true });
    }
    {
        ThumbnailLoader loader(ThumbnailLoader::DecodeFunction(), "", 1);               // no decoder: an error, not a crash
        loader.Enqueue({ "x", wide, 64, true });
        auto results = WaitFor(loader, 1);
        CHECK(results.size() == 1 && !results[0].error.empty());
        ThumbnailLoader thrower([](const std::string&) -> ThumbnailLoader::Decoded { throw std::runtime_error("boom"); }, "", 1);
        thrower.Enqueue({ "y", wide, 64, true });
        results = WaitFor(thrower, 1);
        CHECK(results.size() == 1 && results[0].error == "boom");
    }
    fs::remove_all(dir);
}

int main()
{
    Classification();
    CubeMapOrder();
    ScanClassifiesAndGroups();
    FolderTreeAndQueries();
    FolderStrings();
    ThumbnailMath();
    TgaRoundTrip();
    LoaderWorksAndCaches();
    if (g_failures == 0) std::printf("asset_index_tests: all passed\n");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
