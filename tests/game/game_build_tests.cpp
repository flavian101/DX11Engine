// File > Build Game without the editor: GameBuild copies the runtime, the shaders, the start scene and every file the scene names into
// a temp folder, rewrites the names to point there, and the scene loads from that folder alone (with the engine's own bridge too).
// No GPU: the "Game.exe" is a stand-in file and textures are checked by name, not decoded.
#include "audio/SoundComponents.h"
#include "assets/AssetIds.h"
#include "assets/AssetNames.h"
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelCache.h"
#include "assets/model/ModelImportSettings.h"
#include "assets/model/ModelFiles.h"
#include "assets/model/TextureSearch.h"
#include "project/Project.h"
#include "game/GameBuild.h"
#include "game/SceneFiles.h"
#include "platform/windows/ProgramIcon.h"
#include "game/GameProject.h"
#include "game/GameSystems.h"
#include "scene/GameRuntime.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/texture/TextureCache.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "ui/ScreenComponents.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainQuery.h"
#include "serialization/Json.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <atomic>
#include <windows.h>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// ------------------------------------------------------------------------------------------------ fixtures
static void WriteFile(const fs::path& file, const std::string& bytes)
{
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << bytes;
}

static std::string ReadFile(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    return all.str();
}

struct FakeTexture : RHI::ITexture
{
    explicit FakeTexture(std::string n) : name(std::move(n)) {}
    std::string name;
    const std::string& GetDebugName() const override { return name; }
    void SetDebugName(const std::string& n) override { name = n; }
    uint64_t GetGPUHandle() const override { return 0; }
    size_t GetMemoryUsage() const override { return 0; }
    bool IsValid() const override { return true; }
    RHI::TextureType GetType() const override { return RHI::TextureType{}; }
    RHI::TextureFormat GetFormat() const override { return RHI::TextureFormat{}; }
    uint32_t GetWidth() const override { return 1; }
    uint32_t GetHeight() const override { return 1; }
    uint32_t GetDepth() const override { return 1; }
    uint32_t GetMipLevels() const override { return 1; }
    uint32_t GetArraySize() const override { return 1; }
    uint32_t GetSampleCount() const override { return 1; }
    bool Update(const void*, uint32_t, uint32_t) override { return true; }
    bool GenerateMips() override { return true; }
    bool ReadPixels(void*, uint32_t, uint32_t) override { return true; }
    void* GetNativeHandle() const override { return nullptr; }
};

// A bridge over a folder: names are what it was told, and loading checks that the named file is really there (relative to 'root').
struct FolderBridge : IAssetBridge
{
    std::string root;
    std::map<const void*, std::string> names;             // object -> the name saving gives it
    std::set<std::string> resolved, missing;               // every name loading asked for, by outcome

    bool Exists(const std::string& stored)
    {
        std::error_code ec;
        const bool there = fs::is_regular_file(AssetNames::FromStoredPath(stored, root), ec);
        (there ? resolved : missing).insert(stored);
        return there;
    }
    std::string NameOf(const void* p) { auto it = names.find(p); return it == names.end() ? std::string() : it->second; }

    std::string NameMesh(const Mesh& m) override { return NameOf(&m); }
    std::string NameMaterial(const Material&) override { return {}; }
    std::string NameTexture(const RHI::ITexture& t, TextureSlot) override { return NameOf(&t); }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }

    std::shared_ptr<Mesh> ResolveMesh(const std::string& name) override
    {
        std::string model; AssetNames::ModelPart part{}; size_t index = 0;
        if (AssetNames::ParseModelPart(name, model, part, index) && !Exists(model)) return nullptr;
        return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string& name, TextureSlot) override
    {
        std::array<std::string, 6> faces;
        if (AssetNames::ParseCubeMapName(name, faces))
        {
            bool all = true;
            for (const std::string& f : faces) all = Exists(f) && all;
            return all ? std::make_shared<FakeTexture>(name) : nullptr;
        }
        return Exists(name) ? std::make_shared<FakeTexture>(name) : nullptr;
    }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
    TerrainBuild BuildTerrain(const TerrainSettings& settings) override
    {
        return TerrainBuilder::Build(settings, [this](const std::string& stored, std::vector<uint8_t>& bytes)
        {
            Exists(stored);
            return TerrainBuilder::ReadFile(AssetNames::FromStoredPath(stored, root), bytes);
        }, nullptr);
    }
};

// A project and, outside it, the files a scene may also use (an imported ship with its buffer and textures, a heightmap).
struct TestProject
{
    fs::path temp, root, elsewhere, bin, output;

    TestProject()
    {
        temp = fs::temp_directory_path() / "dx_game_build_tests";
        fs::remove_all(temp);
        root = temp / "project";
        elsewhere = temp / "Downloads";
        bin = temp / "bin";
        output = temp / "My Game";

        WriteFile(root / "assets/shaders/Lit.hlsl", "float4 main() : SV_Target { return 1; }");
        WriteFile(root / "assets/shaders/include/Common.hlsli", "// common");
        WriteFile(root / "licenses/JoltPhysics.txt", "Copyright Jorrit Rouwe");
        WriteFile(root / "licenses/miniaudio.txt", "David Reid");
        WriteFile(root / "assets/textures/grass.jpg", "grass pixels");
        WriteFile(root / "assets/textures/unused.jpg", "not named by the scene");
        for (const char* face : { "px", "nx", "py", "ny", "pz", "nz" }) WriteFile(root / (std::string("assets/sky/") + face + ".png"), face);
        WriteFile(bin / "Game.exe", "MZ stand-in");
        WriteFile(bin / "runtime.dll", "MZ dll");
        WriteFile(bin / "Game.pdb", "symbols: not shipped");

        // an imported model outside the project: the .gltf names its buffer and a texture in a sub folder (with a space, as a URI)
        WriteFile(elsewhere / "ship/ship.gltf",
                  R"({ "buffers": [ { "uri": "ship.bin" } ], "images": [ { "uri": "tex/hull%20paint.png" } ] })");
        WriteFile(elsewhere / "ship/ship.bin", "vertices");
        WriteFile(elsewhere / "ship/tex/hull paint.png", "hull");
        WriteFile(elsewhere / "ship/tex/other.png", "not named by the model");
        // a 3 x 3 heightmap, brighter to the right
        WriteFile(elsewhere / "hills.r16", std::string("\0\0\0\x20\0\x40\0\0\0\x20\0\x40\0\0\0\x20\0\x40", 18));
    }
    ~TestProject() { std::error_code ec; fs::remove_all(temp, ec); }
};

// The scene as the editor would save it: a box with a project texture, an imported ship, a heightmap terrain, a cube map sky.
static std::string MakeScene(TestProject& p)
{
    FolderBridge bridge;
    bridge.root = p.root.generic_string();
    Scene scene;

    auto box = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    bridge.names[box.get()] = "primitive/cube?size=1";
    auto grass = std::make_shared<FakeTexture>("grass");
    bridge.names[grass.get()] = "assets/textures/grass.jpg";
    auto paint = MaterialFactory::CreateLitMaterial("paint");
    paint->SetTexture(TextureSlot::Diffuse, grass);
    SceneFactory::CreateMesh(scene, "Box", box, paint);

    auto hull = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("hull", 1.0f)), nullptr);
    bridge.names[hull.get()] = AssetNames::ModelPartName((p.elsewhere / "ship/ship.gltf").generic_string(), AssetNames::ModelPart::Mesh, 0);
    SceneFactory::CreateMesh(scene, "Ship", hull, MaterialFactory::CreateLitMaterial("hull"));

    std::array<std::string, 6> faces;
    const char* names[] = { "px", "nx", "py", "ny", "pz", "nz" };
    for (int i = 0; i < 6; ++i) faces[i] = std::string("assets/sky/") + names[i] + ".png";
    auto sky = std::make_shared<FakeTexture>("sky");
    bridge.names[sky.get()] = AssetNames::CubeMapName(faces);
    auto skyMaterial = MaterialFactory::CreateLitMaterial("sky");
    skyMaterial->SetTexture(TextureSlot::Environment, sky);
    SceneFactory::CreateMesh(scene, "Sky", box, skyMaterial);

    TerrainSettings s;
    s.source = TerrainSettings::Source::Heightmap;
    s.heightmap = (p.elsewhere / "hills.r16").generic_string();
    s.columns = 0; s.rows = 0; s.spacing = 1.0f; s.baseHeight = 2.0f; s.heightScale = 100.0f;
    TerrainBuild built = bridge.BuildTerrain(s);
    CHECK(built.ok());
    Entity ground = scene.CreateEntity("Hills");
    ground.Add<TerrainComponent>(TerrainComponent{ s, built.heightfield });
    MeshRendererComponent renderer; renderer.materials = { MaterialFactory::CreateLitMaterial("ground") };
    ground.Add<MeshRendererComponent>(renderer);

    SceneFactory::CreatePlayer(scene, { 0.0f, 3.0f, 0.0f });

    // on the screen: a text in a font of the project, a picture from elsewhere, a button to another scene
    Entity title = scene.CreateEntity("Title");
    title.Add<ScreenRectComponent>();
    title.Add<ScreenTextComponent>().font = "assets/fonts/Old.ttf";
    title.Add<ScreenImageComponent>().picture = (p.elsewhere / "frame.png").generic_string();
    title.Add<ScreenButtonComponent>().does = ButtonDoes::GoToScene;
    title.Get<ScreenButtonComponent>().scene = "scenes/end.dxscene";

    // what is heard: several files of one sound, one of them from elsewhere
    Entity bell = scene.CreateEntity("Bell");
    bell.Add<SoundComponent>().files = { "assets/sounds/bell.wav", (p.elsewhere / "gong.ogg").generic_string() };

    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    WriteFile(p.root / "assets/sounds/bell.wav", "ding");
    WriteFile(p.root / "assets/sounds/unused.wav", "dong");
    WriteFile(p.elsewhere / "gong.ogg", "a gong");
    WriteFile(p.root / "assets/fonts/Old.ttf", "letters");
    WriteFile(p.elsewhere / "frame.png", "a frame");
    WriteFile(p.root / "scenes/end.dxscene", saved.text);                                  // the same scene again: its button leads to itself
    return saved.text;
}

// ------------------------------------------------------------------------------------------------ tests
static void TestBuildAndLoad()
{
    TestProject p;
    const std::string text = MakeScene(p);
    WriteFile(p.root / "scenes/island.dxscene", text);
    CHECK(text.find(p.elsewhere.generic_string()) != std::string::npos);      // the editor's scene names files outside the project

    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "scenes/island.dxscene";
    options.projectRoot = p.root;
    options.executable = p.bin / "Game.exe";
    options.title = "Island";
    options.antiAliasing.method = AntiAliasing::Fxaa;
    options.waterMirrorSteps = 5;
    options.sound.groups[static_cast<size_t>(SoundGroup::Music)] = 0.5f;
    options.layers.Add("Barrier");
    const GameBuild::Result r = GameBuild::Build(options);
    CHECK(r.ok && r.error.empty());
    for (const std::string& w : r.warnings) std::printf("  warning: %s\n", w.c_str());
    CHECK(r.warnings.empty());

    // the runtime, the shaders, game.json
    CHECK(fs::is_regular_file(p.output / "licenses/JoltPhysics.txt"));
    CHECK(fs::is_regular_file(p.output / "Game.exe") && fs::is_regular_file(p.output / "runtime.dll"));
    CHECK(!fs::exists(p.output / "Game.pdb"));
    CHECK(fs::is_regular_file(p.output / "assets/shaders/Lit.hlsl") && fs::is_regular_file(p.output / "assets/shaders/include/Common.hlsli"));
    GameProject project;
    CHECK(GameProject::FromJson(ReadFile(p.output / "game.json"), project).ok);
    CHECK(project.title == "Island" && project.startScene == "scenes/island.dxscene" && project.antiAliasing.method == AntiAliasing::Fxaa && project.waterMirrorSteps == 5 && project.sound == options.sound && project.layers == options.layers);
    CHECK(fs::is_regular_file(p.output / "licenses/miniaudio.txt"));
    CHECK(project.StartScenePath(p.output) == r.startScene && fs::is_regular_file(r.startScene));

    // what the scene names, and only that
    CHECK(fs::is_regular_file(p.output / "assets/textures/grass.jpg"));                    // inside the project: the same place
    CHECK(!fs::exists(p.output / "assets/textures/unused.jpg"));
    CHECK(ReadFile(p.output / "assets/sounds/bell.wav") == "ding" && !fs::exists(p.output / "assets/sounds/unused.wav"));
    CHECK(fs::is_regular_file(p.output / "assets/fonts/Old.ttf") && r.scenes == 2 && fs::is_regular_file(p.output / "scenes/end.dxscene"));
    CHECK(fs::is_regular_file(p.output / "assets/sky/nz.png"));
    const std::string built = ReadFile(r.startScene);
    CHECK(built.find(p.elsewhere.generic_string()) == std::string::npos);                  // nothing points outside any more
    CHECK(built.find(p.root.generic_string()) == std::string::npos);
    const Json::ParseResult parsed = Json::Parse(built);
    CHECK(parsed.ok);
    std::string shipName, heightmap, frame, gong;
    for (size_t i = 0; i < parsed.value["entities"].Size(); ++i)
    {
        const Json::Value& e = parsed.value["entities"].At(i);
        if (e["name"].AsString() == "Ship") shipName = e["meshRenderer"]["mesh"].AsString();
        if (e["name"].AsString() == "Bell") gong = e["sound"]["files"].At(1).AsString();
        if (e["name"].AsString() == "Title") frame = e["screenImage"]["picture"].AsString();
        if (e["name"].AsString() == "Hills") heightmap = e["terrain"]["heightmap"].AsString();
    }
    CHECK(gong.rfind("external/", 0) == 0 && ReadFile(p.output / gong) == "a gong");
    CHECK(frame.rfind("external/", 0) == 0 && ReadFile(p.output / frame) == "a frame");
    std::string shipFile; AssetNames::ModelPart part{}; size_t index = 99;
    CHECK(AssetNames::ParseModelPart(shipName, shipFile, part, index) && index == 0);
    CHECK(shipFile.rfind("external/ship-", 0) == 0 && fs::is_regular_file(p.output / shipFile));
    const fs::path shipFolder = (p.output / shipFile).parent_path();
    CHECK(fs::is_regular_file(shipFolder / "ship.bin") && fs::is_regular_file(shipFolder / "tex/hull paint.png"));   // what the model names, beside it
    CHECK(!fs::exists(shipFolder / "tex/other.png"));
    CHECK(heightmap.rfind("external/", 0) == 0 && fs::is_regular_file(p.output / heightmap));

    // the scene loads from the build folder alone: every name is found there
    {
        FolderBridge bridge;
        bridge.root = p.output.generic_string();
        Scene scene;
        const SceneSerializer::LoadResult loaded = SceneSerializer::Load(built, scene, bridge);
        CHECK(loaded.ok && loaded.warnings.empty());
        CHECK(bridge.missing.empty() && bridge.resolved.size() >= 9);       // texture, 6 faces, the model, the heightmap
        CHECK(scene.FindByName("Hills").Has<TerrainComponent>() && scene.FindByName("Player").Has<CharacterControllerComponent>());
    }
    // ... and with the engine's own bridge, as Game.exe loads it (no device: the ground and the box, not the pictures)
    {
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        EngineAssetBridge bridge(nullptr, models, importer, log, p.output.generic_string());
        Scene scene;
        const SceneSerializer::LoadResult loaded = SceneSerializer::Load(built, scene, bridge);
        CHECK(loaded.ok);
        TransformSystem::Update(scene);
        const TerrainComponent* t = scene.FindByName("Hills").TryGet<TerrainComponent>();
        CHECK(t && t->heightfield && t->heightfield->Columns() == 3 && t->heightfield->At(2, 1) > t->heightfield->At(0, 1));
        const MeshRendererComponent* boxRenderer = scene.FindByName("Box").TryGet<MeshRendererComponent>();
        CHECK(boxRenderer && boxRenderer->mesh);
    }

    // building again into the same folder replaces what is there
    const GameBuild::Result again = GameBuild::Build(options);
    CHECK(again.ok && again.warnings.empty() && ReadFile(again.startScene) == built);
}

// The cooked copies of the images the scene uses go along (TextureCache), found again by the game: a copy keeps its file name, size and
// time of change, which is all a cooked name depends on. Cooked files of images the build does not take stay behind.
static void TestCookedTexturesComeAlong()
{
    TestProject p;
    WriteFile(p.root / "scenes/island.dxscene", MakeScene(p));
    const fs::path cache = p.root / ".cache/textures";
    const fs::path grass = p.root / "assets/textures/grass.jpg", hull = p.elsewhere / "ship/tex/hull paint.png", unused = p.root / "assets/textures/unused.jpg";
    // an old time of change, so a copy that took the time of copying would be noticed
    fs::last_write_time(grass, fs::last_write_time(grass) - std::chrono::hours(48));
    const std::string grassCooked = TextureCache::CookedNameFor(grass.string(), TextureColorSpace::SRGB, 0, true, true);
    const std::string grassLinear = TextureCache::CookedNameFor(grass.string(), TextureColorSpace::Linear, 1024, true, false);
    const std::string hullCooked = TextureCache::CookedNameFor(hull.string(), TextureColorSpace::SRGB, 2048, true, true);
    const std::string unusedCooked = TextureCache::CookedNameFor(unused.string(), TextureColorSpace::SRGB, 0, true, true);
    CHECK(!grassCooked.empty() && grassCooked != grassLinear && !hullCooked.empty());
    for (const std::string& name : { grassCooked, grassLinear, hullCooked, unusedCooked }) WriteFile(cache / name, "DDS stand-in");
    WriteFile(cache / "stale-0123456789abcdef.dds", "an old version of something");

    std::string ship;
    for (const auto& e : fs::directory_iterator(p.elsewhere / "ship")) if (e.path().extension() == ".gltf") ship = e.path().string();
    CHECK(!ship.empty());
    const std::string shipCooked = ModelCache::NameFor(ship, ModelImportSettings::LoadFor(ship).ToLoadOptions().Key());
    CookedModel cooked;
    cooked.materials.resize(1);
    cooked.materials[0].textures.push_back({ TextureSlot::Diffuse, "*0", "embedded-77.dds" });
    CHECK(!shipCooked.empty() && ModelCache::Write((p.root / ".cache/models" / shipCooked).string(), ModelCache::Pack(ship, cooked)));
    WriteFile(p.root / ".cache/models/old-0123456789abcdef.dxmodel", "another one");
    WriteFile(cache / "embedded-77.dds", "DDS stand-in");
    WriteFile(cache / "embedded-78.dds", "of another model");

    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "scenes/island.dxscene";
    options.projectRoot = p.root;
    const GameBuild::Result r = GameBuild::Build(options);
    CHECK(r.ok);

    const fs::path built = p.output / ".cache/textures";
    CHECK(fs::is_regular_file(built / grassCooked) && fs::is_regular_file(built / grassLinear) && fs::is_regular_file(built / hullCooked));
    CHECK(!fs::exists(built / unusedCooked) && !fs::exists(built / "stale-0123456789abcdef.dds"));

    // ... and the model that is kept ready to load, with the pictures inside it (ModelCache)
    CHECK(fs::is_regular_file(p.output / ".cache/models" / shipCooked) && fs::is_regular_file(built / "embedded-77.dds") && !fs::exists(built / "embedded-78.dds"));
    CHECK(std::distance(fs::directory_iterator(p.output / ".cache/models"), fs::directory_iterator()) == 1);

    // the game asks for the same names for its copies of the images
    CHECK(fs::last_write_time(p.output / "assets/textures/grass.jpg") == fs::last_write_time(grass));
    CHECK(TextureCache::CookedNameFor((p.output / "assets/textures/grass.jpg").string(), TextureColorSpace::SRGB, 0, true, true) == grassCooked);
    bool hullFound = false;
    for (const auto& entry : fs::recursive_directory_iterator(p.output / "external"))
        if (entry.path().filename() == "hull paint.png")
            hullFound = TextureCache::CookedNameFor(entry.path().string(), TextureColorSpace::SRGB, 2048, true, true) == hullCooked;
    CHECK(hullFound);

    // a picture with a limit of its own: the setting goes along, and only what is cooked with it
    WriteFile(p.root / "assets/textures/grass.jpg.import", "max_size=1024\n");
    fs::remove_all(p.output);
    CHECK(GameBuild::Build(options).ok && fs::is_regular_file(p.output / "assets/textures/grass.jpg.import"));
    CHECK(!fs::exists(built / grassCooked) && fs::is_regular_file(built / grassLinear) && fs::is_regular_file(built / hullCooked));

    // no cache in the project: nothing to copy, and no warning
    fs::remove_all(p.root / ".cache");
    fs::remove_all(p.output);
    const GameBuild::Result bare = GameBuild::Build(options);
    CHECK(bare.ok && bare.warnings.empty() && !fs::exists(p.output / ".cache"));
}

// A model that names its textures as they were on its author's disk, kept in a "textures" folder BESIDE the model's folder (an asset
// store's horse/source/Horse.fbx and horse/textures/): the importer finds them there (TextureSearch), so the build must copy them, to
// the same place relative to the model, where the importer will find them again in the game.
static void TestTexturesBesideTheModelsFolder()
{
    TestProject p;
    const fs::path horse = p.root / "assets/models/horse";
    // as a binary FBX has them: strings between length bytes, one with a stray letter after it
    std::string fbx = "Kaydara FBX Binary";
    for (const char* s : { "RelativeFilename", "C:\\Users\\artist\\Desktop\\Horse\\Horse.fbm\\TX_Horse_Albedo.png", "Filename",
                           "D:/old/TX_Horse_Normals.pngQ", "D:/old/TX_Horse_Normals.png" })
    {
        fbx.push_back('\0');
        fbx.push_back('\x01');
        fbx += s;
    }
    WriteFile(horse / "source/Horse.fbx", fbx);
    WriteFile(horse / "textures/TX_Horse_Albedo.png", "albedo");
    WriteFile(horse / "textures/TX_Horse_Normals.png", "normals");
    WriteFile(horse / "textures/TX_Unused.png", "not named");

    // the rule itself
    const std::vector<fs::path> folders = TextureSearch::Folders(horse / "source");
    CHECK(!folders.empty() && fs::equivalent(folders.front(), horse / "source"));
    bool sibling = false;
    for (const fs::path& f : folders) sibling = sibling || fs::equivalent(f, horse / "textures");
    CHECK(sibling);
    CHECK(fs::path(TextureSearch::Resolve("C:\\Users\\artist\\Desktop\\Horse\\TX_Horse_Albedo.png", horse / "source")) == fs::path(horse / "textures/TX_Horse_Albedo.png"));
    CHECK(TextureSearch::Resolve("nowhere.png", horse / "source").empty());
    CHECK(TextureSearch::Resolve("*0", horse / "source") == "*0");

    // what the build takes along, and where
    std::set<std::string> names;
    for (const ModelFiles::File& f : ModelFiles::Of(horse / "source/Horse.fbx")) names.insert(f.from.filename().string());
    CHECK(names.count("TX_Horse_Albedo.png") && names.count("TX_Horse_Normals.png") && !names.count("TX_Unused.png"));

    WriteFile(p.root / "scenes/horse.dxscene", R"({ "format": "dxengine.scene", "version": 1, "entities": [
        { "id": "0000000000000001", "name": "Horse", "meshRenderer": { "mesh": "model/assets/models/horse/source/Horse.fbx#mesh/0", "materials": [] } } ] })");
    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "scenes/horse.dxscene";
    options.projectRoot = p.root;
    const GameBuild::Result r = GameBuild::Build(options);
    CHECK(r.ok);
    CHECK(fs::is_regular_file(p.output / "assets/models/horse/source/Horse.fbx"));
    CHECK(fs::is_regular_file(p.output / "assets/models/horse/textures/TX_Horse_Albedo.png"));
    CHECK(fs::is_regular_file(p.output / "assets/models/horse/textures/TX_Horse_Normals.png"));
    CHECK(!fs::exists(p.output / "assets/models/horse/textures/TX_Unused.png"));
    // and the game's importer finds them from the built model's folder
    CHECK(!TextureSearch::Resolve("C:\\Users\\artist\\Desktop\\Horse\\TX_Horse_Albedo.png", p.output / "assets/models/horse/source").empty());

    // two models in one folder, each with a picture from far away, of the same name: each finds its own where neither original is
    const std::string wood = (p.root / "lib/wood/basecolor.png").generic_string(), brick = (p.root / "lib/brick/basecolor.png").generic_string();
    WriteFile(wood, "wood"); WriteFile(brick, "brick");
    for (const auto& [name, picture] : { std::pair("a", wood), std::pair("b", brick) })
    {
        WriteFile(p.root / "assets/models" / (std::string(name) + ".obj"), std::string("mtllib ") + name + ".mtl\n");
        WriteFile(p.root / "assets/models" / (std::string(name) + ".mtl"), "map_Kd " + picture + "\n");
    }
    WriteFile(p.root / "scenes/horse.dxscene", R"({ "format": "dxengine.scene", "version": 1, "entities": [
        { "id": "0000000000000001", "name": "A", "meshRenderer": { "mesh": "model/assets/models/a.obj#mesh/0", "materials": [] } },
        { "id": "0000000000000002", "name": "B", "meshRenderer": { "mesh": "model/assets/models/b.obj#mesh/0", "materials": [] } } ] })");
    CHECK(GameBuild::Build(options).ok);
    fs::remove_all(p.root / "lib");
    const auto shown = [&](const std::string& picture) { std::ifstream in(TextureSearch::Resolve(picture, p.output / "assets/models")); std::string text; in >> text; return text; };
    CHECK(shown(wood) == "wood" && shown(brick) == "brick");
}

static void TestSculptedGroundAndMissingFiles()
{
    TestProject p;
    WriteFile(p.root / "terrains/00000000000000ab.terrain", "sculpted heights");
    WriteFile(p.root / "scenes/carved.dxscene", R"({ "format": "dxengine.scene", "version": 1, "entities": [
        { "id": "0000000000000001", "name": "Ground", "terrain": { "source": "data", "dataId": "00000000000000ab", "revision": 3 } },
        { "id": "0000000000000002", "name": "Lost", "terrain": { "source": "data", "dataId": "00000000000000cd", "revision": 1 } },
        { "id": "0000000000000003", "name": "assets/textures/grass.jpg", "meshRenderer": { "mesh": "model/C:/nowhere/gone.fbx#mesh/0", "materials": [] } }
    ] })");
    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "scenes/carved.dxscene";
    options.projectRoot = p.root;
    const GameBuild::Result r = GameBuild::Build(options);                 // no executable: the content only
    CHECK(r.ok);
    CHECK(fs::is_regular_file(p.output / "terrains/00000000000000ab.terrain"));
    CHECK(r.warnings.size() == 2);                                          // the second ground and the model are not there
    const std::string built = ReadFile(r.startScene);
    CHECK(built.find("model/C:/nowhere/gone.fbx#mesh/0") != std::string::npos);    // a missing file keeps its name (and says so)
    CHECK(!fs::exists(p.output / "assets/textures/grass.jpg"));             // an entity's NAME is never a file
}

// A prefab goes along like the scene does: what it names too, and the prefabs inside it, one inside itself included.
static void TestPrefabs()
{
    TestProject p;
    const auto image = [&](const char* name) { WriteFile(p.root / name, "picture"); };
    image("assets/textures/brass.png");
    image("assets/textures/red.png");
    const fs::path outside = p.temp / "elsewhere" / "wood.png";
    WriteFile(outside, "picture");
    WriteFile(p.root / "assets/prefabs/lamp.dxprefab", R"({ "format": "dxengine.prefab", "version": 1, "entities": [
        { "id": "00000000000000a1", "name": "assets/textures/red.png", "meshRenderer": { "mesh": "primitive/cube?size=1", "materials": [ { "material": { "name": "m", "textures": { "Diffuse": "assets/textures/brass.png", "Normal": ")" + outside.generic_string() + R"(" } } } ] } } ] })");
    WriteFile(p.root / "assets/prefabs/room.dxprefab", R"({ "format": "dxengine.prefab", "version": 1, "entities": [ { "id": "00000000000000b1", "name": "Room" },
        { "id": "00000000000000b2", "name": "Lamp", "parent": "00000000000000b1", "prefab": { "file": "assets/prefabs/lamp.dxprefab" } },
        { "id": "00000000000000b3", "name": "Room", "parent": "00000000000000b1", "prefab": { "file": "assets/prefabs/room.dxprefab" } } ] })");
    WriteFile(p.root / "scenes/house.dxscene", R"({ "format": "dxengine.scene", "version": 3, "entities": [
        { "id": "0000000000000001", "name": "Room", "prefab": { "file": "assets/prefabs/room.dxprefab", "changes": [ { "part": "0000000000000001", "set": { "meshRenderer/materials/0/material/textures/Diffuse": "assets/textures/red.png" } } ] } } ] })");
    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "scenes/house.dxscene";
    options.projectRoot = p.root;
    const GameBuild::Result r = GameBuild::Build(options);
    CHECK(r.ok && r.warnings.empty());
    CHECK(fs::is_regular_file(p.output / "assets/prefabs/room.dxprefab") && fs::is_regular_file(p.output / "assets/textures/brass.png") && fs::is_regular_file(p.output / "assets/textures/red.png"));
    const std::string lamp = ReadFile(p.output / "assets/prefabs/lamp.dxprefab");
    CHECK(lamp.find("assets/textures/brass.png") != std::string::npos && lamp.find(outside.generic_string()) == std::string::npos && lamp.find("external/elsewhere-") != std::string::npos);
    CHECK(Json::Parse(ReadFile(r.startScene)).value["entities"].At(0)["prefab"]["file"].AsString() == "assets/prefabs/room.dxprefab");
}

// A material file names a graph, and the picture that the graph reads.
static void TestMaterialGraphs()
{
    TestProject p;
    WriteFile(p.root / "assets/textures/noise.png", "picture");
    WriteFile(p.root / "assets/materials/Fire.dxgraph", R"({ "format": "dxengine.materialgraph", "version": 1, "nodes": [ { "id": 1, "type": "Output", "at": [0, 0] } ], "links": [] })");
    WriteFile(p.root / "assets/materials/Torch.dxmat", R"({ "format": "dxengine.material", "version": 1, "material": { "shading": "Lit", "graph": { "file": "assets/materials/Fire.dxgraph" }, "textures": { "GraphColor0": "assets/textures/noise.png" } } })");
    WriteFile(p.root / "scenes/torch.dxscene", R"({ "format": "dxengine.scene", "version": 3, "entities": [
        { "id": "0000000000000001", "name": "Torch", "meshRenderer": { "mesh": "primitive/cube?size=1", "materials": [ { "ref": "assets/materials/Torch.dxmat" } ] } } ] })");
    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "scenes/torch.dxscene";
    options.projectRoot = p.root;
    const GameBuild::Result r = GameBuild::Build(options);
    CHECK(r.ok && r.warnings.empty());
    CHECK(fs::is_regular_file(p.output / "assets/materials/Torch.dxmat") && fs::is_regular_file(p.output / "assets/materials/Fire.dxgraph") && fs::is_regular_file(p.output / "assets/textures/noise.png"));
    CHECK(Json::Parse(ReadFile(p.output / "assets/materials/Torch.dxmat")).value["material"]["graph"]["file"].AsString() == "assets/materials/Fire.dxgraph");
}

static std::string DoorScene(const std::string& entities) { return R"({ "format": "dxengine.scene", "version": 3, "entities": [ )" + entities + " ] }"; }
static std::string ADoor(const char* id, const char* name, const std::string& scene, const char* arrive)
{
    return std::string(R"({ "id": "00000000000000)") + id + R"(", "name": ")" + name + R"(", "sceneDoor": { "scene": ")" + scene + R"(", "arriveAt": ")" + arrive + R"(" } })";
}
static bool Among(const std::vector<std::string>& list, const std::string& part)
{
    for (const std::string& s : list) if (s.find(part) != std::string::npos) return true;
    return false;
}

// Three scenes whose doors lead round in a circle, one behind a prefab's door, one that nobody leads to; one from outside the project.
static fs::path MakeConnected(TestProject& p)
{
    const fs::path far_ = p.temp / "elsewhere" / "tower.dxscene";
    WriteFile(p.root / "assets/textures/moss.png", "moss");
    WriteFile(p.root / "assets/textures/bones.png", "bones");
    WriteFile(p.root / "assets/textures/loading.png", "loading");
    WriteFile(p.root / "assets/prefabs/gate.dxprefab", R"({ "format": "dxengine.prefab", "version": 1, "entities": [ { "id": "00000000000000c1", "name": "Gate" },)"
              + ADoor("c2", "Fog", "assets/scenes/cliff.dxscene", "Inside the gate") + " ] }");
    const std::string gate = R"({ "id": "00000000000000d1", "name": "Copy", "prefab": { "file": "assets/prefabs/gate.dxprefab" } })";
    const std::string box = R"({ "id": "00000000000000e1", "name": "Box", "meshRenderer": { "mesh": "primitive/cube?size=1", "materials": [ { "material": { "name": "m", "textures": { "Diffuse": "assets/textures/)";
    WriteFile(p.root / "assets/scenes/fort.dxscene", DoorScene(ADoor("01", "Down", "assets/scenes/crypt.dxscene", "Stairs") + "," + gate + "," + box + R"(moss.png" } } } ] } })"));
    WriteFile(p.root / "assets/scenes/crypt.dxscene", DoorScene(ADoor("01", "Up", "assets/scenes/fort.dxscene", "Down") + R"(, { "id": "0000000000000002", "name": "Stairs" },)" + box + R"(bones.png" } } } ] } })"));
    WriteFile(p.root / "assets/scenes/cliff.dxscene", DoorScene(ADoor("01", "To the tower", far_.generic_string(), "") + "," + gate + R"(, { "id": "0000000000000002", "name": "Inside the gate" })"));
    WriteFile(far_, DoorScene(ADoor("01", "Back", "Assets\\\\Scenes\\\\Cliff.dxscene", "Copy")));
    WriteFile(p.root / "assets/scenes/alone.dxscene", DoorScene(""));
    return far_;
}

static GameBuild::Options ConnectedOptions(const TestProject& p)
{
    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "assets/scenes/fort.dxscene";
    options.projectRoot = p.root;
    options.executable = p.bin / "Game.exe";
    options.title = "Ash: the \"Fort\"";
    options.programName = options.title;
    options.loadingPicture = "assets/textures/loading.png";
    options.width = 1600;
    options.height = 900;
    options.fullScreen = true;
    return options;
}

static void TestScenesBehindDoors()
{
    TestProject p;
    const fs::path tower = MakeConnected(p);
    const GameBuild::Options options = ConnectedOptions(p);
    const GameBuild::Result r = GameBuild::Build(options);
    for (const std::string& w : r.warnings) std::printf("  warning: %s\n", w.c_str());
    CHECK(r.ok && r.warnings.empty() && r.scenes == 4 && r.removed.empty());
    for (const char* file : { "assets/scenes/fort.dxscene", "assets/scenes/crypt.dxscene", "assets/scenes/cliff.dxscene", "assets/textures/moss.png", "assets/textures/bones.png", "assets/textures/loading.png", "assets/prefabs/gate.dxprefab" })
        CHECK(fs::is_regular_file(p.output / file));
    CHECK(!fs::exists(p.output / "assets/scenes/alone.dxscene"));
    CHECK(r.program == fs::absolute(p.output) / "Ash_ the _Fort_.exe" && fs::is_regular_file(r.program) && !fs::exists(p.output / "Game.exe") && !fs::exists(p.output / "Ash_ the _Fort_.exe.new"));
    GameProject project;
    CHECK(GameProject::FromJson(ReadFile(p.output / "game.json"), project).ok);
    CHECK(project.startScene == "assets/scenes/fort.dxscene" && project.title == options.title && project.width == 1600 && project.height == 900 && project.fullScreen && project.loadingPicture == "assets/textures/loading.png");

    // the scene from elsewhere has another name there, and the door to it says so; its door back leads into the build, not to the project
    std::string towerName;
    for (const std::string& file : r.copied) if (file.find("tower.dxscene") != std::string::npos) towerName = file;
    CHECK(towerName.rfind("external/", 0) == 0);
    CHECK(Json::Parse(ReadFile(p.output / "assets/scenes/cliff.dxscene")).value["entities"].At(0)["sceneDoor"]["scene"].AsString() == towerName);
    const auto read = [&](const std::string& stored, std::string& text) { text = ReadFile(p.output / stored); return !text.empty(); };
    const std::vector<SceneFiles::Reached> inside = SceneFiles::From(project.startScene, read);
    CHECK(inside.size() == 4);
    for (const SceneFiles::Reached& scene : inside) CHECK(scene.found && scene.problems.empty() && scene.scene.find(p.temp.generic_string()) == std::string::npos);

    // what is wrong with doors is said, and the game is built all the same
    WriteFile(p.root / "assets/scenes/fort.dxscene", DoorScene(ADoor("01", "Down", "assets/scenes/crypt.dxscene", "Cellar") + "," + ADoor("02", "Nowhere", "", "") + "," + ADoor("03", "Lost", "assets/scenes/lost.dxscene", "")));
    const GameBuild::Result odd = GameBuild::Build(options);
    CHECK(odd.ok && Among(odd.warnings, "'Cellar'") && Among(odd.warnings, "'Nowhere' leads nowhere") && Among(odd.warnings, "'Lost' leads to 'assets/scenes/lost.dxscene'"));
    CHECK(Among(odd.warnings, "'Down'") );            // the crypt's door back arrives at "Down", which is still there
    (void)tower;
}

// Files that were moved without the editor since the scenes were saved (AssetIds): the game has them where they are now, and neither ids nor lists.
static void TestMovedFiles()
{
    TestProject p;
    MakeConnected(p);
    WriteFile(p.root / "Fort.dxproject", "{ \"format\": \"dxengine.project\", \"version\": 1 }");
    const std::string root = p.root.generic_string();
    for (const char* file : { "assets/prefabs/gate.dxprefab", "assets/scenes/fort.dxscene", "assets/scenes/crypt.dxscene", "assets/scenes/cliff.dxscene" })
        WriteFile(p.root / file, AssetIds(root).Stamp(ReadFile(p.root / file)));
    const auto move = [&](const std::string& from, const std::string& to, bool with)
    {
        fs::create_directories((p.root / to).parent_path());
        fs::rename(p.root / from, p.root / to);
        if (with) fs::rename(p.root / (from + ".id"), p.root / (to + ".id"));
    };
    move("assets/textures/moss.png", "assets/pictures/green.png", true);
    move("assets/textures/bones.png", "assets/pictures/white.png", false);           // (its .id stayed behind)
    move("assets/prefabs/gate.dxprefab", "assets/gate.dxprefab", true);
    move("assets/scenes/crypt.dxscene", "assets/scenes/deep/crypt.dxscene", true);
    const GameBuild::Result r = GameBuild::Build(ConnectedOptions(p));
    for (const std::string& w : r.warnings) std::printf("  warning: %s\n", w.c_str());
    CHECK(r.ok && r.warnings.empty() && r.scenes == 4);
    for (const char* file : { "assets/pictures/green.png", "assets/pictures/white.png", "assets/gate.dxprefab", "assets/scenes/deep/crypt.dxscene" }) CHECK(fs::is_regular_file(p.output / file));
    for (const auto& e : fs::recursive_directory_iterator(p.output))
    {
        CHECK(e.path().extension() != ".id" && e.path().filename() != "asset_ids.json");
        const std::string kind = e.path().extension().string();
        if (kind == ".dxscene" || kind == ".dxprefab") CHECK(ReadFile(e.path()).find("assetIds") == std::string::npos && ReadFile(e.path()).find("moss.png") == std::string::npos);
    }
}

static void TestBuildingAgain()
{
    TestProject p;
    MakeConnected(p);
    GameBuild::Options options = ConnectedOptions(p);
    const GameBuild::Result first = GameBuild::Build(options);
    CHECK(first.ok && first.written == first.copied.size() && first.bytes == first.bytesWritten);
    // nothing changed: nothing is written
    const GameBuild::Result again = GameBuild::Build(options);
    CHECK(again.ok && again.written == 0 && again.bytesWritten == 0 && again.copied.size() == first.copied.size() && again.bytes == first.bytes && again.removed.empty());
    // one picture, one scene: those two
    WriteFile(p.root / "assets/textures/moss.png", "greener moss");
    WriteFile(p.root / "assets/scenes/crypt.dxscene", DoorScene(R"({ "id": "0000000000000002", "name": "Stairs" })"));
    // ... and what the crypt does not name any more goes. What the player or somebody else put there stays, and so does what they changed.
    WriteFile(p.output / "saves/one.sav", "a saved game");
    WriteFile(p.output / ".cache/textures/new.dds", "cooked by the game");
    const GameBuild::Result some = GameBuild::Build(options);
    CHECK(some.ok && some.written == 2 && ReadFile(p.output / "assets/textures/moss.png") == "greener moss");
    CHECK(some.removed.size() == 1 && some.removed[0] == "assets/textures/bones.png" && !fs::exists(p.output / "assets/textures/bones.png"));
    CHECK(fs::exists(p.output / "saves/one.sav") && fs::exists(p.output / ".cache/textures/new.dds"));
    // another name for the program: the old one goes. A file that was changed in the folder is somebody's own.
    WriteFile(p.output / "assets/textures/loading.png", "painted over");
    options.programName = "Ash";
    options.loadingPicture.clear();
    const GameBuild::Result renamed = GameBuild::Build(options);
    CHECK(renamed.ok && fs::exists(p.output / "Ash.exe") && !fs::exists(p.output / "Ash_ the _Fort_.exe") && ReadFile(p.output / "assets/textures/loading.png") == "painted over");
    // the folders that are empty now go too
    WriteFile(p.root / "assets/scenes/fort.dxscene", DoorScene(""));
    const GameBuild::Result bare = GameBuild::Build(options);
    CHECK(bare.ok && bare.scenes == 1 && !fs::exists(p.output / "assets/prefabs") && !fs::exists(p.output / "external"));

    // a record that names files outside the folder is not believed
    WriteFile(p.temp / "precious.txt", "mine");
    const auto stampOf = [](const fs::path& f) { return std::to_string(fs::file_size(f)) + "-" + std::to_string(fs::last_write_time(f).time_since_epoch().count()); };
    const std::string mine = stampOf(p.temp / "precious.txt");
    WriteFile(p.output / ".build.json", R"({ "format": "dxengine.build", "version": 1, "files": { "../precious.txt": ")" + mine + R"(", ")" + (p.temp / "precious.txt").generic_string() + R"(": ")" + mine + R"(", "assets/../../precious.txt": ")" + mine + R"(" } })");
    CHECK(GameBuild::Build(options).ok && ReadFile(p.temp / "precious.txt") == "mine");
}

// The compiled shaders that were used since a shader was changed; the game using them (their time) changes nothing for the next build.
static void TestCompiledShaders()
{
    TestProject p;
    MakeConnected(p);
    const fs::path cache = p.root / ".cache/shaders";
    const auto now = fs::last_write_time(p.root / "assets/shaders/Lit.hlsl");
    for (const char* name : { "old.dxbc", "used.dxbc", "later.dxbc", "half.dxbc.12-3.tmp" }) WriteFile(cache / name, name);
    fs::last_write_time(cache / "old.dxbc", now - std::chrono::hours(1));
    fs::last_write_time(cache / "used.dxbc", now + std::chrono::hours(1));
    fs::last_write_time(cache / "later.dxbc", now + std::chrono::hours(3));
    const GameBuild::Options options = ConnectedOptions(p);
    CHECK(GameBuild::Build(options).ok);
    const fs::path built = p.output / ".cache/shaders";
    CHECK(fs::exists(built / "used.dxbc") && fs::exists(built / "later.dxbc") && !fs::exists(built / "old.dxbc") && !fs::exists(built / "half.dxbc.12-3.tmp"));
    WriteFile(built / "its own.dxbc", "compiled by the game");
    fs::last_write_time(built / "used.dxbc", now + std::chrono::hours(9));
    CHECK(GameBuild::Build(options).written == 0);
    // a shader is changed: what was used before that does not go along any more
    fs::last_write_time(p.root / "assets/shaders/Lit.hlsl", now + std::chrono::hours(2));
    const GameBuild::Result r = GameBuild::Build(options);
    CHECK(r.ok && r.removed.size() == 1 && !fs::exists(built / "used.dxbc") && fs::exists(built / "later.dxbc") && fs::exists(built / "its own.dxbc"));
}

static void TestStopping()
{
    TestProject p;
    MakeConnected(p);
    GameBuild::Options options = ConnectedOptions(p);
    std::atomic<bool> stop = true;
    options.stop = &stop;
    GameBuild::Result r = GameBuild::Build(options);
    CHECK(!r.ok && r.stopped && !fs::exists(p.output));                      // before anything was written
    // in the middle of it: what is there is known, so the next build finishes it
    stop = false;
    int files = 0;
    uint64_t last = 0;
    bool backwards = false, looked = false;
    options.progress = [&](const std::string&, uint64_t done, uint64_t total)
    {
        if (total == 0) { looked = true; return; }
        backwards |= done < last || done > total;
        last = done;
        if (++files == 5) stop = true;
    };
    r = GameBuild::Build(options);
    CHECK(!r.ok && r.stopped && r.copied.size() == 5 && looked && !backwards && fs::exists(p.output / ".build.json"));
    stop = false;
    files = -1000;
    last = 0;
    r = GameBuild::Build(options);
    CHECK(r.ok && r.written == r.copied.size() - 4 && !backwards);           // (all but the program are recognized: that one is only trusted after a whole build)
}

// The program's own icon, in a real program (this one).
static void TestIcon()
{
    TestProject p;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    fs::copy_file(self, p.bin / "Game.exe", fs::copy_options::overwrite_existing);
    // a picture twice as wide as it is high: red, half of it see-through (an uncompressed TGA)
    std::string tga("\0\0\2\0\0\0\0\0\0\0\0\0\x40\0\x20\0\x20\x28", 18);
    for (int i = 0; i < 64 * 32; ++i) tga += std::string("\0\0\xff", 3) + (i % 64 < 32 ? '\xff' : '\0');
    WriteFile(p.root / "assets/textures/icon.tga", tga);
    std::string why;
    const std::vector<ProgramIcon::Size> sizes = ProgramIcon::Read(p.root / "assets/textures/icon.tga", why);
    CHECK(why.empty() && sizes.size() == 7 && sizes[0].width == 256 && sizes.back().width == 16 && sizes.back().data.size() == 40 + 16 * 16 * 4 + 16 * 4);
    WriteFile(p.root / "assets/scenes/a.dxscene", DoorScene(""));
    GameBuild::Options options;
    options.output = p.output;
    options.scene = p.root / "assets/scenes/a.dxscene";
    options.projectRoot = p.root;
    options.executable = p.bin / "Game.exe";
    options.icon = p.root / "assets/textures/icon.tga";
    const auto pixelsOf = [&](int side)
    {
        const HMODULE module = LoadLibraryExW((p.output / "Game.exe").c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
        const HICON icon = module ? static_cast<HICON>(LoadImageW(module, MAKEINTRESOURCEW(103), IMAGE_ICON, side, side, 0)) : nullptr;      // as the window asks for it
        std::vector<uint32_t> pixels;
        ICONINFO info{};
        if (icon && GetIconInfo(icon, &info))
        {
            pixels.resize(static_cast<size_t>(side) * side);
            BITMAPINFO b{};
            b.bmiHeader = { sizeof(BITMAPINFOHEADER), side, -side, 1, 32, BI_RGB };
            const HDC dc = GetDC(nullptr);
            GetDIBits(dc, info.hbmColor, 0, static_cast<UINT>(side), pixels.data(), &b, DIB_RGB_COLORS);
            ReleaseDC(nullptr, dc);
            DeleteObject(info.hbmColor);
            DeleteObject(info.hbmMask);
        }
        if (icon) DestroyIcon(icon);
        if (module) FreeLibrary(module);
        return pixels;
    };
    const GameBuild::Result r = GameBuild::Build(options);
    CHECK(r.ok && r.warnings.empty());
    for (const int side : { 16, 32, 48, 256 })
    {
        const std::vector<uint32_t> px = pixelsOf(side);
        const auto at = [&](int x, int y) { return px[static_cast<size_t>(y) * side + x]; };
        CHECK(!px.empty() && at(side / 4, side / 2) == 0xffff0000u && (at(side * 3 / 4, side / 2) >> 24) == 0 && (at(side / 4, 1) >> 24) == 0);       // red; see-through; beside the picture
    }
    CHECK(GameBuild::Build(options).written == 0);                           // the changed program is known again
    // the program still is one: Windows starts it
    STARTUPINFOW start{ sizeof(start) };
    PROCESS_INFORMATION process{};
    std::wstring line = L"\"" + (p.output / "Game.exe").wstring() + L"\" --nothing";
    DWORD code = 99;
    if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process))
    {
        WaitForSingleObject(process.hProcess, 20000);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
    CHECK(code == 0);
    // an .ico out of the engine: the sizes in it, as they are
    const std::vector<ProgramIcon::Size> ico = ProgramIcon::Read(fs::path(DX_ENGINE_ROOT) / "assets/icon/icon.ico", why);
    CHECK(why.empty() && !ico.empty());
    // no picture: the engine's icon, and it is said
    WriteFile(p.root / "assets/textures/icon.tga", "nothing");
    const GameBuild::Result bad = GameBuild::Build(options);
    CHECK(bad.ok && bad.warnings.size() == 1 && Among(bad.warnings, "icon"));
    if (!bad.ok) std::printf("    the build said: %s\n", bad.error.c_str());          // (failed once, on a busy machine, and not again: say why next time)
    if (bad.warnings.size() != 1) for (const std::string& w : bad.warnings) std::printf("    warning: %s\n", w.c_str());
}

static void TestNames()
{
    CHECK(GameBuild::FileName("Ash & Embers") == "Ash & Embers" && GameBuild::FileName("a/b:c?") == "a_b_c_" && GameBuild::FileName(" dots... ") == "dots");
    CHECK(GameBuild::FileName("") == "" && GameBuild::FileName("con") == "_con" && GameBuild::FileName("COM1.x") == "_COM1.x" && GameBuild::FileName("...") == "" && GameBuild::FileName("console") == "console");
}

static void TestRefusals()
{
    TestProject p;
    WriteFile(p.root / "scenes/a.dxscene", R"({ "format": "dxengine.scene", "version": 1, "entities": [] })");
    WriteFile(p.root / "scenes/broken.dxscene", "{ not json");
    GameBuild::Options options;
    options.scene = p.root / "scenes/a.dxscene";
    options.projectRoot = p.root;

    options.output = p.root;                                                // into the project itself
    CHECK(!GameBuild::Build(options).ok);
    options.output = p.output;
    options.executable = p.bin / "Missing.exe";
    GameBuild::Result r = GameBuild::Build(options);
    CHECK(!r.ok && r.error.find("Game.exe") != std::string::npos);
    options.executable.clear();
    options.shaders = p.temp / "no shaders";
    CHECK(!GameBuild::Build(options).ok);
    options.shaders.clear();
    options.scene = p.root / "scenes/broken.dxscene";
    r = GameBuild::Build(options);
    CHECK(!r.ok && !fs::exists(p.output / "game.json"));                    // nothing is written for a scene that cannot be read
}

static void TestDestinations()
{
    const fs::path root = "C:/work/project";
    CHECK(GameBuild::Destination("C:/work/project/assets/a.png", root) == "assets/a.png");
    const std::string outside = GameBuild::Destination("D:/Downloads/my ship/ship.gltf", root);
    CHECK(outside.rfind("external/my_ship-", 0) == 0 && outside.size() > 20 && outside.substr(outside.size() - 10) == "/ship.gltf");
    CHECK(GameBuild::Destination("D:/Downloads/my ship/hull.png", root).substr(0, outside.size() - 9) == outside.substr(0, outside.size() - 9));  // same folder, same place
    CHECK(GameBuild::Destination("E:/Downloads/my ship/hull.png", root).substr(0, outside.size() - 9) != outside.substr(0, outside.size() - 9));  // another folder of that name
    CHECK(ModelFiles::IsModel("x/Horse.FBX") && ModelFiles::IsModel("a.gltf") && !ModelFiles::IsModel("a.png"));
}

// By hand: game_build_tests <scene> <project root> <output folder> <Game.exe>  builds a real scene, as File > Build Game does.
static int BuildByHand(char** argv)
{
    GameBuild::Options options;
    options.scene = argv[1];
    options.projectRoot = argv[2];
    options.output = argv[3];
    options.executable = argv[4];
    options.engineRoot = DX_ENGINE_ROOT;
    options.title = fs::path(argv[1]).stem().string();
    if (const DXEngine::Project::Opened project = DXEngine::Project::Open(options.projectRoot); project.ok)       // as the window does (BuildGameWindow)
    {
        const ProjectInfo::Game& game = project.info.game;
        options.title = options.programName = game.title.empty() ? project.info.name : game.title;
        if (!game.icon.empty()) options.icon = options.projectRoot / game.icon;
        options.loadingPicture = game.loadingPicture;
        options.width = game.width;
        options.height = game.height;
        options.fullScreen = game.fullScreen;
        options.sound = game.sound;
    }
    const auto began = std::chrono::steady_clock::now();
    const GameBuild::Result r = GameBuild::Build(options);
    for (const std::string& w : r.warnings) std::printf("warning: %s\n", w.c_str());
    std::printf(r.ok ? "built: %zu files, start scene %s\n" : "failed: %s\n", r.ok ? r.copied.size() : 0, r.ok ? r.startScene.generic_string().c_str() : r.error.c_str());
    if (!r.ok) return 1;
    std::printf("%.1f s, %zu scenes, %.0f MB; written: %zu files, %.0f MB; removed: %zu\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(),
                r.scenes, r.bytes / 1048576.0, r.written, r.bytesWritten / 1048576.0, r.removed.size());

    // loaded back from the build (as Game.exe does, without a device): the ground under every character
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, fs::path(argv[3]).generic_string());
    Scene scene;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(ReadFile(r.startScene), scene, bridge);
    for (const std::string& w : loaded.warnings) std::printf("load warning: %s\n", w.c_str());
    TransformSystem::Update(scene);
    for (auto id : scene.Registry().view<CharacterControllerComponent, TransformComponent>())
    {
        Entity e = scene.Wrap(id);
        const DirectX::XMFLOAT3 p = e.Get<TransformComponent>().position;
        float ground = 0.0f;
        const bool found = TerrainQuery::HeightAt(scene, p.x, p.z, ground);
        std::printf("%s at (%.1f, %.1f, %.1f): %s %.2f\n", e.Get<NameComponent>().name.c_str(), p.x, p.y, p.z, found ? "ground" : "NO ground", ground);
    }

    // ten seconds of play, as Game.exe runs a frame (no input)
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    if (!game.Start(scene)) { std::printf("the game did not start: %s\n", game.LastError().c_str()); return 1; }
    for (int frame = 0; frame < 600; ++frame)
    {
        if (!game.Update(scene, 1.0f / 60.0f)) { std::printf("the game stopped at frame %d: %s\n", frame, game.LastError().c_str()); return 1; }
        TransformSystem::Update(scene);
    }
    for (auto id : scene.Registry().view<CharacterControllerComponent, TransformComponent>())
    {
        Entity e = scene.Wrap(id);
        const DirectX::XMFLOAT3 p = e.Get<TransformComponent>().position;
        std::printf("after 10 s: %s at (%.1f, %.1f, %.1f)\n", e.Get<NameComponent>().name.c_str(), p.x, p.y, p.z);
    }
    game.Stop(scene);
    return loaded.ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc == 5) return BuildByHand(argv);
    if (argc == 2) return 0;                                 // (TestIcon starts a copy of this program)
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "build into a folder, load the scene from there",   TestBuildAndLoad },
        { "cooked textures come along, found again",         TestCookedTexturesComeAlong },
        { "textures beside the model's folder (the horse)",   TestTexturesBesideTheModelsFolder },
        { "sculpted ground, missing files",                    TestSculptedGroundAndMissingFiles },
        { "prefabs: what they name, prefabs inside them",      TestPrefabs },
        { "material graphs: the file, and its pictures",       TestMaterialGraphs },
        { "refusals: the project itself, no runtime, bad scene", TestRefusals },
        { "where files go",                                    TestDestinations },
        { "every scene behind a door",                         TestScenesBehindDoors },
        { "files that were moved without the editor",          TestMovedFiles },
        { "building again: only what changed",                 TestBuildingAgain },
        { "compiled shaders",                                  TestCompiledShaders },
        { "stopping it",                                       TestStopping },
        { "the program's icon",                                TestIcon },
        { "a name for the program",                            TestNames },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll game build tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
