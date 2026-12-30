// Prefabs (scene/prefab): something built once and placed many times. No GPU, no files: the project is a map of texts.
#include "game/BuiltinComponents.h"
#include "physics/TriggerComponent.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/ComponentRegistry.h"
#include "scene/LinkedCopies.h"
#include "scene/Scene.h"
#include "scene/SceneSnapshot.h"
#include "scene/prefab/Prefab.h"
#include "scene/prefab/PrefabLibrary.h"
#include "serialization/Json.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <set>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

struct ProjectBridge : IAssetBridge
{
    std::map<std::string, std::shared_ptr<Mesh>> meshes;
    std::map<std::string, std::shared_ptr<Material>> materials;
    std::map<std::string, std::string> files;
    std::set<std::string> unloadable;
    bool readOnly = false;

    ProjectBridge()
    {
        for (const char* name : { "primitive/cube", "primitive/sphere" })
            meshes[name] = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
        materials["model/oak"] = std::make_shared<Material>("oak", ShadingModel::Lit);
    }
    std::string NameMesh(const Mesh& mesh) override { for (auto& [n, m] : meshes) if (m.get() == &mesh) return n; return {}; }
    std::string NameMaterial(const Material& material) override { for (auto& [n, m] : materials) if (m.get() == &material) return n; return {}; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string& n) override { const auto it = meshes.find(n); return it != meshes.end() && !unloadable.count(n) ? it->second : nullptr; }
    std::shared_ptr<Material> ResolveMaterial(const std::string& n) override { const auto it = materials.find(n); return it != materials.end() ? it->second : nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
    bool ReadProjectFile(const std::string& n, std::string& bytes) override { const auto it = files.find(n); if (it == files.end()) return false; bytes = it->second; return true; }
    bool WriteProjectFile(const std::string& n, const std::string& bytes, std::string* error) override
    {
        if (readOnly) { if (error) *error = "read only"; return false; }
        files[n] = bytes;
        return true;
    }
};

static const char* kLamp = "assets/prefabs/lamp.dxprefab";
static const char* kRoom = "assets/prefabs/room.dxprefab";

static std::string SaveText(Scene& scene, ProjectBridge& bridge)
{
    const auto saved = SceneSerializer::Save(scene, bridge);
    for (const std::string& w : saved.warnings) std::printf("    save: %s\n", w.c_str());
    CHECK(saved.warnings.empty());
    return saved.text;
}

static bool SameText(const std::string& a, const std::string& b)
{
    if (a == b) return true;
    size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) ++i;
    const size_t from = i > 200 ? i - 200 : 0;
    std::printf("    texts differ:\n--- was\n%s\n--- now\n%s\n", a.substr(from, 500).c_str(), b.substr(from, 500).c_str());
    return false;
}

// Saved, opened, saved: the same text, and every entity has the id it had.
static void RoundTrip(Scene& scene, ProjectBridge& bridge, Scene& loaded)
{
    const std::string text = SaveText(scene, bridge);
    const auto r = SceneSerializer::Load(text, loaded, bridge);
    CHECK(r.ok);
    for (const std::string& w : r.warnings) std::printf("    load: %s\n", w.c_str());
    CHECK(r.warnings.empty());
    CHECK(loaded.EntityCount() == scene.EntityCount());
    for (const auto [id, component] : scene.Registry().view<IdComponent>().each())
    {
        Entity was = scene.Wrap(id), now = loaded.FindByUuid(scene.GetUuid(was));
        CHECK(now.IsValid());
        if (!now.IsValid()) continue;
        CHECK(now.Get<NameComponent>().name == was.Get<NameComponent>().name);
        std::vector<Uuid> before, after;
        for (Entity c : scene.GetChildren(was)) before.push_back(scene.GetUuid(c));
        for (Entity c : loaded.GetChildren(now)) after.push_back(loaded.GetUuid(c));
        CHECK(before == after);
    }
    CHECK(SameText(text, SaveText(loaded, bridge)));
}

static Entity Below(Scene& scene, Entity root, const std::string& name)
{
    std::vector<Entity> pending{ root };
    while (!pending.empty())
    {
        Entity e = pending.back(); pending.pop_back();
        if (e.Get<NameComponent>().name == name) return e;
        for (Entity c : scene.GetChildren(e)) pending.push_back(c);
    }
    return Entity();
}

// A lamp: a foot with a material of its own, a shade below a pole, a light in the shade.
static Entity BuildLamp(Scene& scene, ProjectBridge& bridge)
{
    Entity lamp = scene.CreateEntity("Lamp");
    lamp.Get<TransformComponent>().position = { 5, 0, 5 };
    Entity foot = scene.CreateEntity("Foot", lamp);
    auto brass = std::make_shared<Material>("brass", ShadingModel::Lit);
    brass->SetRoughness(0.3f);
    MeshRendererComponent r;
    r.mesh = bridge.meshes["primitive/cube"];
    r.materials = { brass, bridge.materials["model/oak"] };
    foot.Add<MeshRendererComponent>(r);
    Entity pole = scene.CreateEntity("Pole", lamp);
    pole.Get<TransformComponent>().position = { 0, 1, 0 };
    r.materials = { MaterialFactory::CreateOverride(bridge.materials["model/oak"]) };
    r.materials[0]->SetMetallic(0.75f);
    Entity shade = scene.CreateEntity("Shade", pole);
    shade.Add<MeshRendererComponent>(r);
    Entity light = scene.CreateEntity("Bulb", shade);
    LightComponent l;
    l.type = LightType::Point; l.intensity = 2.0f; l.range = 8.0f;
    light.Add<LightComponent>(l);
    return lamp;
}

static float Intensity(Scene& scene, Entity copy) { Entity b = Below(scene, copy, "Bulb"); return b.IsValid() && b.Has<LightComponent>() ? b.Get<LightComponent>().intensity : -1.0f; }

// ------------------------------------------------------------------------------------------------ tests
static void TestMakeAndPlace()
{
    ProjectBridge bridge;
    Scene scene;
    Entity lamp = BuildLamp(scene, bridge);
    const Uuid bulb = scene.GetUuid(Below(scene, lamp, "Bulb"));
    const auto made = Prefabs::Make(scene, lamp, kLamp, bridge);
    CHECK(made.ok && made.error.empty() && bridge.files.count(kLamp) == 1);
    CHECK(Prefabs::IsCopy(lamp) && Prefabs::CopyOf(scene, Below(scene, lamp, "Bulb")) == lamp);
    CHECK(scene.GetUuid(Below(scene, lamp, "Bulb")) == bulb);
    CHECK(Prefabs::Changes(scene, lamp, bridge).empty());

    Entity second = Prefabs::Place(scene, kLamp, bridge);
    CHECK(second.IsValid() && scene.EntityCount() == 10 && Intensity(scene, second) == 2.0f);
    if (!second.IsValid()) return;
    CHECK(second.Get<TransformComponent>().position.x == 0.0f);
    second.Get<TransformComponent>().position = { 1, 2, 3 };
    second.Get<NameComponent>().name = "Lamp by the door";
    CHECK(Prefabs::Changes(scene, second, bridge).empty());                     // where it is and its name are its own
    // copies draw with the same mesh and materials
    CHECK(Below(scene, second, "Foot").Get<MeshRendererComponent>().materials[0] == Below(scene, lamp, "Foot").Get<MeshRendererComponent>().materials[0]);
    CHECK(Below(scene, second, "Shade").Get<MeshRendererComponent>().materials[0]->GetParent() == bridge.materials["model/oak"]);

    // the scene file does not repeat the lamp
    const std::string text = SaveText(scene, bridge);
    CHECK(text.find("Bulb") == std::string::npos && text.find("intensity") == std::string::npos && text.find("\"version\": 3") != std::string::npos);
    Scene loaded;
    RoundTrip(scene, bridge, loaded);
    CHECK(loaded.EntityCount() == 10 && Prefabs::Copies(loaded, kLamp).size() == 2);

    // a second prefab of that name is refused, a terrainless scene without prefabs still says version 2
    CHECK(!Prefabs::Make(scene, lamp, kLamp, bridge).ok);
    Scene plain;
    plain.CreateEntity("a");
    CHECK(SaveText(plain, bridge).find("\"version\": 2") != std::string::npos);

    Prefabs::Outcome outcome;
    CHECK(!Prefabs::Place(scene, "assets/prefabs/none.dxprefab", bridge, {}, &outcome).IsValid() && !outcome.error.empty());
}

static void TestOwnChanges()
{
    ProjectBridge bridge;
    Scene scene;
    Entity lamp = BuildLamp(scene, bridge);
    CHECK(Prefabs::Make(scene, lamp, kLamp, bridge).ok);
    Entity copy = Prefabs::Place(scene, kLamp, bridge);

    Below(scene, copy, "Bulb").Get<LightComponent>().intensity = 9.0f;                  // a value
    Below(scene, copy, "Pole").Add<LightComponent>();                                   // a component it has not in the file
    Below(scene, copy, "Foot").Remove<MeshRendererComponent>();                         // one it has only in the file
    Below(scene, copy, "Shade").Get<NameComponent>().name = "Big shade";
    Entity extra = scene.CreateEntity("Moth", Below(scene, copy, "Pole"));               // something added ...
    scene.CreateEntity("Wing", extra);
    scene.MoveSibling(extra, scene.FirstChild(Below(scene, copy, "Pole")));              // ... before the shade
    copy.Get<TransformComponent>().scale = { 2, 2, 2 };

    Scene loaded;
    RoundTrip(scene, bridge, loaded);
    Entity again = loaded.FindByUuid(scene.GetUuid(copy));
    CHECK(Intensity(loaded, again) == 9.0f && Below(loaded, again, "Pole").Has<LightComponent>() && !Below(loaded, again, "Foot").Has<MeshRendererComponent>());
    CHECK(Below(loaded, again, "Big shade").IsValid() && again.Get<TransformComponent>().scale.x == 2.0f);
    CHECK(Intensity(loaded, loaded.FindByUuid(scene.GetUuid(lamp))) == 2.0f);

    using Kind = Prefabs::Change::Kind;
    const auto changes = Prefabs::Changes(scene, copy, bridge);
    const auto count = [&](Kind kind) { return std::count_if(changes.begin(), changes.end(), [&](const Prefabs::Change& c) { return c.kind == kind; }); };
    CHECK(count(Kind::Value) == 3 && count(Kind::Gone) == 1 && count(Kind::Renamed) == 1 && count(Kind::Added) == 1);
    CHECK(std::any_of(changes.begin(), changes.end(), [](const Prefabs::Change& c) { return c.path == "light/intensity" && c.name == "Bulb"; }));

    // what is below a part in another order
    Entity turned = Prefabs::Place(scene, kLamp, bridge);
    scene.MoveSibling(Below(scene, turned, "Pole"), Below(scene, turned, "Foot"));
    const auto order = Prefabs::Changes(scene, turned, bridge);
    CHECK(order.size() == 1 && order[0].kind == Kind::Order);
    const Uuid turnedId = scene.GetUuid(turned), copyId = scene.GetUuid(copy), lampId = scene.GetUuid(lamp);
    CHECK(order.size() == 1 && Prefabs::RevertChange(scene, turned, order[0], bridge).ok);
    turned = scene.FindByUuid(turnedId); copy = scene.FindByUuid(copyId); lamp = scene.FindByUuid(lampId);
    CHECK(Prefabs::Changes(scene, turned, bridge).empty() && scene.FirstChild(turned) == Below(scene, turned, "Foot"));

    // a part deleted, one moved to another part, one moved out of the copy
    Entity third = Prefabs::Place(scene, kLamp, bridge);
    scene.DestroyEntity(Below(scene, third, "Foot"));
    scene.SetParent(Below(scene, third, "Bulb"), third);
    Entity fourth = Prefabs::Place(scene, kLamp, bridge);
    scene.SetParent(Below(scene, fourth, "Shade"), Entity());
    Scene more;
    RoundTrip(scene, bridge, more);
    Entity moved = more.FindByUuid(scene.GetUuid(third));
    CHECK(!Below(more, moved, "Foot").IsValid() && more.GetParent(Below(more, moved, "Bulb")) == moved);
    CHECK(Prefabs::Changes(scene, third, bridge).size() == 2);
}

static void TestUpdate()
{
    ProjectBridge bridge;
    Scene scene;
    Entity lamp = BuildLamp(scene, bridge);
    CHECK(Prefabs::Make(scene, lamp, kLamp, bridge).ok);
    Entity plain = Prefabs::Place(scene, kLamp, bridge), own = Prefabs::Place(scene, kLamp, bridge);
    own.Get<TransformComponent>().position = { 7, 7, 7 };
    Below(scene, own, "Bulb").Get<LightComponent>().intensity = 9.0f;
    const Uuid a = scene.GetUuid(lamp), b = scene.GetUuid(plain), c = scene.GetUuid(own), bulbB = scene.GetUuid(Below(scene, plain, "Bulb"));

    Scene elsewhere;                                                                 // another scene of the project, saved before
    Prefabs::Place(elsewhere, kLamp, bridge);
    const std::string other = SaveText(elsewhere, bridge);

    // the first copy is edited: a value, a value another copy has of its own, a new child, one gone
    SceneSnapshot before;
    Below(scene, lamp, "Bulb").Get<LightComponent>().intensity = 4.0f;
    Below(scene, lamp, "Bulb").Get<LightComponent>().range = 20.0f;
    scene.CreateEntity("Switch", Below(scene, lamp, "Pole"));
    scene.DestroyEntity(Below(scene, lamp, "Foot"));
    CHECK(before.Take(scene, bridge).ok);
    const std::string fileBefore = bridge.files[kLamp];
    const auto updated = Prefabs::Update(scene, lamp, bridge);
    if (!updated.ok) std::printf("    %s\n", updated.error.c_str());
    CHECK(updated.ok && updated.warnings.empty() && bridge.files[kLamp] != fileBefore);

    lamp = scene.FindByUuid(a); plain = scene.FindByUuid(b); own = scene.FindByUuid(c);
    CHECK(lamp.IsValid() && plain.IsValid() && own.IsValid() && scene.EntityCount() == 15);
    CHECK(Intensity(scene, lamp) == 4.0f && Intensity(scene, plain) == 4.0f && Intensity(scene, own) == 9.0f);
    CHECK(Below(scene, own, "Bulb").Get<LightComponent>().range == 20.0f && own.Get<TransformComponent>().position.x == 7.0f);
    CHECK(Below(scene, plain, "Switch").IsValid() && !Below(scene, plain, "Foot").IsValid());
    CHECK(scene.GetUuid(Below(scene, plain, "Bulb")) == bulbB);                        // the parts are who they were
    CHECK(Prefabs::Changes(scene, lamp, bridge).empty() && Prefabs::Changes(scene, plain, bridge).empty() && Prefabs::Changes(scene, own, bridge).size() == 1);
    Scene loaded;
    RoundTrip(scene, bridge, loaded);
    CHECK(SceneSerializer::Load(other, elsewhere, bridge).ok && Intensity(elsewhere, elsewhere.FirstRoot()) == 4.0f);

    // undo: the scene and the file; redo: both again
    SceneSnapshot after;
    CHECK(after.Take(scene, bridge).ok);
    const std::string fileAfter = bridge.files[kLamp];
    CHECK(before.Restore(scene, bridge).ok && bridge.files[kLamp] == fileBefore);
    CHECK(Intensity(scene, scene.FindByUuid(b)) == 2.0f && Intensity(scene, scene.FindByUuid(a)) == 4.0f);
    CHECK(Prefabs::Changes(scene, scene.FindByUuid(b), bridge).empty() && Prefabs::Changes(scene, scene.FindByUuid(a), bridge).size() == 4);
    CHECK(after.Restore(scene, bridge).ok && bridge.files[kLamp] == fileAfter && Intensity(scene, scene.FindByUuid(b)) == 4.0f);

    // a file that cannot be written: nothing changes
    bridge.readOnly = true;
    Below(scene, scene.FindByUuid(a), "Bulb").Get<LightComponent>().intensity = 1.0f;
    CHECK(!Prefabs::Update(scene, scene.FindByUuid(a), bridge).ok && Intensity(scene, scene.FindByUuid(b)) == 4.0f && Intensity(scene, scene.FindByUuid(a)) == 1.0f);
}

static void TestRevert()
{
    ProjectBridge bridge;
    Scene scene;
    CHECK(Prefabs::Make(scene, BuildLamp(scene, bridge), kLamp, bridge).ok);
    Entity copy = Prefabs::Place(scene, kLamp, bridge);
    const Uuid id = scene.GetUuid(copy);
    const auto change = [&]
    {
        copy = scene.FindByUuid(id);
        copy.Get<TransformComponent>().position = { 1, 2, 3 };
        Below(scene, copy, "Bulb").Get<LightComponent>().intensity = 9.0f;
        Below(scene, copy, "Bulb").Get<LightComponent>().range = 99.0f;
        Below(scene, copy, "Foot").Remove<MeshRendererComponent>();
        scene.CreateEntity("Wing", scene.CreateEntity("Moth", copy));
        scene.DestroyEntity(Below(scene, copy, "Shade"));
    };
    change();
    CHECK(Prefabs::Revert(scene, copy, bridge).ok);
    copy = scene.FindByUuid(id);
    CHECK(copy.IsValid() && copy.Get<TransformComponent>().position.x == 1.0f && Intensity(scene, copy) == 2.0f);
    CHECK(Prefabs::Changes(scene, copy, bridge).empty() && scene.EntityCount() == 10);

    // one at a time, whichever
    change();
    size_t left = Prefabs::Changes(scene, copy, bridge).size();
    CHECK(left == 3);                                                                  // the mesh, the moth, the shade (with the bulb below it)
    while (left > 0)
    {
        const auto changes = Prefabs::Changes(scene, scene.FindByUuid(id), bridge);
        CHECK(changes.size() == left);
        if (changes.size() != left) return;
        CHECK(Prefabs::RevertChange(scene, scene.FindByUuid(id), changes.front(), bridge).ok);
        --left;
    }
    copy = scene.FindByUuid(id);
    CHECK(Prefabs::Changes(scene, copy, bridge).empty() && Intensity(scene, copy) == 2.0f && !Below(scene, copy, "Wing").IsValid());
    Below(scene, copy, "Bulb").Get<LightComponent>().intensity = 9.0f;
    Below(scene, copy, "Bulb").Get<LightComponent>().range = 99.0f;
    for (const auto& c : Prefabs::Changes(scene, copy, bridge)) if (c.path == "light/range") { CHECK(Prefabs::RevertChange(scene, copy, c, bridge).ok); break; }
    CHECK(Intensity(scene, scene.FindByUuid(id)) == 9.0f && Below(scene, scene.FindByUuid(id), "Bulb").Get<LightComponent>().range == 8.0f);
}

static void TestNested()
{
    ProjectBridge bridge;
    Scene scene;
    Entity lamp = BuildLamp(scene, bridge);
    CHECK(Prefabs::Make(scene, lamp, kLamp, bridge).ok);
    // a room with two lamps, one of them brighter
    Entity room = scene.CreateEntity("Room");
    scene.CreateEntity("Wall", room);
    Entity left = Prefabs::Place(scene, kLamp, bridge, room), right = Prefabs::Place(scene, kLamp, bridge, room);
    left.Get<NameComponent>().name = "Left"; right.Get<NameComponent>().name = "Right";
    Below(scene, right, "Bulb").Get<LightComponent>().intensity = 6.0f;
    scene.CreateEntity("Cable", Below(scene, right, "Pole"));                          // the room's, below a part of the lamp
    const auto made = Prefabs::Make(scene, room, kRoom, bridge);
    CHECK(made.ok && made.warnings.empty());
    CHECK(bridge.files[kRoom].find(kLamp) != std::string::npos && bridge.files[kRoom].find("\"Shade\"") == std::string::npos);
    CHECK(Prefabs::CopyOf(scene, Below(scene, left, "Bulb")) == room && Prefabs::Changes(scene, room, bridge).empty());
    CHECK(!Prefabs::Update(scene, left, bridge).ok);                                   // part of the room

    Entity second = Prefabs::Place(scene, kRoom, bridge);
    CHECK(second.IsValid() && Intensity(scene, Below(scene, second, "Left")) == 2.0f && Intensity(scene, Below(scene, second, "Right")) == 6.0f);
    Below(scene, Below(scene, second, "Left"), "Bulb").Get<LightComponent>().range = 3.0f;
    CHECK(Prefabs::Changes(scene, second, bridge).size() == 1);
    // the second room has a lamp of its own, which has a change
    Entity added = Prefabs::Place(scene, kLamp, bridge, second);
    added.Get<NameComponent>().name = "Added";
    Below(scene, added, "Bulb").Get<LightComponent>().range = 5.0f;
    Scene loaded;
    RoundTrip(scene, bridge, loaded);

    // the lamp changes: in the rooms too, except where the room says something else
    const Uuid first = scene.GetUuid(room), other = scene.GetUuid(second), addedId = scene.GetUuid(added);
    Below(scene, lamp, "Bulb").Get<LightComponent>().intensity = 4.0f;
    scene.CreateEntity("Switch", Below(scene, lamp, "Pole"));
    const auto updated = Prefabs::Update(scene, lamp, bridge);
    if (!updated.ok) std::printf("    %s\n", updated.error.c_str());
    CHECK(updated.ok);
    for (const Uuid id : { first, other })
    {
        Entity r = scene.FindByUuid(id);
        CHECK(Intensity(scene, Below(scene, r, "Left")) == 4.0f && Intensity(scene, Below(scene, r, "Right")) == 6.0f);
        CHECK(Below(scene, Below(scene, r, "Right"), "Switch").IsValid() && Below(scene, Below(scene, r, "Right"), "Cable").IsValid());
    }
    CHECK(Below(scene, Below(scene, scene.FindByUuid(other), "Left"), "Bulb").Get<LightComponent>().range == 3.0f);
    CHECK(Intensity(scene, scene.FindByUuid(addedId)) == 4.0f);
    RoundTrip(scene, bridge, loaded);

    // updating from the lamp that was added inside the second room
    added = scene.FindByUuid(addedId);
    CHECK(Prefabs::CopyOf(scene, added) == added);
    Below(scene, added, "Bulb").Get<LightComponent>().intensity = 1.0f;
    CHECK(Prefabs::Update(scene, added, bridge).ok);
    CHECK(Intensity(scene, scene.FindByUuid(addedId)) == 1.0f && Intensity(scene, Below(scene, scene.FindByUuid(first), "Left")) == 1.0f);
    CHECK(Below(scene, Below(scene, scene.FindByUuid(other), "Left"), "Bulb").Get<LightComponent>().range == 3.0f);
    CHECK(scene.GetParent(scene.FindByUuid(addedId)) == scene.FindByUuid(other) && scene.EntityCount() == loaded.EntityCount());
    RoundTrip(scene, bridge, loaded);

    // updating the room from the one with the added lamp: the first gets it
    CHECK(Prefabs::Update(scene, scene.FindByUuid(other), bridge).ok);
    CHECK(Below(scene, scene.FindByUuid(first), "Added").IsValid() && Prefabs::IsCopy(Below(scene, scene.FindByUuid(first), "Added")));
    CHECK(Prefabs::Changes(scene, scene.FindByUuid(first), bridge).empty() && Prefabs::Changes(scene, scene.FindByUuid(other), bridge).empty());
    RoundTrip(scene, bridge, loaded);

    // a room in the lamp would be inside itself
    Entity free = Prefabs::Place(scene, kLamp, bridge);
    Prefabs::Place(scene, kRoom, bridge, free);
    CHECK(!Prefabs::Update(scene, free, bridge).ok);

    // unpacked: ordinary things, but its lamps are still lamps
    Entity r = scene.FindByUuid(first);
    CHECK(Prefabs::Unpack(scene, r) && !Prefabs::IsCopy(r));
    CHECK(Prefabs::CopyOf(scene, Below(scene, Below(scene, r, "Left"), "Bulb")) == Below(scene, r, "Left") && !Prefabs::CopyOf(scene, Below(scene, r, "Wall")).IsValid());
    CHECK(Prefabs::CopyOf(scene, Below(scene, r, "Cable")) == Below(scene, r, "Right"));
    RoundTrip(scene, bridge, loaded);
}

static void TestReferences()
{
    ProjectBridge bridge;
    Scene scene;
    Entity gate = scene.CreateEntity("Gate");
    Entity plate = scene.CreateEntity("Plate", gate), door = scene.CreateEntity("Door", gate);
    plate.Add<TriggerComponent>();
    MoverComponent mover;
    mover.trigger = scene.GetUuid(plate);
    door.Add<MoverComponent>(mover);
    Entity twin = scene.CreateEntity("Twin", gate);
    LinkedCopies::Link(scene, door, twin);
    CHECK(Prefabs::Make(scene, gate, "gate.dxprefab", bridge).ok && Prefabs::Changes(scene, gate, bridge).empty());
    Entity second = Prefabs::Place(scene, "gate.dxprefab", bridge);
    CHECK(Below(scene, second, "Door").Get<MoverComponent>().trigger == scene.GetUuid(Below(scene, second, "Plate")));      // each door waits for its own plate
    CHECK(door.Get<MoverComponent>().trigger == scene.GetUuid(plate));
    CHECK(LinkedCopies::Members(scene, LinkedCopies::GroupOf(Below(scene, second, "Door"))).size() == 2);
    CHECK(LinkedCopies::GroupOf(Below(scene, second, "Door")) != LinkedCopies::GroupOf(Below(scene, gate, "Door")));
    Scene loaded;
    RoundTrip(scene, bridge, loaded);
    CHECK(Prefabs::Changes(loaded, loaded.FindByUuid(scene.GetUuid(second)), bridge).empty());
}

static void TestMissing()
{
    ProjectBridge bridge;
    Scene scene;
    CHECK(Prefabs::Make(scene, BuildLamp(scene, bridge), kLamp, bridge).ok);
    Entity copy = Prefabs::Place(scene, kLamp, bridge);
    copy.Get<TransformComponent>().position = { 3, 0, 0 };
    Below(scene, copy, "Bulb").Get<LightComponent>().intensity = 9.0f;
    const Uuid id = scene.GetUuid(copy);
    const std::string text = SaveText(scene, bridge), file = bridge.files[kLamp];

    // the file is gone: a place without contents, which keeps what it said through saving and undo
    bridge.files.erase(kLamp);
    Scene loaded;
    const auto r = SceneSerializer::Load(text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty() && r.missing.size() == 2 && loaded.EntityCount() == 2 && loaded.FindByUuid(id).Get<TransformComponent>().position.x == 3.0f);
    CHECK(!Prefabs::Update(loaded, loaded.FindByUuid(id), bridge).ok && !Prefabs::Revert(loaded, loaded.FindByUuid(id), bridge).ok);
    SceneSnapshot undo;
    CHECK(undo.Take(loaded, bridge).ok && undo.Restore(loaded, bridge).ok);
    const std::string kept = SaveText(loaded, bridge);
    bridge.files[kLamp] = file;
    CHECK(SceneSerializer::Load(kept, loaded, bridge).ok && loaded.EntityCount() == 10 && Intensity(loaded, loaded.FindByUuid(id)) == 9.0f);

    // one that was not there and is now can be placed at once; one that another program changed is not written over
    {
        ProjectBridge late;
        Scene here;
        CHECK(!Prefabs::Place(here, kLamp, late).IsValid());
        late.meshes = bridge.meshes;
        late.files[kLamp] = file;
        Entity there = Prefabs::Place(here, kLamp, late);
        CHECK(there.IsValid());
        Below(here, there, "Bulb").Get<LightComponent>().intensity = 4.0f;
        late.files[kLamp] += "\n";
        Prefabs::Outcome refused = Prefabs::Update(here, there, late);
        CHECK(!refused.ok && refused.error.find("another program") != std::string::npos && late.files[kLamp] == file + "\n");
        CHECK(Intensity(here, there) == 4.0f);
        late.files[kLamp] = file;
        CHECK(Prefabs::Update(here, there, late).ok);
    }

    // a mesh that cannot be loaded is no change of the copies: when it is back, so are they
    bridge.unloadable.insert("primitive/cube");
    CHECK(SceneSerializer::Load(text, loaded, bridge).ok);
    const std::string without = SaveText(loaded, bridge);
    bridge.unloadable.clear();
    CHECK(SameText(text, without));

    // not a prefab at all, and one that is inside itself
    bridge.files["bad.dxprefab"] = "{ \"format\": \"dxengine.scene\" }";
    Prefabs::Outcome outcome;
    CHECK(!Prefabs::Place(scene, "bad.dxprefab", bridge, {}, &outcome).IsValid() && outcome.error.find("not a prefab") != std::string::npos);
    bridge.files["loop.dxprefab"] = R"({ "format": "dxengine.prefab", "version": 1, "entities": [ { "id": "00000000000000a1", "name": "loop" },
        { "id": "00000000000000a2", "name": "inner", "parent": "00000000000000a1", "prefab": { "file": "loop.dxprefab" } } ] })";
    Entity loop = Prefabs::Place(scene, "loop.dxprefab", bridge, {}, &outcome);
    CHECK(loop.IsValid() && scene.GetChildren(loop).size() == 1);
}

// A prefab inside another one, things added below parts of copies, changes to parts of the inner one: opened and saved while one of the files
// is away (and undone, and saved again), it is the same scene when the file is back.
static void TestNothingIsLostWhileOneIsAway()
{
    ProjectBridge bridge;
    Scene scene;
    CHECK(Prefabs::Make(scene, BuildLamp(scene, bridge), kLamp, bridge).ok);
    Entity room = scene.CreateEntity("Room");
    scene.CreateEntity("Wall", room);
    for (const char* name : { "Left", "Right" }) Prefabs::Place(scene, kLamp, bridge, room).Get<NameComponent>().name = name;
    scene.CreateEntity("Cable", Below(scene, Below(scene, room, "Right"), "Pole"));               // the room's, below a part of the lamp
    CHECK(Prefabs::Make(scene, room, kRoom, bridge).ok);
    Entity second = Prefabs::Place(scene, kRoom, bridge), left = Below(scene, second, "Left"), right = Below(scene, second, "Right");
    Below(scene, left, "Bulb").Get<LightComponent>().range = 3.0f;                                // a change to a part of the inner one
    Below(scene, right, "Cable").Get<TransformComponent>().position.y = 4.0f;
    scene.DestroyEntity(Below(scene, right, "Shade"));                                            // a part of it taken away
    scene.CreateEntity("Flag", Below(scene, left, "Pole")).Get<TransformComponent>().position.x = 0.5f;       // added below a part of it
    scene.CreateEntity("Hat", Below(scene, scene.FirstRoot(), "Shade"));
    scene.SetParent(Below(scene, second, "Wall"), Below(scene, left, "Pole"));                    // the room's own part, moved below one of the lamp
    const std::string text = SaveText(scene, bridge);
    const auto files = bridge.files;

    for (const std::vector<const char*>& gone : { std::vector<const char*>{ kLamp }, { kRoom }, { kLamp, kRoom } })
    {
        std::printf("    away: %s%s\n", gone[0], gone.size() > 1 ? " ..." : "");
        for (const char* file : gone) bridge.files.erase(file);
        Scene broken;
        const auto r = SceneSerializer::Load(text, broken, bridge);
        CHECK(r.ok && r.warnings.empty() && !r.missing.empty());
        for (const std::string& w : r.warnings) std::printf("    load: %s\n", w.c_str());
        SceneSnapshot undo;
        CHECK(undo.Take(broken, bridge).ok && undo.Restore(broken, bridge).ok);
        std::string why;
        CHECK(!Prefabs::Unpack(broken, broken.FindByUuid(scene.GetUuid(second)), &why) && !why.empty());       // its changes would have no place
        const std::string kept = SaveText(broken, bridge);
        Scene again;
        CHECK(SceneSerializer::Load(kept, again, bridge).ok && SameText(kept, SaveText(again, bridge)));

        bridge.files = files;
        Scene back;
        const auto whole = SceneSerializer::Load(kept, back, bridge);
        CHECK(whole.ok && whole.warnings.empty() && whole.missing.empty() && back.EntityCount() == scene.EntityCount());
        for (const auto [id, component] : scene.Registry().view<IdComponent>().each())
        {
            Entity was = scene.Wrap(id), now = back.FindByUuid(scene.GetUuid(was));
            CHECK(now.IsValid() && now.Get<NameComponent>().name == was.Get<NameComponent>().name);
            if (!now.IsValid()) continue;
            const Entity above = scene.GetParent(was), is = back.GetParent(now);
            CHECK(above.IsValid() == is.IsValid() && (!is.IsValid() || back.GetUuid(is) == scene.GetUuid(above)));
        }
        CHECK(Below(back, back.FindByUuid(scene.GetUuid(left)), "Bulb").Get<LightComponent>().range == 3.0f);
        CHECK(back.FindByUuid(scene.GetUuid(Below(scene, right, "Cable"))).Get<TransformComponent>().position.y == 4.0f);
        CHECK(Prefabs::Changes(back, back.FindByUuid(scene.GetUuid(second)), bridge).size() == Prefabs::Changes(scene, second, bridge).size());

        // found while the scene is open: the same
        for (const char* file : gone) bridge.files.erase(file);
        CHECK(SceneSerializer::Load(text, broken, bridge).ok);
        bridge.files = files;
        CHECK(Prefabs::RenameFiles(broken, [](const AssetReferences::Reference& f) { return f.file; }, bridge).ok);
        CHECK(broken.EntityCount() == scene.EntityCount());
        const Entity flag = broken.FindByUuid(scene.GetUuid(Below(scene, left, "Flag")));
        CHECK(flag.IsValid() && broken.GetParent(flag).IsValid() && broken.GetParent(flag).Get<NameComponent>().name == "Pole");
        CHECK(Below(broken, broken.FindByUuid(scene.GetUuid(left)), "Bulb").Get<LightComponent>().range == 3.0f);

        // Undo of that: without them again, and saved while they are there. Nothing was deleted by it.
        CHECK(undo.Restore(broken, bridge).ok);
        const std::string undone = SaveText(broken, bridge);
        Scene opened;
        CHECK(SceneSerializer::Load(undone, opened, bridge).ok && opened.EntityCount() == scene.EntityCount());
        CHECK(Prefabs::Changes(opened, opened.FindByUuid(scene.GetUuid(second)), bridge).size() == Prefabs::Changes(scene, second, bridge).size());
        CHECK(Prefabs::RenameFiles(broken, [](const AssetReferences::Reference& f) { return f.file; }, bridge).ok && broken.EntityCount() == scene.EntityCount());
    }

    // a prefab whose file goes away while the scene is open: finding another file does not empty its copies
    bridge.files.erase(kLamp);
    CHECK(Prefabs::RenameFiles(scene, [](const AssetReferences::Reference& f) { return f.file; }, bridge).ok);
    bridge.files = files;
    CHECK(SameText(text, SaveText(scene, bridge)));

    // ... nor does another name for the lamp empty a room whose own file is gone
    const size_t all = scene.EntityCount();
    bridge.files.erase(kRoom);
    bridge.files["assets/moved/lamp.dxprefab"] = files.at(kLamp);
    CHECK(Prefabs::RenameFiles(scene, [](const AssetReferences::Reference& f) { return f.file == kLamp ? std::string("assets/moved/lamp.dxprefab") : f.file; }, bridge).ok);
    CHECK(scene.EntityCount() == all);
}

// Duplicated while its prefab is away: when the file is back there are two whole copies, each with parts of its own.
static void DuplicateOfAMissingOne(bool placed)
{
    ProjectBridge bridge;
    Scene scene;
    Entity lamp = BuildLamp(scene, bridge);
    CHECK(Prefabs::Make(scene, lamp, kLamp, bridge).ok);                         // (the one it was made from: its parts have ids of their own)
    if (placed)                                                                  // (a placed one's are made from its id)
    {
        scene.DestroyEntity(lamp);
        lamp = Prefabs::Place(scene, kLamp, bridge);
    }
    Below(scene, lamp, "Bulb").Get<LightComponent>().intensity = 7.0f;
    scene.SetParent(Below(scene, lamp, "Bulb"), Below(scene, lamp, "Foot"));     // (a change that names another part)
    const std::string text = SaveText(scene, bridge), file = bridge.files[kLamp];
    bridge.files.erase(kLamp);
    Scene broken;
    CHECK(SceneSerializer::Load(text, broken, bridge).ok && broken.EntityCount() == 1);
    Entity first = broken.FirstRoot(), copy = broken.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(broken, first.Id(), broken, copy.Id());
    Prefabs::Detach(broken, copy);
    const std::string kept = SaveText(broken, bridge);
    bridge.files[kLamp] = file;
    Scene back;
    const auto r = SceneSerializer::Load(kept, back, bridge);
    CHECK(r.ok && r.warnings.empty() && back.EntityCount() == 10);
    for (const Uuid id : { broken.GetUuid(first), broken.GetUuid(copy) })
    {
        const Entity root = back.FindByUuid(id), bulb = Below(back, root, "Bulb");
        CHECK(bulb.IsValid() && Intensity(back, root) == 7.0f && Below(back, root, "Shade").IsValid());
        if (bulb.IsValid()) CHECK(back.GetParent(bulb).Get<NameComponent>().name == "Foot");
    }
}

static void TestDuplicateOfAMissingOne() { for (const bool placed : { false, true }) DuplicateOfAMissingOne(placed); }

// A lamp in a room in a house, and the lamp's file goes: what a scene changed in the house is there again with it, however it comes back.
static void TestTwoDeepWhileOneIsAway()
{
    const char* const kHouse = "assets/prefabs/house.dxprefab";
    ProjectBridge bridge;
    Scene scene;
    Entity lamp = BuildLamp(scene, bridge);
    lamp.Get<TransformComponent>().scale = { 2, 2, 2 };
    CHECK(Prefabs::Make(scene, lamp, kLamp, bridge).ok);                         // (its parts keep the ids they have)
    Entity house = scene.CreateEntity("House"), room = scene.CreateEntity("Room", house);
    scene.CreateEntity("Book", scene.CreateEntity("Shelf", room));
    scene.SetParent(lamp, room);
    lamp.Get<NameComponent>().name = "Left";
    CHECK(Prefabs::Make(scene, room, kRoom, bridge).ok && Prefabs::Make(scene, house, kHouse, bridge).ok);
    const Uuid firstHouse = scene.GetUuid(house), firstBulb = scene.GetUuid(Below(scene, house, "Bulb"));

    Entity second = Prefabs::Place(scene, kHouse, bridge);
    const Uuid id = scene.GetUuid(second);
    Below(scene, second, "Bulb").Get<LightComponent>().range = 3.0f;
    scene.DestroyEntity(Below(scene, second, "Foot"));
    Entity basket = scene.CreateEntity("Basket", Below(scene, second, "Room"));
    scene.SetParent(Below(scene, second, "Book"), basket);                       // moved below something of the scene's own ...
    scene.DestroyEntity(Below(scene, second, "Shelf"));                          // ... and what it was below deleted
    const std::string text = SaveText(scene, bridge);
    const size_t all = scene.EntityCount();
    const auto files = bridge.files;

    const auto whole = [&](Scene& s, Uuid root, const char* above)
    {
        Entity e = s.FindByUuid(root), book = Below(s, e, "Book"), bulb = Below(s, e, "Bulb"), left = Below(s, e, "Left");
        CHECK(book.IsValid() && bulb.IsValid() && left.IsValid() && !Below(s, e, "Foot").IsValid() && !Below(s, e, "Shelf").IsValid());
        if (!book.IsValid() || !bulb.IsValid() || !left.IsValid())
        {
            std::printf("    below %s (%s): book %d, bulb %d, left %d\n", root.ToString().c_str(), above, book.IsValid(), bulb.IsValid(), left.IsValid());
            return;
        }
        CHECK(s.GetParent(book).Get<NameComponent>().name == above);
        CHECK(bulb.Get<LightComponent>().range == 3.0f && left.Get<TransformComponent>().scale.x == 2.0f);
    };
    whole(scene, id, "Basket");

    bridge.files.erase(kLamp);
    Scene broken;
    CHECK(SceneSerializer::Load(text, broken, bridge).ok);
    Entity mine = broken.FindByUuid(id);
    CHECK(Below(broken, mine, "Book").IsValid() && !Below(broken, mine, "Bulb").IsValid());
    std::string why;
    CHECK(!Prefabs::Unpack(broken, mine, &why) && !why.empty());
    Entity left = Below(broken, mine, "Left");
    CHECK(!Prefabs::CanMove(broken, left, Entity()) && !Prefabs::CanMove(broken, Below(broken, mine, "Room"), Entity()));
    CHECK(Prefabs::CanMove(broken, left, Below(broken, mine, "Room")) && Prefabs::CanMove(broken, mine, Entity()));
    const std::string once = SaveText(broken, bridge);
    Scene again;
    CHECK(SceneSerializer::Load(once, again, bridge).ok && SameText(once, SaveText(again, bridge)));

    // what its place is given meanwhile stays, whether the file is back before the scene is saved or after
    left.Add<LightComponent>().range = 9.0f;
    for (const bool before : { false, true })
    {
        bridge.files.erase(kLamp);
        Scene s;
        CHECK(SceneSnapshot::RestoreText(SceneSerializer::Save(broken, bridge, { .snapshot = true }).text, s, bridge).ok);
        if (before) { bridge.files = files; s.DestroyEntity(Prefabs::Place(s, kLamp, bridge)); }
        const std::string saved = SaveText(s, bridge);
        bridge.files = files;
        Scene back;
        CHECK(SceneSerializer::Load(saved, back, bridge).ok && back.EntityCount() == all);
        whole(back, id, "Basket");
        Entity l = Below(back, back.FindByUuid(id), "Left");
        CHECK(l.Has<LightComponent>() && l.Get<LightComponent>().range == 9.0f);
    }

    // saved without the lamp, then opened without any of them, and duplicated: each is whole again, with parts of its own
    bridge.files.clear();
    Scene none;
    CHECK(SceneSerializer::Load(once, none, bridge).ok);
    Entity copy = none.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(none, none.FindByUuid(id).Id(), none, copy.Id());
    Prefabs::Detach(none, copy);
    const Uuid copyId = none.GetUuid(copy);
    const std::string twice = SaveText(none, bridge);
    bridge.files = files;
    Scene both;
    const auto r = SceneSerializer::Load(twice, both, bridge);
    CHECK(r.ok && r.warnings.empty());
    for (const std::string& w : r.warnings) std::printf("    %s\n", w.c_str());
    whole(both, id, "Basket");
    whole(both, copyId, "Room");                                                 // (the basket was not duplicated)
    CHECK(both.EntityCount() > all);

    // Revert while it is away forgets changes, not which ids its parts have
    bridge.files.erase(kLamp);
    CHECK(SceneSerializer::Load(text, broken, bridge).ok);
    CHECK(Prefabs::Revert(broken, broken.FindByUuid(firstHouse), bridge).ok);
    const std::string reverted = SaveText(broken, bridge);
    bridge.files = files;
    CHECK(SceneSerializer::Load(reverted, broken, bridge).ok && broken.FindByUuid(firstBulb).IsValid());

    // a lamp that was deleted comes back whole or not at all
    scene.DestroyEntity(Below(scene, scene.FindByUuid(id), "Left"));
    const std::string without = SaveText(scene, bridge);
    bridge.files.erase(kLamp);
    CHECK(SceneSerializer::Load(without, broken, bridge).ok);
    for (const Prefabs::Change& change : Prefabs::Changes(broken, broken.FindByUuid(id), bridge))
        if (change.kind == Prefabs::Change::Kind::Removed && change.name == "Left") { const auto o = Prefabs::RevertChange(broken, broken.FindByUuid(id), change, bridge); CHECK(!o.ok && !o.error.empty()); }
    CHECK(!Below(broken, broken.FindByUuid(id), "Left").IsValid());
}

// Any edits to copies of prefabs in prefabs, saved and opened several times with any of the files away: the scene is the same once they are back.
// (400 of them take the better part of a minute in Debug: two processes do half each, side by side)
static unsigned g_firstSeed = 1, g_lastSeed = 200;
static void TestAnyEditsWithAnyAway()
{
    const char* const kHouse = "assets/prefabs/house.dxprefab";
    int differ = 0;
    for (unsigned seed = g_firstSeed; seed <= g_lastSeed; ++seed)
    {
        std::mt19937 random(seed);
        const auto pick = [&](size_t n) { return n ? static_cast<size_t>(random() % n) : 0; };
        ProjectBridge bridge;
        Scene scene;
        Entity lamp = BuildLamp(scene, bridge);
        if (seed % 2) lamp.Get<TransformComponent>().scale = { 2, 2, 2 };
        CHECK(Prefabs::Make(scene, lamp, kLamp, bridge).ok);
        Entity house = scene.CreateEntity("House"), room = scene.CreateEntity("Room", house);
        scene.CreateEntity("Book", scene.CreateEntity("Shelf", room));
        if (seed % 3) scene.SetParent(lamp, room); else Prefabs::Place(scene, kLamp, bridge, room);
        Prefabs::Place(scene, kLamp, bridge, house);
        CHECK(Prefabs::Make(scene, room, kRoom, bridge).ok && Prefabs::Make(scene, house, kHouse, bridge).ok);
        Prefabs::Place(scene, kHouse, bridge);
        Prefabs::Place(scene, kRoom, bridge);

        const auto all = [&] { std::vector<Entity> list, pending = scene.GetRoots(); while (!pending.empty()) { const Entity e = pending.back(); pending.pop_back(); list.push_back(e); for (const Entity& c : scene.GetChildren(e)) pending.push_back(c); } return list; };
        for (size_t edits = 1 + pick(8); edits-- > 0;)
        {
            std::vector<Entity> list = all();
            Entity e = list[pick(list.size())];
            switch (pick(6))
            {
            case 0: e.Get<TransformComponent>().position.y = static_cast<float>(1 + pick(50)); break;
            case 1: e.Get<TransformComponent>().scale.x = static_cast<float>(2 + pick(5)); break;
            case 2: if (scene.GetParent(e).IsValid()) scene.DestroyEntity(e); break;
            case 3: scene.CreateEntity("Added " + std::to_string(edits), e); break;
            case 4: if (!e.Has<LightComponent>()) e.Add<LightComponent>(); e.Get<LightComponent>().range = static_cast<float>(1 + pick(9)); break;
            case 5: if (Entity to = list[pick(list.size())]; to != e && scene.GetParent(e).IsValid()) scene.SetParent(e, to); break;       // (a cycle is refused)
            }
        }
        const std::string text = SaveText(scene, bridge);
        const auto files = bridge.files;
        Scene plain;
        CHECK(SceneSerializer::Load(text, plain, bridge).ok);

        std::string kept = text;
        std::string gone;
        for (size_t times = 1 + pick(3); times-- > 0;)
        {
            bridge.files = files;
            gone += " |";
            for (const char* file : { kLamp, kRoom, kHouse }) if (pick(2)) { bridge.files.erase(file); gone += std::string(" ") + file; }
            Scene broken;
            CHECK(SceneSerializer::Load(kept, broken, bridge).ok);
            kept = SaveText(broken, bridge);
        }
        bridge.files = files;
        Scene back;
        CHECK(SceneSerializer::Load(kept, back, bridge).ok);
        // (in full: every entity with all it has)
        const auto full = [&](Scene& s)
        {
            std::map<std::string, std::string> entities;
            const Json::Value doc = Json::Parse(SceneSerializer::Save(s, bridge, { .snapshot = true }).text).value;
            for (size_t i = 0; i < doc["entities"].Size(); ++i)
            {
                Json::Value entity = doc["entities"].At(i);
                entity.Erase("children");
                if (Json::Value* renderer = entity.Find("meshRenderer"))         // (by what they are: the table's order is another one)
                    for (size_t k = 0; k < (*renderer)["materials"].Size(); ++k)
                        if (Json::Value& m = *renderer->Find("materials")->Element(k); m.Has("material")) m = Json::Value(doc["materials"].At(static_cast<size_t>(m["material"].AsInt(0))));
                entities[entity["id"].AsString()] = entity.Dump(0);
            }
            return entities;
        };
        const auto was = full(plain), is = full(back);
        if (was == is) continue;
        if (++differ > 3) continue;
        std::printf("    seed %u, away%s: %zu entities, now %zu\n", seed, gone.c_str(), was.size(), is.size());
        for (const auto& [id, what] : was)
            if (const auto it = is.find(id); it == is.end()) std::printf("      lost %.200s\n", what.c_str());
            else if (it->second != what) std::printf("      was %.600s\n      is  %.600s\n", what.c_str(), it->second.c_str());
        for (const auto& [id, what] : is) if (!was.count(id)) std::printf("      new  %.200s\n", what.c_str());
        if (differ == 1) std::printf("%s\n----\n%s\n", text.c_str(), kept.c_str());
    }
    if (differ) std::printf("    %d of 400 differ\n", differ);
    CHECK(differ == 0);
}

static void TestMaterialsAndDetach()
{
    ProjectBridge bridge;
    Scene scene;
    CHECK(Prefabs::Make(scene, BuildLamp(scene, bridge), kLamp, bridge).ok);
    Entity one = scene.FirstRoot(), two = Prefabs::Place(scene, kLamp, bridge);
    auto& mine = Below(scene, two, "Foot").Get<MeshRendererComponent>().materials[0];
    const auto shared = mine;
    const auto own = Prefabs::OwnMaterial(scene, Below(scene, two, "Foot"), mine);
    CHECK(own != shared && mine == own && own->GetProperties().roughness == 0.3f && own->GetName() == "brass");
    CHECK(Below(scene, one, "Foot").Get<MeshRendererComponent>().materials[0] == shared);
    CHECK(Prefabs::OwnMaterial(scene, Below(scene, two, "Foot"), own) == own && Prefabs::Changes(scene, two, bridge).empty());
    own->SetRoughness(0.9f);
    const auto changes = Prefabs::Changes(scene, two, bridge);
    CHECK(changes.size() == 1 && changes[0].path == "meshRenderer/materials/0/material/roughness");

    // a part taken for itself (what Duplicate makes) belongs to nothing
    Entity pole = Below(scene, one, "Pole");
    PrefabComponent mark = pole.Get<PrefabComponent>();
    Entity duplicate = scene.CreateEntity("Pole 2", one);
    duplicate.Add<PrefabComponent>(mark);
    Prefabs::Detach(scene, duplicate);
    CHECK(!duplicate.Has<PrefabComponent>() && pole.Has<PrefabComponent>());
    Scene loaded;
    RoundTrip(scene, bridge, loaded);
}

// A scene with a lot of copies: how long saving, opening and an undo step take (printed; the limits only catch something going wrong).
static void TestMany()
{
    ProjectBridge bridge;
    Scene scene;
    CHECK(Prefabs::Make(scene, BuildLamp(scene, bridge), kLamp, bridge).ok);
    for (int i = 1; i < 1000; ++i) Prefabs::Place(scene, kLamp, bridge).Get<TransformComponent>().position.x = static_cast<float>(i);
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto ms = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
    const auto t0 = now();
    const std::string text = SaveText(scene, bridge);
    const auto t1 = now();
    Scene loaded;
    CHECK(SceneSerializer::Load(text, loaded, bridge).ok && loaded.EntityCount() == 5000);
    const auto t2 = now();
    SceneSnapshot step;
    CHECK(step.Take(scene, bridge).ok);
    const auto t3 = now();
    std::printf("    1000 copies of 5: saved in %.0f ms (%zu KB), opened in %.0f ms, an undo step in %.0f ms\n", ms(t0, t1), text.size() / 1024, ms(t1, t2), ms(t2, t3));
    CHECK(ms(t0, t1) < 20000.0 && ms(t1, t2) < 20000.0);
}

// A component that this build does not have goes along with a prefab, into its copies and back into the files.
static void TestAComponentThatIsUnknown()
{
    const auto has = [](Entity e, const char* text)
    {
        const UnloadedComponent* kept = e.IsValid() ? e.TryGet<UnloadedComponent>() : nullptr;
        const UnloadedComponent::Part* part = kept ? kept->Find("guard") : nullptr;
        return part && Json::Parse(part->text).value.SameAs(Json::Parse(text).value);
    };
    ProjectBridge bridge;
    Scene scene;
    const auto r = SceneSerializer::Load(R"({ "format": "dxengine.scene", "version": 2, "entities": [
        { "id": "00000000000000a1", "name": "Hut" },
        { "id": "00000000000000a2", "name": "Man", "parent": "00000000000000a1", "guard": { "sees": 12, "calls": "Halt" } } ] })", scene, bridge);
    CHECK(r.ok && r.warnings.empty());
    CHECK(Prefabs::Make(scene, scene.FindByName("Hut"), kLamp, bridge).ok && bridge.files[kLamp].find("\"guard\"") != std::string::npos);
    Entity second = Prefabs::Place(scene, kLamp, bridge);
    CHECK(second.IsValid());
    if (!second.IsValid()) return;
    CHECK(has(Below(scene, second, "Man"), R"({ "sees": 12, "calls": "Halt" })"));
    CHECK(Prefabs::Changes(scene, second, bridge).empty() && SaveText(scene, bridge).find("\"guard\"") == std::string::npos);     // the prefab says it
    Scene loaded;
    RoundTrip(scene, bridge, loaded);
    size_t men = 0;
    for (Entity copy : Prefabs::Copies(loaded, kLamp)) men += has(Below(loaded, copy, "Man"), R"({ "sees": 12, "calls": "Halt" })");
    CHECK(men == 2);
}

static void TestDiff()
{
    using Json::Value;
    const Value a = Json::Parse(R"({ "x": 1, "list": [1, 2], "o": { "a/b": 1, "t~": true }, "gone": 1, "m": [ { "r": 1 }, { "r": 2, "c": 3 } ] })").value;
    const Value b = Json::Parse(R"({ "x": 1.0, "list": [1, 3], "o": { "a/b": 2, "t~": false }, "new": { "q": 1 }, "m": [ { "r": 1 }, { "r": 5 } ] })").value;
    Value set = Value::MakeObject();
    std::vector<std::string> unset;
    PrefabText::Diff(a, b, "", set, unset);
    CHECK(set.Size() == 5 && set.Has("list") && set.Has("o/a~1b") && set.Has("o/t~0") && set.Has("new") && set.Has("m/1/r"));
    CHECK(unset.size() == 2);
    Value c = a;
    for (const std::string& path : set.Keys()) CHECK(PrefabText::Set(c, path, set[path]));
    for (const std::string& path : unset) CHECK(PrefabText::Unset(c, path));
    CHECK(c.SameAs(b));
    CHECK(!PrefabText::Set(c, "nothing/here", Value(1)) && !PrefabText::Set(c, "m/7/r", Value(1)) && !PrefabText::Unset(c, "m/x/r"));
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc > 1 && std::string(argv[1]) == "--more-edits")
    {
        g_firstSeed = 201; g_lastSeed = 400;
        TestAnyEditsWithAnyAway();
        std::printf(g_failed ? "%d checks failed\n" : "all passed\n", g_failed);
        return g_failed ? 1 : 0;
    }
    const struct { const char* name; void (*run)(); } tests[] = {
        { "Diff", TestDiff }, { "MakeAndPlace", TestMakeAndPlace }, { "OwnChanges", TestOwnChanges }, { "Update", TestUpdate }, { "Revert", TestRevert },
        { "Many", TestMany }, { "Nested", TestNested }, { "References", TestReferences }, { "Missing", TestMissing }, { "NothingIsLostWhileOneIsAway", TestNothingIsLostWhileOneIsAway }, { "DuplicateOfAMissingOne", TestDuplicateOfAMissingOne }, { "TwoDeepWhileOneIsAway", TestTwoDeepWhileOneIsAway }, { "AnyEditsWithAnyAway", TestAnyEditsWithAnyAway }, { "MaterialsAndDetach", TestMaterialsAndDetach }, { "AComponentThatIsUnknown", TestAComponentThatIsUnknown } };
    for (const auto& test : tests)
    {
        const int before = g_failed;
        test.run();
        std::printf("%s %s\n", g_failed == before ? "ok    " : "FAILED", test.name);
    }
    std::printf(g_failed ? "%d checks failed\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
