// Whether the open scene has changes that are not saved (SceneFileController::IsModified), asked the way the editor does it all the time: by what the undo
// history has recorded, without looking at the scene.
#include "editor/EditorContext.h"
#include "editor/SceneFileController.h"
#include "editor/UndoHistory.h"
#include "assets/RenamedFiles.h"
#include "game/BuiltinComponents.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneEnvironment.h"
#include "scene/SceneSnapshot.h"
#include "scene/TransformSystem.h"
#include <cstdio>
#include <filesystem>
#include <map>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static std::map<std::string, std::shared_ptr<Mesh>> g_meshes;
static int g_bridges = 0;                                            // somebody who looks at the scene needs one

struct FakeBridge : IAssetBridge
{
    FakeBridge() { ++g_bridges; }
    std::string NameMesh(const Mesh& mesh) override { for (auto& [n, m] : g_meshes) if (m.get() == &mesh) return n; return {}; }
    std::string NameMaterial(const Material&) override { return {}; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string& name) override { const auto it = g_meshes.find(name); return it == g_meshes.end() ? nullptr : it->second; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
};

struct World
{
    std::string folder = (std::filesystem::temp_directory_path() / "dxengine_unsaved_changes_tests").string();
    Scene scene;
    EditorContext ctx;
    FakeBridge bridge;
    UndoHistory history;
    std::unique_ptr<SceneFileController> file;

    World()
    {
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
        std::filesystem::create_directories(folder);
        ctx.scene = &scene;
        SceneFileController::Hooks hooks;
        hooks.makeBridge = [] { return std::make_unique<FakeBridge>(); };
        hooks.pickSavePath = [this](const std::string&) { return folder + "/a.dxscene"; };
        hooks.pickOpenPath = [this] { return folder + "/a.dxscene"; };
        hooks.sceneReplaced = [this] { CHECK(history.Reset(scene, bridge).ok); };
        hooks.taker = history.Taker();
        file = std::make_unique<SceneFileController>(std::move(hooks));
    }
    ~World() { std::error_code ec; std::filesystem::remove_all(folder, ec); }

    Entity Box(const char* name, float roughness)
    {
        Entity e = scene.CreateEntity(name);
        MeshRendererComponent r;
        r.mesh = g_meshes["model/a.fbx#mesh/0"];
        r.materials = { std::make_shared<Material>("paint", ShadingModel::Lit) };
        r.materials[0]->SetRoughness(roughness);
        e.Add<MeshRendererComponent>(r);
        return e;
    }
    bool Record() { TransformSystem::Update(scene); return history.Record(scene, bridge).changed; }
    bool Undo() { return history.Undo(ctx, bridge).ok; }
    bool Redo() { return history.Redo(ctx, bridge).ok; }
    // What the editor asks in every frame. It does not look at the scene for it, and says what one who does says.
    bool Modified()
    {
        const int before = g_bridges;
        const bool modified = file->IsModified(ctx, history.Version(), history.StateNow());
        CHECK(g_bridges == before);
        CHECK(file->IsModified(ctx) == modified);
        return modified;
    }
    void Save() { CHECK(file->Save(ctx)); }
    void Start() { TransformSystem::Update(scene); CHECK(history.Reset(scene, bridge).ok); }
};

static void TestNeverSaved()
{
    World w;
    w.Start();
    CHECK(w.Modified());                                             // also when there is nothing in it
    w.Save();
    CHECK(!w.Modified());
}

static void TestEditsUndoAndSaves()
{
    World w;
    Entity a = w.Box("A", 0.3f);
    w.Box("B", 0.3f);                                                // (it says what A's material says, and is another one)
    w.Start();
    CHECK(w.Modified());                                             // it was never saved
    w.Save();
    CHECK(!w.Modified());

    a.Get<TransformComponent>().position.x = 3.0f;
    CHECK(w.Record() && w.Modified());
    CHECK(w.Undo() && !w.Modified());
    CHECK(w.Redo() && w.Modified());
    w.Save();
    CHECK(!w.Modified());
    CHECK(w.Undo() && w.Modified());                                 // what was saved lies ahead now
    CHECK(w.Redo() && !w.Modified());

    // values of a material, the scene's surroundings, and something that is gone and comes back
    a.Get<MeshRendererComponent>().materials[0]->SetRoughness(0.9f);
    CHECK(w.Record() && w.Modified() && w.Undo() && !w.Modified());
    SceneEnvironment other = w.scene.GetEnvironment();
    other.skyIntensity += 1.0f;
    w.scene.SetEnvironment(other);
    CHECK(w.Record() && w.Modified() && w.Undo() && !w.Modified());
    w.scene.DestroyEntity(w.scene.FindByName("B"));
    CHECK(w.Record() && w.Modified() && w.Undo() && !w.Modified());

    // done and taken back by hand: the scene is what it was
    Entity again = w.scene.FindByName("A");
    again.Get<TransformComponent>().position.x = 8.0f;
    CHECK(w.Record() && w.Modified());
    again.Get<TransformComponent>().position.x = 3.0f;
    CHECK(w.Record() && !w.Modified());
}

static void TestOpenAndNew()
{
    World w;
    w.Box("A", 0.3f);
    w.Start();
    w.Save();
    w.scene.FindByName("A").Get<NameComponent>().name = "Another";
    CHECK(w.Record() && w.Modified());
    w.Save();
    w.file->Open(w.ctx);                                             // (nothing is unsaved: it does not ask)
    CHECK(!w.file->HasPending() && w.scene.FindByName("Another").IsValid() && !w.Modified());
    w.scene.CreateEntity("More");
    CHECK(w.Record() && w.Modified());
    w.file->Open(w.ctx);
    CHECK(w.file->HasPending());
    w.file->AnswerPending(w.ctx, SceneFileController::Choice::DontSave);
    CHECK(!w.scene.FindByName("More").IsValid() && !w.Modified());
    w.file->New(w.ctx);
    CHECK(w.scene.EntityCount() == 0 && !w.Modified());
    w.Box("B", 0.5f);
    CHECK(w.Record() && w.Modified() && w.Undo() && !w.Modified());
}

// A play session makes the whole scene anew: everything in it is another object that says the same.
static void TestAPlaySession()
{
    World w;
    w.Box("A", 0.3f);
    w.Box("B", 0.3f);
    w.Box("C", 0.6f);
    w.Start();
    w.Save();
    CHECK(!w.Modified());
    const auto play = [&]
    {
        SceneSnapshot snapshot;
        CHECK(snapshot.Take(w.scene, w.bridge).ok);
        w.scene.FindByName("C").Get<MeshRendererComponent>().materials[0]->SetRoughness(0.0f);
        w.scene.DestroyEntity(w.scene.FindByName("A"));
        CHECK(snapshot.Restore(w.scene, w.bridge).ok);
    };
    play();
    CHECK(!w.Modified() && !w.Record() && !w.Modified());
    w.scene.FindByName("B").Get<TransformComponent>().position.y = 1.0f;
    CHECK(w.Record() && w.Modified());
    play();
    CHECK(w.Modified() && !w.Record() && w.Modified());
    CHECK(w.Undo() && !w.Modified());
}

static void TestWithoutAHistory()
{
    World w;
    Entity a = w.Box("A", 0.3f);
    TransformSystem::Update(w.scene);
    w.Save();
    CHECK(!w.history.StateNow());
    uint64_t edits = 1;
    CHECK(!w.file->IsModified(w.ctx, edits, nullptr));
    a.Get<TransformComponent>().position.x = 1.0f;
    CHECK(w.file->IsModified(w.ctx, ++edits, nullptr));              // the scene itself is looked at
    CHECK(w.history.Reset(w.scene, w.bridge).ok && w.Modified());
    a.Get<TransformComponent>().position.x = 0.0f;
    CHECK(w.Record() && !w.Modified());
    w.history.Clear();                                               // (what was saved outlives the history, and the next one is compared with it)
    CHECK(w.history.Reset(w.scene, w.bridge).ok && !w.Modified());

    // one that nobody gave the history's: it looks for itself
    SceneFileController::Hooks hooks;
    hooks.makeBridge = [] { return std::make_unique<FakeBridge>(); };
    hooks.pickSavePath = [&](const std::string&) { return w.folder + "/b.dxscene"; };
    SceneFileController alone(std::move(hooks));
    CHECK(alone.IsModified(w.ctx) && alone.Save(w.ctx) && !alone.IsModified(w.ctx));
    a.Get<MeshRendererComponent>().materials[0]->SetRoughness(0.1f);
    CHECK(alone.IsModified(w.ctx));
}

static void TestOtherNames()
{
    World w;
    Entity a = w.Box("A", 0.3f);
    w.Start();
    w.Save();
    a.Get<TransformComponent>().position.x = 1.0f;
    CHECK(w.Record() && w.Undo() && !w.Modified());
    RenamedFiles renamed("");
    renamed.Add("a.fbx", "oak.fbx");
    auto mesh = g_meshes.extract("model/a.fbx#mesh/0");
    mesh.key() = "model/oak.fbx#mesh/0";
    g_meshes.insert(std::move(mesh));
    CHECK(w.history.Rename(w.ctx, w.bridge, renamed).ok);
    w.file->Renamed(renamed);
    CHECK(!w.Modified() && w.Redo() && w.Modified() && w.Undo() && !w.Modified());
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "never saved",                    TestNeverSaved },
        { "edits, undo and saves",          TestEditsUndoAndSaves },
        { "open and new",                   TestOpenAndNew },
        { "a play session is no change",    TestAPlaySession },
        { "without a history",              TestWithoutAHistory },
        { "files with other names",         TestOtherNames },
    };
    for (const Test& t : tests)
    {
        g_meshes = { { "model/a.fbx#mesh/0", std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr) } };
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll unsaved changes tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
