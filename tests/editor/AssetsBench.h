// A project in a folder on the disk with a scene that names files in every way, the Content Browser and the Inspector on it: real files, real ImGui
// frames, no window, no GPU. (scene_assets_tests, asset_file_tools_tests)
#pragma once
#include <process.h>
#include "../scene/FakeProject.h"
#include "UiPicture.h"
#include "editor/AssetPicker.h"
#include "editor/AssetsPanel.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/InspectorPanel.h"
#include "editor/SceneAssets.h"
#include "editor/UndoHistory.h"
#include "scene/TransformSystem.h"
#include "scene/UnloadedAssets.h"
#include "scene/prefab/Prefab.h"
#include "scene/prefab/PrefabLibrary.h"
#include "scene/material/MaterialLibrary.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static std::string g_look;

static fs::path P(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
static std::string U(const fs::path& p) { const auto s = p.generic_u8string(); return std::string(s.begin(), s.end()); }

// A project in a folder on the disk: a model is there when its file is.
struct Disk : FakeFiles::Project
{
    std::string root;
    std::shared_ptr<PrefabLibrary> library = std::make_shared<PrefabLibrary>();
    std::shared_ptr<MaterialLibrary> materials = std::make_shared<MaterialLibrary>();
    explicit Disk(std::string r) : root(std::move(r)) { models.clear(); SharePrefabs(library); ShareMaterials(materials); }
    std::string Where(const std::string& name) const { return AssetNames::FromStoredPath(name, root); }
    bool IsThere(const std::string& name) override { return fs::exists(P(Where(name))); }
    std::shared_ptr<Mesh> ResolveMesh(const std::string& n) override { Know(n); return Project::ResolveMesh(n); }
    std::shared_ptr<Material> ResolveMaterial(const std::string& n) override { Know(n); return Project::ResolveMaterial(n); }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string& n) override { Learn(n); return unreadable.count(n) ? nullptr : Project::ResolveModel(n); }
    bool ReadProjectFile(const std::string& n, std::string& bytes) override
    {
        std::ifstream in(P(Where(n)), std::ios::binary);
        std::ostringstream text; text << in.rdbuf(); bytes = text.str();
        return static_cast<bool>(in);
    }
    bool WriteProjectFile(const std::string& n, const std::string& bytes, std::string* error) override
    {
        if (readOnly) { if (error) *error = "read only"; return false; }
        fs::create_directories(P(Where(n)).parent_path());
        std::ofstream(P(Where(n)), std::ios::binary) << bytes;
        return true;
    }
    // (as the model library: what the scene still has of the old one keeps its name)
    void ReadAgain(const std::string& n) override { if (const auto it = models.find(n); it != models.end()) { old[n] = it->second; models.erase(it); } again.push_back(n); }
    std::string NameMesh(const Mesh& m) override { return Either([&] { return Project::NameMesh(m); }); }
    std::string NameMaterial(const Material& m) override { return Either([&] { return Project::NameMaterial(m); }); }
    std::string NameModelOfSkeleton(const Skeleton& s) override { return Either([&] { return Project::NameModelOfSkeleton(s); }); }
    std::set<std::string> unreadable;
    std::vector<std::string> again;
    bool readOnly = false;

private:
    std::map<std::string, std::shared_ptr<ModelAsset>> old;
    template<class F> std::string Either(F name) { std::string n = name(); if (n.empty()) { models.swap(old); n = name(); models.swap(old); } return n; }
    void Learn(const std::string& path) { if (!models.count(path) && IsThere(path)) AddModel(path); }
    void Know(const std::string& name) { std::string path; AssetNames::ModelPart part; size_t i; if (AssetNames::ParseModelPart(name, path, part, i)) Learn(path); }
};
// What the editor's function hands out: a bridge per use, over the same project.
struct Through : IAssetBridge
{
    Disk& d;
    explicit Through(Disk& disk) : d(disk) { SharePrefabs(d.library); ShareMaterials(d.materials); }
    std::string NameMesh(const Mesh& m) override { return d.NameMesh(m); }
    std::string NameMaterial(const Material& m) override { return d.NameMaterial(m); }
    std::string NameTexture(const RHI::ITexture& t, TextureSlot s) override { return d.NameTexture(t, s); }
    std::string NameModelOfSkeleton(const Skeleton& s) override { return d.NameModelOfSkeleton(s); }
    std::shared_ptr<Mesh> ResolveMesh(const std::string& n) override { return d.ResolveMesh(n); }
    std::shared_ptr<Material> ResolveMaterial(const std::string& n) override { return d.ResolveMaterial(n); }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string& n, TextureSlot s) override { return d.ResolveTexture(n, s); }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string& n) override { return d.ResolveModel(n); }
    void ReadAgain(const std::string& n) override { d.ReadAgain(n); }
    TerrainBuild BuildTerrain(const TerrainSettings& s) override { return d.BuildTerrain(s); }
    bool ReadProjectFile(const std::string& n, std::string& b) override { return d.ReadProjectFile(n, b); }
    bool WriteProjectFile(const std::string& n, const std::string& b, std::string* e) override { return d.WriteProjectFile(n, b, e); }
    bool SaveTerrainData(const TerrainSettings&, std::string*) override { return true; }
};

struct Bench
{
    fs::path folder = fs::temp_directory_path() / ("dx_assets_bench_" + std::to_string(_getpid()));
    std::string root = U(folder / P("My g\xC3\xA4me"));                // (a name that is not ASCII)
    std::string away = U(folder / "downloads");
    std::unique_ptr<Disk> disk;
    Scene scene;
    EditorContext ctx;
    UndoHistory history;
    AssetsPanel panel;
    InspectorPanel inspector;
    fs::path cwd = fs::current_path();
    bool open = true, inspect = false;

    void File(const std::string& path, size_t bytes = 1000) { fs::create_directories(P(path).parent_path()); std::ofstream(P(path), std::ios::binary) << std::string(bytes, 'x'); }

    Bench()
    {
        std::error_code ec;
        fs::remove_all(folder, ec);
        for (const char* f : { "assets/horse.fbx", "assets/wall.png", "assets/scratches.png", "assets/rock.png", "assets/rock_height.png", "assets/unused.png" }) File(root + "/" + f);
        File(away + "/trees/oak/oak.glb", 5000);
        File(away + "/trees/pine/pine.glb", 3000);
        fs::current_path(P(root));
        disk = std::make_unique<Disk>(root);

        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 900);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        EditorTheme::Apply(1.0f);
        AssetPicker::SetSource(&panel);

        ctx.scene = &scene;
        disk->materials->SetOpenScene(&scene);
        ctx.projectRoot = root;
        ctx.makeBridge = [this] { return std::make_unique<Through>(*disk); };
        ctx.sceneText = [this] { return history.Text(); };
        ctx.sceneAssets.SetPicker([](Assets::AssetKind) { return std::string(); });
    }
    ~Bench()
    {
        AssetPicker::SetSource(nullptr);
        ImGui::DestroyContext();
        fs::current_path(cwd);
        std::error_code ec;
        fs::remove_all(folder, ec);
    }

    // The scene of every way to name a file, with its oak in another folder, and a pine beside it.
    std::string SceneText()
    {
        Scene made;
        FakeFiles::Project names;                                        // (the plain one, for its models)
        FakeFiles::Build(made, names);
        std::string text = SceneSerializer::Save(made, names).text;
        for (size_t at; (at = text.find("D:/downloads/oak.glb")) != std::string::npos;) text.replace(at, 20, away + "/trees/oak/oak.glb");
        Scene more;
        CHECK(SceneSerializer::Load(text, more, *disk).ok);
        MeshRendererComponent pine;
        pine.mesh = disk->ResolveMesh("model/" + away + "/trees/pine/pine.glb#mesh/0");
        CHECK(pine.mesh != nullptr);
        more.CreateEntity("Pine").Add<MeshRendererComponent>(pine);
        const auto saved = SceneSerializer::Save(more, *disk);
        for (const std::string& w : saved.warnings) std::printf("    %s\n", w.c_str());
        return saved.text;
    }
    void Open(const std::string& text)
    {
        disk->models.clear();
        CHECK(SceneSerializer::Load(text, scene, *disk).ok);
        TransformSystem::Update(scene);
        history.Clear();
        CHECK(history.Reset(scene, *disk).ok);
        ctx.sceneState = history.State();
        ctx.sceneAssets.UpdateNow(ctx);
    }
    void Draw(int times = 2)
    {
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(10, 10));
            ImGui::SetNextWindowSize(ImVec2(inspect ? 420.0f : 1260.0f, inspect ? 880.0f : 440.0f));
            if (inspect) inspector.OnImGui(ctx, &open); else panel.OnImGui(ctx, &open);
            ImGui::Render();
            ServiceTextures();
        }
    }
    void Look(const char* name) { if (!g_look.empty()) { Draw(3); Picture(g_look + "/" + name + ".ppm"); } }
    const SceneAsset* Asset(const std::string& end)
    {
        for (const SceneAsset& a : ctx.sceneAssets.All()) if (a.path.size() >= end.size() && a.path.compare(a.path.size() - end.size(), end.size(), end) == 0) return &a;
        return nullptr;
    }
    SceneAssets::Outcome Do(const std::vector<Entity>& keep = {})
    {
        const auto r = ctx.sceneAssets.Apply(ctx, keep);
        std::printf("    %s\n", r.message.c_str());
        for (const auto& w : r.warnings) std::printf("    ! %s\n", w.c_str());
        TransformSystem::Update(scene);
        if (r.changed) { CHECK(history.Record(scene, *disk).ok); ctx.sceneState = history.State(); }
        ctx.sceneAssets.UpdateNow(ctx);
        return r;
    }
    Entity Named(const std::string& name) { for (const auto [id, n] : scene.Registry().view<NameComponent>().each()) if (n.name == name) return scene.Wrap(id); return {}; }
};

